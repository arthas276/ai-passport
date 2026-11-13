// cc_ui.h - LVGL screens for BLE CONSOLE: SCAN / LINK / OUTPUT.
#pragma once
#include "bsp_button.h"
#include "cc_ble.h"

void cc_ui_init(void);
void cc_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev);
void cc_ui_handle_ble(const cc_ble_ev_t *ev);
void cc_ui_on_second(void);
bool cc_ui_scan_idle_deep_sleep(void);
