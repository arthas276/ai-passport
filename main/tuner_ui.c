// tuner_ui.c - tuner UI: main readout screen with instrument modes, an
// instrument picker screen and a settings screen. v1.4: long-OK opens the
// picker (mode cycling is gone), the free modes play an A4 reference tone,
// save failures surface as a status-line notice, the idle dim/sleep policy
// lives here (tuner_ui_poll / tuner_ui_sleep_due, driven by the input task
// in main.c) and the per-frame judgement moved to the pure tuner_logic
// module. All handlers run under bsp_lvgl_lock (called from the input task).
// Keys (main): OK click = freeze/resume; OK long = instrument picker;
// UP/DOWN = step the target string; UP long = reference tone (target string
// in instrument modes, A4 in the free modes); DOWN long = settings.
// Keys (picker): UP/DOWN = move; OK click = confirm+save; OK long = cancel.
// Keys (settings): UP/DOWN = select row; OK = adjust; OK long = save+back.
// On every screen a UP/DOWN double click replays the single click twice
// (fast hopping); OK double stays ignored everywhere. In the picker a held
// UP/DOWN long press auto-scrolls: the repeat is judged every 150 ms, but
// the input task iterates every 64-100 ms, so a row actually lands about
// every 190-210 ms; on the settings screen a UP/DOWN long press acts as one
// single click. The button driver reports PRESS -> RELEASE -> CLICK for
// short/medium presses and PRESS -> LONG -> RELEASE for long ones, but it
// swallows fast UP/DOWN press chains (the library's repeat chain reports no
// click and no long). UP/DOWN therefore go through the pure tuner_keys.h
// recovery module first (one action per physical press); this file itself
// never synthesizes a click - dispatch_key only forwards driver events and
// what tuner_keys hands back, and PRESS is dropped before dispatch.
#include "tuner_ui.h"
#include "tuner.h"
#include "tuner_audio.h"
#include "tuner_pitch.h"
#include "tuner_modes.h"
#include "tuner_settings.h"
#include "tuner_store.h"
#include "tuner_strings.h"
#include "tuner_logic.h"
#include "tuner_idle.h"
#include "tuner_keys.h"
#include "bsp_display.h"
#include "bsp_battery.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_log.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "tuner_ui";

LV_FONT_DECLARE(tuner_font_20);

// Family night-navy palette shared with EAR/OTP (house style).
#define C_BG    0x1B263B
#define C_CARD  0x24344D
#define C_EDGE  0x3A4C6E   // borders / ticks / track edge
#define C_TEXT  0xFFFFFF
#define C_MUTED 0x8D99AE
#define C_OK    0x2ECC71
#define C_BAD   0xE76F51
#define C_ACC   0x4EA8DE   // cyan accent: needle / live elements

#define TRACK_X 20
#define TRACK_W 200
#define CENTER_X 100
// Screen-centre X for elements mounted on the screen itself: the track
// (s_bar) starts at TRACK_X, so its local centre is not the screen's. The
// string-progress dots hang on the screen and must centre here.
#define DOTS_CX (TRACK_X + TRACK_W / 2)
#define PX_PER_CENT 2
#define HINT_ROTATE_US 2500000
#define DOT_MAX 6

// A4 reference tone for the free modes (chromatic/voice), MIDI note 69;
// tuner_audio_tone routes through tuner_note_freq so it follows the user's
// A4 calibration.
#define REF_A4_MIDI 69
// Save-failure notices hold the status line for 2.5 s.
#define NOTICE_HOLD_US 2500000LL
// Battery readout refresh cadence, driven by tuner_ui_poll.
#define TUNER_BATT_REFRESH_MS 60000u

// Instrument picker rows (design 2.6): ten 24 px rows starting below the
// title; the footer sits on the usual bottom line.
#define PICK_ROW_X 16
#define PICK_ROW_W 208
#define PICK_ROW_H 24
#define PICK_ROW_Y0 40

static lv_obj_t *s_scr, *s_title, *s_batt;
static lv_obj_t *s_note;      // big note readout, montserrat_48
static lv_obj_t *s_aux;       // 弦 n/m (instruments) / 音域 C3-A4 (voice)
static lv_obj_t *s_hz;        // frequency, montserrat_20
static lv_obj_t *s_bar, *s_zone, *s_marker;
static lv_obj_t *s_status;
static lv_obj_t *s_hint;
static lv_obj_t *s_dots[DOT_MAX];

static tuner_mode_t s_mode = TUNER_MODE_CHROMATIC;
static tuner_logic_t s_logic;     // per-frame judgement state (pure module)
static uint8_t s_tp;              // transpose semitones (0/2/7/9)
static tuner_settings_t s_eff;    // effective settings (boot or last save)

