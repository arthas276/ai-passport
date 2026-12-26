// main/almanac_app.h — almanac application entry points used by main.c.
#pragma once

#include <stdint.h>

#include "esp_err.h"

// Starts the application: storage, display, LVGL, keys and the first screen.
esp_err_t almanac_app_start(void);
// Called by main.c for every key event that passed the wake guard; when_us is
// the event's driver-report instant (the esp_timer_get_time() reading that
// also consumed the wake guard), so the key-chain recovery in almanac_app.c
// judges report times instead of handling times.
void almanac_app_button_event(int button, int event, int64_t when_us);
