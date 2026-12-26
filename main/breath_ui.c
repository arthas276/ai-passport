// breath_ui.c - LVGL screens for BREATHE: HOME / VOLUME / SESSION / SUMMARY.
//
// Redesigned application UI (mandatory-ui-redesign rule): family night-navy
// base with the app's teal accent (v1.4), own screens and navigation -
// none of the baseline demo shell.
// Built only from lv_obj + labels, the widget set already proven to build
// in this repository. All handlers run on the single input task under
// bsp_lvgl_lock; the only timer is main.c's 1 Hz tick, which arrives as an
// app event so no LVGL access happens from timer callbacks.
#include "breath_ui.h"
#include "breath_idle.h"
#include "breath_keys.h"
#include "breath_store.h"
#include "breath_text.h"      // UI language: breath_strings.h (zh default)
                              // or breath_strings_en.h (BREATH_LANG=en)
#include "bsp_battery.h"
#include "bsp_display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include <stdio.h>

// Palette: family night-navy baseline (same base as EAR/OTP/TUNER), with
// the app's teal kept as its identity accent (v1.4).
#define C_BG     0x1B263B
#define C_CARD   0x24344D
#define C_INK    0xEDEFF3
#define C_DIM    0x8D99AE
#define C_ACCENT 0x53D3B5
#define C_TRACK  0x3A4C6E

// Session orb diameter range (px) mapped to phase progress.
#define ORB_MIN 60
#define ORB_MAX 160
#define HOME_ROWS (BREATH_PATTERN_COUNT + 1)   // patterns + SETUP row
#define SETUP_ROW (BREATH_PATTERN_COUNT)
#define SETTINGS_ROWS 5u   // DURATION / GLOW / VOLUME / YOURS / STATS (v1.4)
#define EDIT_ROWS 4u       // IN / HOLD / OUT / HOLD2 (v1.3)

// Display names: Chinese by default, English in the en build (the engine
// table keeps ASCII labels).
static const char *const MODE_ZH[BREATH_PATTERN_COUNT] = {
    STR_MODE_FLOW, STR_MODE_CALM, STR_MODE_SIGH, STR_MODE_BOX,
    STR_MODE_SLEEP, STR_MODE_WAKE, STR_MODE_YOURS,
};

#define GLOW_LEVELS 3u
static const uint8_t GLOW_PCT[GLOW_LEVELS] = { 100u, 12u, 0u };
static const char *const GLOW_NAMES[GLOW_LEVELS] =
    { STR_GLOW_BRIGHT, STR_GLOW_NIGHT, STR_GLOW_DARK };
static const char *const DUR_NAMES[4] =
    { STR_DUR_FREE, "1 " STR_UNIT_MIN, "3 " STR_UNIT_MIN, "5 " STR_UNIT_MIN };
static const uint8_t DUR_VALUES[4] = { 0u, 1u, 3u, 5u };

static uint8_t dur_index(uint8_t dur_min) {
    for (uint8_t i = 0; i < 4u; i++) {
        if (DUR_VALUES[i] == dur_min) return i;
    }
    return 0u;
}

static uint8_t dur_next(uint8_t dur_min) {
    return DUR_VALUES[(dur_index(dur_min) + 1u) % 4u];
}

typedef enum { SCR_HOME = 0, SCR_SETTINGS, SCR_VOLUME, SCR_EDIT,
               SCR_SESSION, SCR_SUMMARY, SCR_STATS } screen_id_t;

static screen_id_t s_scr_id;
static lv_obj_t *s_scr;
static lv_obj_t *s_batt;            // current screen's battery label
static breath_save_t s_save;
static uint8_t s_sel;               // HOME selection 0..HOME_ROWS-1
static uint8_t s_set_sel;           // SETTINGS selection 0..SETTINGS_ROWS-1
static uint8_t s_vol;               // VOLUME screen live value
static uint8_t s_pattern;           // active session pattern
static uint8_t s_dur;               // active session duration (minutes)
static uint8_t s_edit_sel;          // EDIT selection 0..EDIT_ROWS-1 (v1.3)
static uint8_t s_edit[EDIT_ROWS];   // EDIT live seconds (v1.3)
static bool s_stopping;             // STOP sent, waiting for EV_DONE
static breath_idle_t s_idle;        // idle policy (breath_idle.h, v1.5)
static uint8_t s_dim_pct;           // backlight percent DIM falls to; 100 = never dim
static bool s_backlight_low;        // backlight is below 100% by idle rules
// UP/DOWN key-chain recovery (v1.5, design 2): the driver swallows fast
// press chains, so each key owns one breath_keys_t. Indexed by the stable
// BSP order (bsp_button.h); OK bypasses the recovery entirely.
static breath_keys_t s_keys[2];
_Static_assert(BSP_BTN_UP == 0 && BSP_BTN_DOWN == 1,
               "s_keys is indexed by the fixed BSP UP/DOWN order");
static uint32_t s_sum_cycles, s_sum_ms;
static bool s_milestone_hit;        // SUMMARY: a milestone was crossed
static uint32_t s_milestone_min;    // the threshold that was reached

static lv_obj_t *s_cards[HOME_ROWS], *s_subs[HOME_ROWS], *s_stats;
static lv_obj_t *s_set_cards[SETTINGS_ROWS], *s_set_subs[SETTINGS_ROWS];
static lv_obj_t *s_set_pill;
static lv_obj_t *s_edit_cards[EDIT_ROWS], *s_edit_subs[EDIT_ROWS];
static lv_obj_t *s_edit_pill;
static lv_obj_t *s_vol_val, *s_vol_ind, *s_vol_pill, *s_sum_pill;
static lv_obj_t *s_stats_last, *s_stats_pill;          // v1.4 STATS screen
static lv_obj_t *s_phase, *s_orb, *s_ring, *s_count, *s_cyc, *s_clock;

