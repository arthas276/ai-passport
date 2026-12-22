// Fake NVS for host tests: one in-memory key -> typed-value table shared by
// every TU of the test binary. Covers the behaviours tuner_store.c relies on:
// missing keys, typed u8/u16 reads, type mismatches, and failure injection.
// Copied from the feature/ear-buddy branch's tests/nvs_stubs (same
// repository); extended for the tuner archive with u16 reads/writes,
// nvs_flash_erase, and failure injection.
#include "fake_nvs.h"
#include "nvs.h"
#include <string.h>

#define FNVS_MAX_KEYS 32
#define FNVS_MAX_KEY 16
#define FNVS_MAX_VALUE 512

typedef struct {
    bool used;
    char key[FNVS_MAX_KEY];
    bool is_u8;    // typed entries: exactly one of is_u8 / is_u16 / is_u32
    bool is_u16;
    bool is_u32;
    size_t len;
    uint8_t data[FNVS_MAX_VALUE];
} fnvs_entry_t;

static fnvs_entry_t s_tab[FNVS_MAX_KEYS];
static bool s_open_fail = false;
static bool s_commit_fail = false;
static bool s_opened = false;
static char s_fail_key[FNVS_MAX_KEY];
static bool s_fail_pending = false;
static esp_err_t s_flash_init_err = ESP_OK;   // injected nvs_flash_init result
static bool s_write_fail = false;             // fail every nvs_set_*
static int s_commit_calls = 0;

static fnvs_entry_t *fnvs_find(const char *key) {
    for (int i = 0; i < FNVS_MAX_KEYS; i++) {
        if (s_tab[i].used && strcmp(s_tab[i].key, key) == 0) return &s_tab[i];
    }
    return NULL;
}

static fnvs_entry_t *fnvs_slot(const char *key) {
    fnvs_entry_t *e = fnvs_find(key);
    if (e) return e;
    for (int i = 0; i < FNVS_MAX_KEYS; i++) {
        if (!s_tab[i].used) {
            e = &s_tab[i];
            memset(e, 0, sizeof(*e));
            e->used = true;
            strncpy(e->key, key, FNVS_MAX_KEY - 1);
            return e;
        }
    }
    return NULL;
}

static bool fnvs_take_fail(const char *key) {
    if (s_fail_pending && strcmp(s_fail_key, key) == 0) {
        s_fail_pending = false;
        return true;
    }
    return false;
}

void fnvs_reset(void) {
    memset(s_tab, 0, sizeof(s_tab));
    s_open_fail = false;
    s_commit_fail = false;
    s_opened = false;
    s_fail_pending = false;
    s_flash_init_err = ESP_OK;
    s_write_fail = false;
    s_commit_calls = 0;
}

void fnvs_set_open_fail(bool fail) { s_open_fail = fail; }
void fnvs_set_commit_fail(bool fail) { s_commit_fail = fail; }

void fnvs_set_flash_init_fail(esp_err_t err) { s_flash_init_err = err; }
void fnvs_set_write_fail(bool fail) { s_write_fail = fail; }

int fnvs_commit_count(void) { return s_commit_calls; }

bool fnvs_fail_next_get(const char *key) {
    if (strlen(key) >= FNVS_MAX_KEY) return false;
    strncpy(s_fail_key, key, FNVS_MAX_KEY - 1);
    s_fail_key[FNVS_MAX_KEY - 1] = '\0';
    s_fail_pending = true;
    return true;
}

void fnvs_put_blob(const char *key, const void *data, size_t len) {
    fnvs_entry_t *e = fnvs_slot(key);
    if (!e || len > FNVS_MAX_VALUE) return;
    e->is_u8 = e->is_u16 = e->is_u32 = false;
    e->len = len;
    memcpy(e->data, data, len);
}

void fnvs_put_u8(const char *key, uint8_t value) {
    fnvs_entry_t *e = fnvs_slot(key);
    if (!e) return;
    e->is_u8 = true;
    e->is_u16 = e->is_u32 = false;
    e->len = 1;
    e->data[0] = value;
}

void fnvs_put_u16(const char *key, uint16_t value) {
    fnvs_entry_t *e = fnvs_slot(key);
    if (!e) return;
    e->is_u16 = true;
    e->is_u8 = e->is_u32 = false;
    e->len = sizeof(uint16_t);
    memcpy(e->data, &value, sizeof(uint16_t));
}

