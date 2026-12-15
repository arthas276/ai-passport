// Test control surface for the fake NVS table (see fake_nvs.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Drop every key and clear both injections.
void fnvs_reset(void);
// Make nvs_open report ESP_ERR_NVS_NOT_INITIALIZED (fresh device / no
// partition) until cleared.
void fnvs_set_open_fail(bool fail);
// One-shot: the next nvs_get_* on this key fails (read error). Returns false
// when the key name is too long to register.
bool fnvs_fail_next_get(const char *key);
// Seed helpers (bypass the open check; they only touch the table).
void fnvs_put_blob(const char *key, const void *data, size_t len);
void fnvs_put_u8(const char *key, uint8_t value);
void fnvs_put_u32(const char *key, uint32_t value);
// Assertion helpers: key presence, stored size, and a copy of the value.
bool fnvs_has(const char *key);
size_t fnvs_size(const char *key);
bool fnvs_get(const char *key, void *out, size_t cap);
