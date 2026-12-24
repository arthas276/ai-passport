// breath_idle.h - idle policy for BREATHE (PURE C, static inline, modelled
// on tuner_idle.h so the thresholds are host-testable). The UI owns one
// breath_idle_t: every key calls breath_idle_reset, a session start/end
// calls breath_idle_session, and main.c's 1 Hz tick feeds the elapsed time
// through breath_idle_tick. Dimming stays a v1.4 rule (10 s to the screen's
// current DIM level); sleep adds two limits: 10 idle minutes in general,
// 2 minutes after a screen-off ("dark rest") session so the phone-like
// black display cannot keep the device awake all night.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BREATH_IDLE_DIM_MS     10000u   // backlight DIM after 10 s without keys (v1.4 rule)
#define BREATH_SLEEP_IDLE_MS  600000u   // deep sleep after 10 idle minutes
#define BREATH_SLEEP_DARK_MS   120000u   // deep sleep 2 min after a screen-off session

typedef struct {
    uint32_t idle_ms;   // ms since the last key, saturated at the current sleep limit
    bool dimmed;        // DIM already reported for this idle stretch
    bool sleep_due;     // SLEEP already reported; the owner reads and clears it
    bool in_session;    // session running: time still accumulates to drive DIM
                        // (night glow levels), but SLEEP is never reported
    bool dark_rest;     // a screen-off session just ended: short limit, screen stays dark
} breath_idle_t;

typedef enum {
    BREATH_IDLE_NONE = 0,
    BREATH_IDLE_DIM,     // dim the backlight now
    BREATH_IDLE_SLEEP,   // sleep threshold reached (sleep_due is set)
} breath_idle_action_t;

// Current sleep limit: dark rest ends a screen-off session, so only the key
// brings it back; everything else waits the full idle window.
static inline uint32_t breath_idle_sleep_limit_ms(const breath_idle_t *id) {
    return id->dark_rest ? BREATH_SLEEP_DARK_MS : BREATH_SLEEP_IDLE_MS;
}

// Any key: restart the idle stretch and leave dark rest (the screen is
// back on). Clears a pending sleep_due as well, like tuner_idle.h.
static inline void breath_idle_reset(breath_idle_t *id) {
    id->idle_ms = 0;
    id->dimmed = false;
    id->sleep_due = false;
    id->dark_rest = false;
}

// Session start/end: a fresh stretch in either direction. in_session keeps
// the tick accumulating (night sessions still dim) but never reports SLEEP.
static inline void breath_idle_session(breath_idle_t *id, bool running) {
    id->idle_ms = 0;
    id->dimmed = false;
    id->sleep_due = false;
    id->dark_rest = false;
    id->in_session = running;
}

// A screen-off session just ended: keep the display dark and start the
// short 2-minute window. dimmed starts as already reported so the stretch
// only ever reports SLEEP (the screen must not glow on its own).
static inline void breath_idle_dark_rest(breath_idle_t *id) {
    id->dark_rest = true;
    id->idle_ms = 0;
    id->sleep_due = false;
    id->dimmed = true;
}

// Feed elapsed time. Each threshold is reported once per idle stretch.
// SLEEP leaves sleep_due set for the owner to read and clear; a refused
// sleep (key held, audio busy) is simply reported again on the next tick.
static inline breath_idle_action_t breath_idle_tick(breath_idle_t *id, uint32_t step_ms) {
    uint32_t limit = breath_idle_sleep_limit_ms(id);
    if (id->idle_ms < limit) {
        uint32_t room = limit - id->idle_ms;
        id->idle_ms += step_ms < room ? step_ms : room;
    }
    if (!id->in_session && id->idle_ms >= limit && !id->sleep_due) {
        id->sleep_due = true;
        return BREATH_IDLE_SLEEP;
    }
    if (id->idle_ms >= BREATH_IDLE_DIM_MS && !id->dimmed) {
        id->dimmed = true;
        return BREATH_IDLE_DIM;
    }
    return BREATH_IDLE_NONE;
}
