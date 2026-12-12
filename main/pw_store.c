// main/pw_store.c - see pw_store.h.
#include "pw_store.h"

#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <string.h>

static const char *STORE_TAG = "pwcard";

// Namespace stays "pwcard_v1" from v1.0: renaming orphans every flashed unit.
#define NS "pwcard_v1"
#define KEY "state"

static void defaults(pw_store_t *out) {
    memset(out, 0, sizeof(*out));
    out->version = PW_STORE_VERSION;
}

esp_err_t pw_store_load(pw_store_t *out) {
    defaults(out);
    // v1.3: init 失败原样返回,不再自动 nvs_flash_erase()——旧数据可能还能
    // 通过 pw_store_rebuild 抢救,自动擦除会把它直接清掉。
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) return err;
    nvs_handle_t h;
    err = nvs_open(NS, NVS_READONLY, &h);
    // 命名空间不存在(出厂新机、清空 NVS 后、合并镜像整体刷写后)= 空库:
    // *out 保持默认值(种子全零、0 个站点),按首启流程生成种子,而不是误报
    // 「存储不可用」。
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    uint8_t raw[512];
    size_t len = sizeof(raw);
    err = nvs_get_blob(h, KEY, raw, &len);
    nvs_close(h);
    // 键不存在同样是空库,语义同上。
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    if (len == sizeof(pw_store_t)) {
        pw_store_t blob;
        memcpy(&blob, raw, sizeof(blob));
        if (blob.version != PW_STORE_VERSION) return ESP_ERR_INVALID_STATE;
        if (blob.site_count > PW_SITES_MAX) return ESP_ERR_INVALID_STATE;
        for (uint32_t i = 0; i < blob.site_count; i++) {
            if (!pw_site_valid(&blob.sites[i])) return ESP_ERR_INVALID_STATE;
        }
        *out = blob;
        return ESP_OK;
    }
    if (len == sizeof(pw_store_v1_t)) {
        // v1.0 blob: pure conversion, then self-heal the flash copy so the
        // next boot reads v2 directly.
        pw_store_v1_t old;
        memcpy(&old, raw, sizeof(old));
        if (!pw_store_migrate_v1(&old, out)) return ESP_ERR_INVALID_STATE;
        if (pw_store_save(out) == ESP_OK) {
            ESP_LOGI(STORE_TAG, "存储已从 v1 迁移到 v2 sites=%u",
                     (unsigned)out->site_count);
        } else {
            ESP_LOGW(STORE_TAG, "v1->v2 迁移回写失败,仅内存生效");
        }
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t pw_store_save(const pw_store_t *store) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, KEY, store, sizeof(*store));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t store_erase(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;  // 全新分区无此命名空间
    if (err != ESP_OK) return err;
    err = nvs_erase_all(h);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* 一级重建:NVS 初始化(init 报 NO_FREE_PAGES / NEW_VERSION_FOUND 时先整分区
 * 擦除再重试)→ 擦除本应用命名空间 → 写入全新存储(非零新种子、0 个站点、
 * help_seen=1,重建后按首启流程直接显示帮助页,不再补写),确认擦完之后
 * 确实可写。 */
static bool seed_is_zero(const uint8_t seed[PW_SEED_BYTES]) {
    for (uint32_t i = 0; i < PW_SEED_BYTES; i++) {
        if (seed[i] != 0u) return false;
    }
    return true;
}

static esp_err_t rebuild_try(pw_store_t *out) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(STORE_TAG, "重建:NVS 初始化失败(%s),升级为整片擦除",
                 esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGW(STORE_TAG, "重建:NVS 擦除/初始化失败(%s)", esp_err_to_name(err));
        return err;
    }

    err = store_erase();
    if (err != ESP_OK) {
        ESP_LOGW(STORE_TAG, "重建:命名空间擦除失败(%s)", esp_err_to_name(err));
        return err;
    }

    defaults(out);
    out->help_seen = 1u;
    // 全零种子读作"未生成",重建必须给出非零新种子(概率上必中,循环是防御)
    do {
        esp_fill_random(out->seed, PW_SEED_BYTES);
    } while (seed_is_zero(out->seed));
    err = pw_store_save(out);
    if (err == ESP_OK) {
        ESP_LOGI(STORE_TAG, "重建:已生成新种子");
    } else {
        ESP_LOGW(STORE_TAG, "重建:新存储写入失败(%s)", esp_err_to_name(err));
    }
    return err;
}

esp_err_t pw_store_rebuild(pw_store_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    // 两级救援:第一级只动本应用命名空间;任一步失败才升级为整分区擦除后
    // 从头再来。
    esp_err_t err = rebuild_try(out);
    if (err == ESP_OK) return err;
    ESP_LOGW(STORE_TAG, "重建:第一级失败(%s),升级整片擦除",
             esp_err_to_name(err));
    err = nvs_flash_erase();
    if (err != ESP_OK) {
        ESP_LOGW(STORE_TAG, "重建:整片擦除失败(%s)", esp_err_to_name(err));
        return err;
    }
    return rebuild_try(out);
}
