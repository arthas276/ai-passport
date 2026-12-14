// test_cheer_status.c - host tests for the CHEER status-line formats:
// exact strings, truncation behavior, non-empty output for every view, and
// the Montserrat 14 pixel budget (frozen widths in
// cheer_montserrat14_width.h). The budget is derived from the neighbours
// on the same screen rows, never hard-coded: the voltage label sits
// right-aligned 12 px from the edge, so its widest value leaves the left
// edge at x = 228 - width("4.44V") = 187; the status label starts at x=14
// with a 4 px gap -> 228 - 41 - 14 - 4 = 169 px.
#include <stdio.h>
#include <string.h>

#include "cheer_montserrat14_width.h"
#include "cheer_status.h"

static int fails;

static int call(char *buf, int ret, const char *want) {
    if (ret != (int)strlen(buf) || strcmp(buf, want) != 0) {
        fprintf(stderr, "got \"%s\" (%d), want \"%s\" (%zu)\n", buf, ret,
                want, strlen(want));
        fails++;
        return 0;
    }
    return 1;
}

// Widest producible "<d>.<dd>V" voltage, floored to whole px: the column
// where the right-aligned voltage label can start.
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

static int px_ceil(const char *s) { return (width_q16(s) + 15) / 16; }

static void check_width(const char *s, int budget) {
    int w = px_ceil(s);
    if (w > budget) {
        fprintf(stderr, "over budget: \"%s\" %dpx > %dpx\n", s, w, budget);
        fails++;
    }
}

static int live(char *buf, uint32_t praise, bool muted) {
    const cheer_status_in_t in = { .praise = praise, .muted = muted };
    return cheer_status_render(buf, 64, CHEER_VIEW_LIVE, &in);
}

static int browse(char *buf, int view, int total, bool fav, bool muted) {
    const cheer_status_in_t in = {
        .view = view, .total = total, .fav = fav, .muted = muted,
    };
    return cheer_status_render(buf, 64, CHEER_VIEW_BROWSE, &in);
}

static int favs(char *buf, int view, int total, bool muted) {
    const cheer_status_in_t in = {
        .view = view, .total = total, .muted = muted,
    };
    return cheer_status_render(buf, 64, CHEER_VIEW_FAVS, &in);
}

