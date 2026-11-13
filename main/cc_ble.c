// cc_ble.c - NimBLE central engine. See cc_ble.h for the threading contract.
//
// Connection flow: CONNECT event -> MTU exchange -> probe candidate service
// UUIDs (NUS, FFF0, FFE0, AE00) -> list characteristics, pick write/notify
// by property -> subscribe via a 0x2902 CCCD write when present -> LINKED.
#include "cc_ble.h"

#include <string.h>

#include "cc_cmd.h"
#include "esp_err.h"
#include "esp_log.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_id.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"

static const char *TAG = "cc_ble";

#define CC_SCAN_DEFAULT_MS 8000
#define CC_CONN_TIMEOUT_MS 4000
#define CC_MACRO_GAP_MS 300

// Nordic UART Service + the three transparent-UART families most BLE serial
// adapters use (JDY FFF0, HM-10 FFE0, Telink AE00).
static const ble_uuid128_t CC_SVC_NUS = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
static const ble_uuid16_t CC_SVC_FFF0 =
    BLE_UUID16_INIT(0xfff0);
static const ble_uuid16_t CC_SVC_FFE0 =
    BLE_UUID16_INIT(0xffe0);
static const ble_uuid16_t CC_SVC_AE00 =
    BLE_UUID16_INIT(0xae00);
static const ble_uuid_t *const CC_SVC_CANDIDATES[] = {
    &CC_SVC_NUS.u, &CC_SVC_FFF0.u, &CC_SVC_FFE0.u, &CC_SVC_AE00.u,
};
#define CC_SVC_CAND_COUNT \
    (sizeof(CC_SVC_CANDIDATES) / sizeof(CC_SVC_CANDIDATES[0]))

typedef struct {
    char name[24];
    ble_addr_t addr;
    int8_t rssi;
} cc_dev_t;

static QueueHandle_t s_app_q;
static SemaphoreHandle_t s_lock;

static cc_dev_t s_devs[CC_BLE_DEV_MAX];
static uint8_t s_dev_count;
static volatile uint8_t s_scanning;

static uint16_t s_conn;
static bool s_connected;
static char s_peer_name[24];
static int8_t s_peer_rssi;
static uint16_t s_mtu;
static uint8_t s_svc_idx;
static bool s_svc_found;
static uint16_t s_svc_start, s_svc_end;
static uint16_t s_write_h;
static bool s_write_no_rsp;
static uint16_t s_notify_h;
static uint16_t s_cccd_h;
static volatile bool s_link_ready;

static QueueHandle_t s_send_q;
static void send_task_entry(void *arg);

static void post(uint8_t kind, const char *note) {
    cc_ble_ev_t ev = { .kind = kind };
    if (note) strlcpy(ev.note, note, sizeof(ev.note));
    if (kind == CC_BLE_EV_SCAN) {
        ev.dev_count = s_dev_count;
        ev.scanning = s_scanning;
    } else if (kind == CC_BLE_EV_LINKED) {
        strlcpy(ev.name, s_peer_name, sizeof(ev.name));
        ev.rssi = s_peer_rssi;
        ev.mtu = s_mtu;
    }
    xQueueSend(s_app_q, &ev, 0);   // never block the host task
}

static void link_reset(void) {
    s_connected = false;
    s_link_ready = false;
    s_svc_idx = 0;
    s_svc_found = false;
    s_write_h = 0;
    s_write_no_rsp = false;
    s_notify_h = 0;
    s_cccd_h = 0;
}

static void fail_link(const char *note) {
    if (s_conn) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    link_reset();
    post(CC_BLE_EV_CLOSED, note);
}

// ---------------------------------------------------------------------------
// GATT discovery chain
// ---------------------------------------------------------------------------

static int on_chr_disc(uint16_t conn, const struct ble_gatt_error *err,
                       const struct ble_gatt_chr *chr, void *arg);
static int on_dsc_disc(uint16_t conn, const struct ble_gatt_error *err,
                       uint16_t chr_val_handle,
                       const struct ble_gatt_dsc *dsc, void *arg);
static int on_svc_disc(uint16_t conn, const struct ble_gatt_error *err,
                       const struct ble_gatt_svc *svc, void *arg);