// Settings screen: rebuilt at its own entry, never on exit (family rule).
static lv_obj_t *s_set_scr;
static lv_obj_t *s_set_rows[3], *s_set_labels[3], *s_set_values[3];
static tuner_settings_t s_set;    // working copy while editing
static int s_set_row;
static bool s_on_settings;

// Instrument picker screen: rebuilt at its own entry, same rule as settings.
static lv_obj_t *s_pick_scr;
static lv_obj_t *s_pick_rows[TUNER_MODE_COUNT], *s_pick_labels[TUNER_MODE_COUNT];
static int s_pick_row;
static bool s_on_picker;

// Picker hold-to-scroll: holding UP/DOWN repeats one row per interval until
// the key is released. tuner_ui_poll drives the repeat on every input-task
// loop iteration (no esp_timer); confirm/cancel must clear it.
#define PICK_SCROLL_INTERVAL_US (150 * 1000)
static bool s_pick_scroll;
static bsp_btn_t s_pick_scroll_btn;
static int64_t s_pick_scroll_us;

// UP/DOWN key-chain recovery (v1.4, design 2.12): the driver swallows fast
// press chains, so each key owns one tuner_keys_t. Indexed by the stable
// BSP order (bsp_button.h); OK bypasses the recovery entirely.
static tuner_keys_t s_keys[2];
_Static_assert(BSP_BTN_UP == 0 && BSP_BTN_DOWN == 1,
               "s_keys is indexed by the fixed BSP UP/DOWN order");

// ---- idle policy + battery (v1.4: owned here, driven by tuner_ui_poll) ----
static tuner_idle_t s_idle;       // dim/sleep state (pure tuner_idle.h)
static int64_t s_poll_us;         // last tuner_ui_poll timestamp (0 = first)
static uint32_t s_batt_ms;        // ms since the last battery readout
static char s_batt_text[16];      // last battery label (skip no-op writes)

static int64_t s_hint_us;
static int s_hint_page;

// Save-failure notice: holds the status line until this timestamp (0 = none).
static int64_t s_notice_until;

// Frequency line cache: identical strings skip the LVGL text write.
static char s_hz_text[24];

// Battery readout: "--%" when the gauge is absent or failed. Rewrites the
// label only when the text actually changed and restarts the 60 s cadence.
static void refresh_battery(void) {
    s_batt_ms = 0;
    int soc = bsp_battery_soc();
    char t[16];
    snprintf(t, sizeof(t), soc < 0 ? "--%%" : "%d%%", soc);
    if (strcmp(t, s_batt_text) == 0) return;
    snprintf(s_batt_text, sizeof(s_batt_text), "%s", t);
    lv_label_set_text(s_batt, s_batt_text);
}

// Key or voiced frame: restart the idle stretch. Only the transition out of
// the dimmed state touches the backlight, and it also refreshes the battery
// readout right away (v1.4 agreement).
static void note_activity(void) {
    bool was_dim = s_idle.dimmed;
    tuner_idle_reset(&s_idle);
    if (was_dim) {
        bsp_display_backlight(100);
        refresh_battery();
    }
}

static void set_status(const char *text, uint32_t color) {
    lv_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(color), 0);
    // The big note readout shares the state colour: red when far, green
    // when locked in, plain text otherwise.
    lv_obj_set_style_text_color(s_note, lv_color_hex(color), 0);
}

// Save failures surface on the status line for NOTICE_HOLD_US. The notice
// paints only the status line: set_status would also tint the big note
// readout red while it is still showing a note name. Frame updates keep
// flowing while the notice holds; the status judgement resumes on the first
// frame after it expires (see tuner_ui_handle_audio).
static void show_notice(const char *text) {
    lv_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(C_BAD), 0);
    s_notice_until = esp_timer_get_time() + NOTICE_HOLD_US;
}

// Hint pages rotate every HINT_ROTATE_US so every gesture stays advertised
// within one 240 px line (agreement: hidden operations need on-screen text).
// Instrument modes advertise string stepping; the free modes advertise the
// A4 reference tone instead.
static const char *hint_page_text(int page) {
    bool instr = tuner_mode_string_count(s_mode) > 0;
    if (instr) {
        if (page == 0) return STR_HINT_REF;
        if (page == 1) return STR_HINT_BASIC;
        return STR_HINT_SET;
    }
    if (page == 0) return STR_HINT_REF_FREE;
    if (page == 1) return STR_HINT_BASIC;
    return STR_HINT_SET;
}

static void set_hint(void) {
    const char *t = s_logic.frozen ? STR_HINT_FROZEN
                                   : hint_page_text(s_hint_page % 3);
    lv_label_set_text(s_hint, t);
    lv_obj_set_style_text_color(s_hint,
        lv_color_hex(s_logic.frozen ? C_ACC : C_MUTED), 0);
}

static void hint_tick(void) {
    int64_t now = esp_timer_get_time();
    if (s_hint_us == 0 || now - s_hint_us >= HINT_ROTATE_US) {
        s_hint_us = now;
        s_hint_page++;
        set_hint();
    }
}

