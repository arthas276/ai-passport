// Test control surface for the fake NVS table (see fake_nvs.c). Copied
// from the feature/ear-buddy branch's tests/nvs_stubs (same repository);
// extended for the tuner archive with u16 reads/writes, nvs_flash_erase,
// and failure injection.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// Drop every key and clear all four failure injections (open, commit,
// flash-init, write) plus a pending one-shot get failure.
void fnvs_reset(void);
// Make nvs_open report ESP_ERR_NVS_NOT_INITIALIZED (fresh device / no
// partition) until cleared.
void fnvs_set_open_fail(bool fail);
// Make nvs_commit report ESP_FAIL (write reached the table but the flash
// commit failed) until cleared.
void fnvs_set_commit_fail(bool fail);
// Make nvs_flash_init report err until cleared. nvs_flash_erase also
// clears it, so tuner_store's init -> erase -> re-init recovery path
// succeeds like it does on hardware.
void fnvs_set_flash_init_fail(esp_err_t err);
// Make nvs_set_u8/u16/u32/blob report ESP_FAIL without touching the table
// until cleared.
void fnvs_set_write_fail(bool fail);
// Number of nvs_commit calls since the last fnvs_reset.
int fnvs_commit_count(void);
// One-shot: the next nvs_get_* on this key fails (read error). Returns false
// when the key name is too long to register.
bool fnvs_fail_next_get(const char *key);
// Seed helpers (bypass the open check; they only touch the table).
void fnvs_put_blob(const char *key, const void *data, size_t len);
void fnvs_put_u8(const char *key, uint8_t value);
void fnvs_put_u16(const char *key, uint16_t value);
void fnvs_put_u32(const char *key, uint32_t value);
// Assertion helpers: key presence, stored size, and a copy of the value.
bool fnvs_has(const char *key);
size_t fnvs_size(const char *key);
bool fnvs_get(const char *key, void *out, size_t cap);