static void finish_link(void) {
    // Called once a write characteristic exists. Subscribe if a notify
    // characteristic with a CCCD was found; adapters without either push
    // data unprompted, so LINKED is not gated on the subscription write.
    if (s_notify_h && s_cccd_h) {
        static const uint16_t enable = 0x0001;
        ble_gattc_write_flat(s_conn, s_cccd_h, &enable, sizeof(enable),
                             NULL, NULL);
    }
    s_link_ready = true;
    post(CC_BLE_EV_LINKED, NULL);
}

static int on_dsc_disc(uint16_t conn, const struct ble_gatt_error *err,
                       uint16_t chr_val_handle,
                       const struct ble_gatt_dsc *dsc, void *arg) {
    (void)arg;
    (void)chr_val_handle;
    if (conn != s_conn) return 0;
    if (err && err->status == BLE_HS_EDONE) {
        finish_link();
        return 0;
    }
    if (err) {
        fail_link("DESC ERR");
        return 0;
    }
    if (dsc && dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
        dsc->uuid.u16.value == 0x2902) {
        s_cccd_h = dsc->handle;
    }
    return 0;
}

static int on_chr_disc(uint16_t conn, const struct ble_gatt_error *err,
                       const struct ble_gatt_chr *chr, void *arg) {
    (void)arg;
    if (conn != s_conn) return 0;
    if (err && err->status == BLE_HS_EDONE) {
        if (!s_write_h) {
            fail_link("NO WRITE CHR");
            return 0;
        }
        if (s_notify_h) {
            // CCCD lives between the notify value handle and the service end.
            uint16_t start = (uint16_t)(s_notify_h + 1);
            ble_gattc_disc_all_dscs(s_conn, start, s_svc_end, on_dsc_disc,
                                    NULL);
        } else {
            finish_link();
        }
        return 0;
    }
    if (err || !chr) {
        fail_link("CHR ERR");
        return 0;
    }
    if (!s_write_h &&
        (chr->properties & (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP))) {
        s_write_h = chr->val_handle;
        s_write_no_rsp = (chr->properties & BLE_GATT_CHR_F_WRITE_NO_RSP) &&
                         !(chr->properties & BLE_GATT_CHR_F_WRITE);
    }
    if (!s_notify_h &&
        (chr->properties & (BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_INDICATE))) {
        s_notify_h = chr->val_handle;
    }
    return 0;
}

static int on_svc_disc(uint16_t conn, const struct ble_gatt_error *err,
                       const struct ble_gatt_svc *svc, void *arg) {
    (void)arg;
    if (conn != s_conn) return 0;
    if (err && err->status == BLE_HS_EDONE) {
        if (s_svc_found) {
            ble_gattc_disc_all_chrs(s_conn, s_svc_start, s_svc_end,
                                    on_chr_disc, NULL);
        } else if (++s_svc_idx < CC_SVC_CAND_COUNT) {
            ble_gattc_disc_svc_by_uuid(s_conn, CC_SVC_CANDIDATES[s_svc_idx],
                                       on_svc_disc, NULL);
        } else {
            fail_link("NO UART SVC");
        }
        return 0;
    }
    if (err || !svc) {
        fail_link("SVC ERR");
        return 0;
    }
    s_svc_found = true;
    s_svc_start = svc->start_handle;
    s_svc_end = svc->end_handle;
    return 0;
}

// ---------------------------------------------------------------------------
// GAP events (scan results, connect, MTU, notifications, disconnect)
// ---------------------------------------------------------------------------

