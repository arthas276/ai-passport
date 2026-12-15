// Host stub: flash-level init is irrelevant to the in-memory fake table.
#pragma once
#include "esp_err.h"

esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_secure_init(void);
void nvs_flash_deinit(void);
