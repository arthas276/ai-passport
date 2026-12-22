// tuner_idle.h - idle policy for TUNER (PURE C, static inline, modelled on
// key_guard.h so the thresholds are host-testable). The UI owns one
// tuner_idle_t: every key and every voiced frame calls tuner_idle_reset; the
// input task feeds elapsed time through tuner_idle_tick. Activity means keys
// or voiced sound only - an unvoiced capture frame is NOT activity, so a
// silent room dims and finally sleeps (v1.3 counted every audio event).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TUNER_IDLE_DIM_MS    10000u    // backlight to 30% after 10 s without keys or voiced sound
#define TUNER_SLEEP_IDLE_MS  600000u   // deep sleep after 10 min

typedef struct {
    uint32_t idle_ms;   // saturated at TUNER_SLEEP_IDLE_MS
    bool dimmed;        // DIM already reported for this idle stretch
    bool sleep_due;     // sleep threshold reached; the input task reads and clears it
} tuner_idle_t;

typedef enum {
    TUNER_IDLE_NONE = 0,
    TUNER_IDLE_DIM,     // dim the backlight now
    TUNER_IDLE_SLEEP,   // sleep threshold reached (sleep_due is set)
} tuner_idle_action_t;

// Keys or a voiced frame: restart the idle stretch. Clears a pending
// sleep_due as well (sound inside the poll window cancels the sleep).
static inline void tuner_idle_reset(tuner_idle_t *id) {
    id->idle_ms = 0;
    id->dimmed = false;
    id->sleep_due = false;
}

// Feed elapsed time. Each threshold is reported once per idle stretch.
// SLEEP leaves sleep_due set for the owner to read and clear; a refused
// sleep is simply reported again on the next tick.
static inline tuner_idle_action_t tuner_idle_tick(tuner_idle_t *id, uint32_t step_ms) {
    if (id->idle_ms < TUNER_SLEEP_IDLE_MS) {
        uint32_t room = TUNER_SLEEP_IDLE_MS - id->idle_ms;
        id->idle_ms += step_ms < room ? step_ms : room;
    }
    if (id->idle_ms >= TUNER_SLEEP_IDLE_MS && !id->sleep_due) {
        id->sleep_due = true;
        return TUNER_IDLE_SLEEP;
    }
    if (id->idle_ms >= TUNER_IDLE_DIM_MS && !id->dimmed) {
        id->dimmed = true;
        return TUNER_IDLE_DIM;
    }
    return TUNER_IDLE_NONE;
}
