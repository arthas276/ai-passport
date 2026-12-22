// tuner_stats.h - detection timing and voicing statistics for TUNER (PURE C,
// static inline, modelled on tuner_idle.h so the semantics are
// host-testable). The audio task feeds every frame's detection time plus the
// raw detector verdict; each 60 s window collapses into one summary (worst
// frame, frame count, frames that reached the 64 ms budget, voiced frames
// and the best voiced confidence) at most once a minute. Frames inside the
// first 1.5 s after boot are skipped: they overlap UI initialisation and
// would poison the steady-state numbers. The voicing numbers diagnose rooms
// where ambient noise (a fan) keeps the detector voiced and so keeps
// re-arming the idle timer.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TUNER_FRAME_STATS_WINDOW_US (60 * 1000 * 1000)  /* one summary line per minute at most */
#define TUNER_FRAME_BUDGET_US       (64 * 1000)         /* frame period: 1024 samples at 16 kHz */
#define TUNER_FRAME_HEAVY_US        (32 * 1000)         /* half the budget: only such windows are logged */
#define TUNER_FRAME_STATS_SKIP_US   (1500 * 1000)       /* boot frames overlap UI initialisation */

typedef struct {
    int64_t start_us;   /* first feed() call, anchors the boot skip; 0 until then */
    int64_t worst_us;
    uint32_t frames;
    uint32_t over;      /* frames whose detection reached the budget */
    uint32_t voiced;    /* frames the detector called voiced (hz > 0) */
    uint32_t conf_x100; /* best conf among voiced frames, x100 truncated: 0.715 -> 71, printed 0.71; 0 means no voiced frame */
    int64_t window_us;  /* current window start, 0 until the first counted frame */
} tuner_frame_stats_t;

typedef struct {
    int32_t  worst_ms;
    uint32_t frames;
    uint32_t over;
    uint32_t voiced;    /* frames the detector called voiced (hz > 0) */
    uint32_t conf_x100; /* best conf among voiced frames, x100 truncated; 0 means no voiced frame */
} tuner_frame_summary_t;

// Zero everything: the next call re-anchors the boot skip and the window.
static inline void tuner_frame_stats_reset(tuner_frame_stats_t *st) {
    st->start_us = 0;
    st->worst_us = 0;
    st->frames = 0;
    st->over = 0;
    st->voiced = 0;
    st->conf_x100 = 0;
    st->window_us = 0;
}

// Feed one frame: its detection time (detect_us) measured up to now_us, plus
// the raw detector verdict for the frame (conf, voiced = hz > 0) as returned
// by tuner_pitch_detect, before any readout smoothing. Returns true when a
// window just closed; *out then holds its summary (worst_ms, frames, over,
// voiced, conf_x100). Frames inside the first TUNER_FRAME_STATS_SKIP_US
// after the first call are not counted. A backwards clock resets the window
// start instead of closing the window early or underflowing the counters.
static inline bool tuner_frame_stats_feed(tuner_frame_stats_t *st, int64_t detect_us, int64_t now_us,
                                          float conf, bool voiced, tuner_frame_summary_t *out) {
    if (st->start_us == 0) {
        st->start_us = now_us;   // first call only anchors the boot skip
        return false;
    }
    if (now_us - st->start_us < TUNER_FRAME_STATS_SKIP_US) return false;
    if (st->window_us == 0 || now_us < st->window_us) {
        st->window_us = now_us;  // first counted frame, or the clock went backwards
    }
    st->frames++;
    if (detect_us > st->worst_us) st->worst_us = detect_us;   // non-positive times never raise it
    if (detect_us >= TUNER_FRAME_BUDGET_US) st->over++;
    if (voiced) {
        st->voiced++;
        if (conf > 0.0f) {
            uint32_t cx = (uint32_t)(conf * 100.0f);   // truncated, see conf_x100
            if (cx > st->conf_x100) st->conf_x100 = cx;
        }
    }
    if (now_us - st->window_us >= TUNER_FRAME_STATS_WINDOW_US) {
        if (out) {
            out->worst_ms = (int32_t)(st->worst_us / 1000);
            out->frames = st->frames;
            out->over = st->over;
            out->voiced = st->voiced;
            out->conf_x100 = st->conf_x100;
        }
        st->worst_us = 0;
        st->frames = 0;
        st->over = 0;
        st->voiced = 0;
        st->conf_x100 = 0;
        st->window_us = now_us;  // next window starts here, no remainder carried over
        return true;
    }
    return false;
}
