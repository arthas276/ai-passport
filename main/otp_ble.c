// otp_ble.c - NimBLE Nordic UART Service transport for the link console.
// Lifecycle mirrors main/demo_ble.c (proven init/teardown pattern); the task
// that owns the link page calls start/stop so no button callback ever blocks.
#include "otp_ble.h"

#include "otp_link.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <string.h>

/* ESP-IDF NimBLE 没有公开头声明此函数（官方例程同样 extern 后调用）；
 * 它把 NVS 持久化的 bond 存储回调接进 ble_hs_cfg。 */
extern void ble_store_config_init(void);

static const char *TAG = "otp_ble";
static const char *DEVICE_NAME = "OTP-LINK";

/* 6E400001-B5A3-F393-E0A9-E50E24DCCA9E Nordic UART Service. */
static const ble_uuid128_t NUS_SVC_UUID =
    BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                     0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E);
static const ble_uuid128_t NUS_RX_UUID =
    BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                     0x93, 0xF3, 0xA3, 0xB5, 0x02, 0x00, 0x40, 0x6E);
static const ble_uuid128_t NUS_TX_UUID =
    BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                     0x93, 0xF3, 0xA3, 0xB5, 0x03, 0x00, 0x40, 0x6E);

static SemaphoreHandle_t s_host_stopped;
static TaskHandle_t s_host_task;
static QueueHandle_t s_line_q;
static uint8_t s_addr_type;
static bool s_initialized;
static volatile bool s_start_requested;
static volatile bool s_stopping;
static volatile int s_conn_handle = -1;
/* 连接代次:标识"当前这条连接"。CONNECT 成功、DISCONNECT、主机复位
 * (on_reset)和 otp_ble_stop 各自增一次,旧的在途应答立刻作废,即使句柄被
 * 新连接复用也不会把残余分片发给错误的对端。只在上面几处变化。 */
static volatile uint32_t s_conn_gen;
static uint16_t s_tx_handle;
static char s_rx_line[OTP_LINK_LINE_MAX];
static size_t s_rx_fill;

static int gap_event(struct ble_gap_event *event, void *arg);

static int advertise(void)
{
    struct ble_hs_adv_fields fields = { 0 };
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t *)DEVICE_NAME;
    fields.name_len = strlen(DEVICE_NAME);
    fields.name_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) return rc;
    struct ble_gap_adv_params params = { 0 };
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    return ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "connect status=%d", event->connect.status);
        if (event->connect.status != 0) {
            (void)advertise();
            return 0;
        }
        s_conn_gen++;
        s_conn_handle = event->connect.conn_handle;
        /* 配对由中心端发起:TX 带加密标志、rx_access 拒绝未加密写入,系统在被拒
         * 后自己补配对/加密,设备不主动发起(设备主动发起的配对请求会被 Windows
         * 拒绝并弹出失败的配对向导)。配过对的对端重连时直接用保存的密钥加密。 */
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnect handle=%d reason=%d", event->disconnect.conn.conn_handle,
                 event->disconnect.reason);
        s_conn_gen++;
        s_conn_handle = -1;
        /* 本回调运行在 NimBLE 主机任务里:断开是配对/绑定/写 NVS 等最重路径的
         * 收尾,顺带记录主机任务栈余量最低值(剩余字节 = 字数×4),真机验收留
         * 证据。 */
        ESP_LOGI(TAG, "host stack hwm bytes: %u",
                 (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
        if (s_start_requested && !s_stopping) (void)advertise();
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* 对端带着旧 bond 再次配对(典型:设备刷机或清存储后主机还留着旧密钥):
         * 删掉旧 bond 接受新配对,避免配对卡死或被无限拒绝。 */
        struct ble_gap_conn_desc desc;
        int rc = ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc);
        if (rc == 0) rc = ble_store_util_delete_peer(&desc.peer_id_addr);
        ESP_LOGI(TAG, "repeat pairing, old bond delete rc=%d", rc);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_PARING_COMPLETE: /* 枚举名如此(NimBLE 历史拼写,少一个 I) */
        ESP_LOGI(TAG, "pairing complete status=%d", event->pairing_complete.status);
        return 0;
    case BLE_GAP_EVENT_SUBSCRIBE:
        /* 事件到达不代表链路已加密:Windows 连上后会先订阅 GATT 服务范围内的
         * Service Changed(未加密也能订阅,与本服务的 TX 无关),reason=2 是断
         * 开时对每个已订阅句柄的补报,reason=3 是已配对对端重连加密后协议栈自
         * 动恢复它保存过的订阅——都不等于新的订阅写入。本服务的 TX 带
         * NOTIFY_INDICATE_ENC:对 TX 的未加密订阅在协议栈权限检查处就被拒、
         * 到不了本回调。本事件只留日志(handle、reason、cur_notify),设备不
         * 据此发起配对(配对由中心端在被拒后自己发起)。 */
        ESP_LOGI(TAG, "subscribe handle=%d reason=%d cur_notify=%d",
                 event->subscribe.attr_handle, event->subscribe.reason,
                 event->subscribe.cur_notify);
        return 0;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu=%d", event->mtu.value);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        struct ble_gap_conn_desc d;
        int fd = ble_gap_conn_find(event->enc_change.conn_handle, &d);
        ESP_LOGI(TAG, "enc change status=%d encrypted=%d bonded=%d key_size=%d",
                 event->enc_change.status,
                 fd == 0 ? d.sec_state.encrypted : -1,
                 fd == 0 ? d.sec_state.bonded : -1,
                 fd == 0 ? d.sec_state.key_size : -1);
        return 0;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_start_requested && !s_stopping) (void)advertise();
        return 0;
    default:
        return 0;
    }
}

