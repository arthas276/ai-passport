#pragma once

#include "otp_store.h"

#include "esp_err.h"
#include <stdint.h>

/* Application-owned screens and controls. This is not the baseline hardware
 * test menu: it starts on the code list and never registers a demo entry. */

typedef enum {
    OTP_SCREEN_LIST = 0,
    OTP_SCREEN_CODE,
    OTP_SCREEN_MENU,
    OTP_SCREEN_NAME,
    OTP_SCREEN_SECRET,
    OTP_SCREEN_CLOCK,
    OTP_SCREEN_ADJUST,
    OTP_SCREEN_CONFIRM,
    OTP_SCREEN_LINK,
    OTP_SCREEN_VERIFY,
    OTP_SCREEN_ERROR,
    OTP_SCREEN_REBUILD, /* 存储不可用时的显式重建入口；追加在末尾，不改既有顺序 */
} otp_screen_t;

typedef enum {
    OTP_MENU_ADD = 0,
    OTP_MENU_CLOCK,
    OTP_MENU_ADJUST,
    OTP_MENU_DELETE,
    OTP_MENU_LINK,
    OTP_MENU_COUNT,
} otp_menu_item_t;

typedef struct {
    otp_store_t store;
    otp_screen_t screen;
    otp_screen_t return_screen;
    uint8_t selected;
    uint8_t list_first;     /* 列表页可见窗口的首行（otp_view_list_keep 维护） */
    uint8_t menu_item;
    uint8_t name_len;
    uint8_t secret_len;
    uint8_t cursor;
    char name[OTP_NAME_MAX + 1u];
    char secret[64];
    char pending_code[OTP_CODE_MAX + 1u];
    uint8_t pending_digits; /* 校时页输入位数 = 参照账户 accounts[s_app.selected] 的位数 */
    int8_t adjust_offset;
    char status[48];
    bool battery_ok;
    bool buttons_ok;
    bool storage_ok;
    bool code_masked; /* 码表页遮码显示；进页/切账户/离页时复位为 false */
} otp_app_t;

esp_err_t otp_app_start(void);
void otp_app_stop(void);
void otp_button_event(int button, int event);
uint64_t otp_app_now(const otp_app_t *app);
const char *otp_app_status(const otp_app_t *app);