static void set_marker(float cents) {
    int x = CENTER_X + (int)(cents * (float)PX_PER_CENT);
    if (x < 0) x = 0;
    if (x > TRACK_W - 12) x = TRACK_W - 12;
    lv_obj_set_x(s_marker, x);
}

// Frequency line: skip the LVGL text write when the formatted string is
// unchanged (common while holding a steady pitch).
static void set_hz_text(const char *text) {
    if (strcmp(text, s_hz_text) == 0) return;
    snprintf(s_hz_text, sizeof(s_hz_text), "%s", text);
    lv_label_set_text(s_hz, s_hz_text);
}

// String-progress dots: done = green, current = accent, pending = edge.
static void refresh_dots(void) {
    int n = tuner_mode_string_count(s_mode);
    for (int i = 0; i < DOT_MAX; i++) {
        if (i >= n) {
            lv_obj_add_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
        uint32_t c = (s_logic.strings.done_mask & (uint8_t)(1u << i)) ? C_OK
                   : (i == s_logic.strings.index) ? C_ACC : C_EDGE;
        lv_obj_set_style_bg_color(s_dots[i], lv_color_hex(c), 0);
    }
    if (n > 0) {
        int pitch = 18;
        int x0 = DOTS_CX - (n * 8 + (n - 1) * (pitch - 8)) / 2;
        for (int i = 0; i < n; i++) lv_obj_set_x(s_dots[i], x0 + i * pitch);
    }
}

static void refresh_mode_ui(void) {
    char t[32];
    // Bare mode name in WenKai 20: the longest (尤克里里) is 80 px wide,
    // centred 60..140, clear of the battery readout at top-right.
    lv_label_set_text(s_title, tuner_mode_name(s_mode));
    if (tuner_mode_string_count(s_mode) > 0) {
        snprintf(t, sizeof(t), "%s %d/%d", STR_AUX_STR,
                 s_logic.strings.index + 1, tuner_mode_string_count(s_mode));
        lv_label_set_text(s_aux, t);
    } else if (s_mode == TUNER_MODE_VOICE) {
        snprintf(t, sizeof(t), "%s --", STR_AUX_RANGE);
        lv_label_set_text(s_aux, t);
    } else {
        lv_label_set_text(s_aux, "");
    }
    set_hint();
    refresh_dots();
}

static const char *tp_label(uint8_t tp) {
    switch (tp) {
    case TUNER_TP_BB: return STR_TP_BB;
    case TUNER_TP_EB: return STR_TP_EB;
    case TUNER_TP_F:  return STR_TP_F;
    default:          return STR_TP_OFF;
    }
}

static void refresh_settings_ui(void) {
    static const char *names[3] = { STR_SET_A4, STR_SET_TP, STR_SET_VOL };
    char v[16];
    for (int r = 0; r < 3; r++) {
        bool sel = (r == s_set_row);
        lv_obj_set_style_border_color(s_set_rows[r],
            lv_color_hex(sel ? C_ACC : C_EDGE), 0);
        lv_obj_set_style_border_width(s_set_rows[r], sel ? 2 : 1, 0);
        lv_obj_set_style_text_color(s_set_labels[r],
            lv_color_hex(sel ? C_TEXT : C_MUTED), 0);
        lv_obj_set_style_text_color(s_set_values[r],
            lv_color_hex(sel ? C_ACC : C_MUTED), 0);
        if (r == 0) snprintf(v, sizeof(v), "%u Hz", (unsigned)s_set.a4);
        else if (r == 1) snprintf(v, sizeof(v), "%s", tp_label(s_set.tp));
        else snprintf(v, sizeof(v), "%u", (unsigned)s_set.vol);
        lv_label_set_text(s_set_values[r], v);
        (void)names;
    }
}

static void build_settings_screen(void) {
    if (s_set_scr) {
        lv_obj_delete(s_set_scr);
        s_set_scr = NULL;
    }
    s_set_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_set_scr, lv_color_hex(C_BG), 0);

    lv_obj_t *title = lv_label_create(s_set_scr);
    lv_obj_set_style_text_font(title, &tuner_font_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(C_TEXT), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);
    lv_label_set_text(title, STR_SET_TITLE);

    static const char *names[3] = { STR_SET_A4, STR_SET_TP, STR_SET_VOL };
    for (int r = 0; r < 3; r++) {
        s_set_rows[r] = lv_obj_create(s_set_scr);
        lv_obj_set_size(s_set_rows[r], 208, 44);
        lv_obj_set_pos(s_set_rows[r], 16, 64 + r * 52);
        lv_obj_set_style_bg_color(s_set_rows[r], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_radius(s_set_rows[r], 10, 0);
        lv_obj_clear_flag(s_set_rows[r], LV_OBJ_FLAG_SCROLLABLE);

        s_set_labels[r] = lv_label_create(s_set_rows[r]);
        lv_obj_set_style_text_font(s_set_labels[r], &tuner_font_20, 0);
        lv_obj_align(s_set_labels[r], LV_ALIGN_LEFT_MID, 10, 0);
        lv_label_set_text(s_set_labels[r], names[r]);

        s_set_values[r] = lv_label_create(s_set_rows[r]);
        lv_obj_set_style_text_font(s_set_values[r], &tuner_font_20, 0);
        lv_obj_align(s_set_values[r], LV_ALIGN_RIGHT_MID, -10, 0);
    }

    lv_obj_t *foot = lv_label_create(s_set_scr);
    lv_obj_set_style_text_font(foot, &tuner_font_20, 0);
    lv_obj_set_style_text_color(foot, lv_color_hex(C_MUTED), 0);
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_label_set_text(foot, STR_SET_FOOT);

    refresh_settings_ui();
}

static void enter_settings(void) {
    s_set = s_eff;
    s_set_row = 0;
    s_on_settings = true;
    build_settings_screen();
    lv_screen_load(s_set_scr);
}

static void exit_settings_save(void) {
    s_set.mode = (uint8_t)s_mode;
    tuner_settings_sanitize(&s_set);
    esp_err_t err = tuner_store_save(&s_set);
    if (err != ESP_OK) {
        // Keep running with the edited values even if persistence failed;
        // surface it on the status line once the main screen is back.
        ESP_LOGW(TAG, "settings save: %s", esp_err_to_name(err));
    }
    s_eff = s_set;
    tuner_pitch_set_a4(s_eff.a4);
    s_tp = s_eff.tp;
    tuner_audio_set_volume(s_eff.vol);
    s_on_settings = false;
    s_hint_page = 0;
    s_hint_us = esp_timer_get_time();
    // Frames were discarded while the settings screen was up: drop the
    // stale lock progress so the next string needs a fresh green run.
    tuner_logic_break(&s_logic);
    lv_screen_load(s_scr);
    set_hint();
    if (err != ESP_OK) show_notice(STR_SAVE_FAILED);
}

// Picker row highlight: the current row gets the 2 px accent border and
// white text, the rest a 1 px edge border and muted text (settings rule).
static void refresh_picker_ui(void) {
    for (int i = 0; i < TUNER_MODE_COUNT; i++) {
        bool sel = (i == s_pick_row);
        lv_obj_set_style_border_color(s_pick_rows[i],
            lv_color_hex(sel ? C_ACC : C_EDGE), 0);
        lv_obj_set_style_border_width(s_pick_rows[i], sel ? 2 : 1, 0);
        lv_obj_set_style_text_color(s_pick_labels[i],
            lv_color_hex(sel ? C_TEXT : C_MUTED), 0);
    }
}

static void build_picker_screen(void) {
    if (s_pick_scr) {
        lv_obj_delete(s_pick_scr);
        s_pick_scr = NULL;
    }
    s_pick_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_pick_scr, lv_color_hex(C_BG), 0);

    lv_obj_t *title = lv_label_create(s_pick_scr);
    lv_obj_set_style_text_font(title, &tuner_font_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(C_TEXT), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);
    lv_label_set_text(title, STR_PICK_TITLE);

    for (int i = 0; i < TUNER_MODE_COUNT; i++) {
        s_pick_rows[i] = lv_obj_create(s_pick_scr);
        lv_obj_set_size(s_pick_rows[i], PICK_ROW_W, PICK_ROW_H);
        lv_obj_set_pos(s_pick_rows[i], PICK_ROW_X, PICK_ROW_Y0 + i * PICK_ROW_H);
        lv_obj_set_style_bg_color(s_pick_rows[i], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_radius(s_pick_rows[i], 10, 0);
        lv_obj_clear_flag(s_pick_rows[i], LV_OBJ_FLAG_SCROLLABLE);
        // The 21 px font line would clip inside the 24 px row under the
        // 2 px highlight border; let it overflow instead.
        lv_obj_add_flag(s_pick_rows[i], LV_OBJ_FLAG_OVERFLOW_VISIBLE);

        s_pick_labels[i] = lv_label_create(s_pick_rows[i]);
        lv_obj_set_style_text_font(s_pick_labels[i], &tuner_font_20, 0);
        lv_obj_align(s_pick_labels[i], LV_ALIGN_LEFT_MID, 10, 0);
        lv_label_set_text(s_pick_labels[i], tuner_mode_name((tuner_mode_t)i));
    }

    lv_obj_t *foot = lv_label_create(s_pick_scr);
    lv_obj_set_style_text_font(foot, &tuner_font_20, 0);
    lv_obj_set_style_text_color(foot, lv_color_hex(C_MUTED), 0);
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_label_set_text(foot, STR_PICK_FOOT);

    s_pick_row = (int)s_mode;
    refresh_picker_ui();
}

static void enter_picker(void) {
    s_on_picker = true;
    s_pick_scroll = false;
    build_picker_screen();
    lv_screen_load(s_pick_scr);
}

// OK click in the picker: adopt the highlighted mode, reset every per-frame
// state exactly like the old mode cycling did, return to the main screen
// and persist the choice immediately.
static void confirm_picker(void) {
    s_mode = (tuner_mode_t)s_pick_row;
    tuner_logic_reset(&s_logic);
    tuner_strings_reset(&s_logic.strings);
    tuner_range_reset(&s_logic.range);
    s_hint_page = 0;
    lv_label_set_text(s_note, "--");
    set_hz_text("-- Hz");
    set_status("", C_TEXT);
    s_notice_until = 0;
    set_marker(0.0f);
    refresh_mode_ui();
    s_on_picker = false;
    s_pick_scroll = false;
    lv_screen_load(s_scr);
    esp_err_t err = tuner_store_save_mode((uint8_t)s_mode);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mode save: %s", esp_err_to_name(err));
        show_notice(STR_SAVE_FAILED);
    }
}

