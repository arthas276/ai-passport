// Frame-stats host tests: pure logic from tuner_stats.h, no SDK needed.
// Pins the v1.4 contract: boot frames overlapping UI initialisation are
// skipped, each 60 s window reports worst/frame/over exactly once,
// worst_ms truncates to whole ms, the 64 ms budget boundary lands in "over",
// a backwards clock resets the window instead of underflowing, and
// consecutive windows keep independent stats. Voiced counting and the best
// voiced confidence (as conf * 100, truncated: 0.715 -> 71) are pinned too.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <stdio.h>

#include "tuner_stats.h"

int main(void) {
    tuner_frame_stats_t st;
    tuner_frame_summary_t fs = {0};

    // Boot skip: the first call only anchors the skip and counts nothing.
    tuner_frame_stats_reset(&st);
    assert(!tuner_frame_stats_feed(&st, 5000, 1000000, 0.0f, false, &fs));
    assert(st.start_us == 1000000 && st.window_us == 0);
    assert(st.frames == 0u && st.over == 0u && st.voiced == 0u);

    // Frames inside the first 1.5 s are not counted, right up to 1499999 us.
    assert(!tuner_frame_stats_feed(&st, 5000, 1000000 + 999999, 0.0f, false, &fs));
    assert(!tuner_frame_stats_feed(&st, 5000,
                                   1000000 + TUNER_FRAME_STATS_SKIP_US - 1,
                                   0.9f, true, &fs));
    assert(st.frames == 0u && st.window_us == 0 && st.voiced == 0u);

    // The first frame past the skip ends it: it is counted and the window
    // starts at its own timestamp.
    assert(!tuner_frame_stats_feed(&st, 5000,
                                   1000000 + TUNER_FRAME_STATS_SKIP_US,
                                   0.0f, false, &fs));
    assert(st.frames == 1u);
    assert(st.window_us == 1000000 + TUNER_FRAME_STATS_SKIP_US);

    // Inside the window: frames and worst accumulate, nothing reports yet.
    // A frame that reaches the budget is counted as "over".
    int64_t w0 = st.window_us;
    assert(!tuner_frame_stats_feed(&st, 70000, w0 + 1000000, 0.0f, false, &fs));
    assert(st.frames == 2u && st.worst_us == 70000 && st.over == 1u);
    assert(!tuner_frame_stats_feed(&st, 4321, w0 + 2000000, 0.0f, false, &fs));
    assert(st.frames == 3u && st.worst_us == 70000 && st.over == 1u);
    // A non-positive detect time still counts the frame but never raises
    // the worst.
    assert(!tuner_frame_stats_feed(&st, 0, w0 + 3000000, 0.0f, false, &fs));
    assert(st.frames == 4u && st.worst_us == 70000 && st.over == 1u);

    // Window close: 59.999 s is not enough, 60.000 s closes and reports.
    assert(!tuner_frame_stats_feed(&st, 1000,
                                   w0 + TUNER_FRAME_STATS_WINDOW_US - 1,
                                   0.0f, false, &fs));
    assert(st.frames == 5u);
    assert(tuner_frame_stats_feed(&st, 1000,
                                  w0 + TUNER_FRAME_STATS_WINDOW_US,
                                  0.0f, false, &fs));
    assert(fs.worst_ms == 70 && fs.frames == 6u && fs.over == 1u);

    // After the close the counters are zeroed and the new window starts at
    // the closing timestamp.
    assert(st.frames == 0u && st.over == 0u && st.worst_us == 0);
    assert(st.window_us == w0 + TUNER_FRAME_STATS_WINDOW_US);

    // Consecutive windows are independent: the previous worst is not
    // carried over. A window holding only small frames reports them
    // truncated to whole ms (4321 us -> 4 ms).
    int64_t w1 = st.window_us;
    assert(!tuner_frame_stats_feed(&st, 4321, w1 + 1000000, 0.0f, false, &fs));
    assert(st.frames == 1u && st.worst_us == 4321 && st.over == 0u);
    assert(tuner_frame_stats_feed(&st, 4321,
                                  w1 + TUNER_FRAME_STATS_WINDOW_US,
                                  0.0f, false, &fs));
    assert(fs.worst_ms == 4 && fs.frames == 2u && fs.over == 0u);
    assert(st.window_us == w1 + TUNER_FRAME_STATS_WINDOW_US);

    // Budget boundary: 63999 us is not "over", 64000 us is.
    int64_t w2 = st.window_us;
    assert(!tuner_frame_stats_feed(&st, TUNER_FRAME_BUDGET_US - 1,
                                   w2 + 1000000, 0.0f, false, &fs));
    assert(st.over == 0u && st.worst_us == TUNER_FRAME_BUDGET_US - 1);
    assert(!tuner_frame_stats_feed(&st, TUNER_FRAME_BUDGET_US,
                                   w2 + 2000000, 0.0f, false, &fs));
    assert(st.over == 1u && st.worst_us == TUNER_FRAME_BUDGET_US);

    // A backwards clock must neither close the window nor underflow the
    // counters: the window restarts from the earlier timestamp.
    int64_t w3 = st.window_us;
    assert(!tuner_frame_stats_feed(&st, 1000, w3 + 10000000, 0.0f, false, &fs));
    assert(st.frames == 3u);
    assert(!tuner_frame_stats_feed(&st, 1000, w3 - 1, 0.0f, false, &fs));
    assert(st.window_us == w3 - 1 && st.frames == 4u);
    // The backwards clock only restarts the window start; the counters keep
    // accumulating, so the summary at the next close covers every frame
    // counted since the last close (pre-restart frames included).
    assert(tuner_frame_stats_feed(&st, 1000,
                                  (w3 - 1) + TUNER_FRAME_STATS_WINDOW_US,
                                  0.0f, false, &fs));
    assert(fs.worst_ms == 64 && fs.frames == 5u && fs.over == 1u);
    assert(st.frames == 0u && st.over == 0u && st.worst_us == 0);
    assert(st.window_us == (w3 - 1) + TUNER_FRAME_STATS_WINDOW_US);

    // Voiced counting and confidence: voiced counts the frames the detector
    // called voiced, the best conf is kept as conf * 100 truncated
    // (0.715f * 100 = 71.5 -> 71, printed as 0.71), an unvoiced frame
    // affects neither no matter its conf, and a voiced frame with a
    // non-positive detect time still counts.
    tuner_frame_stats_reset(&st);
    assert(!tuner_frame_stats_feed(&st, 5000, 2000000, 0.0f, false, &fs));
    int64_t v0 = 2000000 + TUNER_FRAME_STATS_SKIP_US;
    assert(!tuner_frame_stats_feed(&st, 5000, v0, 0.715f, true, &fs));
    assert(st.voiced == 1u && st.conf_x100 == 71u);
    // Unvoiced frames never touch the counters, not even with a high conf.
    assert(!tuner_frame_stats_feed(&st, 5000, v0 + 64000, 0.99f, false, &fs));
    assert(st.voiced == 1u && st.conf_x100 == 71u);
    // A lower voiced conf does not lower the best.
    assert(!tuner_frame_stats_feed(&st, 5000, v0 + 128000, 0.7f, true, &fs));
    assert(st.voiced == 2u && st.conf_x100 == 71u);
    // A higher voiced conf becomes the new best (0.95f * 100 -> 95).
    assert(!tuner_frame_stats_feed(&st, 5000, v0 + 192000, 0.95f, true, &fs));
    assert(st.voiced == 3u && st.conf_x100 == 95u);
    // Voiced with a zero detect time still counts as voiced.
    assert(!tuner_frame_stats_feed(&st, 0, v0 + 256000, 0.5f, true, &fs));
    assert(st.voiced == 4u && st.conf_x100 == 95u);
    assert(st.frames == 5u && st.worst_us == 5000);

    // The window summary carries voiced and conf_x100, then both reset.
    assert(tuner_frame_stats_feed(&st, 5000,
                                  v0 + TUNER_FRAME_STATS_WINDOW_US,
                                  0.0f, false, &fs));
    assert(fs.worst_ms == 5 && fs.frames == 6u && fs.over == 0u);
    assert(fs.voiced == 4u && fs.conf_x100 == 95u);
    assert(st.voiced == 0u && st.conf_x100 == 0u && st.frames == 0u);

    // A window without any voiced frame reports voiced 0 / conf_x100 0.
    int64_t v1 = st.window_us;
    assert(!tuner_frame_stats_feed(&st, 5000, v1 + 1000000, 0.0f, false, &fs));
    assert(tuner_frame_stats_feed(&st, 5000,
                                  v1 + TUNER_FRAME_STATS_WINDOW_US,
                                  0.0f, false, &fs));
    assert(fs.voiced == 0u && fs.conf_x100 == 0u);

    // Reset returns to the pre-first-call state: the next feed anchors a
    // fresh skip instead of continuing the old window.
    tuner_frame_stats_reset(&st);
    assert(st.start_us == 0 && st.window_us == 0 && st.frames == 0u);
    assert(st.voiced == 0u && st.conf_x100 == 0u);
    assert(!tuner_frame_stats_feed(&st, 1000, 5000000, 0.0f, false, &fs));
    assert(st.start_us == 5000000 && st.frames == 0u);
    assert(!tuner_frame_stats_feed(&st, 1000,
                                   5000000 + TUNER_FRAME_STATS_SKIP_US,
                                   0.0f, false, &fs));
    assert(st.frames == 1u
           && st.window_us == 5000000 + TUNER_FRAME_STATS_SKIP_US);

    puts("tuner frame stats tests: PASS");
    return 0;
}
