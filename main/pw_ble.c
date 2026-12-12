// pw_ble.c - NimBLE Nordic UART Service transport for the link console.
// Lifecycle mirrors main/demo_ble.c (proven init/teardown pattern); the task
// that owns the link page calls start/stop so no button callback ever blocks.
#include "pw_ble.h"

#include "pw_link.h"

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
 * 它把 NVS 持久化的 bond 存储回调接进 ble_hs_cfg。打开 NVS 持久化
 * （CONFIG_BT_NIMBLE_NVS_PERSIST）后，这个函数除了注册存储回调，每次调用还会
 * 先清空内存表再从 NVS 恢复一遍已保存的配对。 */
extern void ble_store_config_init(void);

static const char *TAG = "pw_ble";
static const char *DEVICE_NAME = "PWCARD-LINK";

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
static uint16_t s_tx_handle;
static pw_line_acc_t s_ble_acc;          /* 蓝牙收包组帧(与 USB 各自独立) */
/* 联机任务请求清空累加器的标志:组帧累加器只在 NimBLE 主机任务里复位
 * (rx_access 入口消费),避免与主机任务的喂字节并发读写。 */
static volatile bool s_acc_purge_req;
/* 超长行哨兵(N4):回调上下文不能发送,向行队列投递一个首字节为
 * PW_BLE_TOO_LONG_MARK 的缓冲,联机任务取到后代发「ERR 行太长」。真实主机
 * 的指令行首字节只会是 ASCII 字母,不会撞上 0x01。 */
