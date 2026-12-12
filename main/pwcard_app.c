// main/pwcard_app.c - 密码卡 UI and state machine: eleven LVGL screens (card
// grid, site list, password reveal, add/edit wizard, settings, quad-confirm,
// seed view, seed entry, help, PC-link console, storage-broken), a button
// queue drained under the LVGL lock, and the repo-standard idle dim -> deep
// sleep policy. Derivation lives in pw_core.c, persistence in pw_store.c,
// the link line protocol in pw_link.c (USB transport here, BLE in pw_ble.c).
// Theme: 家族夜航蓝 card layout - palette and layout metrics live in
// pw_view.h (same six colors as the OTP token v1.7 design); every screen is
// a BG backdrop with content on CARD rounded panels, TRACK selection rows
// and ACCENT emphasis.
#include "pwcard_app.h"
#include "pw_ble.h"
#include "pw_link.h"
#include "pw_power.h"
#include "pw_view.h"
#include "pwcard_strings.h"

#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"

#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"

#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(pw_font_22);

static const char *TAG = "pwcard";

typedef struct {
    int button;
    int event;
} pw_key_t;

static pw_app_t s_app;
static pw_power_t s_power;
static QueueHandle_t s_keys;
static TaskHandle_t s_key_task;
static lv_timer_t *s_timer;
static volatile bool s_ready;
static int8_t s_soc = -1;
static uint8_t s_soc_tick;

// v1.3 联机(电脑联机页):USB-Serial-JTAG 与 BLE 共用一条行协议。界面与库的
// 访问都在 bsp_lvgl_lock 内完成,多行应答先在锁内格式化进下面的静态快照/
// 缓冲,放锁之后由 link_task 逐行发送,期间不再访问 s_app。快照含种子明文,
// 发完立即清零。
static volatile bool s_link_open;
static TaskHandle_t s_link_task;
static bool s_usb_link_ok;                    // USB-Serial-JTAG 驱动安装成功
static char s_link_last[40];                  // 联机页最近一条结果(强调色)
static unsigned s_link_count;                 // 收到的指令条数(0 = 含等待行)
static char s_link_reply[PW_LINK_LINE_MAX];   // 单行应答 / 多行的结束行
static pw_store_t s_link_snapshot;            // LIST/EXPORT 站点库快照(440B .bss)
static volatile pw_link_cmd_t s_link_pending; // 待发多行;NONE = 只有结束行
static char s_ble_line[PW_LINK_LINE_MAX];     // 蓝牙行独立缓冲(不与 USB 共用)
static char s_link_card[PW_ROWS_N][PW_COLS_N + 1u];  // CARD 锁内格式化快照
static uint8_t s_link_seed[PW_SEED_BYTES];    // SEED 候选种子
static volatile int s_link_seed_state;        // 0 空闲 1 等用户 2 确认 3 取消
static uint32_t s_link_seed_ticks;            // 等待确认的 250ms tick 计数

static lv_obj_t *s_scr[PW_SCREEN_N];
static lv_obj_t *s_foot[PW_SCREEN_N];
static lv_obj_t *s_toast;
static lv_timer_t *s_toast_timer;
static lv_timer_t *s_flash_timer;

// CARD screen widgets
static lv_obj_t *s_card_cells[PW_ROWS_N][PW_COLS_N];
static lv_obj_t *s_card_cell_labels[PW_ROWS_N][PW_COLS_N];
static lv_obj_t *s_card_row_headers[PW_ROWS_N];
static lv_obj_t *s_card_bar;         // cursor-row TRACK bar behind the grid
static lv_obj_t *s_card_batt;
// SITES
static lv_obj_t *s_sites_names[PW_SITES_VISIBLE];
static lv_obj_t *s_sites_cursor;     // selected-row TRACK block (moved)
// PASS
static lv_obj_t *s_pass_name;
static lv_obj_t *s_pass_sum;
static lv_obj_t *s_pass_label;
static lv_obj_t *s_pass_bar;
static lv_obj_t *s_pass_note;
static lv_obj_t *s_pass_hint_del;    // v1.2: long-press UP deletes this site
static lv_obj_t *s_pass_hint_edit;   // v1.2: long-press DOWN edits this site
// WIZARD
static lv_obj_t *s_wiz_title;
static lv_obj_t *s_wiz_chip;
static lv_obj_t *s_wiz_value;
static lv_obj_t *s_wiz_unit;
static lv_obj_t *s_wiz_name_lbl;
static lv_obj_t *s_wiz_wheel[7];
static lv_obj_t *s_wiz_wheel_lbl[7];
// SETTINGS: six row blocks (the selected one gets the TRACK fill)
static lv_obj_t *s_set_items[6];
static lv_obj_t *s_set_blocks[6];
// CONFIRM
static lv_obj_t *s_confirm_msg;
static lv_obj_t *s_confirm_note;        // v1.3: 说明行(CRC / 原数据无法恢复)
static char s_confirm_note_buf[16];
// LINK (v1.3)
static lv_obj_t *s_link_body;
static lv_obj_t *s_link_result;
// STORAGE (v1.3)
static lv_obj_t *s_storage_body;
static lv_obj_t *s_storage_detail;
// SEED
static lv_obj_t *s_seed_line1;
static lv_obj_t *s_seed_line2;
static lv_obj_t *s_seed_crc;
// SEEDIN (v1.2 seed-entry wheel)
static lv_obj_t *s_seedin_line1;
static lv_obj_t *s_seedin_line2;
static lv_obj_t *s_seedin_status;
static lv_obj_t *s_seedin_wheel[7];
static lv_obj_t *s_seedin_wheel_lbl[7];

static void show_screen(pw_screen_t next);
static void render_link(void);

/* 仅在文本变化时重设标签(tick 每 250ms 重绘联机页用,避免无谓刷新)。 */
static void set_label_text(lv_obj_t *label, const char *text) {
    const char *cur = lv_label_get_text(label);
    if (cur && strcmp(cur, text) == 0) return;
    lv_label_set_text(label, text);
}

static lv_obj_t *make_label(lv_obj_t *parent, int y, int w, uint32_t color,
                            const lv_font_t *font) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

static lv_obj_t *make_footer(lv_obj_t *parent, const char *text) {
    lv_obj_t *foot = make_label(parent, PW_VIEW_FOOT_Y, PW_VIEW_FOOT_W,
                                PW_VIEW_C_DIM, &pw_font_22);
    lv_label_set_text(foot, text);
    return foot;
}

