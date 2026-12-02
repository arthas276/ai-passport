// cc_ui.c - LVGL screens for BLE CONSOLE: SCAN / LINK / OUTPUT.
//
// Family night-navy palette (EAR/OTP baseline). All handlers run on the
// single dispatch task under bsp_lvgl_lock; cc_ble events arrive from the
// same task's queue, so this module single-hands the cc_rx response buffer.
#include "cc_ui.h"

#include <stdio.h>
#include <string.h>

#include "bsp_battery.h"
#include "bsp_display.h"
#include "cc_cmd.h"
#include "cc_rxbuf.h"
#include "lvgl.h"

// Family palette: EAR/OTP night-navy baseline (TUNER lesson: the family
// base comes from sibling trees, not a generic design system).
#define C_BG     0x1B263B
#define C_CARD   0x24344D
#define C_EDGE   0x3A4C6E
#define C_MUTED  0x8D99AE
#define C_INK    0xFFFFFF
#define C_ACCENT 0x4EA8DE
#define C_BAD    0xE76F51

#define SCAN_ROWS 7u      // visible window rows; the scan table caps at 8
#define LINK_ROWS 6u      // visible command window (23 entries scroll under)
#define VIEW_LINES 13u    // body 56..264 at 16 px lines; pill top edge y=276
#define VIEW_MAX_LEN (VIEW_LINES * (CC_RX_COLS + 1) + 1)

typedef enum { SCR_SCAN = 0, SCR_LINK, SCR_VIEW } screen_id_t;

static screen_id_t s_scr_id;
static lv_obj_t *s_scr;
static lv_obj_t *s_batt;

static cc_ble_dev_t s_devs[CC_BLE_DEV_MAX];
static uint8_t s_dev_n;
static uint8_t s_scan_sel;
static uint8_t s_scanning;
static char s_note[20];          // last CLOSED/NOTE text for the SCAN footer

static char s_peer[24];
static int8_t s_peer_rssi;
static uint16_t s_mtu;
static uint8_t s_cmd_sel;
static char s_last_sent[24];

static cc_rxbuf_t s_rx;
static uint16_t s_view_first;
static bool s_view_follow;

static bool s_dimmed;
static uint32_t s_idle_ms;

static lv_obj_t *s_scan_cards[SCAN_ROWS], *s_scan_names[SCAN_ROWS],
    *s_scan_rssis[SCAN_ROWS], *s_scan_stats, *s_scan_pill, *s_scan_empty;
static lv_obj_t *s_link_status, *s_link_pill;
static lv_obj_t *s_link_cards[LINK_ROWS], *s_link_labels[LINK_ROWS],
    *s_link_tags[LINK_ROWS];
static lv_obj_t *s_view_sub, *s_view_pill;
static lv_obj_t *s_view_rows[VIEW_LINES];
static char s_view_text[VIEW_MAX_LEN];

static void enter_scan(void);
static void enter_link(void);
static void enter_view(void);

static void refresh_battery(void) {
    if (!s_batt) return;
    int soc = bsp_battery_soc();
    if (soc < 0) {
        lv_label_set_text(s_batt, "--%");
    } else {
        lv_label_set_text_fmt(s_batt, "%d%%", soc);
    }
}

static lv_obj_t *screen_create(void) {
    if (s_scr) lv_obj_delete(s_scr);
    s_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_screen_load(s_scr);
    s_batt = NULL;
    s_idle_ms = 0;
    return s_scr;
}

static void header(lv_obj_t *scr, const char *title) {
    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_INK), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_width(t, 150);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_label_set_text(t, title);

    s_batt = lv_label_create(scr);
    lv_obj_set_style_text_font(s_batt, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(C_MUTED), 0);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -8, 14);
    refresh_battery();
}

// Same hint pill as the family apps: 232x34 rounded bar, 216 px label area,
// 204 px text budget enforced by the repository's frozen-glyph test.
static lv_obj_t *hint_pill_create(lv_obj_t *parent) {
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, 232, 34);
    lv_obj_align(pill, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_radius(pill, 17, 0);
    lv_obj_set_style_bg_color(pill, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 2, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(C_EDGE), 0);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *label = lv_label_create(pill);
    lv_obj_remove_style_all(label);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(label, 216);
    lv_obj_center(label);
    return pill;
}

static void hint_pill_set(lv_obj_t *pill, const char *text) {
    if (!pill) return;
    lv_obj_t *label = lv_obj_get_child(pill, 0);
    if (label) lv_label_set_text(label, text);
}