int main(void) {
    char buf[64];
    const int status_budget = 228 - volt_left_px() - 14 - 4;   // 169 px
    if (status_budget != 169) {
        fprintf(stderr, "status budget moved: %d\n", status_budget);
        fails++;
    }

    // live: exact strings at every format boundary
    call(buf, live(buf, 0, true), "MUTED  UPL SOUND");
    call(buf, live(buf, 99999, true), "MUTED  UPL SOUND");
    call(buf, live(buf, 0, false), "UP/DN HIST  UPL MUTE");
    call(buf, live(buf, 319, false), "UP/DN HIST  UPL MUTE");
    call(buf, live(buf, 320, false), "MAX 320/480");
    call(buf, live(buf, 479, false), "MAX 479/480");
    call(buf, live(buf, 480, false), "MOON 480/640");
    call(buf, live(buf, 639, false), "MOON 639/640");
    call(buf, live(buf, 640, false), "SAKURA 640/800");
    call(buf, live(buf, 799, false), "SAKURA 799/800");
    call(buf, live(buf, 800, false), "LAKE 800/1000");
    call(buf, live(buf, 999, false), "LAKE 999/1000");
    call(buf, live(buf, 1000, false), "STAR 1000/1250");
    call(buf, live(buf, 1249, false), "STAR 1249/1250");
    call(buf, live(buf, 1250, false), "DAWN 1250/1600");
    call(buf, live(buf, 1599, false), "DAWN 1599/1600");
    call(buf, live(buf, 1600, false), "COMET 1600/2000");
    call(buf, live(buf, 1999, false), "COMET 1999/2000");
    call(buf, live(buf, 2000, false), "AURORA 2000");
    call(buf, live(buf, 99999, false), "AURORA 99999");

    // browse / favs / flashes: exact strings (separator is TWO spaces)
    call(buf, browse(buf, 20, 20, true, false), "-20/20 FAV");
    call(buf, browse(buf, 3, 20, false, false), "-3/20");
    call(buf, browse(buf, 20, 20, true, true), "-20/20 FAV  MUTED");
    call(buf, browse(buf, 0, 1, false, true), "-0/1  MUTED");
    call(buf, favs(buf, 19, 32, false), "F20/32");
    call(buf, favs(buf, 31, 32, true), "F32/32  MUTED");
    call(buf, favs(buf, 0, 1, false), "F1/1");
    call(buf, favs(buf, 0, 0, false), "NO FAVS");
    call(buf, favs(buf, 0, 0, true), "NO FAVS  MUTED");
    call(buf, cheer_status_flash(buf, sizeof(buf), "FAV 320 SAVED!"),
         "FAV 320 SAVED!");
    call(buf, cheer_status_flash(buf, sizeof(buf), "AURORA GLOW!"),
         "AURORA GLOW!");

    // progress: exact strings at the stage/top-stage/five-digit boundaries;
    // from 10000 the "- MAX" suffix is dropped (five digits would push the
    // line past the aux column)
    call(buf, cheer_status_progress(buf, sizeof(buf), 0), "PRAISE 0 / 10");
    call(buf, cheer_status_progress(buf, sizeof(buf), 9), "PRAISE 9 / 10");
    call(buf, cheer_status_progress(buf, sizeof(buf), 10), "PRAISE 10 / 30");
    call(buf, cheer_status_progress(buf, sizeof(buf), 319),
         "PRAISE 319 / 320");
    call(buf, cheer_status_progress(buf, sizeof(buf), 320),
         "PRAISE 320 - MAX");
    call(buf, cheer_status_progress(buf, sizeof(buf), 9999),
         "PRAISE 9999 - MAX");
    call(buf, cheer_status_progress(buf, sizeof(buf), 10000),
         "PRAISE 10000");
    call(buf, cheer_status_progress(buf, sizeof(buf), 99999),
         "PRAISE 99999");
    call(buf, cheer_status_progress(buf, sizeof(buf), 123456),
         "PRAISE 123456");
    // aux column x=96 on the 240 px screen, 4 px right margin: 140 px
    const int progress_budget = 240 - 96 - 4;
    static const uint32_t progress[] = {
        0, 9, 10, 319, 320, 9999, 10000, 99999, 123456,
    };
    for (size_t i = 0; i < sizeof(progress) / sizeof(progress[0]); i++) {
        if (cheer_status_progress(buf, sizeof(buf), progress[i]) < 0) {
            fprintf(stderr, "progress %lu: did not fit\n",
                    (unsigned long)progress[i]);
            fails++;
            continue;
        }
        check_width(buf, progress_budget);
    }

    // pixel budget: EVERY producible line stays within the derived budget
    static const uint32_t praise[] = {
        0, 9, 10, 319, 320, 479, 480, 639, 640, 799, 800, 999, 1000, 1249,
        1250, 1599, 1600, 1999, 2000, 9999, 99999, 123456,
    };
    for (size_t i = 0; i < sizeof(praise) / sizeof(praise[0]); i++) {
        for (int m = 0; m <= 1; m++) {
            int ret = live(buf, praise[i], m == 1);
            if (ret < 0) {
                fprintf(stderr, "live %lu m=%d: did not fit\n",
                        (unsigned long)praise[i], m);
                fails++;
                continue;
            }
            check_width(buf, status_budget);
        }
        // every view kind writes a non-empty resting line (F2)
        int ret = browse(buf, praise[i] % 21, 20, praise[i] % 2 == 0,
                         praise[i] % 3 == 0);
        if (ret <= 0 || buf[0] == '\0') {
            fprintf(stderr, "browse %lu: empty\n", (unsigned long)praise[i]);
            fails++;
        } else {
            check_width(buf, status_budget);
        }
        ret = favs(buf, praise[i] % 32, (int)(praise[i] % 33),
                   praise[i] % 2 == 1);
        if (ret <= 0 || buf[0] == '\0') {
            fprintf(stderr, "favs %lu: empty\n", (unsigned long)praise[i]);
            fails++;
        } else {
            check_width(buf, status_budget);
        }
    }
    check_width("-20/20 FAV  MUTED", status_budget);
    check_width("-1/20", status_budget);
    check_width("F32/32  MUTED", status_budget);
    check_width("F1/1", status_budget);
    check_width("NO FAVS  MUTED", status_budget);
    check_width("FAV 10 SAVED!", status_budget);
    check_width("FAV 320 SAVED!", status_budget);
    static const char *tiers[] = { "MOON", "SAKURA", "LAKE", "STAR", "DAWN",
                                   "COMET", "AURORA" };
    for (size_t i = 0; i < sizeof(tiers) / sizeof(tiers[0]); i++) {
        char event[24];
        snprintf(event, sizeof(event), "%s GLOW!", tiers[i]);
        check_width(event, status_budget);
    }

    // truncation: -1 and still NUL-terminated within cap
    const cheer_status_in_t t_live = { .praise = 320 };
    const cheer_status_in_t t_browse = {
        .view = 5, .total = 64, .fav = true, .muted = true,
    };
    const cheer_status_in_t t_favs = { .view = 3, .total = 3, .muted = true };
    memset(buf, 'A', sizeof(buf));
    if (cheer_status_render(buf, 8, CHEER_VIEW_LIVE, &t_live) != -1 ||
        strlen(buf) >= 8) {
        fprintf(stderr, "truncated live: ret/bad NUL\n");
        fails++;
    }
    memset(buf, 'A', sizeof(buf));
    if (cheer_status_render(buf, 8, CHEER_VIEW_BROWSE, &t_browse) != -1 ||
        strlen(buf) >= 8) {
        fprintf(stderr, "truncated browse: ret/bad NUL\n");
        fails++;
    }
    memset(buf, 'A', sizeof(buf));
    if (cheer_status_render(buf, 4, CHEER_VIEW_FAVS, &t_favs) != -1 ||
        strlen(buf) >= 4) {
        fprintf(stderr, "truncated favs: ret/bad NUL\n");
        fails++;
    }
    memset(buf, 'A', sizeof(buf));
    if (cheer_status_flash(buf, 6, "NO FAVS") != -1 || strlen(buf) >= 6) {
        fprintf(stderr, "truncated flash: ret/bad NUL\n");
        fails++;
    }
    if (cheer_status_render(buf, sizeof(buf), CHEER_VIEW_LIVE, NULL) != -1) {
        fprintf(stderr, "NULL in must fail\n");
        fails++;
    }

    if (fails) {
        fprintf(stderr, "cheer status: %d failures\n", fails);
        return 1;
    }
    printf("cheer status: formats/truncation/pixel budget ok\n");
    return 0;
}