static int rx_access(uint16_t conn_handle, uint16_t attr_handle,
                     struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    struct ble_gap_conn_desc desc;
    int fd = ble_gap_conn_find(conn_handle, &desc);
    if (fd != 0 || !desc.sec_state.encrypted) {
        /* 未加密写入一律拒绝,设备不主动发起配对。错误码区分对端:配过对(存储
         * 里能按身份地址读到 LTK)、只是这条链路没加密 → INSUFFICIENT_ENC,对端
         * 会用保存的密钥恢复加密;陌生对端 → INSUFFICIENT_AUTHEN,对端会发起
         * 配对。日志不含写入内容。 */
        bool bonded = false;
        if (fd == 0) {
            struct ble_store_key_sec key_sec;
            struct ble_store_value_sec value_sec;
            memset(&key_sec, 0, sizeof key_sec);
            key_sec.peer_addr = desc.peer_id_addr;
            bonded = ble_store_read_peer_sec(&key_sec, &value_sec) == 0 &&
                     value_sec.ltk_present;
        }
        ESP_LOGW(TAG, "write before encryption refused bonded=%d", bonded);
        return bonded ? BLE_ATT_ERR_INSUFFICIENT_ENC
                      : BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    }
    uint8_t chunk[64];
    uint16_t out_len = 0;
    int rc = ble_hs_mbuf_to_flat(ctxt->om, chunk, sizeof(chunk) - 1u, &out_len);
    if (rc != 0) return BLE_ATT_ERR_UNLIKELY;
    for (uint16_t i = 0; i < out_len; i++) {
        char ch = (char)chunk[i];
        if (ch == '\n' || ch == '\r') {
            if (s_rx_fill == 0) continue;
            s_rx_line[s_rx_fill] = '\0';
            s_rx_fill = 0;
            if (xQueueSend(s_line_q, s_rx_line, 0) != pdTRUE) {
                ESP_LOGW(TAG, "line queue full, dropped");
            }
            continue;
        }
        if (s_rx_fill + 1u >= sizeof(s_rx_line)) {
            s_rx_fill = 0;  /* overflow: discard the line like USB does */
            continue;
        }
        s_rx_line[s_rx_fill++] = ch;
    }
    return 0;
}