static const uint8_t s_too_long_mark[PW_LINK_LINE_MAX] = {PW_BLE_TOO_LONG_MARK};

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
        s_conn_handle = event->connect.conn_handle;
        /* 配对由中心端发起:未加密链路上的订阅(TX 带加密标志)和写入(rx_access)
         * 都会被拒绝,系统在被拒后自己补一次配对/加密,设备不主动发起——设备
         * 主动发起的配对请求会被 Windows 拒绝并弹出失败的配对向导。配过对的对端
         * 重连时直接用保存的密钥加密,不再走配对(见 pw_ble_start 的安全设置)。 */
        pw_line_reset(&s_ble_acc); /* N5:累加器按连接独立,主机任务上下文复位 */
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnect handle=%d reason=%d", event->disconnect.conn.conn_handle,
                 event->disconnect.reason);
        s_conn_handle = -1;
        pw_line_reset(&s_ble_acc); /* N5:残行不得跨连接带入下一个对端 */
        if (s_start_requested && !s_stopping) (void)advertise();
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* 对端带着一条旧配对又发起配对:联机页开着就是用户在场,设备上也没有
         * 更细的确认手段,按官方例程处理——丢弃旧配对、接受新配对。 */
        struct ble_gap_conn_desc desc;
        int rc = ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc);
        if (rc == 0) rc = ble_store_util_delete_peer(&desc.peer_id_addr);
        ESP_LOGI(TAG, "repeat pairing, old bond delete rc=%d", rc);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_PARING_COMPLETE: /* 枚举名如此(NimBLE 历史拼写,少一个 I) */
        ESP_LOGI(TAG, "pairing complete status=%d", event->pairing_complete.status);
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        /* NoInputNoOutput(Just Works)下不应出现 passkey 交互,留日志便于排查。 */
        ESP_LOGI(TAG, "passkey action=%d", event->passkey.params.action);
        return 0;
    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGI(TAG, "subscribe handle=%d reason=%d cur=%d val=%d",
                 event->subscribe.attr_handle, event->subscribe.reason,
                 event->subscribe.cur_notify, event->subscribe.cur_indicate);
        /* TX 带 NOTIFY_INDICATE_ENC:未加密的 CCCD 写入在 NimBLE 的权限检查处
         * 就被拒、到不了应用回调,所以本服务的订阅只会在已加密链路上出现(R2)。
         * Windows 连上后会订阅 GATT 服务的 Service Changed 指示(句柄在 GAP/
         * GATT 服务范围内),与本服务的 TX 无关;只有 attr_handle ==
         * s_tx_handle + 1 才是订阅了 TX。本事件只留日志。
         * reason 有三个来源(BLE_GAP_SUBSCRIBE_REASON_*,见 host/ble_gap.h):
         * 1=对端写入订阅描述符;2=连接断开时对每个已订阅的句柄各报一次(通知
         * 应用已不再订阅);3=已配对的对端重新连上并加密后,协议栈自动恢复它
         * 保存过的订阅。已配对的电脑重连时会打出 subscribe handle=<TX 的句柄>
         * reason=3,即使本次它还没有写订阅;断开时会打 reason=2。真机对日志时
         * 别把它们误读成新的订阅写入。 */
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
    /* 联机任务请求过的清空在这里执行:累加器的一切复位都发生在主机任务
     * 上下文,与喂字节天然串行,不存在跨任务的并发读写(N5)。 */
    if (s_acc_purge_req) {
        s_acc_purge_req = false;
        pw_line_reset(&s_ble_acc);
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    struct ble_gap_conn_desc desc;
    int fd = ble_gap_conn_find(conn_handle, &desc);
    if (fd != 0 || !desc.sec_state.encrypted) {
        /* 未加密链路上的写入一律拒绝。设备不主动发起配对(设备主动发起的请求
         * 会被 Windows 拒绝并弹出失败的配对向导),由中心端在被拒后自己补配对。
         * 错误码沿用协议栈对「带加密标志的属性」的约定(ble_att_svr.c 的
         * ble_att_svr_check_perms):对端和我们配过对(存储里能按它的身份地址
         * 读到 LTK)、只是这条连接还没加密 → INSUFFICIENT_ENC,对端会用保存的
         * 密钥发起加密;不认识的对端 → INSUFFICIENT_AUTHEN,对端会发起配对。 */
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
        switch (pw_line_feed(&s_ble_acc, chunk[i])) {
        case PW_LINE_READY:
            if (xQueueSend(s_line_q, s_ble_acc.buf, 0) != pdTRUE) {
                ESP_LOGW(TAG, "line queue full, dropped");
            }
            break;
        case PW_LINE_TOO_LONG:
            /* NimBLE 回调上下文不能发送:向同一个行队列投一个哨兵项,联机
             * 任务取到后代发「ERR 行太长」。每条超长行各投一次,多条超长行
             * 各回一次;队列满(联机任务没在消费)时只能放弃并告警。 */
            if (xQueueSend(s_line_q, s_too_long_mark, 0) != pdTRUE) {
                ESP_LOGW(TAG, "too-long mark dropped, line queue full");
            }
            break;
        default:
            break;
        }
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
                /* 订阅(CCCD 写入)要求已加密的连接:未加密链路上的订阅和写入都
                 * 被拒绝,CCCD 写入在 NimBLE 的权限检查处就被拒、到不了应用回调
                 * (配过对的对端回 INSUFFICIENT_ENC,不认识的对端回
                 * INSUFFICIENT_AUTHEN),被动收不到 EXPORT 的种子行和 CARD。
                 * 配对由中心端发起:系统在被拒后自己补配对,设备不主动发起——
                 * 设备主动发起的请求会被 Windows 拒绝并弹出失败的配对向导。 */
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
    s_conn_handle = -1; /* 主机复位后句柄已失效,继续使用会指向不存在的连接 */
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
    /* nimble_port_run() 在联机页关闭(nimble_port_stop)后返回:此处打印主机任务
     * 在整个联机期间的栈余量最低值(剩余字节),覆盖配对(密钥分发、存 NVS)
     * 在内的最坏情况。 */
    ESP_LOGI(TAG, "host stack hwm bytes: %u",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    xSemaphoreGive(s_host_stopped);
    for (;;) vTaskSuspend(NULL);
}

esp_err_t pw_ble_start(void)
{
    if (s_initialized) return ESP_OK;
    s_stopping = false;
    s_start_requested = true;
    s_conn_handle = -1;
    if (!s_line_q) {
        s_line_q = xQueueCreate(8, PW_LINK_LINE_MAX);
        if (!s_line_q) {
            ESP_LOGE(TAG, "line queue create failed");
            return ESP_ERR_NO_MEM;
        }
    }
    /* 上一会话可能残留了没人消费的完整行(如关页瞬间到达的指令):清掉,
     * 重开联机后不得执行。此时主机任务还没跑,直接复位累加器没有并发。 */
    xQueueReset(s_line_q);
    s_acc_purge_req = false;
    pw_line_reset(&s_ble_acc);
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }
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
    /* 配对：Just Works（设备没有键盘和屏幕）+ 记住配对。双方分发加密密钥和身份
     * 密钥，配对结果经 ble_store_config 存进 NVS（命名空间 nimble_bond，与站点
     * 数据分属不同命名空间）。站点数据的一级重建一般只擦站点命名空间，保存的
     * 配对保留；但 NVS 分区本身初始化失败（NO_FREE_PAGES / NEW_VERSION_FOUND）
     * 时，一级重建也会先整分区擦除，配对同样丢失。第二级重建和整机刷写是整片
     * 擦除，配对一并清掉。这些情况下主机（手机或电脑）那边还记着配对，需要在
     * 主机上删除设备后重新配对。重启后仍认得配对过的手机或电脑，再次连接时
     * 直接用保存的密钥加密，不再重新配对。配对存满
     * （CONFIG_BT_NIMBLE_MAX_BONDS，默认 3 台）时淘汰最旧的一条，新手机总能
     * 配上。安全连接（SC）沿用 Kconfig 默认值。 */
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    if (xTaskCreatePinnedToCore(host_task, "pw_ble", NIMBLE_HS_STACK_SIZE,
                                NULL, configMAX_PRIORITIES - 4, &s_host_task,
                                NIMBLE_CORE) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto failed_start;
    }
    return ESP_OK;

failed_start:
    ESP_LOGE(TAG, "ble start failed: %s", esp_err_to_name(err));
    s_start_requested = false;
    /* 主机任务尚未创建,无需 nimble_port_stop:直接 deinit 释放控制器,并清掉
     * 初始化标志,下次打开联机页可以重试。 */
    if (s_initialized) {
        nimble_port_deinit();
        s_initialized = false;
    }
    if (s_host_stopped) {
        vSemaphoreDelete(s_host_stopped);
        s_host_stopped = NULL;
    }
    s_stopping = false;
    return err;
}

esp_err_t pw_ble_stop(void)
{
    s_start_requested = false;
    if (!s_initialized) return ESP_OK;
    s_stopping = true;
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

bool pw_ble_ready(void)
{
    return s_initialized && s_conn_handle >= 0;
}

bool pw_ble_pop_line(char *buf, size_t cap)
{
    if (!s_line_q) return false;
    if (cap < PW_LINK_LINE_MAX) return false;
    return xQueueReceive(s_line_q, buf, 0) == pdTRUE;
}

void pw_ble_purge_lines(void)
{
    /* 联机任务上下文只做线程安全的部分:置「请求清空」标志,清行队列(超长
     * 行哨兵也一并清掉),累加器交给主机任务在下次 rx_access 入口复位。
     * 顺序有讲究(R3):必须先置标志、再清队列——若反过来,两句之间进来的
     * rx_access 看不到标志、不会复位累加器,SEED 等待期间留下的残行就会与
     * 当时的字节拼成一条指令;先置标志则该窗口内的任何写入都先复位累加器。 */
    s_acc_purge_req = true;
    if (s_line_q) xQueueReset(s_line_q);
}

bool pw_ble_reply(const char *text)
{
    /* 连接已失效时立即放弃:后续通知与重试都没有意义。 */
    if (!pw_ble_ready()) return false;
    /* 订阅已要求加密,发送前再确认一次:未加密的连接(配对尚未完成或中途
     * 降级)一个字节也不发。 */
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(s_conn_handle, &desc) != 0 ||
        !desc.sec_state.encrypted) {
        return false;
    }
    /* 一条通知最多携带 MTU-3 字节；MTU 尚未协商完成时按默认 23 算。
     * 超长应答（逐行 LIST/EXPORT）拆成连续多条等长通知发送，USB 路径不受影响。
     * 单条通知失败（mbuf 不足或协议栈忙）延时 10 毫秒重试，最多 5 次；期间
     * 连接失效就不再重试。仍失败就放弃本段剩余内容，并补发一个换行（最多
     * 3 次、每次间隔 10 毫秒），让接收端拿到一条不完整的行，而不是把下一条
     * 应答拼进残行（EXPORT 行被拼接会把密钥读错）。 */
    uint16_t mtu = ble_att_mtu(s_conn_handle);
    if (mtu < 23u) mtu = 23u;
    size_t chunk_max = (size_t)mtu - 3u;
    size_t len = strlen(text);
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > chunk_max) n = chunk_max;
        bool sent = false;
        for (unsigned attempt = 0u; attempt <= 5u && !sent; ++attempt) {
            if (!pw_ble_ready()) break; /* 发送途中断开:不再重试 */
            if (attempt > 0u) vTaskDelay(pdMS_TO_TICKS(10));
            struct os_mbuf *om = ble_hs_mbuf_from_flat(text + off, n);
            if (!om) continue;   /* ble_gatts_notify_custom 会接管并释放 om */
            sent = ble_gatts_notify_custom(s_conn_handle, s_tx_handle, om) == 0;
        }
        if (!sent) {
            for (unsigned attempt = 0u; attempt < 3u; ++attempt) {
                if (!pw_ble_ready()) break;
                struct os_mbuf *om = ble_hs_mbuf_from_flat("\n", 1u);
                if (om && ble_gatts_notify_custom(s_conn_handle, s_tx_handle, om) == 0) break;
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            return false;
        }
        off += n;
    }
    return true;
}