static void devs_upsert(const ble_addr_t *addr, const char *name,
                        uint8_t name_len, int8_t rssi) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t i = 0;
    while (i < s_dev_count &&
           !(s_devs[i].addr.type == addr->type &&
             memcmp(s_devs[i].addr.val, addr->val, 6) == 0)) {
        i++;
    }
    if (i == CC_BLE_DEV_MAX) {
        xSemaphoreGive(s_lock);
        return;   // list full this window; rescan to see more
    }
    if (i == s_dev_count) s_dev_count++;
    s_devs[i].addr = *addr;
    s_devs[i].rssi = rssi;
    uint8_t n = name_len < sizeof(s_devs[i].name) - 1
                    ? name_len : (uint8_t)(sizeof(s_devs[i].name) - 1);
    memcpy(s_devs[i].name, name, n);
    s_devs[i].name[n] = '\0';
    xSemaphoreGive(s_lock);
}

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        struct ble_hs_adv_fields f;
        if (ble_hs_adv_parse_fields(&f, event->disc.data,
                                    event->disc.length_data) != 0) {
            return 0;
        }
        if (f.name_len == 0) return 0;   // unnamed: unusable row
        devs_upsert(&event->disc.addr, (const char *)f.name, f.name_len,
                    event->disc.rssi);
        post(CC_BLE_EV_SCAN, NULL);
        return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        s_scanning = 0;
        post(CC_BLE_EV_SCAN, NULL);
        return 0;
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            post(CC_BLE_EV_CLOSED, "CONN FAIL");
            return 0;
        }
        s_conn = event->connect.conn_handle;
        s_connected = true;
        ble_gattc_exchange_mtu(s_conn, NULL, NULL);
        ble_gattc_disc_svc_by_uuid(s_conn, CC_SVC_CANDIDATES[0],
                                   on_svc_disc, NULL);
        return 0;
    case BLE_GAP_EVENT_MTU:
        if (event->mtu.conn_handle == s_conn) s_mtu = event->mtu.value;
        return 0;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (event->notify_rx.conn_handle != s_conn) return 0;
        // Walk the mbuf chain: ble_hs_mbuf_to_flat has no offset parameter,
        // so re-calling it would restart from byte 0 every chunk.
        for (struct os_mbuf *om = event->notify_rx.om; om;
             om = SLIST_NEXT(om, om_next)) {
            const uint8_t *p = om->om_data;
            uint16_t left = om->om_len;
            while (left > 0) {
                uint16_t take = left > sizeof(((cc_ble_ev_t *)0)->data)
                                    ? (uint16_t)sizeof(((cc_ble_ev_t *)0)->data)
                                    : left;
                cc_ble_ev_t ev = { .kind = CC_BLE_EV_RX, .len = take };
                memcpy(ev.data, p, take);
                xQueueSend(s_app_q, &ev, 0);
                p += take;
                left = (uint16_t)(left - take);
            }
        }
        return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT:
        if (!s_connected) return 0;
        link_reset();
        post(CC_BLE_EV_CLOSED, "LINK LOST");
        return 0;
    default:
        return 0;
    }
}

// ---------------------------------------------------------------------------
// Host lifecycle
// ---------------------------------------------------------------------------

static uint8_t s_own_addr_type;

static void on_sync(void) {
    if (ble_hs_util_ensure_addr(0) != 0 ||
        ble_hs_id_infer_auto(0, &s_own_addr_type) != 0) {
        ESP_LOGE(TAG, "addr setup failed");
        return;
    }
    cc_ble_scan_start(CC_SCAN_DEFAULT_MS);
}

static void on_reset(int reason) {
    ESP_LOGE(TAG, "host reset: %d", reason);
    link_reset();
    s_scanning = 0;
    post(CC_BLE_EV_CLOSED, "HOST RESET");
}

static void host_task(void *arg) {
    (void)arg;
    nimble_port_run();   // returns only on nimble_port_stop()
    vTaskDelete(NULL);
}

void cc_ble_init(QueueHandle_t app_q) {
    s_app_q = app_q;
}

void cc_ble_boot(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    s_send_q = xQueueCreate(8, sizeof(uint8_t));
    if (!s_send_q) return;
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed");
        return;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    xTaskCreate(host_task, "cc_nimble", NIMBLE_HS_STACK_SIZE, NULL,
                configMAX_PRIORITIES - 4, NULL);
    xTaskCreate(send_task_entry, "cc_send", 3072, NULL, 3, NULL);
}

