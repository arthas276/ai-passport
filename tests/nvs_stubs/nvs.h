// Host stub of the NVS API subset used by main/tuner_store.c. The fake
// key->blob table and the failure injection live in fake_nvs.c, so every TU
// in the test binary shares one state (see tests/nvs_stubs/fake_nvs.h).
// Copied from the feature/ear-buddy branch's tests/nvs_stubs (same
// repository); extended for the tuner archive with u16 reads/writes,
// nvs_flash_erase, and failure injection.
#pragma once
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

typedef uint32_t nvs_handle_t;

typedef enum {
    NVS_READONLY = 0,
    NVS_READWRITE = 1,
} nvs_open_mode_t;

// Error codes mirror the ESP-IDF NVS error space.
#define ESP_ERR_NVS_BASE 0x1100
#define ESP_ERR_NVS_NOT_INITIALIZED  ((esp_err_t)0x1101)
#define ESP_ERR_NVS_NOT_FOUND        ((esp_err_t)0x1102)
#define ESP_ERR_NVS_TYPE_MISMATCH    ((esp_err_t)0x1103)
#define ESP_ERR_NVS_READ_ONLY        ((esp_err_t)0x1104)
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE ((esp_err_t)0x1105)
#define ESP_ERR_NVS_INVALID_NAME     ((esp_err_t)0x1106)
#define ESP_ERR_NVS_INVALID_HANDLE   ((esp_err_t)0x1107)
#define ESP_ERR_NVS_NO_FREE_PAGES    ((esp_err_t)0x1108)
#define ESP_ERR_NVS_NEW_VERSION_FOUND ((esp_err_t)0x1109)
#define ESP_ERR_NVS_INVALID_LENGTH   ((esp_err_t)0x110d)

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode,
                   nvs_handle_t *out_handle);
void nvs_close(nvs_handle_t handle);
esp_err_t nvs_commit(nvs_handle_t handle);
esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out_value);
esp_err_t nvs_get_u16(nvs_handle_t handle, const char *key, uint16_t *out_value);
esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out_value);
esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value);
esp_err_t nvs_set_u16(nvs_handle_t handle, const char *key, uint16_t value);
esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value);
// out_value == NULL stores the required size in *length. Otherwise *length
// is the buffer capacity: a too-small buffer returns ESP_ERR_NVS_INVALID_LENGTH
// with *length set to the required size and nothing written.
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out_value,
                       size_t *length);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                       size_t length);
