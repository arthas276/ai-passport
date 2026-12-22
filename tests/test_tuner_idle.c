// Idle-policy host tests: pure logic from tuner_idle.h, no SDK needed.
// Pins the v1.4 contract (v14-design.md section 3 "idle"): dim once at 10 s,
// sleep once at 10 min, saturation, reset semantics and SLEEP-before-DIM
// when one step crosses both thresholds.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <stdio.h>

#include "tuner_idle.h"

int main(void) {
    tuner_idle_t id = {0};

    // 9999 ms of quiet: every tick stays NONE, nothing latched yet.
    for (uint32_t ms = 0; ms < 9999u; ++ms) {
        assert(tuner_idle_tick(&id, 1u) == TUNER_IDLE_NONE);
    }
    assert(id.idle_ms == 9999u);
    assert(!id.dimmed);
    assert(!id.sleep_due);

    // The 1 ms that reaches TUNER_IDLE_DIM_MS dims exactly once; later
    // ticks in the same stretch keep returning NONE.
    assert(tuner_idle_tick(&id, 1u) == TUNER_IDLE_DIM);
    assert(id.dimmed);
    assert(tuner_idle_tick(&id, 1u) == TUNER_IDLE_NONE);
    assert(tuner_idle_tick(&id, 1000u) == TUNER_IDLE_NONE);

    // Activity restarts the stretch: retimed from zero, dimmed cleared,
    // so the dim threshold fires again after a fresh 10 s.
    tuner_idle_reset(&id);
    assert(id.idle_ms == 0u);
    assert(!id.dimmed);
    assert(!id.sleep_due);
    assert(tuner_idle_tick(&id, 9999u) == TUNER_IDLE_NONE);
    assert(tuner_idle_tick(&id, 1u) == TUNER_IDLE_DIM);

    // Mixed step sizes accumulate exactly.
    tuner_idle_reset(&id);
    assert(tuner_idle_tick(&id, 1234u) == TUNER_IDLE_NONE);
    assert(tuner_idle_tick(&id, 4321u) == TUNER_IDLE_NONE);
    assert(tuner_idle_tick(&id, 4444u) == TUNER_IDLE_NONE);
    assert(id.idle_ms == 9999u);
    assert(tuner_idle_tick(&id, 1u) == TUNER_IDLE_DIM);
    assert(id.idle_ms == 10000u);

    // Reaching TUNER_SLEEP_IDLE_MS reports SLEEP once and latches sleep_due.
    assert(tuner_idle_tick(&id, 590000u) == TUNER_IDLE_SLEEP);
    assert(id.sleep_due);
    assert(id.idle_ms == TUNER_SLEEP_IDLE_MS);

    // Past the sleep threshold idle_ms stays saturated: a huge step must
    // neither grow the counter nor wrap it, and nothing is reported while
    // sleep_due stays set.
    assert(tuner_idle_tick(&id, 0xFFFFFFFFu) == TUNER_IDLE_NONE);
    assert(id.idle_ms == TUNER_SLEEP_IDLE_MS);
    assert(id.sleep_due);

    // A single huge step that crosses both thresholds reports SLEEP first;
    // DIM is not emitted on that tick.
    tuner_idle_reset(&id);
    assert(tuner_idle_tick(&id, 600001u) == TUNER_IDLE_SLEEP);
    assert(id.sleep_due);
    assert(id.idle_ms == TUNER_SLEEP_IDLE_MS);

    // The owner reads and clears sleep_due (tuner_ui_sleep_due); the next
    // tick reports SLEEP again, so a refused sleep is retried.
    id.sleep_due = false;
    assert(tuner_idle_tick(&id, 100u) == TUNER_IDLE_SLEEP);
    assert(id.sleep_due);

    // A zero step after read-and-clear still reports SLEEP: the counter is
    // already saturated, so no time has to pass for the retry.
    id.sleep_due = false;
    assert(tuner_idle_tick(&id, 0u) == TUNER_IDLE_SLEEP);
    assert(id.sleep_due);

    // Past the sleep threshold a retry tick never reports DIM either: the
    // SLEEP branch wins first. This stretch came from one huge step that
    // crossed both thresholds, so DIM must stay unemitted for good.
    id.sleep_due = false;
    assert(tuner_idle_tick(&id, 4321u) == TUNER_IDLE_SLEEP);
    assert(id.sleep_due);
    assert(!id.dimmed);

    // A normal dim-then-saturate stretch behaves the same: after DIM fired
    // at 10 s and the sleep threshold was reached, only SLEEP retries come
    // out, never a second DIM.
    tuner_idle_reset(&id);
    assert(tuner_idle_tick(&id, 10000u) == TUNER_IDLE_DIM);
    assert(tuner_idle_tick(&id, 590000u) == TUNER_IDLE_SLEEP);
    id.sleep_due = false;
    assert(tuner_idle_tick(&id, 0u) == TUNER_IDLE_SLEEP);
    assert(id.sleep_due);

    // tuner_idle_reset also cancels a pending sleep (a voiced frame inside
    // the poll window stops this one).
    tuner_idle_reset(&id);
    assert(!id.sleep_due);
    assert(tuner_idle_tick(&id, 100u) == TUNER_IDLE_NONE);
    assert(!id.sleep_due);

    puts("tuner idle policy tests: PASS");
    return 0;
}
