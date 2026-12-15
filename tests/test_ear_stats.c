// Host test for the STATS accuracy row and the quiz/review headers: format,
// rounding boundaries, empty rows, dirty-data clamping, combo suffix
// thresholds, miss clamping, and snprintf truncation semantics.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ear_stats.h"

int main(void)
{
    char buf[64];

    // Format: "<name> <pct>% <ok>/<tried>", no spaces around "/".
    assert(ear_stats_acc_row(buf, sizeof(buf), "CHORD", 7, 3) ==
           (int)strlen("CHORD 43% 3/7"));
    assert(strcmp(buf, "CHORD 43% 3/7") == 0);
    assert(ear_stats_acc_row(buf, sizeof(buf), "SCALE", 100, 90) > 0);
    assert(strcmp(buf, "SCALE 90% 90/100") == 0);

    // Rounding boundaries: nearest, half up (1/3 -> 33%, 2/3 -> 67%).
    ear_stats_acc_row(buf, sizeof(buf), "I", 3, 1);
    assert(strcmp(buf, "I 33% 1/3") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "I", 3, 2);
    assert(strcmp(buf, "I 67% 2/3") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "I", 8, 1);    // 12.5% -> 13
    assert(strcmp(buf, "I 13% 1/8") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "I", 8, 5);    // 62.5% -> 63
    assert(strcmp(buf, "I 63% 5/8") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "I", 5, 0);
    assert(strcmp(buf, "I 0% 0/5") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "I", 5, 5);
    assert(strcmp(buf, "I 100% 5/5") == 0);

    // Nothing answered: 0/0 and the dirty 5/0 both render "--".
    ear_stats_acc_row(buf, sizeof(buf), "SCALE", 0, 0);
    assert(strcmp(buf, "SCALE --") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "CADENCE", 0, 5);
    assert(strcmp(buf, "CADENCE --") == 0);

    // Dirty data (correct > tried): score shown as-is, pct clamped to 100.
    ear_stats_acc_row(buf, sizeof(buf), "C", 5, 8);
    assert(strcmp(buf, "C 100% 8/5") == 0);
    ear_stats_acc_row(buf, sizeof(buf), "C", 0xFFFFFFFFu, 0xFFFFFFFFu);
    assert(strcmp(buf, "C 100% 4294967295/4294967295") == 0);
    // 19999/20000 = 99.995% must not round past 100.
    ear_stats_acc_row(buf, sizeof(buf), "C", 20000, 19999);
    assert(strcmp(buf, "C 100% 19999/20000") == 0);

    // Large real-world numbers (v2.2 devtest image: 9999 tried, 8765 correct).
    ear_stats_acc_row(buf, sizeof(buf), "I", 9999, 8765);
    assert(strcmp(buf, "I 88% 8765/9999") == 0);

    // Widest realistic rows still terminate inside a 64-byte buffer.
    assert(ear_stats_acc_row(buf, sizeof(buf), "INTERVAL", 9999, 9999) ==
           (int)strlen("INTERVAL 100% 9999/9999"));
    assert(strcmp(buf, "INTERVAL 100% 9999/9999") == 0);

    // snprintf return semantics: truncated write reports the full length.
    memset(buf, 'x', sizeof(buf));
    int n = ear_stats_acc_row(buf, 8, "INTERVAL", 9999, 9999);
    assert(n == (int)strlen("INTERVAL 100% 9999/9999"));
    assert(buf[7] == '\0');
    assert(memcmp(buf, "INTERVA", 7) == 0);
    // cap 0 writes nothing (and reports the would-be length).
    n = ear_stats_acc_row(NULL, 0, "INTERVAL", 9999, 9999);
    assert(n == (int)strlen("INTERVAL 100% 9999/9999"));

    // ---- quiz header: "Q <q>/<n> LV<lvl>" + " x<combo>" from 3 ----
    // Regression pin (v2.0 bug): a short combo must not leave a stray
    // trailing 0 - "Q 3/10 LV20" used to render for combo 0.
    ear_stats_quiz_hdr(buf, sizeof(buf), 3, 10, 2, 0);
    assert(strcmp(buf, "Q 3/10 LV2") == 0);
    // Below the suffix threshold: same shape for combo 2.
    ear_stats_quiz_hdr(buf, sizeof(buf), 3, 10, 2, 2);
    assert(strcmp(buf, "Q 3/10 LV2") == 0);
    // Threshold boundary: the suffix starts exactly at combo 3.
    ear_stats_quiz_hdr(buf, sizeof(buf), 3, 10, 2, EAR_STATS_COMBO_SHOW);
    assert(strcmp(buf, "Q 3/10 LV2 x3") == 0);
    // Longest realistic header (width test pins this row too).
    ear_stats_quiz_hdr(buf, sizeof(buf), 10, 10, 5, 12);
    assert(strcmp(buf, "Q 10/10 LV5 x12") == 0);

    // ---- review header: "R <q>/<n> MISS <miss>" + " x<combo>" from 3 ----
    // Regression pin (v2.0 bug): combo 0 must render "MISS 9", not
    // "MISS 90" (the stray %u used to append a 0).
    ear_stats_review_hdr(buf, sizeof(buf), 1, 10, 9, 0);
    assert(strcmp(buf, "R 1/10 MISS 9") == 0);
    ear_stats_review_hdr(buf, sizeof(buf), 1, 10, 9, 2);
    assert(strcmp(buf, "R 1/10 MISS 9") == 0);
    ear_stats_review_hdr(buf, sizeof(buf), 1, 10, 9, EAR_STATS_COMBO_SHOW);
    assert(strcmp(buf, "R 1/10 MISS 9 x3") == 0);
    ear_stats_review_hdr(buf, sizeof(buf), 10, 10, 9, 12);
    assert(strcmp(buf, "R 10/10 MISS 9 x12") == 0);

    // Miss clamp: 9999 still shows in full, 10000 becomes "9999+" so the
    // line cannot run off the panel.
    ear_stats_review_hdr(buf, sizeof(buf), 1, 10, EAR_STATS_MISS_CLAMP, 0);
    assert(strcmp(buf, "R 1/10 MISS 9999") == 0);
    ear_stats_review_hdr(buf, sizeof(buf), 1, 10, EAR_STATS_MISS_CLAMP + 1u,
                         0);
    assert(strcmp(buf, "R 1/10 MISS 9999+") == 0);
    ear_stats_review_hdr(buf, sizeof(buf), 1, 10, 0xFFFFFFFFu, 0);
    assert(strcmp(buf, "R 1/10 MISS 9999+") == 0);
    // Clamped miss still carries the combo suffix.
    ear_stats_review_hdr(buf, sizeof(buf), 10, 10, 10000, 12);
    assert(strcmp(buf, "R 10/10 MISS 9999+ x12") == 0);

    // snprintf semantics on both headers: a small cap never overruns and
    // the return still reports the full length.
    memset(buf, 'x', sizeof(buf));
    n = ear_stats_quiz_hdr(buf, 8, 10, 10, 5, 12);
    assert(n == (int)strlen("Q 10/10 LV5 x12"));
    assert(buf[7] == '\0');
    assert(memcmp(buf, "Q 10/10", 7) == 0);
    n = ear_stats_quiz_hdr(NULL, 0, 3, 10, 2, 0);
    assert(n == (int)strlen("Q 3/10 LV2"));
    memset(buf, 'x', sizeof(buf));
    n = ear_stats_review_hdr(buf, 12, 10, 10, 10000, 12);
    assert(n == (int)strlen("R 10/10 MISS 9999+ x12"));
    assert(buf[11] == '\0');
    assert(memcmp(buf, "R 10/10 MIS", 11) == 0);
    n = ear_stats_review_hdr(NULL, 0, 1, 10, 9, 0);
    assert(n == (int)strlen("R 1/10 MISS 9"));

    printf("stats: acc_row + quiz/review headers (combo, miss clamp, "
           "truncation) ok\n");
    return 0;
}
