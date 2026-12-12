// main/pwcard_app.h - application-owned screens and state machine for the
// password card; not the baseline hardware test menu.
#pragma once

#include "pw_core.h"
#include "pw_store.h"

#include "esp_err.h"
#include <stdint.h>

typedef enum {
    PW_SCREEN_CARD = 0,     // S1: the 8x10 derived card grid
    PW_SCREEN_SITES,        // S2: site list
    PW_SCREEN_PASS,         // S3: masked / revealed site password
    PW_SCREEN_WIZARD,       // S4: add/edit-site wizard (mode,row,col,len,name)
    PW_SCREEN_SETTINGS,     // S5: regen / seed / restore / clear / help / link
    PW_SCREEN_CONFIRM,      // double-confirm for regen, clear, delete, restore
    PW_SCREEN_SEED,         // seed hex view (+CRC)
    PW_SCREEN_SEEDIN,       // v1.2: type a seed in from another device
    PW_SCREEN_HELP,         // how-to overlay (first boot + from settings)
    PW_SCREEN_LINK,         // v1.3: 电脑联机 (USB + BLE console, gates writes)
    PW_SCREEN_STORAGE,      // v1.3: 存储不可用 page (OK -> rebuild confirm)
    PW_SCREEN_N,
} pw_screen_t;

#define PW_REVEAL_MS 8000u
#define PW_SITES_VISIBLE 8u
#define PW_WIZ_EDIT_NONE 0xFFu

typedef struct {
    pw_screen_t screen;
    bool storage_ok;
    pw_store_t store;
    uint8_t cursor_row;                       // CARD
    uint8_t site_cursor;                      // SITES
    uint8_t site_top;                         // SITES scroll window
    uint32_t reveal_ms;                       // PASS: 0 = masked
    uint8_t wiz_step;                         // WIZARD: 0 mode 1 row 2 col 3 len 4 name
    uint8_t wiz_row, wiz_col, wiz_len;        // WIZARD picks
    uint8_t wiz_mode;                         // WIZARD pick: pw_mode_t
    uint8_t wiz_edit_idx;                     // WIZARD: PW_WIZ_EDIT_NONE or site index
    pw_name_input_t wiz_input;                // WIZARD name typing wheel
    pw_hex_input_t seedin;                    // SEEDIN hex typing wheel
    uint8_t set_cursor;                       // SETTINGS (6 items, v1.3)
    uint8_t confirm_what;                     // CONFIRM: 0 regen 1 clear 2 delete 3 restore
                                              //          4 link seed apply 5 storage rebuild
    uint8_t confirm_idx;                      // CONFIRM: site index for what==2
    pw_screen_t confirm_back;                 // CONFIRM: cancel returns here
    bool help_back_settings;                  // HELP return target
} pw_app_t;

esp_err_t pwcard_app_start(void);
void pwcard_app_stop(void);
void pwcard_button_event(int button, int event);