static int tx_access(uint16_t conn_handle, uint16_t attr_handle,
                     struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) return 0;
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &NUS_SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &NUS_RX_UUID.u,
                .access_cb = rx_access,
                .flags = BLE_GATT_CHR_F_WRITE,
            },
            {
                .uuid = &NUS_TX_UUID.u,
                .access_cb = tx_access,
                /* 订阅(CCCD 写入)要求已加密的连接:未加密链路上的订阅在协议栈
                 * 的权限检查处就被拒、到不了应用回调,由中心端在被拒后自己发起
                 * 配对,被动收不到 EXPORT 行。 */
                .flags = BLE_GATT_CHR_F_NOTIFY |
                         BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC,
                .val_handle = &s_tx_handle,
            },
            { 0 },
        },
    },
    { 0 },
};

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "host reset: %d", reason);
    /* 主机复位后句柄已失效,继续使用会指向不存在的连接:代次自增让在途的
     * 应答发送立刻作废。 */
    s_conn_gen++;
    s_conn_handle = -1;
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &s_addr_type);
    if (rc == 0 && s_start_requested && !s_stopping) rc = advertise();
    if (rc != 0) ESP_LOGE(TAG, "sync/advertise failed: %d", rc);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    /* nimble_port_run() 在联机页关闭(nimble_port_stop)后返回:此处打印主机
     * 任务在整个联机期间的栈余量最低值(剩余字节 = 字数×4),覆盖配对(密钥
     * 分发、存 NVS)在内的最坏情况,真机验收留证据。 */
    ESP_LOGI(TAG, "host stack hwm bytes: %u",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    xSemaphoreGive(s_host_stopped);
    for (;;) vTaskSuspend(NULL);
}