// Move the picker highlight one row (dir = +1 down / -1 up, wrapping). The
// four "walk one row" sites - single click, double click, hold start and the
// poll auto-scroll - share this so the direction mapping lives in one place.
static void picker_step(int dir) {
    s_pick_row = (s_pick_row + TUNER_MODE_COUNT + dir) % TUNER_MODE_COUNT;
}

static void handle_picker_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    // Releasing the auto-scroll key stops the repeat.
    if (s_pick_scroll && ev == BSP_BTN_RELEASE && btn == s_pick_scroll_btn) {
        s_pick_scroll = false;
        return;
    }
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) {
        // Cancel: leave the mode untouched and just go back. Frames were
        // discarded while away, so drop the stale lock progress.
        tuner_logic_break(&s_logic);
        s_on_picker = false;
        s_pick_scroll = false;
        lv_screen_load(s_scr);
        return;
    }
    if (ev == BSP_BTN_LONG && (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN)) {
        // Hold-to-scroll: move one row now, then one per interval while the
        // key stays held (tuner_ui_poll drives the repeat).
        picker_step(btn == BSP_BTN_UP ? -1 : 1);
        refresh_picker_ui();
        s_pick_scroll = true;
        s_pick_scroll_btn = btn;
        s_pick_scroll_us = esp_timer_get_time();
        return;
    }
    // UP/DOWN double clicks replay the single click twice (fast hopping);
    // the gate keeps OK double click ignored (single click still confirms).
    bool updown = (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN);
    if (ev != BSP_BTN_CLICK && !(updown && ev == BSP_BTN_DOUBLE)) return;
    if (btn == BSP_BTN_UP) {
        int steps = (ev == BSP_BTN_DOUBLE) ? 2 : 1;
        while (steps--) picker_step(-1);
        refresh_picker_ui();
    } else if (btn == BSP_BTN_DOWN) {
        int steps = (ev == BSP_BTN_DOUBLE) ? 2 : 1;
        while (steps--) picker_step(1);
        refresh_picker_ui();
    } else if (btn == BSP_BTN_OK) {
        confirm_picker();
    }
}