uint8_t cc_ble_scan_snapshot(cc_ble_dev_t *out, uint8_t max) {
    if (!out) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t n = s_dev_count < max ? s_dev_count : max;
    for (uint8_t i = 0; i < n; i++) {
        strlcpy(out[i].name, s_devs[i].name, sizeof(out[i].name));
        out[i].rssi = s_devs[i].rssi;
    }
    xSemaphoreGive(s_lock);
    return n;
}

void cc_ble_scan_start(uint16_t duration_ms) {
    if (s_connected || s_link_ready) return;
    struct ble_gap_disc_params p = {
        .itvl = 0, .window = 0, .filter_policy = 0,
        .limited = 0, .passive = 0, .filter_duplicates = 1,
    };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_dev_count = 0;
    xSemaphoreGive(s_lock);
    if (ble_gap_disc(s_own_addr_type, duration_ms, &p, gap_event, NULL) ==
        0) {
        s_scanning = 1;
        post(CC_BLE_EV_SCAN, NULL);
    }
}

void cc_ble_connect(uint8_t idx) {
    if (s_connected || s_scanning) {
        if (s_scanning) {
            ble_gap_disc_cancel();
            s_scanning = 0;
        } else {
            return;
        }
    }
    ble_addr_t addr;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (idx >= s_dev_count) {
        xSemaphoreGive(s_lock);
        post(CC_BLE_EV_CLOSED, "DEV GONE");
        return;
    }
    addr = s_devs[idx].addr;
    strlcpy(s_peer_name, s_devs[idx].name, sizeof(s_peer_name));
    s_peer_rssi = s_devs[idx].rssi;
    xSemaphoreGive(s_lock);

    struct ble_gap_conn_params cp = {
        .scan_itvl = 16, .scan_window = 16,
        .itvl_min = BLE_GAP_INITIAL_CONN_ITVL_MIN,
        .itvl_max = BLE_GAP_INITIAL_CONN_ITVL_MAX,
        .latency = BLE_GAP_INITIAL_CONN_LATENCY,
        .supervision_timeout = BLE_GAP_INITIAL_SUPERVISION_TIMEOUT,
        .min_ce_len = 0, .max_ce_len = 0,
    };
    if (ble_gap_connect(s_own_addr_type, &addr, CC_CONN_TIMEOUT_MS, &cp,
                        gap_event, NULL) != 0) {
        post(CC_BLE_EV_CLOSED, "CONN FAIL");
    }
}

bool cc_ble_ready(void) {
    return s_link_ready;
}

void cc_ble_disconnect(void) {
    if (s_connected && s_conn) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

// ---------------------------------------------------------------------------
// Send pump: one queued command index expands to its lines, paced
// ---------------------------------------------------------------------------

static void send_one_line(const char *line) {
    char buf[CC_CMD_LINE_MAX + 3];
    int n = snprintf(buf, sizeof(buf), "%s\r\n", line);
    if (n <= 0) return;
    if (n > (int)sizeof(buf)) n = (int)sizeof(buf);
    int rc;
    if (s_write_no_rsp) {
        rc = ble_gattc_write_no_rsp_flat(s_conn, s_write_h, buf,
                                         (uint16_t)n);
    } else {
        rc = ble_gattc_write_flat(s_conn, s_write_h, buf, (uint16_t)n,
                                  NULL, NULL);
    }
    if (rc != 0) ESP_LOGW(TAG, "write rc=%d", rc);
}

void send_task_entry(void *arg) {
    (void)arg;
    uint8_t cmd;
    for (;;) {
        if (xQueueReceive(s_send_q, &cmd, portMAX_DELAY) != pdTRUE) continue;
        uint16_t lines = cc_cmd_line_count(cmd);
        for (uint16_t i = 0; i < lines; i++) {
            if (!s_link_ready) break;
            send_one_line(cc_cmd_line(cmd, i));
            if (i + 1 < lines) vTaskDelay(pdMS_TO_TICKS(CC_MACRO_GAP_MS));
        }
        cc_ble_ev_t ev = { .kind = CC_BLE_EV_SENT };
        xQueueSend(s_app_q, &ev, 0);
    }
}

void cc_ble_send(uint8_t cmd_idx) {
    if (!s_link_ready) return;
    xQueueSend(s_send_q, &cmd_idx, 0);
}
