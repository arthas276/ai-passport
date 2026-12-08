#include "otp_store.h"

#include "nvs.h"
#include "nvs_flash.h"

#include <sys/time.h>

#include <string.h>

#define STORE_KEY "vault"

/* NVS blob 的唯一暂存区,放在静态存储而不是任务栈上。安全性依赖三个事实:
 * 1) 编解码器已改为按偏移直读直写,不会再叠出第二个整库大小的栈帧;
 * 2) 加载只发生在 otp_app_start(所有应用任务创建之前)的主任务里;
 * 3) 所有保存都发生在 bsp_lvgl_lock 之内(按键任务/联机任务二选一持锁)。
 * 三个调用方互斥,单一静态缓冲不会被并发使用;每次用完立即清零,明文密钥
 * 不残留。 */
static uint8_t s_blob[OTP_STORE_CODEC_V2_SIZE];

esp_err_t otp_store_load(otp_store_t *store) {
    if (!store) return ESP_ERR_INVALID_ARG;
    memset(store, 0, sizeof(*store));
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        return err;
    }
    if (err != ESP_OK) return err;

    nvs_handle_t handle;
    err = nvs_open(OTP_STORE_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;

    /* 按长度识别旧版:v1 布局(8 账号、无 alg)读入后迁移为 v2,v2 直接校验;
     * 其余长度或字段非法保持"存储不可用"。 */
    size_t size = sizeof(s_blob);
    err = nvs_get_blob(handle, STORE_KEY, s_blob, &size);
    nvs_close(handle);
    if (err != ESP_OK) {
        memset(s_blob, 0, sizeof(s_blob)); /* 失败路径同样不残留暂存内容 */
        return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    }
    bool decoded = otp_store_codec_decode(s_blob, size, store);
    memset(s_blob, 0, sizeof(s_blob)); /* 明文密钥不留在暂存区 */
    if (!decoded) return ESP_ERR_INVALID_VERSION;

    /* RTC 掉电检测:系统时间比上次校准还早一小时以上,说明时间已丢。 */
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (store->clock_ready && (uint64_t)tv.tv_sec + 3600ull < store->last_unix) {
        store->clock_ready = false;
    }
    return ESP_OK;
}

esp_err_t otp_store_save(const otp_store_t *store) {
    if (!store) return ESP_ERR_INVALID_ARG;
    size_t size = 0;
    if (!otp_store_codec_encode(store, s_blob, sizeof(s_blob), &size)) {
        memset(s_blob, 0, sizeof(s_blob));
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open(OTP_STORE_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, STORE_KEY, s_blob, size);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    memset(s_blob, 0, sizeof(s_blob)); /* 明文密钥不留在暂存区 */
    return err;
}

esp_err_t otp_store_erase(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(OTP_STORE_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    err = nvs_erase_all(handle);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

/* 一级重建:nvs_flash_init(init 返回 NO_FREE_PAGES/NEW_VERSION_FOUND 时先
 * 整分区擦除再重试)→ 清掉本应用命名空间(NOT_FOUND 视为成功,与
 * otp_store_erase 一致)→ 清零 store → 写入空库确认确实可写。 */
static esp_err_t rebuild_try(otp_store_t *store) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;

    err = otp_store_erase();
    if (err != ESP_OK) return err;

    memset(store, 0, sizeof(*store));
    /* 空库写一次,确认擦完之后确实可写;这也是重建后的初始状态。 */
    return otp_store_save(store);
}

esp_err_t otp_store_rebuild(otp_store_t *store) {
    if (!store) return ESP_ERR_INVALID_ARG;
    /* L7 两级救援:第一级只动本应用命名空间(蓝牙配对保留);任一步失败才
     * 升级为整分区擦除后从头再来一遍——会连同蓝牙配对一起清掉,保证启动时
     * init 成功、但命名空间擦除或空库写入失败的设备也有出路。 */
    esp_err_t err = rebuild_try(store);
    if (err == ESP_OK) return err;
    err = nvs_flash_erase();
    if (err != ESP_OK) return err;
    return rebuild_try(store);
}

otp_status_t otp_store_add(otp_store_t *store, const otp_account_t *account) {
    if (!store || !otp_account_used(account)) return OTP_ERR_FORMAT;
    if (store->count >= OTP_STORE_MAX) return OTP_ERR_FULL;
    for (uint8_t i = 0; i < store->count; ++i) {
        if (strncmp(store->accounts[i].name, account->name, OTP_NAME_MAX) == 0) return OTP_ERR_FORMAT;
    }
    store->accounts[store->count++] = *account;
    return OTP_OK;
}

otp_status_t otp_store_remove(otp_store_t *store, uint8_t index) {
    if (!store || index >= store->count) return OTP_ERR_RANGE;
    memmove(&store->accounts[index], &store->accounts[index + 1u],
            (store->count - index - 1u) * sizeof(store->accounts[0]));
    memset(&store->accounts[store->count - 1u], 0, sizeof(store->accounts[0]));
    --store->count;
    return OTP_OK;
}

void otp_store_set_clock(otp_store_t *store, uint64_t unix_sec) {
    if (!store) return;
    struct timeval tv = { .tv_sec = (time_t)unix_sec, .tv_usec = 0 };
    if (settimeofday(&tv, NULL) != 0) return;
    store->last_unix = unix_sec;
    store->clock_ready = true;
}

uint64_t otp_store_now(const otp_store_t *store) {
    if (!store || !store->clock_ready) return 0u;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec > 0 ? (uint64_t)tv.tv_sec : 0u;
}