// Screen dispatch, defined below the screen handlers; tuner_ui_poll already
// dispatches recovered key-chain actions (tuner_keys_long_due), so the
// forward declaration sits here with the other entry points.
static void dispatch_key(bsp_btn_t btn, bsp_btn_ev_t ev);

// Build the main screen.
void tuner_ui_init(QueueHandle_t app_q, const tuner_settings_t *saved) {
    (void)app_q;
    srand((unsigned)esp_random());
    tuner_keys_reset(&s_keys[0]);
    tuner_keys_reset(&s_keys[1]);
    s_eff = *saved;
    tuner_settings_sanitize(&s_eff);
    s_mode = (tuner_mode_t)s_eff.mode;
    s_tp = s_eff.tp;
    tuner_logic_reset(&s_logic);
    tuner_idle_reset(&s_idle);
    s_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(C_BG), 0);

    s_title = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_title, &tuner_font_20, 0);
    lv_obj_set_style_text_color(s_title, lv_color_hex(C_TEXT), 0);
    lv_obj_align(s_title, LV_ALIGN_TOP_MID, 0, 8);

    s_batt = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_batt, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(C_MUTED), 0);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -8, 12);
    refresh_battery();

    s_note = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_note, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_note, lv_color_hex(C_TEXT), 0);
    lv_obj_align(s_note, LV_ALIGN_TOP_MID, 0, 64);
    lv_label_set_text(s_note, "--");

    s_aux = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_aux, &tuner_font_20, 0);
    lv_obj_set_style_text_color(s_aux, lv_color_hex(C_ACC), 0);
    lv_obj_align(s_aux, LV_ALIGN_TOP_MID, 0, 122);
    lv_label_set_text(s_aux, "");

    s_hz = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_hz, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_hz, lv_color_hex(C_MUTED), 0);
    lv_obj_align(s_hz, LV_ALIGN_TOP_MID, 0, 154);
    set_hz_text("-- Hz");

    for (int i = 0; i < DOT_MAX; i++) {
        s_dots[i] = lv_obj_create(s_scr);
        lv_obj_set_size(s_dots[i], 8, 8);
        lv_obj_set_pos(s_dots[i], DOTS_CX - 4, 196);
        lv_obj_set_style_bg_color(s_dots[i], lv_color_hex(C_EDGE), 0);
        lv_obj_set_style_radius(s_dots[i], 4, 0);
        lv_obj_set_style_border_width(s_dots[i], 0, 0);
        lv_obj_clear_flag(s_dots[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
    }

    s_bar = lv_obj_create(s_scr);
    lv_obj_set_size(s_bar, TRACK_W, 14);
    lv_obj_set_pos(s_bar, TRACK_X, 220);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_border_color(s_bar, lv_color_hex(C_EDGE), 0);
    lv_obj_set_style_border_width(s_bar, 1, 0);
    lv_obj_set_style_radius(s_bar, 7, 0);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);

    s_zone = lv_obj_create(s_bar);
    lv_obj_set_size(s_zone, (int)(TUNER_IN_TUNE_CENTS * 2 * PX_PER_CENT), 14);
    lv_obj_set_pos(s_zone, CENTER_X - (int)(TUNER_IN_TUNE_CENTS * PX_PER_CENT), 0);
    lv_obj_set_style_bg_color(s_zone, lv_color_hex(C_OK), 0);
    lv_obj_set_style_border_width(s_zone, 0, 0);
    lv_obj_set_style_radius(s_zone, 7, 0);
    lv_obj_clear_flag(s_zone, LV_OBJ_FLAG_SCROLLABLE);

    // Centre tick: one-pixel reference line under the needle at rest.
    lv_obj_t *tick = lv_obj_create(s_bar);
    lv_obj_set_size(tick, 2, 14);
    lv_obj_set_pos(tick, CENTER_X - 1, 0);
    lv_obj_set_style_bg_color(tick, lv_color_hex(C_EDGE), 0);
    lv_obj_set_style_border_width(tick, 0, 0);
    lv_obj_clear_flag(tick, LV_OBJ_FLAG_SCROLLABLE);

    s_marker = lv_obj_create(s_bar);
    lv_obj_set_size(s_marker, 12, 26);
    lv_obj_set_pos(s_marker, CENTER_X, -6);
    lv_obj_set_style_bg_color(s_marker, lv_color_hex(C_ACC), 0);
    lv_obj_set_style_border_width(s_marker, 0, 0);
    lv_obj_set_style_radius(s_marker, 4, 0);
    lv_obj_clear_flag(s_marker, LV_OBJ_FLAG_SCROLLABLE);

    s_status = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_status, &tuner_font_20, 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 246);
    lv_label_set_text(s_status, "");

    s_hint = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_hint, &tuner_font_20, 0);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(C_MUTED), 0);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -10);

    lv_screen_load(s_scr);
    refresh_mode_ui();
}

