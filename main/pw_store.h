// main/pw_store.h - NVS load/save for the pw_store_t blob defined in the
// pure pw_core.h header. NVS is ordinary Flash; the seed never leaves the
// device.
#pragma once

#include "pw_core.h"

#include "esp_err.h"

/* Fresh defaults: version set, everything else zero (empty card, no sites).
 * A zero seed means "not generated yet"; the app rolls one on first boot.
 * Returns ESP_OK, or an NVS error after which *out still holds the defaults.
 * Load never erases flash on its own: an init failure is reported as-is so
 * the old data can still be rescued through pw_store_rebuild. */
esp_err_t pw_store_load(pw_store_t *out);
esp_err_t pw_store_save(const pw_store_t *store);

/* Two-stage rebuild for an unreadable store (esp. when the user confirms on
 * the 存储不可用 page). Stage 1 keeps the rest of flash: init NVS (erasing the
 * partition only when init itself reports NO_FREE_PAGES / NEW_VERSION_FOUND),
 * erase this namespace, then write a fresh store (nonzero random seed, zero
 * sites, help_seen=1 - the caller continues straight to the help page without
 * a second write) to prove the region is writable. If any stage-1 step
 * fails, stage 2 erases the whole NVS partition and runs the same flow again.
 * On success *out holds the new store. */
esp_err_t pw_store_rebuild(pw_store_t *out);
