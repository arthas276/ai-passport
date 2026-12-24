// Host test for the BREATHE idle policy (breath_idle.h): dim once at 10 s,
// sleep once at 10 idle minutes (2 minutes after a dark rest), sessions
// never sleep, reset/session/dark_rest semantics, saturation without
// overflow, and re-reporting after a refused sleep.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include "breath_idle.h"

#ifdef NDEBUG
#error "test_breath_idle.c relies on assert(); compile without NDEBUG (-UNDEBUG)"
#endif

int main(void)
{
    breath_idle_t id;

    // 10 s reports DIM exactly once, then goes quiet until the sleep window.
    breath_idle_reset(&id);
    assert(breath_idle_tick(&id, 9999u) == BREATH_IDLE_NONE);
    assert(breath_idle_tick(&id, 1u) == BREATH_IDLE_DIM);
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    assert(id.idle_ms == 12000u);

    // 600 s reports SLEEP exactly once (sleep_due stays set for the owner).
    for (uint32_t s = 0; s < 587u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(id.idle_ms == 599000u);
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_SLEEP);
    assert(id.idle_ms == BREATH_SLEEP_IDLE_MS);
    assert(id.sleep_due);
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);   // only once
    assert(id.idle_ms == BREATH_SLEEP_IDLE_MS);                 // saturated

    // A refused sleep (sleep_due cleared by the owner) is reported again.
    id.sleep_due = false;
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_SLEEP);

    // Any key resets the whole stretch, including a pending sleep and
    // dark_rest/dimmed.
    breath_idle_reset(&id);
    assert(id.idle_ms == 0u && !id.dimmed && !id.sleep_due && !id.dark_rest);
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);

    // Sessions never report SLEEP, even far past the idle window, but the
    // night DIM at 10 s still fires once.
    breath_idle_session(&id, true);
    assert(id.in_session);
    for (uint32_t s = 0; s < 9u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_DIM);
    for (uint32_t s = 0; s < 700u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(id.idle_ms == BREATH_SLEEP_IDLE_MS);   // accumulates, saturated
    assert(!id.sleep_due);

    // session(false) leaves the stretch fresh and no longer in session:
    // the next 600 s of idle reports SLEEP again (summary pages can sleep).
    breath_idle_session(&id, false);
    assert(!id.in_session);
    assert(id.idle_ms == 0u && !id.dimmed && !id.sleep_due);
    for (uint32_t s = 0; s < 9u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_DIM);   // 10 s
    for (uint32_t s = 0; s < 589u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_SLEEP);

    // Dark rest: screen-off session end reports SLEEP at 120 s, never DIM
    // on its own (dimmed starts as reported). The UI ends the session
    // (session(false)) before entering dark rest; same order here.
    breath_idle_session(&id, false);
    breath_idle_dark_rest(&id);
    assert(id.dark_rest && id.dimmed && !id.sleep_due && id.idle_ms == 0u);
    for (uint32_t s = 0; s < 119u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_SLEEP);
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);

    // A key ends dark rest: the limit is the full 10 minutes again and DIM
    // is reported once more (the screen lit up).
    breath_idle_reset(&id);
    assert(breath_idle_sleep_limit_ms(&id) == BREATH_SLEEP_IDLE_MS);
    assert(breath_idle_tick(&id, BREATH_IDLE_DIM_MS) == BREATH_IDLE_DIM);

    // Saturation: a huge step lands exactly on the limit, never overflows.
    breath_idle_reset(&id);
    assert(breath_idle_tick(&id, UINT32_MAX) == BREATH_IDLE_SLEEP);
    assert(id.idle_ms == BREATH_SLEEP_IDLE_MS);
    breath_idle_session(&id, true);
    // one huge step past both thresholds still reports only DIM in session
    assert(breath_idle_tick(&id, UINT32_MAX) == BREATH_IDLE_DIM);
    assert(id.idle_ms == BREATH_SLEEP_IDLE_MS);
    breath_idle_session(&id, false);   // UI order: end session, then dark rest
    breath_idle_dark_rest(&id);
    assert(breath_idle_tick(&id, UINT32_MAX) == BREATH_IDLE_SLEEP);
    assert(id.idle_ms == BREATH_SLEEP_DARK_MS);

    // session() ends dark rest as well: a new session started from the
    // dark summary begins with the ordinary rules.
    breath_idle_reset(&id);
    breath_idle_dark_rest(&id);
    assert(id.dark_rest);
    breath_idle_session(&id, true);
    assert(!id.dark_rest && id.in_session && id.idle_ms == 0u && !id.dimmed);

    // dark_rest() starts its window from zero even when the previous
    // stretch had saturated (the summary tick may have run past the limit).
    breath_idle_session(&id, false);
    assert(breath_idle_tick(&id, UINT32_MAX) == BREATH_IDLE_SLEEP);
    assert(id.idle_ms == BREATH_SLEEP_IDLE_MS);
    breath_idle_dark_rest(&id);
    assert(id.idle_ms == 0u && !id.sleep_due);
    assert(breath_idle_sleep_limit_ms(&id) == BREATH_SLEEP_DARK_MS);
    for (uint32_t s = 0; s < 119u; s++) {
        assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_NONE);
    }
    assert(breath_idle_tick(&id, 1000u) == BREATH_IDLE_SLEEP);

    // Zero step is a no-op but still reports a due threshold once.
    breath_idle_reset(&id);
    assert(breath_idle_tick(&id, 0u) == BREATH_IDLE_NONE);
    assert(breath_idle_tick(&id, BREATH_SLEEP_IDLE_MS) == BREATH_IDLE_SLEEP);
    id.sleep_due = false;
    assert(breath_idle_tick(&id, 0u) == BREATH_IDLE_SLEEP);

    return 0;
}