// ---------------------------------------------------------------------------
// SCAN
// ---------------------------------------------------------------------------

static void refresh_scan(void) {
    // 7-row window over the up-to-8-row table, driven by the selection the
    // same way LINK windows its commands; display order = insertion order.
    uint8_t top = s_scan_sel >= SCAN_ROWS - 1
                      ? (uint8_t)(s_scan_sel - (SCAN_ROWS - 2))
                      : 0;
    if (s_dev_n >= SCAN_ROWS && top + SCAN_ROWS > s_dev_n) {
        top = (uint8_t)(s_dev_n - SCAN_ROWS);
    }
    for (uint8_t i = 0; i < SCAN_ROWS; i++) {
        uint8_t idx = (uint8_t)(top + i);
        bool visible = idx < s_dev_n;
        lv_obj_set_style_border_width(s_scan_cards[i],
                                      visible && idx == s_scan_sel ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_scan_cards[i], lv_color_hex(C_ACCENT), 0);
        if (visible) {
            lv_label_set_text(s_scan_names[i], s_devs[idx].name);
            lv_label_set_text_fmt(s_scan_rssis[i], "%d", s_devs[idx].rssi);
        }
    }
    if (s_note[0]) {
        lv_label_set_text_fmt(s_scan_stats, "%u FOUND - %s", s_dev_n, s_note);
    } else {
        lv_label_set_text_fmt(s_scan_stats, "%u FOUND - %s", s_dev_n,
                              s_scanning ? "SCAN" : "IDLE");
    }
    lv_obj_set_style_text_color(s_scan_stats,
                                lv_color_hex(s_note[0] ? C_BAD : C_MUTED), 0);
    lv_obj_add_flag(s_scan_empty, s_dev_n ? LV_OBJ_FLAG_HIDDEN : 0);
}

