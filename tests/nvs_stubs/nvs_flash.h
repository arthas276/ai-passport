// Host stub: flash-level init/erase are irrelevant to the in-memory fake
// table, so they only provide the API surface.
#pragma once
#include "esp_err.h"

esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_erase(void);
esp_err_t nvs_flash_secure_init(void);
void nvs_flash_deinit(void);