/* 家族夜航蓝的卡片内容面板：CARD 底、圆角 16、x=12 宽 216，无描边无阴影。 */
static lv_obj_t *make_panel(lv_obj_t *parent, int y, int h) {
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_pos(panel, PW_VIEW_PANEL_X, y);
    lv_obj_set_size(panel, PW_VIEW_PANEL_W, h);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(panel, PW_VIEW_PANEL_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(panel, lv_color_hex(PW_VIEW_C_CARD),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    return panel;
}

/* 列表行块：圆角 10 的 TRACK 底块，未选中时整块透明。 */
static lv_obj_t *make_row_block(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *block = lv_obj_create(parent);
    lv_obj_set_pos(block, x, y);
    lv_obj_set_size(block, w, h);
    lv_obj_clear_flag(block, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(block, PW_VIEW_ROW_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_all(block, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(block, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(block, lv_color_hex(PW_VIEW_C_TRACK),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(block, LV_OPA_TRANSP, LV_PART_MAIN);
    return block;
}

/* 打字轮的 7 槽小格：底透明（坐在卡片面板上），框线颜色固定 TRACK，
 * render 时只切换中间槽的框线宽度。 */
static lv_obj_t *make_wheel_tile(lv_obj_t *parent, int x, int y,
                                 lv_obj_t **lbl_out) {
    lv_obj_t *tile = lv_obj_create(parent);
    lv_obj_set_pos(tile, x, y);
    lv_obj_set_size(tile, PW_VIEW_WHEEL_W, PW_VIEW_WHEEL_H);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(tile, PW_VIEW_WHEEL_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_all(tile, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(tile, 0, LV_PART_MAIN);
    lv_obj_set_style_border_color(tile, lv_color_hex(PW_VIEW_C_TRACK),
                                  LV_PART_MAIN);
    lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_t *gl = lv_label_create(tile);
    lv_obj_set_style_text_font(gl, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(gl, lv_color_hex(PW_VIEW_C_DIM),
                                LV_PART_MAIN);
    lv_obj_center(gl);
    *lbl_out = gl;
    return tile;
}

static lv_obj_t *make_screen(uint32_t bg) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);
    return scr;
}

static void toast_cb(lv_timer_t *timer) {
    (void)timer;
    if (s_toast) {
        lv_obj_delete(s_toast);
        s_toast = NULL;
    }
    s_toast_timer = NULL;
}

static void toast(const char *text) {
    lv_obj_t *scr = lv_screen_active();
    if (s_toast) {
        lv_obj_delete(s_toast);
        s_toast = NULL;
    }
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
        s_toast_timer = NULL;
    }
    // CARD 圆角小块 + INK 文字：按内容自适应宽度（最长提示 88 px），在 BG
    // 与卡片上都清楚可见。
    s_toast = lv_label_create(scr);
    lv_obj_set_width(s_toast, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(s_toast, &pw_font_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_toast, lv_color_hex(PW_VIEW_C_INK),
                                LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(PW_VIEW_C_CARD),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_toast, PW_VIEW_TOAST_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_toast, PW_VIEW_TOAST_PAD_H, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_toast, PW_VIEW_TOAST_PAD_V, LV_PART_MAIN);
    lv_label_set_text(s_toast, text);
    lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, PW_VIEW_TOAST_Y);
    s_toast_timer = lv_timer_create(toast_cb, 1200, NULL);
    lv_timer_set_repeat_count(s_toast_timer, 1);
}

static void flash_cb(lv_timer_t *timer) {
    (void)timer;
    if (s_foot[s_app.screen]) {
        lv_obj_set_style_text_color(s_foot[s_app.screen],
                                    lv_color_hex(PW_VIEW_C_DIM), LV_PART_MAIN);
    }
    s_flash_timer = NULL;
}

// Any key press on a screen where UP/DOWN have nothing to do still answers:
// the footer lights up briefly instead of the press vanishing silently.
static void foot_flash(void) {
    lv_obj_t *foot = s_foot[s_app.screen];
    if (!foot) return;
    lv_obj_set_style_text_color(foot, lv_color_hex(PW_VIEW_C_ACCENT),
                                LV_PART_MAIN);
    if (s_flash_timer) lv_timer_delete(s_flash_timer);
    s_flash_timer = lv_timer_create(flash_cb, 250, NULL);
    lv_timer_set_repeat_count(s_flash_timer, 1);
}

static void battery_refresh(void) {
    s_soc = bsp_battery_soc();
}

static void render_battery(lv_obj_t *label) {
    if (!label) return;
    if (s_soc < 0) {
        lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(label, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(label, "%d%%", s_soc);
}

// ---------------------------------------------------------------- CARD (S1)

static void build_card(void) {
    if (s_scr[PW_SCREEN_CARD]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_CARD] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_APP_NAME);
    s_card_batt = make_label(scr, 4, 60, PW_VIEW_C_DIM,
                             &lv_font_montserrat_14);
    lv_obj_set_style_text_align(s_card_batt, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_align(s_card_batt, LV_ALIGN_TOP_RIGHT, -8, 4);
    make_panel(scr, PW_VIEW_CARD_PANEL_Y, PW_VIEW_CARD_PANEL_H);
    // 游标行高亮：网格背后的 TRACK 圆角条，先建在单元格之下
    s_card_bar = lv_obj_create(scr);
    lv_obj_set_pos(s_card_bar, PW_VIEW_GRID_X0, PW_VIEW_GRID_Y0);
    lv_obj_set_size(s_card_bar, PW_VIEW_GRID_W, PW_VIEW_CELL_H);
    lv_obj_clear_flag(s_card_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(s_card_bar, PW_VIEW_BAR_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_card_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_card_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_card_bar, lv_color_hex(PW_VIEW_C_TRACK),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_card_bar, LV_OPA_COVER, LV_PART_MAIN);
    for (uint32_t c = 0; c < PW_COLS_N; c++) {
        lv_obj_t *h = make_label(scr, PW_VIEW_CARD_HEAD_Y, PW_VIEW_CELL_W,
                                 PW_VIEW_C_DIM, &lv_font_montserrat_14);
        lv_obj_align(h, LV_ALIGN_TOP_LEFT,
                     (int32_t)(PW_VIEW_GRID_X0 + c * PW_VIEW_CELL_PX),
                     PW_VIEW_CARD_HEAD_Y);
        lv_label_set_text_fmt(h, "%c", (char)('A' + c));
    }
    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        s_card_row_headers[r] = make_label(scr, 0, PW_VIEW_CARD_ROWNUM_W,
                                           PW_VIEW_C_DIM,
                                           &lv_font_montserrat_14);
        lv_obj_align(s_card_row_headers[r], LV_ALIGN_TOP_LEFT,
                     PW_VIEW_CARD_ROWNUM_X,
                     (int32_t)(PW_VIEW_GRID_Y0 + (r * PW_VIEW_CELL_PY) + 4));
        lv_label_set_text_fmt(s_card_row_headers[r], "%u", (unsigned)(r + 1u));
        for (uint32_t c = 0; c < PW_COLS_N; c++) {
            lv_obj_t *cell = lv_obj_create(scr);
            lv_obj_set_pos(cell,
                           (int32_t)(PW_VIEW_GRID_X0 + c * PW_VIEW_CELL_PX),
                           (int32_t)(PW_VIEW_GRID_Y0 + r * PW_VIEW_CELL_PY));
            lv_obj_set_size(cell, PW_VIEW_CELL_W, PW_VIEW_CELL_H);
            lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_style_radius(cell, 3, LV_PART_MAIN);
            lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
            lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_t *gl = lv_label_create(cell);
            lv_obj_set_style_text_font(gl, &lv_font_montserrat_14, LV_PART_MAIN);
            lv_obj_set_style_text_color(gl, lv_color_hex(PW_VIEW_C_INK),
                                        LV_PART_MAIN);
            lv_obj_center(gl);
            s_card_cells[r][c] = cell;
            s_card_cell_labels[r][c] = gl;
        }
    }
    s_foot[PW_SCREEN_CARD] = make_footer(scr, STR_CARD_FOOT);
}

static void render_card(void) {
    char card[PW_ROWS_N][PW_COLS_N + 1u];
    pw_card_build(s_app.store.seed, card);
    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        for (uint32_t c = 0; c < PW_COLS_N; c++) {
            lv_label_set_text_fmt(s_card_cell_labels[r][c], "%c", card[r][c]);
        }
    }
    // 游标行 = 该行背后的 TRACK 圆角条，单元格文字始终 INK
    lv_obj_set_pos(s_card_bar, PW_VIEW_GRID_X0,
                   (int32_t)(PW_VIEW_GRID_Y0 +
                             s_app.cursor_row * PW_VIEW_CELL_PY));
    render_battery(s_card_batt);
}

// ---------------------------------------------------------------- SITES (S2)

static void build_sites(void) {
    if (s_scr[PW_SCREEN_SITES]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_SITES] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_SITES_TITLE);
    make_panel(scr, PW_VIEW_SITES_PANEL_Y, PW_VIEW_SITES_PANEL_H);
    // 选中行 = TRACK 圆角行块（圆角 10），随游标移动
    s_sites_cursor = make_row_block(scr, PW_VIEW_ROW_X, PW_VIEW_LIST_Y0,
                                    PW_VIEW_ROW_W, PW_VIEW_ROW_H);
    lv_obj_set_style_bg_opa(s_sites_cursor, LV_OPA_COVER, LV_PART_MAIN);
    for (uint32_t i = 0; i < PW_SITES_VISIBLE; i++) {
        const int y =
            (int)PW_VIEW_LIST_Y0 + (int)i * (int)PW_VIEW_ROW_STEP;
        s_sites_names[i] = make_label(scr, 0, PW_VIEW_ROW_TEXT_W,
                                      PW_VIEW_C_DIM,
                                      &lv_font_montserrat_20);
        lv_obj_set_style_text_align(s_sites_names[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_align(s_sites_names[i], LV_ALIGN_TOP_LEFT,
                     PW_VIEW_ROW_TEXT_X, y + 3);
    }
    s_foot[PW_SCREEN_SITES] = make_footer(scr, STR_SITES_FOOT);
}

/* Rows on the SITES screen: the stored sites plus a trailing fixed
 * "add site" row (hidden once the 32-site cap is reached). */
static uint32_t sites_total(void) {
    return s_app.store.site_count +
           (s_app.store.site_count < PW_SITES_MAX ? 1u : 0u);
}

static void render_sites(void) {
    const uint32_t count = s_app.store.site_count;
    const uint32_t total = sites_total();
    for (uint32_t i = 0; i < PW_SITES_VISIBLE; i++) {
        const uint32_t idx = s_app.site_top + i;
        const bool active = idx == s_app.site_cursor;
        if (idx < count) {
            const pw_site_t *site = &s_app.store.sites[idx];
            char name[PW_NAME_MAX + 2u];
            if (site->name[0] == '\0') {
                snprintf(name, sizeof(name), "--");
            } else {
                snprintf(name, sizeof(name), "%s", site->name);
            }
            lv_obj_set_style_text_font(s_sites_names[i],
                                       &lv_font_montserrat_20, LV_PART_MAIN);
            lv_label_set_text(s_sites_names[i], name);
            lv_obj_set_style_text_color(
                s_sites_names[i],
                lv_color_hex(active ? PW_VIEW_C_INK : PW_VIEW_C_DIM),
                LV_PART_MAIN);
        } else if (idx == count) {  // the fixed add-site row
            lv_obj_set_style_text_font(s_sites_names[i], &pw_font_22,
                                       LV_PART_MAIN);
            lv_label_set_text(s_sites_names[i], STR_WIZ_TITLE);
            lv_obj_set_style_text_color(
                s_sites_names[i],
                lv_color_hex(active ? PW_VIEW_C_INK : PW_VIEW_C_DIM),
                LV_PART_MAIN);
        } else {
            lv_label_set_text(s_sites_names[i], "");
        }
    }
    const int32_t rel = (int32_t)s_app.site_cursor - (int32_t)s_app.site_top;
    if (total > 0 && rel >= 0 && rel < (int32_t)PW_SITES_VISIBLE) {
        lv_obj_set_pos(s_sites_cursor, PW_VIEW_ROW_X,
                       (int32_t)PW_VIEW_LIST_Y0 +
                           rel * (int32_t)PW_VIEW_ROW_STEP);
    }
}

static void sites_scroll_to_cursor(void) {
    if (s_app.site_cursor < s_app.site_top) {
        s_app.site_top = s_app.site_cursor;
    } else if (s_app.site_cursor >= s_app.site_top + PW_SITES_VISIBLE) {
        s_app.site_top = (uint8_t)(s_app.site_cursor - (PW_SITES_VISIBLE - 1u));
    }
}

// ----------------------------------------------------------------- PASS (S3)

static void build_pass(void) {
    if (s_scr[PW_SCREEN_PASS]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_PASS] = scr;
    s_pass_name = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                             PW_VIEW_C_INK, &lv_font_montserrat_20);
    s_pass_sum = make_label(scr, 28, PW_VIEW_TITLE_W, PW_VIEW_C_DIM,
                            &pw_font_22);
    lv_obj_t *panel = make_panel(scr, PW_VIEW_PASS_PANEL_Y,
                                 PW_VIEW_PASS_PANEL_H);
    s_pass_label = lv_label_create(panel);
    lv_obj_set_style_text_color(s_pass_label, lv_color_hex(PW_VIEW_C_DIM),
                                LV_PART_MAIN);
    lv_obj_center(s_pass_label);
    lv_obj_t *track = lv_obj_create(scr);
    lv_obj_set_pos(track, PW_VIEW_BAR_X, PW_VIEW_BAR_Y);
    lv_obj_set_size(track, PW_VIEW_BAR_W, PW_VIEW_BAR_H);
    lv_obj_clear_flag(track, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(track, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_all(track, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(track, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(track, lv_color_hex(PW_VIEW_C_TRACK),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, LV_PART_MAIN);
    s_pass_bar = lv_obj_create(scr);
    lv_obj_set_pos(s_pass_bar, PW_VIEW_BAR_X, PW_VIEW_BAR_Y);
    lv_obj_set_size(s_pass_bar, 0, PW_VIEW_BAR_H);
    lv_obj_clear_flag(s_pass_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(s_pass_bar, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_pass_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_pass_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_pass_bar, lv_color_hex(PW_VIEW_C_ACCENT),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_pass_bar, LV_OPA_COVER, LV_PART_MAIN);
    s_pass_note = make_label(scr, 156, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                             &pw_font_22);
    lv_label_set_text(s_pass_note, STR_PASS_NOTE);
    s_pass_hint_del = make_label(scr, 244, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                                 &pw_font_22);
    lv_label_set_text(s_pass_hint_del, STR_PASS_HINT_DEL);
    s_pass_hint_edit = make_label(scr, 268, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                                  &pw_font_22);
    lv_label_set_text(s_pass_hint_edit, STR_PASS_HINT_EDIT);
    s_foot[PW_SCREEN_PASS] = make_footer(scr, STR_PASS_FOOT);
}

// 倒计时条填充与「8秒后遮蔽」提示同色：ACCENT，最后 2 秒一起变 ALERT。
static void pass_reveal_style(uint32_t reveal_ms) {
    const bool alert = reveal_ms > 0u && reveal_ms <= PW_VIEW_REVEAL_ALERT_MS;
    const uint32_t color = alert ? PW_VIEW_C_ALERT : PW_VIEW_C_ACCENT;
    lv_obj_set_style_bg_color(s_pass_bar, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_pass_note, lv_color_hex(color),
                                LV_PART_MAIN);
}

// Widest-case check: 16 chars at 28 px cannot fit the panel, so render_pass
// adapts the reveal font 28 -> 20 -> 14 -> 12 on the measured label width
// (live measurement via public API: LVGL 9 keeps lv_text_get_width in a
// private header).

static void render_pass(void) {
    const uint32_t count = s_app.store.site_count;
    if (count == 0 || s_app.site_cursor >= count) {
        show_screen(PW_SCREEN_SITES);
        return;
    }
    const pw_site_t *site = &s_app.store.sites[s_app.site_cursor];
    const bool is_pin = site->mode == PW_MODE_PIN;
    if (site->name[0] == '\0') {
        lv_label_set_text(s_pass_name, is_pin ? "-- PIN" : "--");
    } else if (is_pin) {
        lv_label_set_text_fmt(s_pass_name, "%s PIN", site->name);
    } else {
        lv_label_set_text(s_pass_name, site->name);
    }
    lv_label_set_text_fmt(s_pass_sum, "%u行%c列%u位", (unsigned)(site->row + 1u),
                          (char)('A' + site->col), (unsigned)site->len);
    char buf[PW_LEN_MAX + 1u];
    if (s_app.reveal_ms == 0u) {
        memset(buf, '*', site->len);
        buf[site->len] = '\0';
        lv_obj_set_style_text_color(s_pass_label, lv_color_hex(PW_VIEW_C_DIM),
                                    LV_PART_MAIN);
    } else if (is_pin) {
        pw_pin(s_app.store.seed, site->row, site->col, site->len, buf);
        lv_obj_set_style_text_color(s_pass_label, lv_color_hex(PW_VIEW_C_INK),
                                    LV_PART_MAIN);
    } else {
        pw_password(s_app.store.seed, site->row, site->col, site->len, buf);
        lv_obj_set_style_text_color(s_pass_label, lv_color_hex(PW_VIEW_C_INK),
                                    LV_PART_MAIN);
    }
    lv_label_set_text(s_pass_label, buf);
    static const lv_font_t *fits[4] = {
        &lv_font_montserrat_28,
        &lv_font_montserrat_20,
        &lv_font_montserrat_14,
        &lv_font_montserrat_12,
    };
    for (uint32_t i = 0; i < 3u; i++) {
        lv_obj_set_style_text_font(s_pass_label, fits[i], LV_PART_MAIN);
        lv_obj_update_layout(s_pass_label);
        if (lv_obj_get_width(s_pass_label) <= PW_VIEW_PASS_FIT_W) break;
    }
    lv_obj_center(s_pass_label);
    const int32_t w = (int32_t)((PW_VIEW_BAR_W * (uint64_t)s_app.reveal_ms) /
                                (uint64_t)PW_REVEAL_MS);
    lv_obj_set_size(s_pass_bar, w, PW_VIEW_BAR_H);
    pass_reveal_style(s_app.reveal_ms);
    if (s_app.reveal_ms > 0u) {
        lv_obj_clear_flag(s_pass_note, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_pass_note, LV_OBJ_FLAG_HIDDEN);
    }
}

// --------------------------------------------------------------- WIZARD (S4)

static void build_wizard(void) {
    if (s_scr[PW_SCREEN_WIZARD]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_WIZARD] = scr;
    s_wiz_title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                             PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(s_wiz_title, STR_WIZ_TITLE);
    // 步骤小徽标（"1/5 模式"）用 ACCENT 文字
    s_wiz_chip = make_label(scr, 34, PW_VIEW_TITLE_W, PW_VIEW_C_ACCENT,
                            &pw_font_22);
    make_panel(scr, PW_VIEW_WIZ_PANEL_Y, PW_VIEW_WIZ_PANEL_H);
    s_wiz_value = make_label(scr, 84, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                             &lv_font_montserrat_28);
    s_wiz_unit = make_label(scr, 126, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                            &pw_font_22);
    lv_label_set_text(s_wiz_unit, STR_UNIT_LEN);
    // name step: typed text with a trailing underscore cursor, then a 7-tile
    // window onto the 41-entry typing wheel (chars + delete + done)
    s_wiz_name_lbl = make_label(scr, 66, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                                &lv_font_montserrat_20);
    for (uint32_t i = 0; i < 7u; i++) {
        s_wiz_wheel[i] = make_wheel_tile(
            scr, (int)(PW_VIEW_WHEEL_X0 + i * PW_VIEW_WHEEL_STEP),
            PW_VIEW_WIZ_WHEEL_Y, &s_wiz_wheel_lbl[i]);
    }
    s_foot[PW_SCREEN_WIZARD] = make_footer(scr, STR_WIZ_FOOT);
}

static void wizard_reset(void) {
    s_app.wiz_step = 0;
    s_app.wiz_mode = PW_MODE_STD;
    s_app.wiz_row = 0;
    s_app.wiz_col = 0;
    s_app.wiz_len = 8u;
    s_app.wiz_edit_idx = PW_WIZ_EDIT_NONE;
    pw_name_reset(&s_app.wiz_input);
}

// v1.2: prefill the wizard from an existing site; DONE overwrites it in place.
static void wizard_edit_start(uint32_t idx) {
    const pw_site_t *site = &s_app.store.sites[idx];
    s_app.wiz_step = 0;
    s_app.wiz_mode = site->mode;
    s_app.wiz_row = site->row;
    s_app.wiz_col = site->col;
    s_app.wiz_len = site->len;
    s_app.wiz_edit_idx = (uint8_t)idx;
    pw_name_reset(&s_app.wiz_input);
    s_app.wiz_input.len = (uint8_t)strlen(site->name);
    memcpy(s_app.wiz_input.name, site->name, sizeof(s_app.wiz_input.name));
}

static void render_wizard(void) {
    static const char *steps[5] = {
        STR_STEP_MODE, STR_STEP_ROW, STR_STEP_COL, STR_STEP_LEN, STR_STEP_NAME,
    };
    lv_label_set_text(s_wiz_title, s_app.wiz_edit_idx == PW_WIZ_EDIT_NONE
                                      ? STR_WIZ_TITLE
                                      : STR_WIZ_EDIT);
    lv_label_set_text_fmt(s_wiz_chip, "%u/5 %s", (unsigned)(s_app.wiz_step + 1u),
                          steps[s_app.wiz_step]);
    const bool name_step = s_app.wiz_step == 4u;
    if (name_step) {
        lv_obj_add_flag(s_wiz_value, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_wiz_unit, LV_OBJ_FLAG_HIDDEN);
        char shown[PW_NAME_MAX + 2u];
        snprintf(shown, sizeof(shown), "%s", s_app.wiz_input.name);
        if (s_app.wiz_input.len < PW_NAME_MAX) {
            shown[s_app.wiz_input.len] = '_';
            shown[s_app.wiz_input.len + 1u] = '\0';
        }
        if (s_app.wiz_input.len == 0u) {
            lv_obj_set_style_text_color(s_wiz_name_lbl,
                                        lv_color_hex(PW_VIEW_C_DIM),
                                        LV_PART_MAIN);
        } else {
            lv_obj_set_style_text_color(s_wiz_name_lbl,
                                        lv_color_hex(PW_VIEW_C_INK),
                                        LV_PART_MAIN);
        }
        lv_label_set_text(s_wiz_name_lbl, shown);
        for (uint32_t i = 0; i < 7u; i++) {
            const uint32_t entry =
                (s_app.wiz_input.cursor + PW_NAME_WHEEL_N + i - 3u) %
                PW_NAME_WHEEL_N;
            const bool center = i == 3u;
            const char c = pw_name_wheel_char(entry);
            if (c == '\0') {
                lv_obj_set_style_text_font(s_wiz_wheel_lbl[i], &pw_font_22,
                                           LV_PART_MAIN);
                lv_label_set_text(s_wiz_wheel_lbl[i],
                                  entry == PW_NAME_IDX_DELETE
                                      ? STR_WHEEL_DELETE
                                      : STR_WHEEL_DONE);
            } else {
                lv_obj_set_style_text_font(s_wiz_wheel_lbl[i],
                                           &lv_font_montserrat_20,
                                           LV_PART_MAIN);
                lv_label_set_text_fmt(s_wiz_wheel_lbl[i], "%c", c);
            }
            // 中间槽 INK + TRACK 框线，其余槽 DIM、无框线
            lv_obj_set_style_text_color(
                s_wiz_wheel_lbl[i],
                lv_color_hex(center ? PW_VIEW_C_INK : PW_VIEW_C_DIM),
                LV_PART_MAIN);
            lv_obj_set_style_border_width(
                s_wiz_wheel[i],
                center ? PW_VIEW_WHEEL_BORDER : 0, LV_PART_MAIN);
        }
    } else {
        lv_obj_add_flag(s_wiz_name_lbl, LV_OBJ_FLAG_HIDDEN);
        for (uint32_t i = 0; i < 7u; i++) {
            lv_obj_add_flag(s_wiz_wheel[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_clear_flag(s_wiz_value, LV_OBJ_FLAG_HIDDEN);
        if (s_app.wiz_step == 0u) {
            /* U1:模式步的大字与其他步统一(Montserrat 28),显示行协议的
             * 模式名;中文说明放说明行 s_wiz_unit(DIM、22px),切换 密码/PIN
             * 不再跳字号与字形。文字每次进入本步都重设:从长度步退回时不会
             * 残留「位」。 */
            lv_obj_set_style_text_font(s_wiz_value, &lv_font_montserrat_28,
                                       LV_PART_MAIN);
            lv_label_set_text(s_wiz_value,
                              s_app.wiz_mode == PW_MODE_PIN ? "PIN" : "PW");
            lv_label_set_text(s_wiz_unit, s_app.wiz_mode == PW_MODE_PIN
                                              ? STR_MODE_PIN
                                              : STR_MODE_PW);
            lv_obj_clear_flag(s_wiz_unit, LV_OBJ_FLAG_HIDDEN);
        } else if (s_app.wiz_step == 3u) {
            lv_obj_set_style_text_font(s_wiz_value, &lv_font_montserrat_28,
                                       LV_PART_MAIN);
            lv_label_set_text_fmt(s_wiz_value, "%u", (unsigned)s_app.wiz_len);
            /* U1:模式步复用了说明行,长度步进位要把它写回「位」 */
            lv_label_set_text(s_wiz_unit, STR_UNIT_LEN);
            lv_obj_clear_flag(s_wiz_unit, LV_OBJ_FLAG_HIDDEN);
        } else if (s_app.wiz_step == 2u) {
            lv_obj_set_style_text_font(s_wiz_value, &lv_font_montserrat_28,
                                       LV_PART_MAIN);
            lv_label_set_text_fmt(s_wiz_value, "%c",
                                  (char)('A' + s_app.wiz_col));
            lv_obj_add_flag(s_wiz_unit, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_set_style_text_font(s_wiz_value, &lv_font_montserrat_28,
                                       LV_PART_MAIN);
            lv_label_set_text_fmt(s_wiz_value, "%u",
                                  (unsigned)(s_app.wiz_row + 1u));
            lv_obj_add_flag(s_wiz_unit, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (name_step) {
        for (uint32_t i = 0; i < 7u; i++) {
            lv_obj_clear_flag(s_wiz_wheel[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_clear_flag(s_wiz_name_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(s_foot[PW_SCREEN_WIZARD],
                      name_step ? STR_WIZ_NAME_FOOT : STR_WIZ_FOOT);
}

// ------------------------------------------------------------- SETTINGS (S5)

static void build_settings(void) {
    if (s_scr[PW_SCREEN_SETTINGS]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_SETTINGS] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_SET_TITLE);
    make_panel(scr, PW_VIEW_SET_PANEL_Y, PW_VIEW_SET_PANEL_H);
    static const char *items[6] = {
        STR_SET_REGEN, STR_SET_SEED, STR_SET_RESTORE, STR_SET_CLEAR,
        STR_SET_HELP, STR_LINK_TITLE,
    };
    for (uint32_t i = 0; i < 6u; i++) {
        // 每项一个圆角行块：选中项 TRACK 底，其余透明（替换旧游标条方案）
        s_set_blocks[i] = make_row_block(scr, PW_VIEW_ROW_X,
                                         (int)(PW_VIEW_LIST_Y0 +
                                               i * PW_VIEW_SET_STEP),
                                         PW_VIEW_ROW_W, PW_VIEW_SET_H);
        s_set_items[i] = make_label(scr, 0, PW_VIEW_ROW_TEXT_W,
                                    PW_VIEW_C_DIM, &pw_font_22);
        lv_obj_set_style_text_align(s_set_items[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_align(s_set_items[i], LV_ALIGN_TOP_LEFT, PW_VIEW_ROW_TEXT_X,
                     (int32_t)(PW_VIEW_LIST_Y0 + i * PW_VIEW_SET_STEP + 3u));
        lv_label_set_text(s_set_items[i], items[i]);
    }
    s_foot[PW_SCREEN_SETTINGS] = make_footer(scr, STR_SET_FOOT);
}

static void render_settings(void) {
    for (uint32_t i = 0; i < 6u; i++) {
        const bool active = i == s_app.set_cursor;
        lv_obj_set_style_bg_opa(s_set_blocks[i],
                                active ? LV_OPA_COVER : LV_OPA_TRANSP,
                                LV_PART_MAIN);
        lv_obj_set_style_text_color(
            s_set_items[i],
            lv_color_hex(active ? PW_VIEW_C_INK : PW_VIEW_C_DIM),
            LV_PART_MAIN);
    }
}

// ------------------------------------------------------ CONFIRM / SEED / HELP

static void build_confirm(void) {
    if (s_scr[PW_SCREEN_CONFIRM]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_CONFIRM] = scr;
    make_panel(scr, PW_VIEW_CONFIRM_PANEL_Y, PW_VIEW_CONFIRM_PANEL_H);
    s_confirm_msg = make_label(scr, 110, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                               &pw_font_22);
    s_confirm_note = make_label(scr, 150, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                                &pw_font_22);
    s_foot[PW_SCREEN_CONFIRM] = make_footer(scr, STR_CONFIRM_FOOT);
}

static void render_confirm(void) {
    const char *msg = STR_CONFIRM_REGEN;
    const char *note = "";
    if (s_app.confirm_what == 1u) {
        msg = STR_CONFIRM_CLEAR;
    } else if (s_app.confirm_what == 2u) {
        msg = STR_CONFIRM_DELETE;
    } else if (s_app.confirm_what == 3u || s_app.confirm_what == 4u) {
        msg = STR_CONFIRM_RESTORE;  // 4: 联机 SEED 沿用「换种子 密码将全变」
    } else if (s_app.confirm_what == 5u) {
        msg = STR_CONFIRM_WIPE;     // 5: 存储不可用页进来的重建确认
        note = STR_CONFIRM_GONE;
    }
    if (s_app.confirm_what == 4u) {
        snprintf(s_confirm_note_buf, sizeof(s_confirm_note_buf), "CRC %02x",
                 (unsigned)pw_seed_crc8(s_link_seed));
        note = s_confirm_note_buf;
    } else if (s_app.confirm_what == 3u) {
        // 与联机恢复一致:机上恢复也显示候选种子(已录入的 32 位 hex)的 CRC
        uint8_t candidate[PW_SEED_BYTES];
        if (pw_seed_from_hex(s_app.seedin.text, candidate)) {
            snprintf(s_confirm_note_buf, sizeof(s_confirm_note_buf), "CRC %02x",
                     (unsigned)pw_seed_crc8(candidate));
            note = s_confirm_note_buf;
        }
    }
    lv_label_set_text(s_confirm_msg, msg);
    lv_label_set_text(s_confirm_note, note);
}

// ---------------------------------------------------------------- LINK (v1.3)

static void build_link(void) {
    if (s_scr[PW_SCREEN_LINK]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_LINK] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_LINK_TITLE);
    make_panel(scr, PW_VIEW_LINK_PANEL_Y, PW_VIEW_LINK_PANEL_H);
    s_link_body = make_label(scr, 104, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                             &pw_font_22);
    s_link_result = make_label(scr, 186, PW_VIEW_LABEL_W, PW_VIEW_C_ACCENT,
                               &pw_font_22);
    s_foot[PW_SCREEN_LINK] = make_footer(scr, STR_LINK_FOOT);
}

static void render_link(void) {
    set_label_text(s_link_body,
                   s_link_count ? STR_LINK_USB_ON : STR_LINK_USB_WAIT);
    set_label_text(s_link_result, s_link_last[0] ? s_link_last : "");
}

// -------------------------------------------------------------- STORAGE (v1.3)

static void build_storage(void) {
    if (s_scr[PW_SCREEN_STORAGE]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_STORAGE] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_APP_NAME);
    make_panel(scr, PW_VIEW_STORAGE_PANEL_Y, PW_VIEW_STORAGE_PANEL_H);
    s_storage_body = make_label(scr, 110, PW_VIEW_LABEL_W, PW_VIEW_C_ALERT,
                                &pw_font_22);
    lv_label_set_text(s_storage_body, STR_STORAGE_BODY);
    s_storage_detail = make_label(scr, 150, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                                  &pw_font_22);
    lv_label_set_text(s_storage_detail, STR_STORAGE_DETAIL);
    s_foot[PW_SCREEN_STORAGE] = make_footer(scr, STR_STORAGE_FOOT);
}

static void build_seed(void) {
    if (s_scr[PW_SCREEN_SEED]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_SEED] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_SEED_TITLE);
    make_panel(scr, PW_VIEW_SEED_PANEL_Y, PW_VIEW_SEED_PANEL_H);
    s_seed_line1 = make_label(scr, 110, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                              &lv_font_montserrat_14);
    s_seed_line2 = make_label(scr, 132, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                              &lv_font_montserrat_14);
    s_seed_crc = make_label(scr, 152, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                            &lv_font_montserrat_14);
    lv_obj_t *hint = make_label(scr, 176, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                                &pw_font_22);
    lv_label_set_text(hint, STR_SEED_HINT);
    s_foot[PW_SCREEN_SEED] = make_footer(scr, STR_BACK_FOOT);
}

static void render_seed(void) {
    char hex[2u * PW_SEED_BYTES + 1u];
    char line[17];
    pw_seed_hex(s_app.store.seed, hex);
    memcpy(line, hex, 16);
    line[16] = '\0';
    lv_label_set_text(s_seed_line1, line);
    lv_label_set_text(s_seed_line2, hex + 16);
    lv_label_set_text_fmt(s_seed_crc, "CRC %02x",
                          (unsigned)pw_seed_crc8(s_app.store.seed));
}

// ------------------------------------------------------------ SEEDIN (v1.2)

static void build_seedin(void) {
    if (s_scr[PW_SCREEN_SEEDIN]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_SEEDIN] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_SET_RESTORE);
    make_panel(scr, PW_VIEW_SEEDIN_PANEL_Y, PW_VIEW_SEEDIN_PANEL_H);
    s_seedin_line1 = make_label(scr, 46, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                                &lv_font_montserrat_14);
    s_seedin_line2 = make_label(scr, 66, PW_VIEW_LABEL_W, PW_VIEW_C_INK,
                                &lv_font_montserrat_14);
    s_seedin_status = make_label(scr, 96, PW_VIEW_LABEL_W, PW_VIEW_C_DIM,
                                 &lv_font_montserrat_14);
    for (uint32_t i = 0; i < 7u; i++) {
        s_seedin_wheel[i] = make_wheel_tile(
            scr, (int)(PW_VIEW_WHEEL_X0 + i * PW_VIEW_WHEEL_STEP),
            PW_VIEW_SEEDIN_WHEEL_Y, &s_seedin_wheel_lbl[i]);
    }
    s_foot[PW_SCREEN_SEEDIN] = make_footer(scr, STR_WIZ_NAME_FOOT);
}

static void render_seedin(void) {
    char shown[PW_HEX_INPUT_MAX + 2u];
    memset(shown, 0, sizeof(shown));
    memcpy(shown, s_app.seedin.text, s_app.seedin.len);
    if (s_app.seedin.len < PW_HEX_INPUT_MAX) {
        shown[s_app.seedin.len] = '_';  // typing cursor
    }
    char line[17];
    snprintf(line, sizeof(line), "%.16s", shown);
    lv_label_set_text(s_seedin_line1, line);
    snprintf(line, sizeof(line), "%.16s", shown + 16);
    lv_label_set_text(s_seedin_line2, line);
    if (s_app.seedin.len < PW_HEX_INPUT_MAX) {
        lv_label_set_text_fmt(s_seedin_status, "%u/32",
                              (unsigned)s_app.seedin.len);
    } else {
        uint8_t seed[PW_SEED_BYTES];
        if (pw_seed_from_hex(s_app.seedin.text, seed)) {
            lv_label_set_text_fmt(s_seedin_status, "CRC %02x",
                                  (unsigned)pw_seed_crc8(seed));
        } else {
            lv_label_set_text(s_seedin_status, "--");
        }
    }
    for (uint32_t i = 0; i < 7u; i++) {
        const uint32_t entry =
            (s_app.seedin.cursor + PW_HEX_WHEEL_N + i - 3u) % PW_HEX_WHEEL_N;
        const bool center = i == 3u;
        const char c = pw_hex_wheel_char(entry);
        if (c == '\0') {
            lv_obj_set_style_text_font(s_seedin_wheel_lbl[i], &pw_font_22,
                                       LV_PART_MAIN);
            lv_label_set_text(s_seedin_wheel_lbl[i],
                              entry == PW_HEX_IDX_DELETE ? STR_WHEEL_DELETE
                                                         : STR_WHEEL_DONE);
        } else {
            lv_obj_set_style_text_font(s_seedin_wheel_lbl[i],
                                       &lv_font_montserrat_20, LV_PART_MAIN);
            lv_label_set_text_fmt(s_seedin_wheel_lbl[i], "%c", c);
        }
        // 录入轮样式同 WIZARD：中间槽 INK + TRACK 框线，其余 DIM
        lv_obj_set_style_text_color(
            s_seedin_wheel_lbl[i],
            lv_color_hex(center ? PW_VIEW_C_INK : PW_VIEW_C_DIM),
            LV_PART_MAIN);
        lv_obj_set_style_border_width(
            s_seedin_wheel[i], center ? PW_VIEW_WHEEL_BORDER : 0,
            LV_PART_MAIN);
    }
}

static void build_help(void) {
    if (s_scr[PW_SCREEN_HELP]) return;
    lv_obj_t *scr = make_screen(PW_VIEW_C_BG);
    s_scr[PW_SCREEN_HELP] = scr;
    lv_obj_t *title = make_label(scr, PW_VIEW_TITLE_Y, PW_VIEW_TITLE_W,
                                 PW_VIEW_C_INK, &pw_font_22);
    lv_label_set_text(title, STR_SET_HELP);
    // B8/N13:HELP 面板 x=4、w=232(与底栏同宽;最宽说明行实测 219 px),
    // 说明行标签仍 x=8、宽 224,墨迹边距 7 px 与 8 px,全部落面板内
    lv_obj_t *panel = make_panel(scr, PW_VIEW_HELP_PANEL_Y, PW_VIEW_HELP_PANEL_H);
    lv_obj_set_pos(panel, PW_VIEW_HELP_PANEL_X, PW_VIEW_HELP_PANEL_Y);
    lv_obj_set_size(panel, PW_VIEW_HELP_PANEL_W, PW_VIEW_HELP_PANEL_H);
    static const char *lines[4] = {
        STR_HELP_L1, STR_HELP_L2, STR_HELP_L3, STR_SEED_HINT,
    };
    for (uint32_t i = 0; i < 4u; i++) {
        // 首行 INK、其余 DIM；标签 224 宽(x=8 居中),保证不折行
        lv_obj_t *l = make_label(scr, (int)(PW_VIEW_HELP_Y0 + i * PW_VIEW_HELP_STEP),
                                 PW_VIEW_HELP_LABEL_W,
                                 i == 0u ? PW_VIEW_C_INK : PW_VIEW_C_DIM,
                                 &pw_font_22);
        lv_label_set_text(l, lines[i]);
    }
    s_foot[PW_SCREEN_HELP] = make_footer(scr, STR_BACK_FOOT);
}

static void show_screen(pw_screen_t next) {
    s_app.screen = next;
    switch (next) {
    case PW_SCREEN_SITES:
        build_sites();
        render_sites();
        lv_screen_load(s_scr[PW_SCREEN_SITES]);
        break;
    case PW_SCREEN_PASS:
        build_pass();
        lv_screen_load(s_scr[PW_SCREEN_PASS]);  // load first: font fit measures
        render_pass();                            // the live label via layout
        break;
    case PW_SCREEN_WIZARD:
        build_wizard();
        render_wizard();
        lv_screen_load(s_scr[PW_SCREEN_WIZARD]);
        break;
    case PW_SCREEN_SETTINGS:
        build_settings();
        render_settings();
        lv_screen_load(s_scr[PW_SCREEN_SETTINGS]);
        break;
    case PW_SCREEN_CONFIRM:
        build_confirm();
        render_confirm();
        lv_screen_load(s_scr[PW_SCREEN_CONFIRM]);
        break;
    case PW_SCREEN_SEED:
        build_seed();
        render_seed();
        lv_screen_load(s_scr[PW_SCREEN_SEED]);
        break;
    case PW_SCREEN_SEEDIN:
        build_seedin();
        render_seedin();
        lv_screen_load(s_scr[PW_SCREEN_SEEDIN]);
        break;
    case PW_SCREEN_HELP:
        build_help();
        lv_screen_load(s_scr[PW_SCREEN_HELP]);
        break;
    case PW_SCREEN_LINK:
        build_link();
        render_link();
        lv_screen_load(s_scr[PW_SCREEN_LINK]);
        break;
    case PW_SCREEN_STORAGE:
        build_storage();
        lv_screen_load(s_scr[PW_SCREEN_STORAGE]);
        break;
    case PW_SCREEN_CARD:
    default:
        build_card();
        render_card();
        lv_screen_load(s_scr[PW_SCREEN_CARD]);
        break;
    }
}

// ------------------------------------------------------------------ actions

/* store_write 的改动函数:在静态副本上改,返回 0 表示改动完成;非 0 是拒绝
 * 原因(1 站点已满 2 名称重复 3 无此站点),调用方据此选择提示文案。 */
typedef int (*pw_stage_edit_t)(pw_store_t *stage, void *ctx);

/* 联机 ADD:追加到列表末尾,名称重复拒绝(与向导录入不同,联机通道按协议
 * 必须查重)。 */
static int stage_add_site(pw_store_t *stage, void *ctx) {
    const pw_site_t *site = ctx;
    if (stage->site_count >= PW_SITES_MAX) return 1;
    for (uint32_t i = 0; i < stage->site_count; i++) {
        if (strcmp(stage->sites[i].name, site->name) == 0) return 2;
    }
    stage->sites[stage->site_count++] = *site;
    return 0;
}

/* 联机 SET:按名称原位修改,列表位置不变。 */
static int stage_set_site(pw_store_t *stage, void *ctx) {
    const pw_site_t *site = ctx;
    for (uint32_t i = 0; i < stage->site_count; i++) {
        if (strcmp(stage->sites[i].name, site->name) == 0) {
            stage->sites[i] = *site;
            return 0;
        }
    }
    return 3;
}

static int stage_del_site_by_name(pw_store_t *stage, void *ctx) {
    const char *name = ctx;
    for (uint32_t i = 0; i < stage->site_count; i++) {
        if (strcmp(stage->sites[i].name, name) == 0) {
            memmove(&stage->sites[i], &stage->sites[i + 1u],
                    (stage->site_count - 1u - i) * sizeof(stage->sites[0]));
            stage->site_count--;
            // 尾部空出的槽位清零:旧站点名不再留在闪存里
            memset(&stage->sites[stage->site_count], 0,
                   sizeof(stage->sites[0]));
            return 0;
        }
    }
    return 3;
}

/* 向导保存(编辑=原位覆盖 idx;新增=追加,沿用 v1.2 语义不查重)与确认删除
 * (按 idx)共用带上下文的改动。 */
typedef struct {
    uint32_t idx;         // PW_WIZ_EDIT_NONE = 新增
    pw_site_t site;
} pw_stage_site_at_t;

static int stage_site_at(pw_store_t *stage, void *ctx) {
    const pw_stage_site_at_t *sa = ctx;
    if (sa->idx != (uint32_t)PW_WIZ_EDIT_NONE) {
        if (sa->idx >= stage->site_count) return 3;
        stage->sites[sa->idx] = sa->site;
        return 0;
    }
    if (stage->site_count >= PW_SITES_MAX) return 1;
    stage->sites[stage->site_count++] = sa->site;
    return 0;
}

static int stage_del_site_idx(pw_store_t *stage, void *ctx) {
    const uint32_t idx = *(const uint32_t *)ctx;
    if (idx >= stage->site_count) return 3;
    memmove(&stage->sites[idx], &stage->sites[idx + 1u],
            (stage->site_count - 1u - idx) * sizeof(stage->sites[0]));
    stage->site_count--;
    // 尾部空出的槽位清零:旧站点名不再留在闪存里
    memset(&stage->sites[stage->site_count], 0, sizeof(stage->sites[0]));
    return 0;
}

static bool seed_all_zero(const uint8_t seed[PW_SEED_BYTES]) {
    for (uint32_t i = 0; i < PW_SEED_BYTES; i++) {
        if (seed[i] != 0u) return false;
    }
    return true;
}

static int stage_clear_sites(pw_store_t *stage, void *ctx) {
    (void)ctx;
    memset(stage->sites, 0, sizeof(stage->sites));  // 旧站点名不留闪存
    stage->site_count = 0;
    return 0;
}

static int stage_regen_seed(pw_store_t *stage, void *ctx) {
    (void)ctx;
    // 全零种子读作「未生成」,与首启/重建一致:重取直到非零
    do {
        esp_fill_random(stage->seed, PW_SEED_BYTES);
    } while (seed_all_zero(stage->seed));
    return 0;
}

static int stage_set_seed(pw_store_t *stage, void *ctx) {
    memcpy(stage->seed, ctx, PW_SEED_BYTES);
    return 0;
}

/* 首启:空种子滚动成非零新种子,并标记帮助页已看。 */
static int stage_first_boot(pw_store_t *stage, void *ctx) {
    (void)ctx;
    if (seed_all_zero(stage->seed)) {
        // 全零种子会被读作「未生成」,与 pw_store_rebuild 一致:重取直到非零
        do {
            esp_fill_random(stage->seed, PW_SEED_BYTES);
        } while (seed_all_zero(stage->seed));
    }
    stage->help_seen = 1u;
    return 0;
}

/* 启动修复的统计:N8——renamed 是名称规范化改动的站点数,cleaned 是从
 * 空闲槽里清掉的非零旧记录数(v1.2 删除站点只做 site_count--,升级上来的
 * 设备空闲槽里还留着旧站点字节,LIST/EXPORT 不读它们,但落盘会把垃圾一起
 * 写回)。 */
typedef struct {
    uint32_t renamed;
    uint32_t cleaned;
} pw_boot_fix_t;

/* D7/N8:启动规范化——就地规范化所有站点名称,并清掉空闲槽里的旧站点
 * 记录。若规范化因此出现重名不删改(保留两者,查找命中第一个)。规范化
 * 本体是纯逻辑层的 pw_site_name_normalize。 */
static int stage_normalize_names(pw_store_t *stage, void *ctx) {
    pw_boot_fix_t *fix = ctx;
    fix->renamed = 0u;
    fix->cleaned = 0u;
    for (uint32_t i = 0u; i < stage->site_count; i++) {
        if (pw_site_name_normalize(stage->sites[i].name)) fix->renamed++;
    }
    for (uint32_t i = stage->site_count; i < PW_SITES_MAX; i++) {
        const pw_site_t zero = {0};
        if (memcmp(&stage->sites[i], &zero, sizeof(pw_site_t)) != 0) {
            memset(&stage->sites[i], 0, sizeof(pw_site_t));
            fix->cleaned++;
        }
    }
    return 0;
}

static int stage_help_seen(pw_store_t *stage, void *ctx) {
    (void)ctx;
    stage->help_seen = 1u;
    return 0;
}

/* 统一写入路径(v1.3):先在静态暂存副本上改动,pw_store_save 成功后才整体
 * 换入 s_app.store;任何一步失败返回 false 且内存库不变,不会出现保存失败后
 * 内存与闪存不一致的半更新(pw_store_t 440 字节,副本不放任务栈)。只在
 * LVGL 锁内调用(按键任务/联机任务持锁互斥;启动早期尚无并发任务)。
 * *edit_reason 回传 stage 改动的拒绝原因,供调用方区分提示文案。 */
static bool store_write(pw_stage_edit_t edit, void *ctx, int *edit_reason) {
    static pw_store_t stage;  // .bss,不在 4 KiB 任务栈上;用完即清零
    stage = s_app.store;
    const int reason = edit ? edit(&stage, ctx) : 0;
    if (edit_reason) *edit_reason = reason;
    if (reason != 0 || pw_store_save(&stage) != ESP_OK) {
        memset(&stage, 0, sizeof(stage));
        return false;
    }
    s_app.store = stage;
    memset(&stage, 0, sizeof(stage));
    return true;
}

static void wizard_save(void) {
    /* N6:编辑模式下索引已过期(目标站点被联机通道删除)时不落库——按「新增」
     * 处理会把编辑内容追加成新站点还提示已保存,索引顺移时更会覆盖别的站点。
     * 提示「无此站点」并回站点列表。 */
    if (s_app.wiz_edit_idx != PW_WIZ_EDIT_NONE &&
        s_app.wiz_edit_idx >= s_app.store.site_count) {
        toast(STR_ERR_NO_SITE);
        show_screen(PW_SCREEN_SITES);
        return;
    }
    const bool editing = s_app.wiz_edit_idx != PW_WIZ_EDIT_NONE;
    if (!editing && s_app.store.site_count >= PW_SITES_MAX) {
        toast(STR_SITES_FULL);
        return;
    }
    // trailing spaces are the wheel's blank filler, not content
    char name[PW_NAME_MAX + 1u];
    memset(name, 0, sizeof(name));  // 拷贝后 NUL 之后的字节必须为 0,不留栈垃圾进库
    uint32_t end = s_app.wiz_input.len;
    while (end > 0u && s_app.wiz_input.name[end - 1u] == ' ') end--;
    if (end == 0u) {
        // D5(v1.2 既有缺陷):空名站点联机通道无法表达(LIST 行会变成
        // "LIST 1  PW 3 C 8",主机工具解析失败)。拒绝保存,留在名称步可重输。
        toast(STR_ERR_SITE_INVALID);
        return;
    }
    memcpy(name, s_app.wiz_input.name, end);
    // B4:与启动规范化同一道闸(去首尾空格、折叠连续空格),联机 SET/DEL
    // 才能按规范化名称命中向导录入的站点。
    (void)pw_site_name_normalize(name);

    pw_stage_site_at_t sa;
    memset(&sa, 0, sizeof(sa));
    sa.idx = editing ? (uint32_t)s_app.wiz_edit_idx : (uint32_t)PW_WIZ_EDIT_NONE;
    sa.site.row = s_app.wiz_row;
    sa.site.col = s_app.wiz_col;
    sa.site.len = s_app.wiz_len;
    sa.site.mode = s_app.wiz_mode;
    memcpy(sa.site.name, name, sizeof(sa.site.name));

    int reason = 0;
    if (!store_write(stage_site_at, &sa, &reason)) {
        if (reason == 3) {
            // B5(防御):开头的过期索引守卫已把此分支挡在前面,这里是第二道
            // 闸;同样回站点列表,不写库
            toast(STR_ERR_NO_SITE);
            show_screen(PW_SCREEN_SITES);
            return;
        }
        // 内存库未变:站点已满(早检后的竞态)或保存失败,留在向导页可重试
        toast(reason == 1 ? STR_SITES_FULL : STR_SAVE_FAIL);
        ESP_LOGW(TAG, "向导保存失败 reason=%d", reason);
        return;
    }
    if (editing) {
        s_app.site_cursor = s_app.wiz_edit_idx;
    } else {
        s_app.site_cursor = (uint8_t)(s_app.store.site_count - 1u);
    }
    sites_scroll_to_cursor();
    ESP_LOGI(TAG, "site %s idx=%u mode=%u row=%u col=%u len=%u count=%u",
             editing ? "edited" : "added",
             (unsigned)(editing ? s_app.wiz_edit_idx
                               : s_app.store.site_count - 1u),
             (unsigned)sa.site.mode, (unsigned)(sa.site.row + 1u),
             (unsigned)('A' + sa.site.col), (unsigned)sa.site.len,
             (unsigned)s_app.store.site_count);
    show_screen(PW_SCREEN_SITES);
    toast(STR_TOAST_SAVED);
}

static void wizard_step(int dir) {
    switch (s_app.wiz_step) {
    case 0:  // mode: any delta toggles between 密码 and PIN
        if (dir != 0) {
            s_app.wiz_mode =
                (s_app.wiz_mode == PW_MODE_STD) ? PW_MODE_PIN : PW_MODE_STD;
        }
        if (s_app.wiz_mode == PW_MODE_PIN) {
            if (s_app.wiz_len > PW_PIN_LEN_MAX) s_app.wiz_len = PW_PIN_LEN_MAX;
        } else {
            if (s_app.wiz_len < PW_LEN_MIN) s_app.wiz_len = PW_LEN_MIN;
        }
        break;
    case 1:
        s_app.wiz_row = (uint8_t)((s_app.wiz_row + PW_ROWS_N +
                                   (dir > 0 ? 1u : PW_ROWS_N - 1u)) %
                                  PW_ROWS_N);
        break;
    case 2:
        s_app.wiz_col = (uint8_t)((s_app.wiz_col + PW_COLS_N +
                                   (dir > 0 ? 1u : PW_COLS_N - 1u)) %
                                  PW_COLS_N);
        break;
    case 3: {
        const uint32_t lo = PW_LEN_MIN;
        const uint32_t hi = s_app.wiz_mode == PW_MODE_PIN ? PW_PIN_LEN_MAX
                                                          : PW_LEN_MAX;
        s_app.wiz_len = (uint8_t)(lo +
                                  ((s_app.wiz_len - lo + hi - lo + 1u +
                                    (dir > 0 ? 1u : hi - lo)) %
                                   (hi - lo + 1u)));
        break;
    }
    default: {
        const uint32_t n = PW_NAME_WHEEL_N;
        s_app.wiz_input.cursor =
            (s_app.wiz_input.cursor + n + (dir > 0 ? 1u : n - 1u)) % n;
        break;
    }
    }
    render_wizard();
}

static void wizard_ok(void) {
    if (s_app.wiz_step < 4u) {
        s_app.wiz_step++;
        render_wizard();
        return;
    }
    switch (pw_name_ok(&s_app.wiz_input)) {
    case PW_NAME_DONE:
        wizard_save();
        return;
    case PW_NAME_FULL:
        foot_flash();  // name is already 8 chars: delete or finish first
        return;
    default:
        break;
    }
    render_wizard();
}

static void confirm_execute(void) {
    if (s_app.confirm_what == 0u) {  // 重生成卡
        if (store_write(stage_regen_seed, NULL, NULL)) {
            show_screen(PW_SCREEN_SETTINGS);
            toast(STR_TOAST_REGEN);
            ESP_LOGI(TAG, "card regenerated");
        } else {
            toast(STR_SAVE_FAIL);  // 内存库未变,留在确认页可重试
            ESP_LOGW(TAG, "重生成保存失败");
        }
    } else if (s_app.confirm_what == 1u) {  // 清空站点
        if (store_write(stage_clear_sites, NULL, NULL)) {
            s_app.site_cursor = 0;
            s_app.site_top = 0;
            show_screen(PW_SCREEN_SETTINGS);
            toast(STR_TOAST_CLEAR);
            ESP_LOGI(TAG, "sites cleared");
        } else {
            toast(STR_SAVE_FAIL);
            ESP_LOGW(TAG, "清空保存失败");
        }
    } else if (s_app.confirm_what == 2u) {  // 删除站点
        uint32_t idx = s_app.confirm_idx;
        int reason = 0;
        if (!store_write(stage_del_site_idx, &idx, &reason)) {
            if (reason == 3) {
                // 索引过期(该站点已被联机通道删除):回站点列表,不报保存失败
                toast(STR_ERR_NO_SITE);
                show_screen(PW_SCREEN_SITES);
                return;
            }
            toast(STR_SAVE_FAIL);
            ESP_LOGW(TAG, "删除保存失败 idx=%u reason=%d", (unsigned)idx, reason);
            return;
        }
        if (s_app.site_cursor >= s_app.store.site_count &&
            s_app.site_cursor > 0u) {
            s_app.site_cursor =
                (uint8_t)(s_app.store.site_count > 0u
                              ? s_app.store.site_count - 1u
                              : 0u);
        }
        sites_scroll_to_cursor();
        ESP_LOGI(TAG, "site deleted idx=%u count=%u", (unsigned)idx,
                 (unsigned)s_app.store.site_count);
        show_screen(PW_SCREEN_SITES);
        toast(STR_TOAST_DELETED);
    } else if (s_app.confirm_what == 3u) {  // 恢复 SEEDIN 输入的种子
        uint8_t seed[PW_SEED_BYTES];
        if (!pw_seed_from_hex(s_app.seedin.text, seed)) {
            show_screen(PW_SCREEN_SETTINGS);
            toast(STR_SEED_INVALID);
            return;
        }
        if (store_write(stage_set_seed, seed, NULL)) {
            ESP_LOGI(TAG, "seed restored");
            show_screen(PW_SCREEN_SETTINGS);
            toast(STR_TOAST_RESTORED);
        } else {
            toast(STR_SAVE_FAIL);
            ESP_LOGW(TAG, "恢复种子保存失败");
        }
    } else if (s_app.confirm_what == 4u) {  // 联机 SEED:应用候选种子(站点保留)
        if (s_link_seed_state != 1) {
            // 超时/取消已收尾(联机任务将回已取消):不写库,离开确认页
            show_screen(s_link_open ? PW_SCREEN_LINK : PW_SCREEN_SETTINGS);
            return;
        }
        if (store_write(stage_set_seed, s_link_seed, NULL)) {
            s_link_seed_state = 2;  // 已确认:联机任务据此回 OK SEED
            s_link_seed_ticks = 0u;
            snprintf(s_link_last, sizeof(s_link_last), "%s", STR_RES_SEED_OK);
            ESP_LOGI(TAG, "seed applied via link");
            show_screen(PW_SCREEN_LINK);
        } else {
            toast(STR_SAVE_FAIL);  // 留在确认页可重试,联机任务继续等待
            ESP_LOGW(TAG, "联机换种子保存失败");
        }
    } else {  // 5: 存储不可用页确认重建
        const esp_err_t rebuild_err = pw_store_rebuild(&s_app.store);
        if (rebuild_err != ESP_OK) {
            show_screen(PW_SCREEN_STORAGE);
            toast(STR_REBUILD_FAIL);
            ESP_LOGW(TAG, "存储重建失败(%s)", esp_err_to_name(rebuild_err));
            return;
        }
        s_app.storage_ok = true;
        s_app.site_cursor = 0;
        s_app.site_top = 0;
        // 重建写入的全新存储已带新种子与 help_seen=1:直接按首启后的帮助页
        // 继续,不再补写(重建页上那次补写失败时提示挂在确认页,用户看不到)。
        ESP_LOGI(TAG, "存储已重建,按首启继续");
        show_screen(PW_SCREEN_HELP);
    }
}

/* 确认页取消(单击上下 / 长按 OK):联机 SEED 等待中的取消要通知联机任务
 * (结果置为已取消,任务回 ERR 已取消),其余确认类型只是返回。 */
static void confirm_cancel(void) {
    if (s_app.confirm_what == 4u && s_link_seed_state == 1) {
        s_link_seed_state = 3;
        s_link_seed_ticks = 0u;
        snprintf(s_link_last, sizeof(s_link_last), "%s", STR_ERR_CANCELED);
    }
    // 联机已关闭时回设置页,不回已停止的联机页
    if (s_app.confirm_what == 4u && !s_link_open) {
        show_screen(PW_SCREEN_SETTINGS);
    } else {
        show_screen(s_app.confirm_back);
    }
}

// ------------------------------------------------------------- 联机任务 (v1.3)

static bool link_write(const char *text) {
    /* 纯蓝牙场景没有主机取走 USB 数据,256 字节发送缓冲永远腾不出来,每行会
     * 白等满 100 毫秒超时;未连接时直接跳过 USB 写。连接时维持原 100 毫秒
     * 超时;USB 路径不回报错误。两个通道各自发送,结果再相或——不能写成
     * `usb_written || pw_ble_reply(text)`,短路会让插着电脑(哪怕只取电)时
     * 蓝牙一路收不到任何应答。pw_ble_reply 在未就绪时自身就是 no-op,无条件
     * 调用没有代价。返回值表示「至少有一个通道接受了这一行」,两个都不通才
     * 返回 false 停止多行 LIST/EXPORT/CARD 的剩余行;只连 USB 时视为已发送。 */
    bool usb_written = false;
    if (usb_serial_jtag_is_connected()) {
        (void)usb_serial_jtag_write_bytes((const uint8_t *)text, strlen(text),
                                          pdMS_TO_TICKS(100));
        usb_written = true;
    }
    bool ble_sent = pw_ble_reply(text);
    return usb_written || ble_sent;
}

/* 应用一条已解析的联机指令:只在 LVGL 锁内改库/更新界面,并把应答(含 LIST/
 * EXPORT/CARD 的快照)写进静态发送区;真正的发送由 link_handle_line 在放锁
 * 之后完成,锁外不再访问 s_app。之前若每行都在锁内 link_write,USB/蓝牙阻塞
 * 期间按键任务拿不到界面锁,按键事件会被丢弃。
 * 返回值只对 SEED 有意义:true = 已受理(进入确认页等待用户),false = 未受理
 * (联机已关页:静默丢弃不应答;联机仍开着但界面不在联机页:已回「ERR 联机
 * 忙」)。两种未受理都不得进入 SEED 收尾段排空/清队列。 */
static bool link_apply(pw_link_msg_t *msg) {
    s_link_pending = PW_LINK_CMD_NONE;
    /* R4:锁内复查。指令出队后可能在等锁期间被关页(按键任务持同一把锁处理
     * 界面,走到这里说明锁已到手):关页则本行静默丢弃——不执行、不写库、
     * 不应答(s_link_reply 里可能残留上一条应答,不得发出),SEED 同样丢弃。 */
    if (!s_link_open) return false;
    bool seed_accepted = false;
    switch (msg->cmd) {
    case PW_LINK_CMD_ADD: {
        int reason = 0;
        if (!store_write(stage_add_site, &msg->site, &reason)) {
            if (reason == 1) {
                snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                         STR_SITES_FULL);
            } else if (reason == 2) {
                snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                         STR_ERR_NAME_DUP);
            } else {
                snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                         STR_SAVE_FAIL);
            }
        } else {
            snprintf(s_link_reply, sizeof(s_link_reply), "OK ADD %s\n",
                     msg->site.name);
            snprintf(s_link_last, sizeof(s_link_last), STR_RES_ADD,
                     msg->site.name);
        }
        break;
    }
    case PW_LINK_CMD_SET: {
        int reason = 0;
        if (!store_write(stage_set_site, &msg->site, &reason)) {
            snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                     reason == 3 ? STR_ERR_NO_SITE : STR_SAVE_FAIL);
        } else {
            snprintf(s_link_reply, sizeof(s_link_reply), "OK SET %s\n",
                     msg->site.name);
            snprintf(s_link_last, sizeof(s_link_last), STR_RES_SET,
                     msg->site.name);
        }
        break;
    }
    case PW_LINK_CMD_DEL: {
        int reason = 0;
        if (!store_write(stage_del_site_by_name, msg->site.name, &reason)) {
            snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                     reason == 3 ? STR_ERR_NO_SITE : STR_SAVE_FAIL);
        } else {
            // 游标落在被删项之后时前移,继续选中相邻站点
            if (s_app.site_cursor >= s_app.store.site_count &&
                s_app.site_cursor > 0u) {
                s_app.site_cursor =
                    (uint8_t)(s_app.store.site_count > 0u
                                  ? s_app.store.site_count - 1u
                                  : 0u);
            }
            sites_scroll_to_cursor();
            snprintf(s_link_reply, sizeof(s_link_reply), "OK DEL %s\n",
                     msg->site.name);
            snprintf(s_link_last, sizeof(s_link_last), STR_RES_DEL,
                     msg->site.name);
        }
        break;
    }
    case PW_LINK_CMD_LIST:
        /* 每站点一行与 EXPORT 同构,逐行发回:32 站点的一行式应答会被应答
         * 缓冲和 BLE MTU 截断。锁内只做快照,行的发送在放锁后进行。 */
        s_link_snapshot = s_app.store;
        s_link_pending = PW_LINK_CMD_LIST;
        snprintf(s_link_reply, sizeof(s_link_reply), "OK LIST %u\n",
                 (unsigned)s_app.store.site_count);
        snprintf(s_link_last, sizeof(s_link_last), STR_RES_LIST,
                 (unsigned)s_app.store.site_count);
        break;
    case PW_LINK_CMD_EXPORT:
        /* 行在 pw_link.c 的纯函数里格式化。种子是 EXPORT 独有的例外;同样
         * 锁内快照、锁外逐行发送,发完清零快照。 */
        s_link_snapshot = s_app.store;
        s_link_pending = PW_LINK_CMD_EXPORT;
        snprintf(s_link_reply, sizeof(s_link_reply), "OK EXPORT %u\n",
                 (unsigned)s_app.store.site_count);
        snprintf(s_link_last, sizeof(s_link_last), STR_RES_EXPORT,
                 (unsigned)s_app.store.site_count);
        break;
    case PW_LINK_CMD_CARD:
        pw_card_build(s_app.store.seed, s_link_card);
        s_link_pending = PW_LINK_CMD_CARD;
        strcpy(s_link_reply, "OK CARD\n");
        snprintf(s_link_last, sizeof(s_link_last), "%s", STR_RES_CARD);
        break;
    case PW_LINK_CMD_SEED:
        if (s_app.screen != PW_SCREEN_LINK) {
            /* 「ERR 联机忙」只适用于这种情况(R5):联机仍开着、但当前界面不是
             * 联机页(如用户正停留在某个确认页)——不受理,避免顶掉用户正在看
             * 的页面。回一行「ERR 联机忙」,不进收尾段(不排空 USB、不清蓝牙
             * 队列),后续指令照常处理(N2)。关页后到达的行不走到这里:
             * link_apply 开头的锁内复查(R4)已把它们静默丢弃。 */
            snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                     STR_LINK_BUSY);
            break;
        }
        /* 候选种子存静态缓冲,切确认页等用户;结果出来前联机任务停在这里,
         * 不处理后续指令。 */
        memcpy(s_link_seed, msg->seed, PW_SEED_BYTES);
        s_app.confirm_what = 4u;
        s_app.confirm_back = PW_SCREEN_LINK;
        s_link_seed_state = 1;
        s_link_seed_ticks = 0u;
        snprintf(s_link_last, sizeof(s_link_last), "%s", STR_RES_SEED_WAIT);
        show_screen(PW_SCREEN_CONFIRM);
        seed_accepted = true;
        break;
    default:
        snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                 STR_ERR_UNKNOWN);
        break;
    }
    s_link_count++;
    if (s_app.screen == PW_SCREEN_LINK) render_link();
    return seed_accepted;
}

/* A8:排空 USB 接收缓冲(联机开始前、SEED 握手收尾时复用)。 */
static void link_drain_usb(void) {
    uint8_t stale[64];
    while (usb_serial_jtag_read_bytes(stale, sizeof(stale), 0) > 0) {
        // 丢弃:只排空,不解析
    }
}

static void link_handle_line(const char *line) {
    /* 页面已关闭(关页瞬间/上一会话残留)的指令不再执行。 */
    if (!s_link_open) return;
    pw_link_msg_t msg;
    const char *err = NULL;
    if (!pw_link_parse(line, &msg, &err)) {
        if (!err) return;  // 空行:忽略不回
        char bad[PW_LINK_LINE_MAX];
        snprintf(bad, sizeof(bad), "ERR %s\n", err);
        link_write(bad);
        return;
    }
    if (!bsp_lvgl_lock(1000)) {
        link_write("ERR 忙\n");
        return;
    }
    /* 存储不可用时除横幅外一切指令回同一错误(该状态下联机页不可达,这是
     * 防御:主机的任何指令都不得触碰半损坏的库)。storage_ok 可能被按键
     * 任务改写,只在锁内读。 */
    if (!s_app.storage_ok) {
        snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                 STR_STORAGE_BODY);
        bsp_lvgl_unlock();
        link_write(s_link_reply);
        return;
    }
    const bool seed_accepted = link_apply(&msg);
    bsp_lvgl_unlock();

    /* R4:锁内复查判了关页——本行静默丢弃:不应答、不发多行内容,也不得把
     * s_link_reply 里残留的上一条应答发出去。s_link_pending 已被 link_apply
     * 复位,下面的逐行段本就不会进入,这里直接返回。 */
    if (!s_link_open) return;

    /* 锁外发送:从这里开始不再访问 s_app,只碰静态发送区。LIST/EXPORT/CARD
     * 先逐行发(某行发送失败即停,剩余行不发,避免每行白等重试);联机页被
     * 关闭(N3)时逐行段同样立即停发——只有结束行总是发出,让主机靠行数不符
     * 发现传输中断。 */
    if (s_link_pending == PW_LINK_CMD_LIST ||
        s_link_pending == PW_LINK_CMD_EXPORT ||
        s_link_pending == PW_LINK_CMD_CARD) {
        char line_out[PW_LINK_LINE_MAX];
        if (s_link_pending == PW_LINK_CMD_CARD) {
            for (uint32_t r = 0; s_link_open && r < PW_ROWS_N; ++r) {
                if (!pw_link_format_card_row(s_link_card[r], r + 1u, line_out,
                                             sizeof(line_out)) ||
                    !link_write(line_out)) {
                    break;
                }
            }
        } else {
            const uint32_t count = s_link_snapshot.site_count;
            bool flowing = true;
            if (s_link_pending == PW_LINK_CMD_EXPORT) {
                /* EXPORT 前导:PWCARD 版本行 + 种子行(取快照,与站点行一致)。
                 * R1:写「PWCARD 1」期间用户可能关页,种子行写前要再查一次
                 * s_link_open——关页后不再发出种子行与任何站点行。任一行
                 * 失败或关页即停,结束行总是发出(N3)。 */
                char seed_line[48];
                flowing = s_link_open && link_write("PWCARD 1\n");
                if (flowing && s_link_open &&
                    pw_link_format_seed(s_link_snapshot.seed, seed_line,
                                        sizeof(seed_line))) {
                    flowing = link_write(seed_line);
                }
            }
            for (uint32_t i = 0; flowing && s_link_open && i < count; ++i) {
                bool sent;
                if (s_link_pending == PW_LINK_CMD_LIST) {
                    sent = pw_link_format_list(&s_link_snapshot.sites[i],
                                               i + 1u, line_out,
                                               sizeof(line_out)) &&
                           link_write(line_out);
                } else {
                    sent = pw_link_format_site(&s_link_snapshot.sites[i],
                                               line_out, sizeof(line_out)) &&
                           link_write(line_out);
                }
                if (!sent) break;
            }
        }
        memset(&s_link_snapshot, 0, sizeof(s_link_snapshot)); /* 种子不残留 */
        memset(s_link_card, 0, sizeof(s_link_card));          /* 卡面不残留 */
        s_link_pending = PW_LINK_CMD_NONE;
    }
    if (msg.cmd == PW_LINK_CMD_SEED && seed_accepted) {
        /* 只有被受理的 SEED 才进收尾段(N2):被拒的 SEED 已回「ERR 联机忙」,
         * 不等待用户、不排空 USB、不清蓝牙队列,否则后面排队的指令会被静默
         * 丢弃。 */
        /* SEED 已切到确认页:50 ms 轮询用户结果(上限 65 秒),期间不处理后续
         * 指令;tick 在 60 秒无操作时按取消处理。 */
        for (uint32_t i = 0u; i < 1300u && s_link_seed_state == 1; ++i) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        if (s_link_seed_state == 1) {
            /* 65 秒硬超时(tick 的 60 秒取消没来得及生效):锁内收尾,确认页
             * 不得残留;联机已关闭则回设置页。 */
            if (bsp_lvgl_lock(1000)) {
                if (s_app.screen == PW_SCREEN_CONFIRM &&
                    s_app.confirm_what == 4u) {
                    s_link_seed_state = 3;
                    s_link_seed_ticks = 0u;
                    snprintf(s_link_last, sizeof(s_link_last), "%s",
                             STR_ERR_CANCELED);
                    show_screen(s_link_open ? PW_SCREEN_LINK
                                            : PW_SCREEN_SETTINGS);
                }
                bsp_lvgl_unlock();
            }
        }
        /* 等待期间到达的指令一律丢弃(与「等待期间不处理后续指令」一致):
         * 先排空 USB 缓冲、复位蓝牙行队列,再回复结果。 */
        link_drain_usb();
        pw_ble_purge_lines();
        if (s_link_seed_state == 2) {
            strcpy(s_link_reply, "OK SEED\n");
        } else {
            snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                     STR_ERR_CANCELED);
        }
        s_link_seed_state = 0;
        s_link_seed_ticks = 0u;
        memset(s_link_seed, 0, sizeof(s_link_seed)); /* 候选种子用完清零 */
    }
    link_write(s_link_reply);
}

static void link_task(void *arg) {
    (void)arg;
    char line[PW_LINK_LINE_MAX];
    pw_line_acc_t acc;
    pw_line_reset(&acc);
    /* USB 驱动常驻:联机页关闭期间主机发来的字节会一直留在 256 字节接收
     * 缓冲里,其中可能有早已超时被主机放弃的指令(如 DEL)。发出横幅前先把
     * 积压字节排空丢弃;蓝牙侧的行队列与组帧累加器由 pw_ble_start 在主机
     * 任务启动前清空,累加器此后只在 NimBLE 主机任务里复位(按连接独立)。 */
    link_drain_usb();
    link_write("OK LINK OPEN\n");
    esp_err_t ble_err = pw_ble_start();
    if (ble_err != ESP_OK) {
        /* 蓝牙起不来不拦 USB:本会话仅 USB 联机可用,下次打开可重试。 */
        ESP_LOGE(TAG, "蓝牙启动失败(%s),本会话仅 USB 可用",
                 esp_err_to_name(ble_err));
    }
    while (s_link_open) {
        uint8_t ch = 0;
        int n = usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(100));
        if (n > 0) {
            switch (pw_line_feed(&acc, ch)) {
            case PW_LINE_READY:
                if (s_link_open) link_handle_line(acc.buf);
                break;
            case PW_LINE_TOO_LONG:
                /* 超长行已丢弃到行尾,回一次错误(字符串宏与协议文本同源)。 */
                snprintf(line, sizeof(line), "ERR %s\n", STR_ERR_LINE_LONG);
                link_write(line);
                break;
            default:
                break;
            }
        }
        while (s_link_open && pw_ble_pop_line(s_ble_line, sizeof(s_ble_line))) {
            /* 蓝牙回调不能发送:超长行的哨兵项(PW_BLE_TOO_LONG_MARK 打头,
             * 真实指令行的首字节只会是 ASCII 字母)由本任务代发错误;哨兵
             * 与后续合法行同队 FIFO,错误应答先于合法行的应答(N4)。 */
            if ((uint8_t)s_ble_line[0] == PW_BLE_TOO_LONG_MARK) {
                snprintf(line, sizeof(line), "ERR %s\n", STR_ERR_LINE_LONG);
                link_write(line);
                continue;
            }
            link_handle_line(s_ble_line);
        }
    }
    link_write("OK LINK CLOSE\n");
    pw_ble_stop();
    ESP_LOGI(TAG, "stack hwm bytes: link=%u keys=%u",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
             s_key_task ? (unsigned)(uxTaskGetStackHighWaterMark(s_key_task) *
                                     sizeof(StackType_t))
                        : 0u);
    s_link_task = NULL;
    vTaskDelete(NULL);
}

static bool link_start(void) {
    /* 旧联机任务还没退出(句柄只在任务自身退出时清空)时不允许重开,否则两个
     * 任务共用 s_link_reply / s_link_snapshot / s_link_pending,旧任务退出时
     * 的 pw_ble_stop() 还会关掉新会话。USB 驱动未安装时同样拒绝(不得在未
     * 安装的驱动上读串口)。创建失败同样返回 false,由调用点决定去留(提示
     * 「联机忙」并留在设置页),这里不自行切页。 */
    if (s_link_task != NULL) return false;
    if (!s_usb_link_ok) return false;
    s_link_last[0] = '\0';
    s_link_count = 0;
    s_link_seed_state = 0;
    s_link_seed_ticks = 0u;
    memset(s_link_seed, 0, sizeof(s_link_seed));
    memset(s_link_card, 0, sizeof(s_link_card));
    s_link_open = true;
    if (xTaskCreate(link_task, "pw_link", 4096, NULL, 4, &s_link_task) !=
        pdPASS) {
        s_link_open = false;
        s_link_task = NULL;
        return false;
    }
    return true;
}

static void link_stop(void) {
    s_link_open = false;  /* 任务在下个 100ms 轮询自行退出 */
}

// -------------------------------------------------------------- key dispatch

static void step_screen(int button) {
    const int dir = button == BSP_BTN_UP ? -1 : 1;
    switch (s_app.screen) {
    case PW_SCREEN_CARD:
        s_app.cursor_row = (uint8_t)((s_app.cursor_row + PW_ROWS_N + dir) %
                                     PW_ROWS_N);
        render_card();
        break;
    case PW_SCREEN_SITES: {
        const uint32_t total = sites_total();
        s_app.site_cursor =
            (uint8_t)((s_app.site_cursor + total + dir) % total);
        sites_scroll_to_cursor();
        render_sites();
        break;
    }
    case PW_SCREEN_WIZARD:
        wizard_step(dir);
        break;
    case PW_SCREEN_SETTINGS:
        s_app.set_cursor = (uint8_t)((s_app.set_cursor + 6u + dir) % 6u);
        render_settings();
        break;
    case PW_SCREEN_SEEDIN: {
        const uint32_t n = PW_HEX_WHEEL_N;
        s_app.seedin.cursor =
            (s_app.seedin.cursor + n + (dir > 0 ? 1u : n - 1u)) % n;
        render_seedin();
        break;
    }
    default:
        foot_flash();
        break;
    }
}

static void sleep_warn(const char *step, esp_err_t err) {
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "deep sleep 继续:%s 失败: %s", step,
                 esp_err_to_name(err));
    }
}

// BSP terminal-shutdown order (contract of demo_low_power.c), running inside
// the LVGL timer: display stop already excludes concurrent refreshes.
static void enter_sleep(void) {
    int mv = bsp_button_read_mv();
    if (mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN) return;  // held: retry next tick
    int level = 0;
    if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) esp_restart();
    sleep_warn("GPIO wake arm",
               esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO,
                                                 ESP_GPIO_WAKEUP_GPIO_LOW));
    sleep_warn("CW2017 suspend", bsp_battery_sleep());
    sleep_warn("ES8311 suspend", bsp_audio_sleep());
    sleep_warn("I2S pin release", bsp_audio_prepare_deep_sleep());
    sleep_warn("shared I2C pin release", bsp_i2c_prepare_deep_sleep());
    sleep_warn("ST7789 suspend", bsp_display_prepare_deep_sleep());
    esp_deep_sleep_start();
    esp_restart();
}

static int s_hold_btn = -1;
static uint32_t s_hold_ms;

static void tick(lv_timer_t *timer) {
    (void)timer;
    /* 联机页=正被电脑/手机操作,等待种子确认同样不睡(配对、抄种子与手动确认
     * 都可能超过 60 秒空闲阈值);退出联机页即恢复常规策略。 */
    if (s_app.screen == PW_SCREEN_LINK ||
        (s_app.screen == PW_SCREEN_CONFIRM && s_app.confirm_what == 4u &&
         s_link_seed_state == 1)) {
        pw_power_activity(&s_power);
    }
    pw_power_advance(&s_power, 250u);
    bsp_display_backlight(pw_power_backlight(&s_power));
    if (++s_soc_tick >= 20u) {  // battery is an I2C read: 5 s cadence, cached
        s_soc_tick = 0u;
        battery_refresh();
        if (s_app.screen == PW_SCREEN_CARD) render_battery(s_card_batt);
    }
    if (s_app.screen == PW_SCREEN_PASS && s_app.reveal_ms > 0u) {
        s_app.reveal_ms = s_app.reveal_ms > 250u ? s_app.reveal_ms - 250u : 0u;
        if (s_app.reveal_ms == 0u) {
            render_pass();
            ESP_LOGI(TAG, "reveal timed out, masked");
        } else {
            const int32_t w =
                (int32_t)((PW_VIEW_BAR_W * (uint64_t)s_app.reveal_ms) /
                          (uint64_t)PW_REVEAL_MS);
            lv_obj_set_size(s_pass_bar, w, PW_VIEW_BAR_H);
            pass_reveal_style(s_app.reveal_ms);
        }
    }
    if (s_hold_btn >= 0) {  // hold-to-repeat: 400 ms delay, 150 ms steps
        s_hold_ms += 250u;
        if (s_hold_ms >= 400u && ((s_hold_ms - 400u) % 150u) < 250u) {
            step_screen(s_hold_btn);
        }
    }
    if (s_app.screen == PW_SCREEN_CONFIRM && s_app.confirm_what == 4u &&
        s_link_seed_state == 1) {
        s_link_seed_ticks++;
        if (s_link_seed_ticks >= 240u) {  // 240 x 250 ms = 60 秒无操作
            s_link_seed_state = 3;        // 按取消处理:联机任务回 ERR 已取消
            s_link_seed_ticks = 0u;
            snprintf(s_link_last, sizeof(s_link_last), "%s", STR_ERR_CANCELED);
            // 联机已关闭时回设置页,不回已停止的联机页
            show_screen(s_link_open ? PW_SCREEN_LINK : PW_SCREEN_SETTINGS);
        }
    }
    if (s_app.screen == PW_SCREEN_LINK) render_link();
    if (pw_power_should_sleep(&s_power)) enter_sleep();
}

static void handle_key(int button, int event) {
    pw_power_activity(&s_power);
    bsp_display_backlight(PW_BACKLIGHT_ACTIVE);
    if (event == BSP_BTN_RELEASE) {
        if ((int)button == s_hold_btn) s_hold_btn = -1;
        return;
    }
    if (event == BSP_BTN_PRESS &&
        (button == BSP_BTN_UP || button == BSP_BTN_DOWN)) {
        switch (s_app.screen) {
        case PW_SCREEN_CARD:
        case PW_SCREEN_SITES:
        case PW_SCREEN_WIZARD:
        case PW_SCREEN_SETTINGS:
        case PW_SCREEN_SEEDIN:
            s_hold_btn = button;
            s_hold_ms = 0;
            step_screen(button);
            return;
        case PW_SCREEN_PASS:
            if (s_app.reveal_ms > 0u) {  // any non-OK key kills a reveal
                s_app.reveal_ms = 0u;
                render_pass();
            } else {
                foot_flash();
            }
            return;
        default:
            foot_flash();
            return;
        }
    }
    if (event == BSP_BTN_CLICK &&
        (button == BSP_BTN_UP || button == BSP_BTN_DOWN)) {
        if (s_app.screen == PW_SCREEN_LINK) {
            // 联机页:任意键单击关闭,先停联机再回设置页
            link_stop();
            show_screen(PW_SCREEN_SETTINGS);
        } else if (s_app.screen == PW_SCREEN_CONFIRM) {
            confirm_cancel();
        } else {
            foot_flash();
        }
        return;
    }
    // v1.2: on the password screen, long-press UP deletes this site (through
    // the double-confirm screen) and long-press DOWN reopens the wizard
    // prefilled for editing - both hinted on screen above the footer.
    if (event == BSP_BTN_LONG && s_app.screen == PW_SCREEN_PASS &&
        (button == BSP_BTN_UP || button == BSP_BTN_DOWN) &&
        s_app.site_cursor < s_app.store.site_count) {
        s_app.reveal_ms = 0u;
        if (button == BSP_BTN_UP) {
            s_app.confirm_what = 2u;
            s_app.confirm_idx = s_app.site_cursor;
            s_app.confirm_back = PW_SCREEN_PASS;
            show_screen(PW_SCREEN_CONFIRM);
        } else {
            wizard_edit_start(s_app.site_cursor);
            show_screen(PW_SCREEN_WIZARD);
        }
        return;
    }
    if (event == BSP_BTN_LONG && button == BSP_BTN_OK) {
        switch (s_app.screen) {
        case PW_SCREEN_CARD:
            s_app.set_cursor = 0;
            show_screen(PW_SCREEN_SETTINGS);
            break;
        case PW_SCREEN_SITES:
            show_screen(PW_SCREEN_CARD);
            break;
        case PW_SCREEN_PASS:
            s_app.reveal_ms = 0u;
            show_screen(PW_SCREEN_SITES);
            break;
        case PW_SCREEN_WIZARD:
            show_screen(PW_SCREEN_SITES);
            break;
        case PW_SCREEN_SETTINGS:
            show_screen(PW_SCREEN_CARD);
            break;
        case PW_SCREEN_CONFIRM:
            confirm_cancel();
            break;
        case PW_SCREEN_SEED:
            show_screen(PW_SCREEN_SETTINGS);
            break;
        case PW_SCREEN_SEEDIN:
            show_screen(PW_SCREEN_SETTINGS);
            break;
        case PW_SCREEN_LINK:
            // 离开联机页时长按 OK 也要停联机(BLE/USB 只在该页开放)
            link_stop();
            show_screen(PW_SCREEN_SETTINGS);
            break;
        case PW_SCREEN_STORAGE:
            break;  // 长按 OK 不动:存储不可用时只能走 OK 单击的重建确认
        case PW_SCREEN_HELP:
        default:
            show_screen(s_app.help_back_settings ? PW_SCREEN_SETTINGS
                                                 : PW_SCREEN_CARD);
            break;
        }
        return;
    }
    if (event != BSP_BTN_CLICK) return;
    if (button == BSP_BTN_OK) {
        switch (s_app.screen) {
        case PW_SCREEN_CARD:
            show_screen(PW_SCREEN_SITES);
            break;
        case PW_SCREEN_SITES:
            if (s_app.site_cursor >= s_app.store.site_count) {
                // the fixed add-site row
                wizard_reset();
                show_screen(PW_SCREEN_WIZARD);
            } else {
                s_app.reveal_ms = 0u;
                show_screen(PW_SCREEN_PASS);
            }
            break;
        case PW_SCREEN_PASS:
            s_app.reveal_ms = s_app.reveal_ms > 0u ? 0u : PW_REVEAL_MS;
            render_pass();
            if (s_app.reveal_ms > 0u) {
                ESP_LOGI(TAG, "password revealed site=%u",
                         (unsigned)s_app.site_cursor);
            }
            break;
        case PW_SCREEN_WIZARD:
            wizard_ok();
            break;
        case PW_SCREEN_SETTINGS:
            switch (s_app.set_cursor) {
            case 0:
                s_app.confirm_what = 0;
                s_app.confirm_back = PW_SCREEN_SETTINGS;
                show_screen(PW_SCREEN_CONFIRM);
                break;
            case 1:
                show_screen(PW_SCREEN_SEED);
                break;
            case 2:
                pw_hex_reset(&s_app.seedin);
                show_screen(PW_SCREEN_SEEDIN);
                break;
            case 3:
                s_app.confirm_what = 1;
                s_app.confirm_back = PW_SCREEN_SETTINGS;
                show_screen(PW_SCREEN_CONFIRM);
                break;
            case 4:
                s_app.help_back_settings = true;
                show_screen(PW_SCREEN_HELP);
                break;
            case 5:
                // 电脑联机:旧联机任务还没退出或创建失败时提示「联机忙」,
                // 留在设置页(旧任务退出时还会关掉新会话的蓝牙)。
                if (link_start()) {
                    show_screen(PW_SCREEN_LINK);
                } else {
                    toast(STR_LINK_BUSY);
                }
                break;
            default:
                break;
            }
            break;
        case PW_SCREEN_CONFIRM:
            confirm_execute();
            break;
        case PW_SCREEN_SEED:
            show_screen(PW_SCREEN_SETTINGS);
            break;
        case PW_SCREEN_SEEDIN:
            switch (pw_hex_ok(&s_app.seedin)) {
            case PW_HEX_DONE: {
                if (s_app.seedin.len < PW_HEX_INPUT_MAX) {
                    foot_flash();  // incomplete seed: keep typing
                    break;
                }
                uint8_t seed[PW_SEED_BYTES];
                bool all_zero = true;
                if (pw_seed_from_hex(s_app.seedin.text, seed)) {
                    for (uint32_t i = 0; i < PW_SEED_BYTES; i++) {
                        if (seed[i] != 0u) all_zero = false;
                    }
                }
                if (all_zero) {
                    toast(STR_SEED_INVALID);  // zero seed reads as "not set"
                    break;
                }
                s_app.confirm_what = 3u;
                s_app.confirm_back = PW_SCREEN_SETTINGS;
                show_screen(PW_SCREEN_CONFIRM);
                break;
            }
            case PW_HEX_FULL:
                foot_flash();  // already 32 digits: delete or finish first
                break;
            default:
                render_seedin();
                break;
            }
            break;
        case PW_SCREEN_STORAGE:
            // 存储不可用:唯一出口是重建确认(新存储页,OK 后按首启继续)
            s_app.confirm_what = 5u;
            s_app.confirm_back = PW_SCREEN_STORAGE;
            show_screen(PW_SCREEN_CONFIRM);
            break;
        case PW_SCREEN_LINK:
            // 任意键单击(含 OK)关闭:先停联机再回设置页
            link_stop();
            show_screen(PW_SCREEN_SETTINGS);
            break;
        case PW_SCREEN_HELP:
        default:
            show_screen(s_app.help_back_settings ? PW_SCREEN_SETTINGS
                                                 : PW_SCREEN_CARD);
            s_app.help_back_settings = false;
            break;
        }
    }
}

static void key_task(void *arg) {
    (void)arg;
    pw_key_t key;
    while (xQueueReceive(s_keys, &key, portMAX_DELAY) == pdTRUE) {
        if (!bsp_lvgl_lock(300)) {
            ESP_LOGW(TAG, "lvgl lock timeout, key dropped b=%d e=%d",
                     key.button, key.event);
            continue;
        }
        handle_key(key.button, key.event);
        bsp_lvgl_unlock();
    }
}

static void button_callback(bsp_btn_t button, bsp_btn_ev_t event, void *user) {
    (void)user;
    // main.c owns the wake guard and may still swallow this event.
    extern void on_key(int button, int event);
    on_key((int)button, (int)event);
}

void pwcard_button_event(int button, int event) {
    pw_key_t key = {.button = button, .event = event};
    if (s_keys) (void)xQueueSend(s_keys, &key, 0);
}

esp_err_t pwcard_app_start(void) {
    memset(&s_app, 0, sizeof(s_app));
    pw_power_reset(&s_power);
    s_hold_btn = -1;
    // 存储不可用时不生成种子、不写闪存、不弹帮助页:进入存储页,一切会写库
    // 的入口都不可达,唯一的出路是 OK -> 确认 -> pw_store_rebuild。
    esp_err_t err = pw_store_load(&s_app.store);
    s_app.storage_ok = err == ESP_OK;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "存储不可用(%s),进入存储页等待重建", esp_err_to_name(err));
    }
    // D7/N8:旧数据(v1.2 打字轮)允许名称以空格开头或含连续空格——加载成功
    // 后、首启处理之前规范化一次(去首尾空格、连续空格折叠为一个,重名不删
    // 改);同时把 v1.2 只减计数删除留下的空闲槽旧站点记录清零。两类改动合并
    // 为一次就地生效并经统一写入路径落盘;保存失败只影响闪存副本,内存按
    // 修复后的库继续运行,下次开机再试。
    if (s_app.storage_ok) {
        pw_boot_fix_t fix;
        (void)stage_normalize_names(&s_app.store, &fix);
        if (fix.renamed > 0u || fix.cleaned > 0u) {
            if (store_write(NULL, NULL, NULL)) {  // NULL edit = 原样保存当前库
                ESP_LOGI(TAG, "站点名称规范化 %u 个,空闲槽旧站点清理 %u 条",
                         (unsigned)fix.renamed, (unsigned)fix.cleaned);
            } else {
                ESP_LOGW(TAG,
                         "站点名称规范化保存失败,%u 个名称与 %u 条空闲槽清理"
                         "仅在内存生效",
                         (unsigned)fix.renamed, (unsigned)fix.cleaned);
            }
        }
    }
    const bool seed_blank = seed_all_zero(s_app.store.seed);
    const bool help_missing = s_app.store.help_seen == 0u;
    const bool first_boot = s_app.storage_ok && (seed_blank || help_missing);
    bool seed_save_failed = false;
    if (first_boot) {
        if (seed_blank) {
            // 首启生成种子与 help_seen 也走统一写入路径(一次落盘)
            if (store_write(stage_first_boot, NULL, NULL)) {
                ESP_LOGI(TAG, "首启:已生成新卡种子");
            } else {
                // D2:种子没落盘不得带着未落盘的随机种子继续运行(重启后种子
                // 和所有密码都会变)——恢复默认库,置存储不可用,等用户在存储
                // 页确认重建(重建的第二级整片擦除,通常能修复 NVS)。
                memset(&s_app.store, 0, sizeof(s_app.store));
                s_app.store.version = PW_STORE_VERSION;
                s_app.storage_ok = false;
                seed_save_failed = true;
                ESP_LOGW(TAG, "首启种子保存失败,已恢复默认库,进入存储页等待重建");
            }
        } else {
            // 种子早已在闪存,本次首启只补 help_seen:失败只影响下次开机的
            // 帮助页提示,内存库保持加载到的内容,照常进入帮助页。
            if (store_write(stage_help_seen, NULL, NULL)) {
                ESP_LOGI(TAG, "首启:补记帮助页已读");
            } else {
                ESP_LOGW(TAG, "首启 help_seen 补写失败,下次开机重试");
            }
        }
    }

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) return ESP_FAIL;
    bsp_display_backlight(PW_BACKLIGHT_ACTIVE);
    if (bsp_battery_init() == ESP_OK) battery_refresh();
    (void)bsp_audio_init();
    (void)bsp_audio_sleep();

    // USB-Serial-JTAG 联机通道:驱动常驻,读写只在联机任务里发生;安装失败
    // 时 link_start 拒绝开会话(提示「联机忙」),不得在未安装的驱动上读串口。
    usb_serial_jtag_driver_config_t link_cfg = {
        .rx_buffer_size = 256,
        .tx_buffer_size = 256,
    };
    s_usb_link_ok = usb_serial_jtag_driver_install(&link_cfg) == ESP_OK;
    if (!s_usb_link_ok) {
        ESP_LOGE(TAG, "USB-Serial-JTAG 驱动安装失败,联机不可用");
    }

    s_keys = xQueueCreate(8, sizeof(pw_key_t));
    if (!s_keys ||
        xTaskCreate(key_task, "pwcard_keys", 4096, NULL, 5, &s_key_task) !=
            pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (bsp_button_init(button_callback, NULL) != ESP_OK) return ESP_FAIL;
    if (!bsp_lvgl_lock(1000)) return ESP_ERR_TIMEOUT;
    s_app.help_back_settings = false;
    if (!s_app.storage_ok) {
        show_screen(PW_SCREEN_STORAGE);
        if (seed_save_failed) {
            // B1:首启种子保存失败——说明行显示「保存失败」而不是「原数据
            // 无法读取」(数据还在,是写入失败,重建即可)。
            lv_label_set_text(s_storage_detail, STR_SAVE_FAIL);
        }
    } else if (first_boot) {
        show_screen(PW_SCREEN_HELP);
    } else {
        show_screen(PW_SCREEN_CARD);
    }
    s_timer = lv_timer_create(tick, 250, NULL);
    bsp_lvgl_unlock();
    s_ready = true;
    ESP_LOGI(TAG, "pwcard v1.3");
    ESP_LOGI(TAG, "密码卡就绪 sites=%u", (unsigned)s_app.store.site_count);
    return ESP_OK;
}

void pwcard_app_stop(void) {
    s_ready = false;
    if (s_key_task) {
        vTaskDelete(s_key_task);
        s_key_task = NULL;
    }
    if (s_keys) {
        vQueueDelete(s_keys);
        s_keys = NULL;
    }
}