static void enter_scan(void) {
    s_scr_id = SCR_SCAN;
    s_scan_sel = 0;
    // Keep s_note: CLOSED/NOTE stores the disconnect reason right before
    // entering SCAN, and the footer must show it until the next scan starts.
    lv_obj_t *scr = screen_create();
    header(scr, "SCAN");

    for (uint8_t i = 0; i < SCAN_ROWS; i++) {
        // Geometry budget (240x320): stats line 36..52, rows 56..264 at
        // pitch 30 / height 28 (Montserrat 20 line 22 + 2*2 pad), 12 px
        // clear of the hint pill whose top edge sits at y=276.
        int y = 56 + (int)i * 30;
        s_scan_cards[i] = lv_obj_create(scr);
        lv_obj_set_pos(s_scan_cards[i], 16, y);
        lv_obj_set_size(s_scan_cards[i], 208, 28);
        lv_obj_set_style_radius(s_scan_cards[i], 8, 0);
        lv_obj_set_style_bg_color(s_scan_cards[i], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_border_width(s_scan_cards[i], 0, 0);
        lv_obj_set_style_pad_all(s_scan_cards[i], 2, 0);
        lv_obj_remove_flag(s_scan_cards[i], LV_OBJ_FLAG_SCROLLABLE);

        s_scan_names[i] = lv_label_create(s_scan_cards[i]);
        lv_obj_set_style_text_font(s_scan_names[i], &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(s_scan_names[i], lv_color_hex(C_INK), 0);
        lv_obj_set_width(s_scan_names[i], 150);
        lv_label_set_long_mode(s_scan_names[i], LV_LABEL_LONG_DOT);
        lv_obj_align(s_scan_names[i], LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(s_scan_names[i], "");

        s_scan_rssis[i] = lv_label_create(s_scan_cards[i]);
        lv_obj_set_style_text_font(s_scan_rssis[i], &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_scan_rssis[i], lv_color_hex(C_MUTED), 0);
        lv_obj_align(s_scan_rssis[i], LV_ALIGN_RIGHT_MID, -4, 0);
        lv_label_set_text(s_scan_rssis[i], "");
    }

    s_scan_empty = lv_label_create(scr);
    lv_obj_set_style_text_font(s_scan_empty, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_scan_empty, lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_text_align(s_scan_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_scan_empty, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_scan_empty, "NO DEVICES\nLONG OK TO SCAN");

    s_scan_stats = lv_label_create(scr);
    lv_obj_set_style_text_font(s_scan_stats, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_scan_stats, lv_color_hex(C_MUTED), 0);
    lv_obj_set_width(s_scan_stats, 216);
    lv_label_set_long_mode(s_scan_stats, LV_LABEL_LONG_DOT);
    lv_obj_align(s_scan_stats, LV_ALIGN_TOP_LEFT, 12, 36);
    lv_label_set_text(s_scan_stats, "");

    s_scan_pill = hint_pill_create(scr);
    hint_pill_set(s_scan_pill, "OK: LINK   LONG: RESCAN");
    refresh_scan();
}

// ---------------------------------------------------------------------------
// LINK
// ---------------------------------------------------------------------------

static void refresh_link(void) {
    uint8_t top = s_cmd_sel >= LINK_ROWS - 1 ? (uint8_t)(s_cmd_sel - (LINK_ROWS - 2))
                                             : 0;
    if (top + LINK_ROWS > CC_CMD_COUNT) {
        top = (uint8_t)(CC_CMD_COUNT - LINK_ROWS);
    }
    for (uint8_t i = 0; i < LINK_ROWS; i++) {
        uint8_t idx = (uint8_t)(top + i);
        bool sel = idx == s_cmd_sel;
        lv_obj_set_style_border_width(s_link_cards[i], sel ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_link_cards[i], lv_color_hex(C_ACCENT), 0);
        lv_label_set_text(s_link_labels[i], CC_CMDS[idx].label);
        lv_label_set_text(s_link_tags[i], cc_grp_tag(CC_CMDS[idx].grp));
    }
    if (s_last_sent[0]) {
        lv_label_set_text_fmt(s_link_status, "SENT %s", s_last_sent);
    } else {
        lv_label_set_text_fmt(s_link_status, "LINK %ddBm MTU %u",
                              s_peer_rssi, s_mtu);
    }
}

static void enter_link(void) {
    s_scr_id = SCR_LINK;
    lv_obj_t *scr = screen_create();
    header(scr, s_peer);

    s_link_status = lv_label_create(scr);
    lv_obj_set_style_text_font(s_link_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_link_status, lv_color_hex(C_MUTED), 0);
    lv_obj_align(s_link_status, LV_ALIGN_TOP_LEFT, 12, 36);
    // One text line between the header and the first command card (y 56):
    // fixed box, so an over-long status cannot wrap onto the card. The
    // frozen-glyph test keeps both status texts inside it.
    lv_obj_set_size(s_link_status, 216, 16);
    lv_label_set_long_mode(s_link_status, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_remove_flag(s_link_status, LV_OBJ_FLAG_SCROLLABLE);
    lv_label_set_text(s_link_status, "");

    for (uint8_t i = 0; i < LINK_ROWS; i++) {
        int y = 56 + (int)i * 33;
        s_link_cards[i] = lv_obj_create(scr);
        lv_obj_set_pos(s_link_cards[i], 16, y);
        lv_obj_set_size(s_link_cards[i], 208, 30);
        lv_obj_set_style_radius(s_link_cards[i], 8, 0);
        lv_obj_set_style_bg_color(s_link_cards[i], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_border_width(s_link_cards[i], 0, 0);
        lv_obj_set_style_pad_all(s_link_cards[i], 3, 0);
        lv_obj_remove_flag(s_link_cards[i], LV_OBJ_FLAG_SCROLLABLE);

        s_link_labels[i] = lv_label_create(s_link_cards[i]);
        lv_obj_set_style_text_font(s_link_labels[i], &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_link_labels[i], lv_color_hex(C_INK), 0);
        lv_obj_align(s_link_labels[i], LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(s_link_labels[i], "");

        s_link_tags[i] = lv_label_create(s_link_cards[i]);
        lv_obj_set_style_text_font(s_link_tags[i], &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_link_tags[i], lv_color_hex(C_MUTED), 0);
        lv_obj_align(s_link_tags[i], LV_ALIGN_RIGHT_MID, -4, 0);
        lv_label_set_text(s_link_tags[i], "");
    }

    s_link_pill = hint_pill_create(scr);
    hint_pill_set(s_link_pill, "OK: SEND   LONG: VIEW");
    refresh_link();
}

// ---------------------------------------------------------------------------
// OUTPUT
// ---------------------------------------------------------------------------

static void refresh_view(void) {
    uint16_t lines = cc_rx_lines(&s_rx);
    if (s_view_follow) {
        s_view_first = lines > VIEW_LINES ? (uint16_t)(lines - VIEW_LINES) : 0;
    }
    if (lines > VIEW_LINES && s_view_first > lines - VIEW_LINES) {
        s_view_first = (uint16_t)(lines - VIEW_LINES);
    }
    uint16_t shown = cc_rx_window(&s_rx, s_view_first, VIEW_LINES,
                                  s_view_text, sizeof(s_view_text));
    char *line = s_view_text;
    for (uint16_t i = 0; i < VIEW_LINES; i++) {
        char *end = strchr(line, '\n');
        if (end) *end = '\0';
        lv_label_set_text(s_view_rows[i], i < shown ? line : "");
        if (end) line = end + 1;
    }
    uint16_t lost = cc_ble_rx_dropped();
    if (lost) {
        lv_label_set_text_fmt(s_view_sub, "%u LINES - %u LOST", lines, lost);
    } else {
        lv_label_set_text_fmt(s_view_sub, "%u LINES", lines);
    }
}

static void enter_view(void) {
    s_scr_id = SCR_VIEW;
    s_view_follow = true;
    lv_obj_t *scr = screen_create();
    header(scr, "OUTPUT");

    s_view_sub = lv_label_create(scr);
    lv_obj_set_style_text_font(s_view_sub, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_view_sub, lv_color_hex(C_MUTED), 0);
    lv_obj_align(s_view_sub, LV_ALIGN_TOP_LEFT, 12, 36);
    lv_label_set_text(s_view_sub, "");

    // One 224x16 cell per line, y 56..264. Montserrat 14 is proportional
    // (3.9-15.8 px per glyph), so a 28-column line of digits or capitals
    // runs past 224 px; a clipped cell keeps it on its own row instead of
    // wrapping the rows below it under the hint pill (y 276).
    for (uint16_t i = 0; i < VIEW_LINES; i++) {
        lv_obj_t *row = lv_label_create(scr);
        lv_obj_set_style_text_font(row, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(row, lv_color_hex(C_INK), 0);
        lv_obj_set_pos(row, 8, 56 + (int)i * 16);
        lv_obj_set_size(row, 224, 16);
        lv_label_set_long_mode(row, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_label_set_text(row, "");
        s_view_rows[i] = row;
    }

    s_view_pill = hint_pill_create(scr);
    hint_pill_set(s_view_pill, "OK: CMD   LONG: UNLINK");
    refresh_view();
}

// ---------------------------------------------------------------------------
// Event handlers (single dispatch task, under bsp_lvgl_lock)
// ---------------------------------------------------------------------------

static void wake(void) {
    s_idle_ms = 0;
    if (s_dimmed) {
        bsp_display_backlight(100);
        s_dimmed = false;
    }
}

// OUTPUT long OK: CLOSED normally follows and enters SCAN. When the link is
// already gone no CLOSED event will follow, so go back now instead of
// stranding the screen with no way out.
static void unlink(void) {
    if (!cc_ble_disconnect()) {
        strlcpy(s_note, "LINK LOST", sizeof(s_note));
        enter_scan();
    }
}

void cc_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    wake();
    if (!s_scr) return;   // screens not built yet
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) {
        switch (s_scr_id) {
        case SCR_SCAN: cc_ble_scan_start(8000); break;
        case SCR_LINK: enter_view(); break;
        default:       unlink(); break;
        }
        return;
    }
    if (ev != BSP_BTN_CLICK) return;

    switch (s_scr_id) {
    case SCR_SCAN:
        if (!s_dev_n) {
            if (btn == BSP_BTN_OK) cc_ble_scan_start(8000);
            return;   // empty list: nothing to select; OK offers a rescan
        }
        if (btn == BSP_BTN_UP) {
            s_scan_sel = (uint8_t)((s_scan_sel + s_dev_n - 1) % s_dev_n);
            refresh_scan();
        } else if (btn == BSP_BTN_DOWN) {
            s_scan_sel = (uint8_t)((s_scan_sel + 1) % s_dev_n);
            refresh_scan();
        } else if (btn == BSP_BTN_OK) {
            strlcpy(s_note, "CONNECTING", sizeof(s_note));
            refresh_scan();
            cc_ble_connect(s_scan_sel);
        }
        break;

    case SCR_LINK:
        if (btn == BSP_BTN_UP) {
            s_cmd_sel = (uint8_t)((s_cmd_sel + CC_CMD_COUNT - 1) % CC_CMD_COUNT);
            refresh_link();
        } else if (btn == BSP_BTN_DOWN) {
            s_cmd_sel = (uint8_t)((s_cmd_sel + 1) % CC_CMD_COUNT);
            refresh_link();
        } else if (btn == BSP_BTN_OK) {
            strlcpy(s_last_sent, CC_CMDS[s_cmd_sel].label,
                    sizeof(s_last_sent));
            refresh_link();
            cc_ble_send(s_cmd_sel);
        }
        break;

    default:   // SCR_VIEW
        if (btn == BSP_BTN_UP && s_view_first > 0) {
            s_view_first = s_view_first > VIEW_LINES
                               ? (uint16_t)(s_view_first - VIEW_LINES) : 0;
            s_view_follow = false;
            refresh_view();
        } else if (btn == BSP_BTN_DOWN) {
            uint16_t lines = cc_rx_lines(&s_rx);
            uint16_t last_first = lines > VIEW_LINES
                                      ? (uint16_t)(lines - VIEW_LINES) : 0;
            if (s_view_first < last_first) {
                s_view_first = (uint16_t)(s_view_first + VIEW_LINES);
                if (s_view_first > last_first) s_view_first = last_first;
                s_view_follow = s_view_first >= last_first;
                refresh_view();
            } else {
                s_view_follow = true;
                refresh_view();
            }
        } else if (btn == BSP_BTN_OK) {
            enter_link();
        }
        break;
    }
}

void cc_ui_handle_ble(const cc_ble_ev_t *ev) {
    if (!s_scr) return;   // events may precede cc_ui_init
    // Output arriving or a send finishing counts as activity: reading a
    // streaming reply must not go dark.
    if (ev->kind == CC_BLE_EV_RX || ev->kind == CC_BLE_EV_SENT ||
        ev->kind == CC_BLE_EV_LINKED) {
        wake();
    }
    switch (ev->kind) {
    case CC_BLE_EV_SCAN:
        s_scanning = ev->scanning;
        s_dev_n = cc_ble_scan_snapshot(s_devs, CC_BLE_DEV_MAX);
        // A fresh scan retires any stale footer reason (CONNECTING, CLOSED,
        // NO UART SVC); mid-scan updates keep a cleared note cleared.
        if (ev->scanning) s_note[0] = '\0';
        // A shrunken table must leave the selection inside it.
        if (s_scan_sel >= s_dev_n) {
            s_scan_sel = s_dev_n ? (uint8_t)(s_dev_n - 1) : 0;
        }
        if (s_scr_id == SCR_SCAN) refresh_scan();
        break;

    case CC_BLE_EV_LINKED:
        strlcpy(s_peer, ev->name, sizeof(s_peer));
        s_peer_rssi = ev->rssi;
        s_mtu = ev->mtu ? ev->mtu : 23;
        s_last_sent[0] = '\0';
        cc_rx_reset(&s_rx);
        enter_link();
        cc_ble_send(0);   // PROMPT: one CR to surface the device prompt
        break;

    case CC_BLE_EV_RX:
        cc_rx_append(&s_rx, ev->data, ev->len);
        if (s_scr_id == SCR_VIEW) refresh_view();
        break;

    case CC_BLE_EV_SENT:
        if (s_scr_id == SCR_LINK) refresh_link();
        break;

    case CC_BLE_EV_CLOSED:
    case CC_BLE_EV_NOTE:
        strlcpy(s_note, ev->note[0] ? ev->note : "CLOSED", sizeof(s_note));
        s_scanning = 0;
        s_dev_n = cc_ble_scan_snapshot(s_devs, CC_BLE_DEV_MAX);
        enter_scan();
        break;

    default:
        break;
    }
}

void cc_ui_on_second(void) {
    refresh_battery();
    s_idle_ms += 1000;
    if (s_idle_ms < 10000u || s_dimmed) return;
    if (s_scr_id == SCR_SCAN && !s_scanning && !cc_ble_ready()) {
        bsp_display_backlight(30);
        s_dimmed = true;
    } else if (s_scr_id != SCR_SCAN) {
        bsp_display_backlight(30);
        s_dimmed = true;
    }
}

bool cc_ui_scan_idle_deep_sleep(void) {
    // Only the SCAN screen may deep-sleep, and only idle: never mid-scan,
    // never linked, and never while the user just interacted.
    return s_scr_id == SCR_SCAN && !s_scanning && !cc_ble_ready() &&
           s_idle_ms >= 60000u;
}

void cc_ui_init(void) {
    cc_rx_reset(&s_rx);
    s_view_first = 0;
    s_view_follow = true;
    enter_scan();
    bsp_display_backlight(100);
    s_dimmed = false;
}