void fnvs_put_u32(const char *key, uint32_t value) {
    fnvs_entry_t *e = fnvs_slot(key);
    if (!e) return;
    e->is_u32 = true;
    e->is_u8 = e->is_u16 = false;
    e->len = sizeof(uint32_t);
    memcpy(e->data, &value, sizeof(uint32_t));
}

bool fnvs_has(const char *key) { return fnvs_find(key) != NULL; }

size_t fnvs_size(const char *key) {
    fnvs_entry_t *e = fnvs_find(key);
    return e ? e->len : 0;
}

bool fnvs_get(const char *key, void *out, size_t cap) {
    fnvs_entry_t *e = fnvs_find(key);
    if (!e || e->len > cap) return false;
    memcpy(out, e->data, e->len);
    return true;
}

// --- NVS API ---

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode,
                   nvs_handle_t *out_handle) {
    (void)namespace_name;
    (void)open_mode;
    if (s_open_fail || !out_handle) return ESP_ERR_NVS_NOT_INITIALIZED;
    *out_handle = 1;
    s_opened = true;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) {
    (void)handle;
    s_opened = false;
}

esp_err_t nvs_commit(nvs_handle_t handle) {
    s_commit_calls++;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    (void)handle;
    return s_commit_fail ? ESP_FAIL : ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out_value) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (fnvs_take_fail(key)) return ESP_FAIL;
    fnvs_entry_t *e = fnvs_find(key);
    if (!e) return ESP_ERR_NVS_NOT_FOUND;
    if (!e->is_u8) return ESP_ERR_NVS_TYPE_MISMATCH;
    if (out_value) *out_value = e->data[0];
    return ESP_OK;
}

esp_err_t nvs_get_u16(nvs_handle_t handle, const char *key, uint16_t *out_value) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (fnvs_take_fail(key)) return ESP_FAIL;
    fnvs_entry_t *e = fnvs_find(key);
    if (!e) return ESP_ERR_NVS_NOT_FOUND;
    if (!e->is_u16) return ESP_ERR_NVS_TYPE_MISMATCH;
    if (out_value) memcpy(out_value, e->data, sizeof(uint16_t));
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out_value) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (fnvs_take_fail(key)) return ESP_FAIL;
    fnvs_entry_t *e = fnvs_find(key);
    if (!e) return ESP_ERR_NVS_NOT_FOUND;
    if (!e->is_u32) return ESP_ERR_NVS_TYPE_MISMATCH;
    if (out_value) memcpy(out_value, e->data, sizeof(uint32_t));
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (s_write_fail) return ESP_FAIL;
    fnvs_put_u8(key, value);
    return ESP_OK;
}

esp_err_t nvs_set_u16(nvs_handle_t handle, const char *key, uint16_t value) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (s_write_fail) return ESP_FAIL;
    fnvs_put_u16(key, value);
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (s_write_fail) return ESP_FAIL;
    fnvs_put_u32(key, value);
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out_value,
                       size_t *length) {
    (void)handle;
    if (!s_opened || !length) return ESP_ERR_NVS_INVALID_HANDLE;
    if (fnvs_take_fail(key)) return ESP_FAIL;
    fnvs_entry_t *e = fnvs_find(key);
    if (!e) return ESP_ERR_NVS_NOT_FOUND;
    if (e->is_u8 || e->is_u16 || e->is_u32) return ESP_ERR_NVS_TYPE_MISMATCH;
    if (!out_value) {           // size query
        *length = e->len;
        return ESP_OK;
    }
    if (*length < e->len) {     // buffer too small: report, write nothing
        *length = e->len;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out_value, e->data, e->len);
    *length = e->len;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                       size_t length) {
    (void)handle;
    if (!s_opened) return ESP_ERR_NVS_INVALID_HANDLE;
    if (s_write_fail) return ESP_FAIL;
    if (length > FNVS_MAX_VALUE) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    fnvs_put_blob(key, value, length);
    return ESP_OK;
}

esp_err_t nvs_flash_init(void) { return s_flash_init_err; }
// Erasing repairs the partition, so it also clears an injected init
// failure: the load-side init -> erase -> re-init path then succeeds like
// it does on hardware.
esp_err_t nvs_flash_erase(void) {
    s_flash_init_err = ESP_OK;
    return ESP_OK;
}
esp_err_t nvs_flash_secure_init(void) { return ESP_OK; }
void nvs_flash_deinit(void) {}
