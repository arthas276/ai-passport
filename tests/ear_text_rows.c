// ear_text_rows.c - prints every v2.2 generated text line, one per line, for
// the pixel-width test (tests/test_ear_text_width.py measures each line with
// the bundled Montserrat font). Not a test on its own.
//
// Line order (python side depends on it):
//   1..17  HOME XP lines: one sample per design format, plus the three
//          pre-LEGEND samples (0 / 320 / 1279), each tier floor and both
//          sides of every tier boundary (v2.2 review).
//   18..21 STATS accuracy rows, worst case: <name> 100% 9999/9999.
//   22..25 STATS accuracy rows with nothing answered: <name> --.
//   26..27 quiz/review headers, longest realistic:
//          Q 10/10 LV5 x12 and R 10/10 MISS 9999+ x12.
#include <stdio.h>
#include "ear_game.h"
#include "ear_stats.h"

static const uint32_t XP_SAMPLES[] = {
    0, 320, 1279, 1280,      // pre-LEGEND formats + the LEGEND II edge
    1300, 1599, 1600,        // LEGEND II row + the LEGEND III edge
    1750, 1999, 2000,        // LEGEND III row + the LEGEND IV edge
    2100, 2559, 2560,        // LEGEND IV row + the LEGEND V edge
    2600, 3199, 3200, 5000,  // LEGEND V row and the MAX row
};

static const char *const ACC_NAMES[] = {
    "INTERVAL", "CHORD", "SCALE", "CADENCE",
};

int main(void) {
    char buf[64];
    for (size_t i = 0; i < sizeof(XP_SAMPLES) / sizeof(XP_SAMPLES[0]); i++) {
        ear_pet_xp_line(buf, sizeof(buf), XP_SAMPLES[i]);
        puts(buf);
    }
    for (size_t n = 0; n < sizeof(ACC_NAMES) / sizeof(ACC_NAMES[0]); n++) {
        ear_stats_acc_row(buf, sizeof(buf), ACC_NAMES[n], 9999, 9999);
        puts(buf);
    }
    for (size_t n = 0; n < sizeof(ACC_NAMES) / sizeof(ACC_NAMES[0]); n++) {
        ear_stats_acc_row(buf, sizeof(buf), ACC_NAMES[n], 0, 0);
        puts(buf);
    }
    // Quiz/review headers at their longest: last question, top level, the
    // widest combo and a clamped miss count.
    ear_stats_quiz_hdr(buf, sizeof(buf), 10, 10, 5, 12);
    puts(buf);
    ear_stats_review_hdr(buf, sizeof(buf), 10, 10, 10000, 12);
    puts(buf);
    return 0;
}