// DIM level of the current screen (v1.5): the configured glow level in a
// session and on the summary that follows it (night 12%, screen-off 0%),
// 30% everywhere else; 100 = never dim. A key only peeks at full
// brightness, so wake() must come back to this level, not to a plain 30%.
// An aborted session (0 ms, nothing heard) ends on a lit summary whatever
// the glow setting, so the summary ignores the glow level for it.
static uint8_t dim_target(void) {
    if (s_scr_id == SCR_SESSION || s_scr_id == SCR_SUMMARY) {
        const bool aborted = (s_scr_id == SCR_SUMMARY && s_sum_ms == 0u);
        if (s_save.glow != 0u && !aborted) return GLOW_PCT[s_save.glow];
        return s_scr_id == SCR_SESSION ? 100u : 30u;
    }
    return 30u;
}

static void refresh_battery(void) {
    if (!s_batt) return;
    int soc = bsp_battery_soc();
    if (soc < 0) {
        lv_label_set_text(s_batt, "--%");
    } else {
        lv_label_set_text_fmt(s_batt, "%d%%", soc);
    }
}

// Tear down the active screen and return a fresh dark canvas.
static lv_obj_t *screen_create(void) {
    if (s_scr) lv_obj_delete(s_scr);
    s_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_screen_load(s_scr);
    s_batt = NULL;
    breath_idle_reset(&s_idle);
    s_dim_pct = 30;
    return s_scr;
}

static void header(lv_obj_t *scr, const char *title, bool zh) {
    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, zh ? BREATHE_TEXT_FONT : &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_INK), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 10);
    lv_label_set_text(t, title);

    s_batt = lv_label_create(scr);
    lv_obj_set_style_text_font(s_batt, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(C_DIM), 0);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -8, 14);
    refresh_battery();
}

static void enter_home(void);
static void enter_settings(void);
static void enter_volume(void);
static void enter_edit(void);
static void enter_session(void);
static void enter_summary(void);
static void enter_stats(void);

// v1.3: live sub text for the YOURS row ("5 + 5" / "4 + 2 + 6 + 2").
// A static buffer so the engine's copied pattern keeps a stable pointer.
static char s_custom_sub[24];

static void custom_sub_rebuild(void) {
    size_t n = (size_t)snprintf(s_custom_sub, sizeof(s_custom_sub), "%u",
                                s_save.c_in);
    if (s_save.c_hold) {
        n += (size_t)snprintf(s_custom_sub + n, sizeof(s_custom_sub) - n,
                              " + %u", s_save.c_hold);
    }
    n += (size_t)snprintf(s_custom_sub + n, sizeof(s_custom_sub) - n,
                          " + %u", s_save.c_out);
    if (s_save.c_hold2) {
        n += (size_t)snprintf(s_custom_sub + n, sizeof(s_custom_sub) - n,
                              " + %u", s_save.c_hold2);
    }
    (void)n;
}

// Push the saved YOURS pattern into the engine runtime table and refresh
// the sub shown on HOME and SETTINGS. Called at boot and after each edit.
static void apply_custom(void) {
    breath_pattern_t p = {
        .label = "YOURS",
        .sub = s_custom_sub,
        .inhale_ms = (uint16_t)(s_save.c_in * 1000u),
        .hold_ms = (uint16_t)(s_save.c_hold * 1000u),
        .inhale2_ms = 0,   // classic four-phase shape
        .exhale_ms = (uint16_t)(s_save.c_out * 1000u),
        .hold2_ms = (uint16_t)(s_save.c_hold2 * 1000u),
    };
    custom_sub_rebuild();
    breath_engine_set_custom(&p);   // store bounds make this always true
}