esp_err_t otp_ble_start(void)
{
    if (s_initialized) return ESP_OK;
    s_stopping = false;
    s_start_requested = true;
    s_conn_handle = -1;
    s_rx_fill = 0;
    if (!s_line_q) {
        s_line_q = xQueueCreate(8, OTP_LINK_LINE_MAX);
        if (!s_line_q) return ESP_ERR_NO_MEM;
    }
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) return err;
    s_initialized = true;
    s_host_stopped = xSemaphoreCreateBinary();
    if (!s_host_stopped) {
        err = ESP_ERR_NO_MEM;
        goto failed_start;
    }
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(s_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(s_svcs);
    if (rc == 0) rc = ble_svc_gap_device_name_set(DEVICE_NAME);
    if (rc != 0) {
        ESP_LOGE(TAG, "gatt setup failed: %d", rc);
        err = ESP_FAIL;
        goto failed_start;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    /* Just Works（NoInputNoOutput，无 MITM，PRD 边界不变）：打开 bonding，
     * 双方互发 LTK+IRK，bond 经 ble_store_config_init() 接 NVS 持久化。
     * 存满（CONFIG_BT_NIMBLE_MAX_BONDS）时 ble_store_util_status_rr 淘汰
     * 最旧一条，新对端总能配上；配过对的对端重连时直接用保存的密钥加密。 */
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    if (xTaskCreatePinnedToCore(host_task, "otp_ble", NIMBLE_HS_STACK_SIZE,
                                NULL, configMAX_PRIORITIES - 4, &s_host_task,
                                NIMBLE_CORE) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto failed_start;
    }
    return ESP_OK;

failed_start:
    s_start_requested = false;
    (void)otp_ble_stop();
    return err;
}

esp_err_t otp_ble_stop(void)
{
    s_start_requested = false;
    if (!s_initialized) return ESP_OK;
    s_stopping = true;
    /* 拆链从这一刻开始:代次自增让在途的应答发送在下一次核对时立刻放弃。 */
    s_conn_gen++;
    if (s_conn_handle >= 0) {
        (void)ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        s_conn_handle = -1;
    }
    (void)ble_gap_adv_stop();
    int rc = nimble_port_stop();
    if (rc != 0) {
        ESP_LOGE(TAG, "nimble_port_stop failed: %d", rc);
        s_stopping = false;
        return ESP_FAIL;
    }
    if (!s_host_stopped ||
        xSemaphoreTake(s_host_stopped, pdMS_TO_TICKS(2000)) != pdTRUE) {
        ESP_LOGE(TAG, "host stop timeout");
        s_stopping = false;
        return ESP_ERR_TIMEOUT;
    }
    if (s_host_task) {
        vTaskDelete(s_host_task);
        s_host_task = NULL;
    }
    nimble_port_deinit();
    if (s_host_stopped) {
        vSemaphoreDelete(s_host_stopped);
        s_host_stopped = NULL;
    }
    s_initialized = false;
    s_stopping = false;
    return ESP_OK;
}

bool otp_ble_ready(void)
{
    return s_initialized && s_conn_handle >= 0;
}

bool otp_ble_pop_line(char *buf, size_t cap)
{
    if (!s_line_q) return false;
    if (cap < OTP_LINK_LINE_MAX) return false;
    return xQueueReceive(s_line_q, buf, 0) == pdTRUE;
}

/* 应答发送的唯一门,入口核对与每次发送前的复核共用:连接代次一致(没有拆链
 * /重建/主机复位/关页)、句柄仍是当前连接,且这条连接已加密。重试间隔内对端
 * 可能拆链、句柄可能被新的(未加密)中心端复用,所以每一次发送之前都要重新
 * 核对快照,不能只在入口查一次。 */
static bool reply_link_valid(int conn_handle, uint32_t conn_gen)
{
    if (s_conn_gen != conn_gen) return false;
    if (s_conn_handle != conn_handle) return false;
    struct ble_gap_conn_desc desc;
    return ble_gap_conn_find(conn_handle, &desc) == 0 &&
           desc.sec_state.encrypted;
}

static bool send_one_notification(int conn_handle, const char *data, size_t len);

bool otp_ble_reply(const char *text)
{
    /* 连接已失效时立即放弃:后续通知与重试都没有意义。 */
    if (!otp_ble_ready()) return false;
    /* 入口把句柄与代次各读一次,之后的门与发送固定用这份快照:门和发送必须
     * 指同一条连接,否则对端拆链、句柄被复用时,重试的剩余分片会发到新链路。 */
    const int conn_handle = s_conn_handle;
    const uint32_t conn_gen = s_conn_gen;
    /* 未加密(配对尚未完成或中途掉加密)的连接一个字节都不发,等中心端完成
     * 配对/加密后再由上层重发指令。 */
    if (!reply_link_valid(conn_handle, conn_gen)) {
        ESP_LOGW(TAG, "reply dropped: link not encrypted");
        return false;
    }
    /* 一条通知最多携带 MTU-3 字节；MTU 尚未协商完成时按默认 23 算。
     * 超长应答（逐行 LIST/EXPORT）拆成连续多条等长通知发送，USB 路径不受影响。
     * 单条通知失败（mbuf 不足或协议栈忙）延时 10 毫秒重试，最多 5 次；重试
     * 先延时再核对再发送，核对结果紧邻发送、不被重试间隔滞后，连接失效就
     * 不再重试。仍失败就放弃本段剩余内容，并补发一个换行（最多 3 次、每次
     * 间隔 10 毫秒），让接收端拿到一条不完整的行，而不是把下一条应答拼进
     * 残行（EXPORT 行被拼接会把密钥读错）。 */
    uint16_t mtu = ble_att_mtu(conn_handle);
    if (mtu < 23u) mtu = 23u;
    size_t chunk_max = (size_t)mtu - 3u;
    size_t len = strlen(text);
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > chunk_max) n = chunk_max;
        bool sent = false;
        for (unsigned attempt = 0u; attempt <= 5u && !sent; ++attempt) {
            /* 先延时再核对:核对结果若隔着重试间隔再用,拆链/句柄复用可能
             * 正好落在这 10 毫秒里,核对就白做了。 */
            if (attempt > 0u) vTaskDelay(pdMS_TO_TICKS(10));
            if (!reply_link_valid(conn_handle, conn_gen)) break; /* 发送途中断开:不再重试 */
            sent = send_one_notification(conn_handle, text + off, n);
        }
        if (!sent) {
            for (unsigned attempt = 0u; attempt < 3u; ++attempt) {
                if (!reply_link_valid(conn_handle, conn_gen)) break;
                if (send_one_notification(conn_handle, "\n", 1u)) break;
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            return false;
        }
        off += n;
    }
    return true;
}

static bool send_one_notification(int conn_handle, const char *data, size_t len)
{
    /* 单次通知发送:只用调用方传入的快照句柄,不回读全局。mbuf 不足或协议栈
     * 忙都算失败,由调用方决定重试;ble_gatts_notify_custom 会接管并释放 om
     * (失败时也释放)。 */
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    if (!om) return false;
    return ble_gatts_notify_custom(conn_handle, s_tx_handle, om) == 0;
}
