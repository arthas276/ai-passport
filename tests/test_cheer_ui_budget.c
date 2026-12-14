// test_cheer_ui_budget.c - pixel-width guard for CHEER's Montserrat 14
// chrome strings (v1.4; frozen widths in cheer_montserrat14_width.h).
// Budgets mirror the anchored regions in cheer_ui.c and are derived from
// the labels that share the row, never hard-coded:
//   status:   228 - widest "<d>.<dd>V" (voltage label, right-aligned) - 14
//             (status x) - 4 (gap) = 169
//   scene tag: 228 - widest "100%" (battery label, right-aligned) - 84
//             (tag x) = 108
// A failing string must be shortened or the layout re-anchored - never the
// budget widened silently.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "cheer_montserrat14_width.h"

static int px_ceil(const char *s) { return (width_q16(s) + 15) / 16; }

static void check(const char *s, int budget_px) {
    int w = px_ceil(s);
    if (w > budget_px) {
        fprintf(stderr, "over budget: \"%s\" %dpx > %dpx\n", s, w,
                budget_px);
        assert(0);
    }
}

// Widest producible "<d>.<dd>V" voltage, floored to whole px: the column
// where the right-aligned voltage label can start (41 px for "4.44V").
static int volt_left_px(void) {
    int best = 0;
    for (int a = 0; a <= 9; a++) {
        for (int b = 0; b <= 9; b++) {
            for (int c = 0; c <= 9; c++) {
                char v[8];
                snprintf(v, sizeof(v), "%d.%d%dV", a, b, c);
                int w = width_q16(v) / 16;
                if (w > best) best = w;
            }
        }
    }
    return best;
}

int main(void) {
    // Bottom hint column x=96, right margin 4px: 140px.
    check("OK PRAISE", 140);
    check("OKL SCENE", 140);
    check("OK NEW", 140);
    check("OKL FAV", 140);
    check("OKL UNFAV", 140);
    // Top-left status line (x=14) vs the right-aligned voltage label.
    const int status_budget = 228 - volt_left_px() - 14 - 4;   // 169 px
    static const uint32_t praise[] = {
        0, 9, 10, 319, 320, 479, 480, 639, 640, 799, 800, 999, 1000, 1249,
        1250, 1599, 1600, 1999, 2000, 9999, 99999, 123456,
    };
    for (size_t i = 0; i < sizeof(praise) / sizeof(praise[0]); i++) {
        // live, muted and not: formats flip at 320 / 480 / ... / 2000
        char line[32];
        if (praise[i] < 320) {
            snprintf(line, sizeof(line), "UP/DN HIST  UPL MUTE");
        } else if (praise[i] < 480) {
            snprintf(line, sizeof(line), "MAX %lu/%lu",
                     (unsigned long)praise[i], 480UL);
        } else if (praise[i] < 640) {
            snprintf(line, sizeof(line), "MOON %lu/%lu",
                     (unsigned long)praise[i], 640UL);
        } else if (praise[i] < 800) {
            snprintf(line, sizeof(line), "SAKURA %lu/%lu",
                     (unsigned long)praise[i], 800UL);
        } else if (praise[i] < 1000) {
            snprintf(line, sizeof(line), "LAKE %lu/%lu",
                     (unsigned long)praise[i], 1000UL);
        } else if (praise[i] < 1250) {
            snprintf(line, sizeof(line), "STAR %lu/%lu",
                     (unsigned long)praise[i], 1250UL);
        } else if (praise[i] < 1600) {
            snprintf(line, sizeof(line), "DAWN %lu/%lu",
                     (unsigned long)praise[i], 1600UL);
        } else if (praise[i] < 2000) {
            snprintf(line, sizeof(line), "COMET %lu/%lu",
                     (unsigned long)praise[i], 2000UL);
        } else {
            snprintf(line, sizeof(line), "AURORA %lu",
                     (unsigned long)praise[i]);
        }
        check(line, status_budget);
        snprintf(line, sizeof(line), "MUTED  UPL SOUND");
        check(line, status_budget);
    }
    // history browse / favorites browser / flashes
    check("-20/20 FAV  MUTED", status_budget);
    check("-1/20", status_budget);
    check("-20/20 FAV", status_budget);
    check("F32/32  MUTED", status_budget);
    check("F1/1", status_budget);
    check("NO FAVS  MUTED", status_budget);
    check("NO FAVS", status_budget);
    check("FAV 10 SAVED!", status_budget);
    check("FAV 320 SAVED!", status_budget);
    const char *tiers[] = { "MOON", "SAKURA", "LAKE", "STAR", "DAWN",
                            "COMET", "AURORA" };
    for (size_t i = 0; i < sizeof(tiers) / sizeof(tiers[0]); i++) {
        char event[24];
        snprintf(event, sizeof(event), "%s GLOW!", tiers[i]);
        check(event, status_budget);
    }
    // Scene tag x=84 vs the right-aligned battery percent label.
    const int scene_tag_budget = 228 - px_ceil("100%") - 84;   // 108 px
    check("SCENE: DAILY", scene_tag_budget);
    check("SCENE: WORK", scene_tag_budget);
    check("SCENE: STUDY", scene_tag_budget);
    check("SCENE: BRAVE", scene_tag_budget);
    check("SCENE: NIGHT", scene_tag_budget);
    check("SCENE: OUT", scene_tag_budget);
    check("SCENE: CARE", scene_tag_budget);
    check("SCENE: FIT", scene_tag_budget);
    check("SCENE: SAY", scene_tag_budget);
    // Picker panel interior: 160 - 2*2 border - 12: 148px. Rows are the
    // shared chips plus ALL/FAVS.
    check("OK PICK OKL BACK", 148);
    const char *rows[] = { "SCENE", "ALL",  "DAILY", "WORK", "STUDY",
                           "BRAVE", "NIGHT", "OUT",  "CARE", "FIT",
                           "SAY", "FAVS" };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        check(rows[i], 148);
    }
    // Card chip row: inner width 204 - chip x offset 10 - 6px right pad.
    check("DAILY FAV", 188);
    check("WORK FAV", 188);
    check("STUDY FAV", 188);
    check("BRAVE FAV", 188);
    check("NIGHT FAV", 188);
    check("OUT FAV", 188);
    check("CARE FAV", 188);
    check("FIT FAV", 188);
    check("SAY FAV", 188);
    printf("cheer ui budget: chrome strings within budgets\n");
    return 0;
}