// Called by the input task under bsp_lvgl_lock on every loop iteration
// (event or 100 ms timeout): advances the idle policy (dim, battery).
// No-ops until tuner_ui_init (the audio worker can boot first).
void tuner_ui_poll(bool keys_pending) {
    if (s_scr == NULL) return;
    int64_t now = esp_timer_get_time();
    if (s_poll_us == 0) {
        s_poll_us = now;   // first call only anchors the reference time
        return;
    }
    int64_t delta_us = now - s_poll_us;
    if (delta_us < 0) return;   // monotonic clock guard: skip the step
    uint32_t ms = (uint32_t)(delta_us / 1000);
    // Consume only the whole milliseconds from the anchor: the sub-ms
    // remainder stays behind, so the long-run cadence does not drift slow
    // by the truncation of every single poll.
    s_poll_us += (int64_t)ms * 1000;
    tuner_idle_action_t action = tuner_idle_tick(&s_idle, ms);
    if (action == TUNER_IDLE_DIM) {
        bsp_display_backlight(30);
    }
    // TUNER_IDLE_SLEEP is delivered to main.c via tuner_ui_sleep_due().
    // Key-chain recovery (design 2.12): while a chain press (count >= 2) is
    // still held past the long threshold, tuner_keys_long_due reports the
    // missing CLICKs plus one LONG - the library's repeat chain has no long
    // branch, so nothing would ever arrive. Runs for both keys on every
    // iteration, before the picker auto-scroll block: the recovered actions
    // belong to earlier presses and must not queue behind the scroll step.
    // Skipped while a key event is already queued (keys_pending): that
    // event - possibly the RELEASE ending the press - was reported before
    // this poll ran, and judging the press here on the poll instant would
    // preempt it, turning a chain press of just under 500 ms into a LONG by
    // up to the release's processing delay (the LVGL lock wait). The queued
    // event is fed on the next loop iteration and its own RELEASE replay
    // keeps the RELEASE-time judgement as the backstop.
    if (!keys_pending) {
        for (int i = 0; i < 2; i++) {
            tuner_keys_out_t out;
            int n = tuner_keys_long_due(&s_keys[i], now, &out);
            if (n > 0) {
                note_activity();   // a recovered long press is key activity too
                for (int j = 0; j < n; j++) dispatch_key((bsp_btn_t)i, out.ev[j]);
            }
        }
    }
    // Picker hold-to-scroll repeat: runs on every input-task loop iteration
    // (event or 100 ms timeout) while the picker is on screen and the key
    // stays held; its release stops the scroll in handle_picker_key, and
    // confirm/cancel clear it on exit. Holding the key counts as activity,
    // so a long hold never lets the room dim mid-scroll.
    if (s_on_picker && s_pick_scroll
        && now - s_pick_scroll_us >= PICK_SCROLL_INTERVAL_US) {
        s_pick_scroll_us = now;
        picker_step(s_pick_scroll_btn == BSP_BTN_UP ? -1 : 1);
        refresh_picker_ui();
        note_activity();
    }
    s_batt_ms += ms;
    if (s_batt_ms >= TUNER_BATT_REFRESH_MS) refresh_battery();
}