// Bottom hint pill: 232x34 rounded bar, one centered BREATHE_VALUE_FONT
// line (v1.4 hints: WenKai 20 subset in the Chinese default build,
// Montserrat 14 in the en build). Every line must stay inside the 204 px
// text budget; tests/test_hint_budget.py parses the WenKai subset live
// from the generated font source and measures each hint_pill_set line
// against a frozen montserrat_14 table; the English hints are measured by
// tests/test_breath_en_layout.py (T2) against its frozen tables.
static lv_obj_t *hint_pill_create(lv_obj_t *parent) {
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, 232, 34);
    lv_obj_align(pill, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_radius(pill, 17, 0);
    lv_obj_set_style_bg_color(pill, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 2, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(C_TRACK), 0);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *label = lv_label_create(pill);
    lv_obj_remove_style_all(label);
    lv_obj_set_style_text_font(label, BREATHE_VALUE_FONT, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(C_DIM), 0);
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
// HOME
// ---------------------------------------------------------------------------
static void refresh_home(void) {
    for (uint8_t i = 0; i < HOME_ROWS; i++) {
        bool sel = i == s_sel;
        lv_obj_set_style_border_width(s_cards[i], sel ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_cards[i], lv_color_hex(C_ACCENT), 0);
    }
    char sub[48];
    snprintf(sub, sizeof(sub), "%s %s", DUR_NAMES[dur_index(s_save.dur_min)],
             GLOW_NAMES[s_save.glow]);
    lv_label_set_text(s_subs[SETUP_ROW],
                      s_save.dur_min || s_save.glow ? sub : STR_DUR_FREE);
    // YOURS shows the live custom summary, not the engine default copy.
    lv_label_set_text(s_subs[BREATH_PATTERN_CUSTOM], s_custom_sub);
    lv_label_set_text_fmt(s_stats, "%lu min  -  %lu cycles",
                          (unsigned long)s_save.minutes,
                          (unsigned long)s_save.cycles);
}

static void enter_home(void) {
    s_scr_id = SCR_HOME;
    lv_obj_t *scr = screen_create();
    header(scr, "BREATHE", false);

    // v1.3: 8 rows (7 patterns + SETUP) at a 33 px pitch in 30 px cards;
    // montserrat_20 (line height 22) fits the 24 px inner band with pad 3.
    for (uint8_t i = 0; i < HOME_ROWS; i++) {
        int y = 38 + (int)i * 33;
        s_cards[i] = lv_obj_create(scr);
        lv_obj_set_pos(s_cards[i], 16, y);
        lv_obj_set_size(s_cards[i], 208, 30);
        lv_obj_set_style_radius(s_cards[i], 8, 0);
        lv_obj_set_style_bg_color(s_cards[i], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_border_width(s_cards[i], 0, 0);
        lv_obj_set_style_pad_all(s_cards[i], 3, 0);
        lv_obj_remove_flag(s_cards[i], LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *primary = lv_label_create(s_cards[i]);
        lv_obj_set_style_text_font(primary, BREATHE_TEXT_FONT, 0);
        lv_obj_set_style_text_color(primary, lv_color_hex(C_INK), 0);
        lv_obj_align(primary, LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(primary, i < BREATH_PATTERN_COUNT
                                   ? MODE_ZH[i] : STR_SETUP);

        s_subs[i] = lv_label_create(s_cards[i]);
        // v1.4: numeric pattern subs stay on Montserrat 14; the SETUP row
        // carries Chinese setting values and uses the WenKai subset (the
        // en build keeps every sub on Montserrat via BREATHE_VALUE_FONT).
        lv_obj_set_style_text_font(s_subs[i],
                                   i == SETUP_ROW ? BREATHE_VALUE_FONT
                                                  : &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_subs[i], lv_color_hex(C_DIM), 0);
        lv_obj_align(s_subs[i], LV_ALIGN_RIGHT_MID, -4, 0);
        lv_label_set_text(s_subs[i], i < BREATH_PATTERN_COUNT
                                     ? BREATH_PATTERNS[i].sub : "");
    }

    s_stats = lv_label_create(scr);
    lv_obj_set_style_text_font(s_stats, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_stats, lv_color_hex(C_DIM), 0);
    lv_obj_align(s_stats, LV_ALIGN_TOP_MID, 0, 302);
    refresh_home();
}

// ---------------------------------------------------------------------------
// SETTINGS (v1.2): DURATION / GLOW / VOLUME rows; v1.3 adds YOURS. UP/DOWN
// walk the rows; OK on DURATION/GLOW cycles the value directly (saved
// outside playback); OK on VOLUME opens the big adjust screen; OK on YOURS
// opens the pace editor.
// ---------------------------------------------------------------------------
static void refresh_settings(void) {
    for (uint8_t i = 0; i < SETTINGS_ROWS; i++) {
        bool sel = i == s_set_sel;
        lv_obj_set_style_border_width(s_set_cards[i], sel ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_set_cards[i], lv_color_hex(C_ACCENT), 0);
    }
    lv_label_set_text(s_set_subs[0], DUR_NAMES[dur_index(s_save.dur_min)]);
    lv_label_set_text(s_set_subs[1], GLOW_NAMES[s_save.glow]);
    lv_label_set_text_fmt(s_set_subs[2], "%u%%", s_save.vol);
    lv_label_set_text(s_set_subs[3], s_custom_sub);
    lv_label_set_text(s_set_subs[4], "");   // STATS row has no live value
}

static void enter_settings(void) {
    s_scr_id = SCR_SETTINGS;
    lv_obj_t *scr = screen_create();
    header(scr, STR_SETUP, true);

    static const char *const NAMES[SETTINGS_ROWS] =
        { STR_SET_DUR, STR_SET_GLOW, STR_SET_VOL, STR_MODE_YOURS, STR_SET_STATS };
    for (uint8_t i = 0; i < SETTINGS_ROWS; i++) {
        int y = 52 + (int)i * 44;
        s_set_cards[i] = lv_obj_create(scr);
        lv_obj_set_pos(s_set_cards[i], 16, y);
        lv_obj_set_size(s_set_cards[i], 208, 40);
        lv_obj_set_style_radius(s_set_cards[i], 10, 0);
        lv_obj_set_style_bg_color(s_set_cards[i], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_border_width(s_set_cards[i], 0, 0);
        lv_obj_set_style_pad_all(s_set_cards[i], 10, 0);
        lv_obj_remove_flag(s_set_cards[i], LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *primary = lv_label_create(s_set_cards[i]);
        lv_obj_set_style_text_font(primary, BREATHE_TEXT_FONT, 0);
        lv_obj_set_style_text_color(primary, lv_color_hex(C_INK), 0);
        lv_obj_align(primary, LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(primary, NAMES[i]);

        s_set_subs[i] = lv_label_create(s_set_cards[i]);
        // v1.4: DURATION/GLOW values are Chinese (WenKai); VOLUME "70%" and
        // the YOURS numeric summary stay on Montserrat. The en build keeps
        // every value on Montserrat via BREATHE_VALUE_FONT.
        lv_obj_set_style_text_font(s_set_subs[i],
                                   (i == 0u || i == 1u) ? BREATHE_VALUE_FONT
                                                        : &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_set_subs[i], lv_color_hex(C_DIM), 0);
        lv_obj_align(s_set_subs[i], LV_ALIGN_RIGHT_MID, -4, 0);
        lv_label_set_text(s_set_subs[i], "");
    }

    s_set_pill = hint_pill_create(scr);
    hint_pill_set(s_set_pill, STR_HINT_SET);
    refresh_settings();
}

// ---------------------------------------------------------------------------
// EDIT (v1.3): YOURS pace editor. Four value rows (IN/HOLD/OUT/HOLD2 in
// seconds); UP/DOWN adjust the selected row with wrap (no dead keys at
// the bounds), OK advances to the next row, OK on the last row saves and
// returns to SETUP; long-press OK discards and returns.
// ---------------------------------------------------------------------------
static void refresh_edit(void) {
    for (uint8_t i = 0; i < EDIT_ROWS; i++) {
        bool sel = i == s_edit_sel;
        lv_obj_set_style_border_width(s_edit_cards[i], sel ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_edit_cards[i], lv_color_hex(C_ACCENT), 0);
        lv_label_set_text_fmt(s_edit_subs[i], "%u " STR_UNIT_SEC, s_edit[i]);
    }
    hint_pill_set(s_edit_pill, s_edit_sel < EDIT_ROWS - 1u
                                  ? STR_HINT_EDIT : STR_HINT_SAVE);
}

static void enter_edit(void) {
    s_scr_id = SCR_EDIT;
    s_edit_sel = 0;
    s_edit[0] = s_save.c_in;
    s_edit[1] = s_save.c_hold;
    s_edit[2] = s_save.c_out;
    s_edit[3] = s_save.c_hold2;
    lv_obj_t *scr = screen_create();
    header(scr, STR_MODE_YOURS, true);

    static const char *const NAMES[EDIT_ROWS] =
        { STR_EDIT_IN, STR_EDIT_HOLD, STR_EDIT_OUT, STR_EDIT_HOLD2 };
    for (uint8_t i = 0; i < EDIT_ROWS; i++) {
        int y = 48 + (int)i * 56;
        s_edit_cards[i] = lv_obj_create(scr);
        lv_obj_set_pos(s_edit_cards[i], 16, y);
        lv_obj_set_size(s_edit_cards[i], 208, 48);
        lv_obj_set_style_radius(s_edit_cards[i], 10, 0);
        lv_obj_set_style_bg_color(s_edit_cards[i], lv_color_hex(C_CARD), 0);
        lv_obj_set_style_border_width(s_edit_cards[i], 0, 0);
        lv_obj_set_style_pad_all(s_edit_cards[i], 10, 0);
        lv_obj_remove_flag(s_edit_cards[i], LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *primary = lv_label_create(s_edit_cards[i]);
        lv_obj_set_style_text_font(primary, BREATHE_TEXT_FONT, 0);
        lv_obj_set_style_text_color(primary, lv_color_hex(C_INK), 0);
        lv_obj_align(primary, LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(primary, NAMES[i]);

        s_edit_subs[i] = lv_label_create(s_edit_cards[i]);
        lv_obj_set_style_text_font(s_edit_subs[i], BREATHE_VALUE_FONT, 0);
        lv_obj_set_style_text_color(s_edit_subs[i], lv_color_hex(C_DIM), 0);
        lv_obj_align(s_edit_subs[i], LV_ALIGN_RIGHT_MID, -4, 0);
        lv_label_set_text(s_edit_subs[i], "");
    }

    s_edit_pill = hint_pill_create(scr);
    refresh_edit();
}

// ---------------------------------------------------------------------------
// VOLUME
// ---------------------------------------------------------------------------
static void refresh_volume(void) {
    lv_label_set_text_fmt(s_vol_val, "%u", s_vol);
    lv_obj_set_width(s_vol_ind, 180 * s_vol / 100);
}

static void enter_volume(void) {
    s_scr_id = SCR_VOLUME;
    s_vol = s_save.vol;
    lv_obj_t *scr = screen_create();
    header(scr, STR_SET_VOL, true);

    s_vol_val = lv_label_create(scr);
    lv_obj_set_style_text_font(s_vol_val, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_vol_val, lv_color_hex(C_ACCENT), 0);
    lv_obj_align(s_vol_val, LV_ALIGN_TOP_MID, 0, 80);
    lv_label_set_text(s_vol_val, "60");

    lv_obj_t *track = lv_obj_create(scr);
    lv_obj_set_pos(track, 30, 190);
    lv_obj_set_size(track, 180, 12);
    lv_obj_set_style_radius(track, 6, 0);
    lv_obj_set_style_bg_color(track, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_border_width(track, 0, 0);
    lv_obj_set_style_pad_all(track, 0, 0);
    lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);

    s_vol_ind = lv_obj_create(track);
    lv_obj_set_pos(s_vol_ind, 0, 0);
    lv_obj_set_height(s_vol_ind, 12);
    lv_obj_set_style_radius(s_vol_ind, 6, 0);
    lv_obj_set_style_bg_color(s_vol_ind, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_border_width(s_vol_ind, 0, 0);
    lv_obj_remove_flag(s_vol_ind, LV_OBJ_FLAG_SCROLLABLE);

    s_vol_pill = hint_pill_create(scr);
    hint_pill_set(s_vol_pill, STR_HINT_VOL);
    refresh_volume();
}

// ---------------------------------------------------------------------------
// SESSION
// ---------------------------------------------------------------------------
static const char *phase_word(breath_phase_t ph) {
    switch (ph) {
    case BREATH_PHASE_READY:   return STR_PHASE_READY;
    case BREATH_PHASE_INHALE:  return STR_EDIT_IN;
    case BREATH_PHASE_HOLD:    return STR_EDIT_HOLD;
    case BREATH_PHASE_INHALE2: return STR_PHASE_TOPUP;
    case BREATH_PHASE_EXHALE:  return STR_EDIT_OUT;
    default:                   return STR_EDIT_HOLD;
    }
}

static void update_session(const breath_state_t *st) {
    lv_label_set_text(s_phase, phase_word(st->phase));

    int d;
    switch (st->phase) {
    case BREATH_PHASE_INHALE:  d = ORB_MIN + (ORB_MAX - ORB_MIN) * st->progress / 4096; break;
    case BREATH_PHASE_HOLD:    d = ORB_MAX; break;
    // Top-up inhale: resume from three quarters of the span and finish the
    // growth, so a sigh reads as one continuous rise with a second step.
    case BREATH_PHASE_INHALE2: d = ORB_MIN + (ORB_MAX - ORB_MIN) * (12288u + st->progress) / 16384u; break;
    case BREATH_PHASE_EXHALE:  d = ORB_MAX - (ORB_MAX - ORB_MIN) * st->progress / 4096; break;
    default:                   d = ORB_MIN; break;   // READY / HOLD2 rest
    }
    lv_obj_set_size(s_orb, d, d);
    lv_obj_align(s_orb, LV_ALIGN_CENTER, 0, 6);

    lv_label_set_text_fmt(s_count, "%u", (st->phase_left_ms + 999u) / 1000u);
    lv_label_set_text_fmt(s_cyc, "%lu " STR_SESSION_CYC, (unsigned long)st->cycle);
    if (s_dur) {
        uint32_t left = (uint32_t)s_dur * 60000u + BREATH_READY_MS;
        left = st->elapsed_ms >= left ? 0u : left - st->elapsed_ms;
        lv_label_set_text_fmt(s_clock, "-%lu:%02lu",
                              (unsigned long)(left / 60000u),
                              (unsigned long)(left / 1000u % 60u));
    } else {
        lv_label_set_text_fmt(s_clock, "%lu:%02lu",
                              (unsigned long)(st->elapsed_ms / 60000u),
                              (unsigned long)(st->elapsed_ms / 1000u % 60u));
    }
}

static void enter_session(void) {
    s_scr_id = SCR_SESSION;
    s_stopping = false;
    lv_obj_t *scr = screen_create();
    bsp_display_backlight(100);   // settle in bright; GLOW dims after idle
    s_backlight_low = false;
    breath_idle_session(&s_idle, true);
    s_dim_pct = dim_target();

    lv_obj_t *hint = lv_label_create(scr);
    lv_obj_set_style_text_font(hint, BREATHE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(C_DIM), 0);
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, 10, 10);
    lv_label_set_text(hint, STR_SESSION_END);

    s_batt = lv_label_create(scr);
    lv_obj_set_style_text_font(s_batt, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(C_DIM), 0);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -8, 14);
    refresh_battery();

    s_phase = lv_label_create(scr);
    lv_obj_set_style_text_font(s_phase, BREATHE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(s_phase, lv_color_hex(C_INK), 0);
    lv_obj_align(s_phase, LV_ALIGN_TOP_MID, 0, 46);
    lv_label_set_text(s_phase, STR_PHASE_READY);

    // Static rest ring; the growing/shrinking orb inside carries progress.
    s_ring = lv_obj_create(scr);
    lv_obj_set_size(s_ring, 176, 176);
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_radius(s_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ring, lv_color_hex(C_BG), 0);
    lv_obj_set_style_border_width(s_ring, 2, 0);
    lv_obj_set_style_border_color(s_ring, lv_color_hex(C_TRACK), 0);
    lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_SCROLLABLE);

    s_orb = lv_obj_create(scr);
    lv_obj_set_size(s_orb, ORB_MIN, ORB_MIN);
    lv_obj_align(s_orb, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_radius(s_orb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_orb, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_border_width(s_orb, 0, 0);
    lv_obj_remove_flag(s_orb, LV_OBJ_FLAG_SCROLLABLE);

    s_count = lv_label_create(scr);
    lv_obj_set_style_text_font(s_count, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_count, lv_color_hex(C_INK), 0);
    lv_obj_align(s_count, LV_ALIGN_TOP_MID, 0, 246);
    lv_label_set_text(s_count, "3");

    s_cyc = lv_label_create(scr);
    lv_obj_set_style_text_font(s_cyc, BREATHE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(s_cyc, lv_color_hex(C_DIM), 0);
    lv_obj_align(s_cyc, LV_ALIGN_BOTTOM_LEFT, 14, -10);
    lv_label_set_text(s_cyc, "0 " STR_SESSION_CYC);

    s_clock = lv_label_create(scr);
    lv_obj_set_style_text_font(s_clock, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(C_DIM), 0);
    lv_obj_align(s_clock, LV_ALIGN_BOTTOM_RIGHT, -14, -12);
    lv_label_set_text(s_clock, "0:00");

    breath_state_t st;
    breath_engine_at(breath_engine_pattern(s_pattern), 0, &st);
    update_session(&st);
}

// ---------------------------------------------------------------------------
// SUMMARY
// ---------------------------------------------------------------------------
static void enter_summary(void) {
    s_scr_id = SCR_SUMMARY;
    lv_obj_t *scr = screen_create();
    // v1.5: the caller owns the backlight after this returns (glow rules).
    header(scr, STR_SUM_TITLE, true);

    lv_obj_t *big = lv_label_create(scr);
    lv_obj_set_style_text_font(big, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(big, lv_color_hex(C_ACCENT), 0);
    lv_obj_align(big, LV_ALIGN_TOP_MID, 0, 56);
    lv_label_set_text_fmt(big, "%lu", (unsigned long)s_sum_cycles);

    lv_obj_t *unit = lv_label_create(scr);
    lv_obj_set_style_text_font(unit, BREATHE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(unit, lv_color_hex(C_DIM), 0);
    lv_obj_align(unit, LV_ALIGN_TOP_MID, 0, 112);
    lv_label_set_text(unit, STR_SUM_CYC_UNIT);

    lv_obj_t *time = lv_label_create(scr);
    lv_obj_set_style_text_font(time, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(time, lv_color_hex(C_INK), 0);
    lv_obj_align(time, LV_ALIGN_TOP_MID, 0, 142);
    lv_label_set_text_fmt(time, "%lu:%02lu",
                          (unsigned long)(s_sum_ms / 60000u),
                          (unsigned long)(s_sum_ms / 1000u % 60u));

    // Breathing pace this session (v1.2): cycles per guided minute, the
    // number FLOW players try to hold near 5.5. v1.5: Chinese line in the
    // 20 px subset at y 166 (line height 21, ends above the total at 190);
    // the en build renders it in Montserrat 14 via BREATHE_VALUE_FONT.
    if (s_sum_ms >= 60000u) {
        lv_obj_t *pace = lv_label_create(scr);
        lv_obj_set_style_text_font(pace, BREATHE_VALUE_FONT, 0);
        lv_obj_set_style_text_color(pace, lv_color_hex(C_DIM), 0);
        lv_obj_align(pace, LV_ALIGN_TOP_MID, 0, 166);
        lv_label_set_text_fmt(pace, STR_SUM_PACE " %lu.%lu " STR_UNIT_PER_MIN,
                              (unsigned long)(s_sum_cycles * 60u /
                                              (s_sum_ms / 1000u)),
                              (unsigned long)(s_sum_cycles * 600u /
                                              (s_sum_ms / 1000u) % 10u));
    }

    lv_obj_t *tot = lv_label_create(scr);
    lv_obj_set_style_text_font(tot, BREATHE_VALUE_FONT, 0);
    lv_obj_set_style_text_color(tot, lv_color_hex(C_DIM), 0);
    lv_obj_align(tot, LV_ALIGN_TOP_MID, 0, 190);
    lv_label_set_text_fmt(tot, STR_SUM_TOTAL " %lu " STR_UNIT_MIN BREATHE_SUM_SEP
                          "%lu " STR_UNIT_TIMES,
                          (unsigned long)s_save.minutes,
                          (unsigned long)s_save.sessions);

    if (s_milestone_hit) {
        lv_obj_t *ms_val = lv_label_create(scr);
        lv_obj_set_style_text_font(ms_val, BREATHE_VALUE_FONT, 0);
        lv_obj_set_style_text_color(ms_val, lv_color_hex(C_ACCENT), 0);
        lv_obj_align(ms_val, LV_ALIGN_TOP_MID, 0, 224);
        lv_label_set_text_fmt(ms_val, STR_SUM_MILESTONE " %lu " STR_UNIT_MIN,
                              (unsigned long)s_milestone_min);
    }

    s_sum_pill = hint_pill_create(scr);
    hint_pill_set(s_sum_pill, STR_HINT_OKHOME);
}

// ---------------------------------------------------------------------------
// STATS (v1.4): read-only per-pattern overview - the last session line plus
// seven mode rows of guided minutes; reached from the SETUP row 5.
// ---------------------------------------------------------------------------
static void enter_stats(void) {
    s_scr_id = SCR_STATS;
    lv_obj_t *scr = screen_create();
    header(scr, STR_SET_STATS, true);

    s_stats_last = lv_label_create(scr);
    lv_obj_set_style_text_font(s_stats_last, BREATHE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(s_stats_last, lv_color_hex(C_DIM), 0);
    lv_obj_align(s_stats_last, LV_ALIGN_TOP_MID, 0, 42);
    if (s_save.sessions == 0u) {
        lv_label_set_text(s_stats_last, STR_STATS_EMPTY);
    } else {
        lv_label_set_text_fmt(s_stats_last,
                              STR_STATS_LAST " %s %lu " STR_UNIT_MIN,
                              MODE_ZH[s_save.last_mode % BREATH_PATTERN_COUNT],
                              (unsigned long)s_save.last_min);
    }

    for (uint8_t i = 0; i < BREATH_PATTERN_COUNT; i++) {
        lv_obj_t *row = lv_obj_create(scr);
        lv_obj_set_pos(row, 16, 76 + (int)i * 28);
        lv_obj_set_size(row, 208, 26);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(C_CARD), 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 2, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *name = lv_label_create(row);
        lv_obj_set_style_text_font(name, BREATHE_TEXT_FONT, 0);
        lv_obj_set_style_text_color(name, lv_color_hex(C_INK), 0);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(name, MODE_ZH[i]);

        lv_obj_t *val = lv_label_create(row);
        lv_obj_set_style_text_font(val, BREATHE_VALUE_FONT, 0);
        lv_obj_set_style_text_color(val, lv_color_hex(C_DIM), 0);
        lv_obj_align(val, LV_ALIGN_RIGHT_MID, -4, 0);
        lv_label_set_text_fmt(val, "%lu " STR_UNIT_MIN,
                              (unsigned long)s_save.mode_minutes[i]);
    }

    s_stats_pill = hint_pill_create(scr);
    hint_pill_set(s_stats_pill, STR_HINT_BACK);
}

// ---------------------------------------------------------------------------
// Event handlers (single input task, under bsp_lvgl_lock)
// ---------------------------------------------------------------------------
// DIM target for the current stretch (v1.5): 30% off-session, the
// configured glow level in a night/dark session, 100 = never dim.
static void apply_dim(void) {
    if (s_dim_pct < 100u) {
        bsp_display_backlight(s_dim_pct);
        s_backlight_low = true;
    }
}

// Every key event: restart the idle stretch and peek at full brightness if
// the idle rules had lowered it. The DIM level goes back to the current
// screen's own level, so a night or screen-off session settles to its glow
// again after the peek (v1.4 rule) instead of to the generic 30%.
static void wake(void) {
    bool low = s_backlight_low;
    breath_idle_reset(&s_idle);
    s_dim_pct = dim_target();
    if (low) bsp_display_backlight(100);
    s_backlight_low = false;
}

// Screen dispatch for a single click (handle_click): moved verbatim out
// of breath_ui_handle_key when the UP/DOWN key-chain recovery
// (breath_keys.h, v15-design.md 2) moved the dispatch to the events the
// recovery module hands back. Serves driver clicks and replayed ones
// alike.
static void handle_click(bsp_btn_t btn) {
    switch (s_scr_id) {
    case SCR_HOME:
        if (btn == BSP_BTN_UP) {
            s_sel = (uint8_t)((s_sel + HOME_ROWS - 1) % HOME_ROWS);
            refresh_home();
        } else if (btn == BSP_BTN_DOWN) {
            s_sel = (uint8_t)((s_sel + 1) % HOME_ROWS);
            refresh_home();
        } else if (btn == BSP_BTN_OK) {
            if (s_sel < BREATH_PATTERN_COUNT) {
                s_pattern = s_sel;
                s_dur = s_save.dur_min;
                breath_audio_session_start(s_pattern, s_dur);
                enter_session();
            } else {
                s_set_sel = 0;
                enter_settings();
            }
        }
        break;

    case SCR_SETTINGS:
        if (btn == BSP_BTN_UP) {
            s_set_sel = (uint8_t)((s_set_sel + SETTINGS_ROWS - 1) % SETTINGS_ROWS);
            refresh_settings();
        } else if (btn == BSP_BTN_DOWN) {
            s_set_sel = (uint8_t)((s_set_sel + 1) % SETTINGS_ROWS);
            refresh_settings();
        } else if (btn == BSP_BTN_OK) {
            if (s_set_sel == 0) {
                s_save.dur_min = dur_next(s_save.dur_min);
            } else if (s_set_sel == 1) {
                s_save.glow = (uint8_t)((s_save.glow + 1u) % GLOW_LEVELS);
            } else if (s_set_sel == 2) {
                // enter_volume() has already deleted the SETUP screen, so
                // nothing below may touch its widgets again: v1.3 and v1.4
                // fell through to refresh_settings() here and rebooted
                // (use-after-free).
                enter_volume();
                break;
            } else if (s_set_sel == 3) {
                enter_edit();   // v1.3: YOURS pace editor
                break;
            } else {
                enter_stats();  // v1.4: per-pattern overview
                break;
            }
            breath_store_save(&s_save);   // playback is idle here (8.1)
            refresh_settings();
        }
        break;

    case SCR_EDIT:
        // Bounds wrap (1..10 in/out, 0..10 holds) so no key press is a
        // silent no-op at an edge; a wrap is visible as a value change.
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            const int8_t d = btn == BSP_BTN_UP ? 1 : -1;
            const uint8_t lo = (s_edit_sel == 0 || s_edit_sel == 2) ? 1u : 0u;
            const uint8_t span = 10u - lo + 1u;
            s_edit[s_edit_sel] = (uint8_t)(lo + ((int)s_edit[s_edit_sel] - lo +
                                    d + (int)span) % (int)span);
            refresh_edit();
        } else if (btn == BSP_BTN_OK) {
            if (s_edit_sel < EDIT_ROWS - 1u) {
                s_edit_sel++;
                refresh_edit();
            } else {
                s_save.c_in = s_edit[0];
                s_save.c_hold = s_edit[1];
                s_save.c_out = s_edit[2];
                s_save.c_hold2 = s_edit[3];
                breath_store_save(&s_save);   // playback is idle here
                apply_custom();
                enter_settings();
            }
        }
        break;

    case SCR_VOLUME:
        if (btn == BSP_BTN_UP && s_vol <= 90) {
            s_vol = (uint8_t)(s_vol + 10);
            refresh_volume();
        } else if (btn == BSP_BTN_DOWN && s_vol >= 10) {
            s_vol = (uint8_t)(s_vol - 10);
            refresh_volume();
        } else if (btn == BSP_BTN_OK) {
            s_save.vol = s_vol;
            breath_audio_set_volume(s_vol);
            breath_store_save(&s_save);   // playback is idle here (8.1)
            enter_settings();
        }
        break;

    case SCR_SUMMARY:
        if (btn == BSP_BTN_OK) enter_home();
        break;

    case SCR_STATS:   // v1.4: read-only overview; OK returns to SETUP
        if (btn == BSP_BTN_OK) enter_settings();
        break;

    default:
        break;
    }
}

void breath_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev, int64_t when_us) {
    wake();

    if (s_scr_id == SCR_SESSION) {
        if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK && !s_stopping) {
            s_stopping = true;
            breath_audio_session_stop();
        }
        return;
    }
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) {
        // VOLUME discards its live value; SETTINGS returns HOME; EDIT
        // discards the pace edits and returns to SETTINGS.
        if (s_scr_id == SCR_VOLUME) enter_settings();
        else if (s_scr_id == SCR_SETTINGS) enter_home();
        else if (s_scr_id == SCR_EDIT) enter_settings();
        else if (s_scr_id == SCR_STATS) enter_settings();   // v1.4
        return;
    }
    if (btn != BSP_BTN_OK) {
        // UP/DOWN first go through the key-chain recovery (breath_keys.h):
        // only what it hands back is dispatched - the original event is
        // among the outputs, never dispatched in addition. Of that output
        // only CLICK moves the selection: UP/DOWN holds and double clicks
        // have no action on these screens, so LONG/DOUBLE are dropped.
        // when_us is the driver-report instant stamped at enqueue
        // (main.c), so the wait for the LVGL lock cannot skew the key
        // timing. In a session nothing is fed: the early return above
        // keeps the session screen key-silent for UP/DOWN, as in v1.4.
        breath_keys_out_t out;
        int n = breath_keys_feed(&s_keys[btn], ev, when_us, &out);
        for (int i = 0; i < n; i++) {
            if (out.ev[i] == BSP_BTN_CLICK) handle_click(btn);
        }
        return;
    }
    if (ev != BSP_BTN_CLICK) return;   // OK: CLICK only, as in v1.4
    handle_click(btn);
}

// Key-chain long-press recovery beat (v15-design.md 2): while a chain
// press (count >= 2) is still held past the long threshold,
// breath_keys_long_due reports the missing CLICKs plus one LONG early -
// the library's repeat chain has no long branch, so nothing would ever
// arrive. LONG/DOUBLE are dropped (no UP/DOWN hold action exists); the
// CLICKs step the screen when not in a session, after wake() counts the
// recovered press as key activity. Skipped while a key event is already
// queued (keys_pending): that event - possibly the RELEASE ending the
// press - must be fed before the still-held press is judged on the poll
// instant; it is handled on the next loop iteration and its own RELEASE
// replay keeps the RELEASE-time judgement as the backstop.
void breath_ui_poll(bool keys_pending) {
    if (keys_pending) return;
    for (int i = 0; i < 2; i++) {
        breath_keys_out_t out;
        int n = breath_keys_long_due(&s_keys[i], esp_timer_get_time(), &out);
        if (n > 0) {
            wake();
            if (s_scr_id != SCR_SESSION) {
                for (int j = 0; j < n; j++) {
                    if (out.ev[j] == BSP_BTN_CLICK) {
                        handle_click((bsp_btn_t)i);
                    }
                }
            }
        }
    }
}

void breath_ui_handle_audio(const breath_audio_event_t *ev) {
    if (s_scr_id != SCR_SESSION) return;   // stale tick after exit
    if (ev->kind == BREATH_AUDIO_EV_TICK) {
        update_session(&ev->st);
        return;
    }
    // EV_DONE: chime has played; persist stats once, outside playback.
    s_sum_cycles = ev->st.cycle;
    s_sum_ms = ev->st.elapsed_ms;
    uint32_t mins = breath_engine_minutes(s_sum_ms);
    s_save.sessions++;
    s_save.minutes += mins;
    s_save.cycles += s_sum_cycles;
    if (s_pattern < BREATH_PATTERN_COUNT) {   // v1.4 STATS bookkeeping
        s_save.mode_minutes[s_pattern] += mins;
        s_save.last_mode = s_pattern;
        s_save.last_min = mins;
    }
    s_milestone_hit = s_save.minutes >= s_save.milestone;
    if (s_milestone_hit) {
        s_milestone_min = s_save.milestone;
        s_save.milestone = breath_engine_next_milestone(s_save.minutes);
    }
    breath_store_save(&s_save);
    enter_summary();
    // v1.5: end-of-session backlight follows the glow setting. Order is
    // fixed: enter_summary resets the idle stretch, then it is restarted
    // (or handed to dark rest) here. An aborted session (the audio format
    // could not be set) ran 0 ms and no chime was heard, so it ends like a
    // bright one: a lit summary instead of a silent black screen that only
    // looks like a dead battery. dim_target() applies the same rule to the
    // level a key returns to.
    breath_idle_session(&s_idle, false);
    const uint8_t glow = (s_sum_ms == 0u) ? 0u : s_save.glow;
    if (glow == 2u) {                   // screen-off: stay dark, short sleep
        bsp_display_backlight(0);
        s_backlight_low = true;
        breath_idle_dark_rest(&s_idle);
    } else if (glow == 1u) {            // night glow: rest at 12%, not glaring
        bsp_display_backlight(GLOW_PCT[1]);
        s_backlight_low = true;
    } else {                            // bright (or aborted): same as v1.4
        bsp_display_backlight(100);
        s_backlight_low = false;
    }
    s_dim_pct = dim_target();           // after a peek the level returns
}

void breath_ui_on_second(void) {
    refresh_battery();
    // v1.5: idle policy lives in breath_idle.h; DIM fires once per stretch
    // and SLEEP is left pending for main.c (breath_ui_sleep_due).
    if (breath_idle_tick(&s_idle, 1000u) == BREATH_IDLE_DIM) apply_dim();
}

bool breath_ui_sleep_due(void) {
    if (!s_idle.sleep_due) return false;
    s_idle.sleep_due = false;
    return true;
}

void breath_ui_init(void) {
    breath_keys_reset(&s_keys[0]);
    breath_keys_reset(&s_keys[1]);
    breath_store_load(&s_save);
    breath_engine_init();      // runtime table defaults before any use
    apply_custom();            // store -> YOURS slot + live sub
    breath_audio_set_volume(s_save.vol);
    // v1.5: boot with the rhythm of the last completed session selected
    // (first row until a first session has ever finished).
    s_sel = (s_save.sessions != 0u && s_save.last_mode < BREATH_PATTERN_COUNT)
                ? s_save.last_mode : 0u;
    ESP_LOGI("breath_ui", "home: rhythm %u selected", s_sel);
    enter_home();
    bsp_display_backlight(100);
    s_backlight_low = false;
}