// Read-and-clear: main.c checks this right after unlocking LVGL and runs the
// deep-sleep sequence when it returns true. Always false until the UI is up.
bool tuner_ui_sleep_due(void) {
    if (s_scr == NULL) return false;
    bool due = s_idle.sleep_due;
    s_idle.sleep_due = false;
    return due;
}

static void handle_settings_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) {
        exit_settings_save();
        return;
    }
    bool updown = (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN);
    // UP/DOWN long press acts as one single click (three rows need no
    // auto-scroll); LONG is not DOUBLE, so the step count below stays 1.
    bool long_updown = (ev == BSP_BTN_LONG && updown);
    // UP/DOWN double clicks replay the single click twice (fast row
    // hopping); the gate keeps OK double click ignored.
    if (ev != BSP_BTN_CLICK && !(updown && ev == BSP_BTN_DOUBLE)
        && !long_updown) return;
    if (btn == BSP_BTN_UP) {
        int steps = (ev == BSP_BTN_DOUBLE) ? 2 : 1;
        while (steps--) s_set_row = (s_set_row + 2) % 3;
    } else if (btn == BSP_BTN_DOWN) {
        int steps = (ev == BSP_BTN_DOUBLE) ? 2 : 1;
        while (steps--) s_set_row = (s_set_row + 1) % 3;
    } else if (btn == BSP_BTN_OK) {
        if (s_set_row == 0) {
            s_set.a4 = (s_set.a4 >= TUNER_A4_MAX) ? TUNER_A4_MIN
                                                  : (uint16_t)(s_set.a4 + 1);
        } else if (s_set_row == 1) {
            s_set.tp = tuner_tp_next(s_set.tp);
        } else {
            s_set.vol = (s_set.vol >= 100) ? 0 : (uint8_t)(s_set.vol + 10);
        }
    }
    refresh_settings_ui();
}

// Screen dispatch, moved verbatim out of tuner_ui_handle_key when the
// UP/DOWN key-chain recovery (tuner_keys.h, design 2.12) moved the dispatch
// to the events the recovery module hands back. Serves driver events and
// replayed ones alike; never assigns ev, so no path here can invent one.
static void dispatch_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    if (s_on_settings) {
        handle_settings_key(btn, ev);
        return;
    }
    if (s_on_picker) {
        handle_picker_key(btn, ev);
        return;
    }
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) {
        enter_picker();
        return;
    }
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_UP) {
        if (tuner_mode_string_count(s_mode) > 0) {
            tuner_audio_tone(tuner_mode_string_midi(s_mode, s_logic.strings.index),
                             1200);
        } else {
            // Chromatic/voice: hold UP for the A4 reference tone.
            tuner_audio_tone(REF_A4_MIDI, 1200);
        }
        return;
    }
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_DOWN) {
        enter_settings();
        return;
    }
    // UP/DOWN double clicks replay the single click twice (fast string
    // stepping); the gate keeps OK double click ignored.
    bool updown = (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN);
    if (ev != BSP_BTN_CLICK && !(updown && ev == BSP_BTN_DOUBLE)) return;
    if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
        if (tuner_mode_string_count(s_mode) > 0) {
            // Step the target string; tuner_logic_step_string resets the
            // lock state so the new string is judged from scratch.
            int steps = (ev == BSP_BTN_DOUBLE) ? 2 : 1;
            while (steps--) {
                tuner_logic_step_string(&s_logic, s_mode,
                                        btn == BSP_BTN_UP ? -1 : 1);
            }
            refresh_mode_ui();
        }
    } else if (btn == BSP_BTN_OK) {
        s_logic.frozen = !s_logic.frozen;
        set_hint();
    }
    hint_tick();
}

// OK click freezes; OK long opens the instrument picker; UP/DOWN step the
// target string in instrument modes; UP long plays the reference tone
// (target string / A4); DOWN long opens the settings screen. UP/DOWN double
// clicks replay the single click twice; OK double stays ignored. UP/DOWN
// events first go through the key-chain recovery: only what tuner_keys_feed
// hands back is dispatched (the original event included, never in addition),
// and PRESS is not dispatched at all. OK keeps its raw driver semantics - a
// fast OK double click stays swallowed, replaying it would toggle back and
// forth. when_us is the driver-report instant stamped at enqueue (main.c);
// the wait for the LVGL lock before this call must not take part in the key
// timing, so feed() gets when_us and note_activity() keeps the processing
// instant (the idle stretch is measured on handling).
void tuner_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev, int64_t when_us) {
    note_activity();
    if (btn == BSP_BTN_OK) {
        dispatch_key(btn, ev);
        return;
    }
    tuner_keys_out_t out;
    int n = tuner_keys_feed(&s_keys[btn], ev, when_us, &out);
    for (int i = 0; i < n; i++) dispatch_key(btn, out.ev[i]);
}

// Live frame: tuner_logic owns the judgement, this only draws out. A notice
// keeps the status line for NOTICE_HOLD_US while every other update (note,
// frequency, needle, chime, string advance) still flows; the hold expires
// even while paused or frozen, and the status judgement resumes on the first
// frame after it. Safe to call before tuner_ui_init (audio boots first).
void tuner_ui_handle_audio(const void *event) {
    const tuner_event_t *ev = event;
    if (s_scr == NULL) return;
    // Idle rule (v1.4): any voiced frame is activity, whatever screen is up
    // and whether or not the readout is frozen - a silent room may dim.
    if (ev->kind == TUNER_EV_PITCH && ev->hz > 0.0f) note_activity();
    // Expire the notice hold even while paused or frozen, so the status
    // judgement is not delayed by another full hold after resume.
    int64_t now = esp_timer_get_time();
    if (s_notice_until != 0 && now >= s_notice_until) s_notice_until = 0;
    if (s_on_settings || s_on_picker) return;   // capture runs on; the readout is paused
    if (ev->kind != TUNER_EV_PITCH || s_logic.frozen) return;
    hint_tick();

    tuner_logic_in_t in = { .hz = ev->hz, .conf = ev->conf };
    tuner_logic_out_t out;
    tuner_logic_frame(&s_logic, s_mode, &in, &out);

    // Free modes show the written pitch for transposing instruments;
    // string targets are sounding pitch and never transposed. An unvoiced
    // frame transposes -1 to -1 and keeps the "--".
    int16_t shown = out.note;
    if (tuner_mode_string_count(s_mode) == 0) {
        shown = tuner_transpose_midi(out.note, s_tp);
    }
    lv_label_set_text(s_note, shown >= 0 ? tuner_note_name(shown) : "--");

    if (s_mode == TUNER_MODE_VOICE && s_logic.range.lowest >= 0) {
        char t[24];
        snprintf(t, sizeof(t), "%s %s-%s", STR_AUX_RANGE,
                 tuner_note_name(tuner_transpose_midi(s_logic.range.lowest, s_tp)),
                 tuner_note_name(tuner_transpose_midi(s_logic.range.highest, s_tp)));
        lv_label_set_text(s_aux, t);
    }

    if (out.voiced) {
        char t[24];
        snprintf(t, sizeof(t), "%.1f Hz  %+.1fct", (double)out.hz,
                 (double)out.cents);
        set_hz_text(t);
    } else {
        set_hz_text("-- Hz");
    }
    set_marker(out.marker_cents);

    if (out.chime) tuner_audio_cue();
    if (out.strings_changed) refresh_mode_ui();

    // While the notice holds, the status line stays untouched.
    if (s_notice_until != 0 && now < s_notice_until) return;

    switch (out.state) {
    case TUNL_LOW:     set_status(STR_STATUS_LOW, C_BAD); break;
    case TUNL_HIGH:    set_status(STR_STATUS_HIGH, C_BAD); break;
    case TUNL_INTUNE:  set_status(STR_STATUS_INTUNE, C_OK); break;
    case TUNL_ALLDONE: set_status(STR_STATUS_ALLDONE, C_OK); break;
    default:           set_status("", C_TEXT); break;
    }
}
