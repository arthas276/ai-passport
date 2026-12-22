// Host tests for the per-frame tuner logic module: unvoiced reset, lock
// counting, chime arming, string advance, voice range, EMA seeding. Inputs
// are real frequencies around guitar string 5 (A2, 110.00 Hz); the green
// zone is probed at +/-3 cents, the red zone at +/-8 cents.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "tuner.h"
#include "tuner_modes.h"
#include "tuner_pitch.h"
#include "tuner_logic.h"

// Frequency `cents` above hz (equal temperament).
static float shifted(float hz, float cents)
{
    return hz * powf(2.0f, cents / 1200.0f);
}

static void frame(tuner_logic_t *st, tuner_mode_t mode, float hz,
                  tuner_logic_out_t *out)
{
    tuner_logic_in_t in = { hz, 0.90f };
    tuner_logic_frame(st, mode, &in, out);
}

int main(void)
{
    tuner_logic_t st;
    tuner_logic_out_t out;

    // Reset: everything back to string 0, unlocked, needle re-armed.
    tuner_logic_reset(&st);
    assert(!st.frozen && st.lock_cnt == 0 && st.lock_armed && !st.ema_valid);
    assert(st.strings.index == 0 && st.strings.done_mask == 0);
    assert(st.range.lowest == -1 && st.range.highest == -1);
    st.frozen = true;
    st.lock_cnt = 3;
    st.lock_armed = false;
    st.ema_valid = true;
    st.strings.index = 2;
    st.strings.done_mask = 0x08;
    st.range.lowest = 50;
    st.range.highest = 70;
    tuner_logic_reset(&st);
    assert(!st.frozen && st.lock_cnt == 0 && st.lock_armed && !st.ema_valid);
    assert(st.strings.index == 0 && st.strings.done_mask == 0);
    assert(st.range.lowest == -1 && st.range.highest == -1);
    printf("logic: reset ok\n");

    // Unvoiced frame: clears the readout and the lock progress.
    tuner_logic_reset(&st);
    tuner_logic_step_string(&st, TUNER_MODE_GUITAR, 1);   // A2, 110 Hz
    for (int i = 0; i < 3; i++) frame(&st, TUNER_MODE_GUITAR, 110.0f, &out);
    assert(st.lock_cnt == 3 && st.ema_valid);
    frame(&st, TUNER_MODE_GUITAR, 0.0f, &out);
    assert(!out.voiced && out.note == -1);
    assert(out.hz == 0.0f && out.cents == 0.0f && out.marker_cents == 0.0f);
    assert(out.state == TUNL_NONE && !out.chime && !out.strings_changed);
    assert(out.conf == 0.90f);
    assert(st.lock_cnt == 0 && st.lock_armed && !st.ema_valid);
    printf("logic: unvoiced resets readout + lock ok\n");

    // Chromatic lock: exactly 8 consecutive green frames, one chime at the
    // lock frame only; the needle is seeded from the first cents.
    tuner_logic_reset(&st);
    frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(out.voiced && out.hz == 110.0f && out.note == 45);
    assert(out.cents > -0.01f && out.cents < 0.01f);   // 110.00 Hz is A2
    assert(out.state == TUNL_NONE && !out.chime && !out.strings_changed);
    assert(st.lock_cnt == 1 && st.ema_valid);
    assert(out.marker_cents == st.cents_ema);
    for (int i = 0; i < 6; i++) {                      // frames 2..7
        frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
        assert(out.state == TUNL_NONE && !out.chime);
    }
    assert(st.lock_cnt == 7);
    frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);    // frame 8: lock
    assert(st.lock_cnt == 8);
    assert(out.state == TUNL_INTUNE && out.chime);
    assert(!st.lock_armed);
    frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);    // still green...
    frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(out.state == TUNL_INTUNE && !out.chime);    // ...no second chime
    assert(st.lock_cnt == 8);
    printf("logic: 8-frame lock + single chime ok\n");

    // Grading: one out-of-zone frame shows LOW/HIGH and zeroes the count.
    tuner_logic_reset(&st);
    frame(&st, TUNER_MODE_CHROMATIC, shifted(110.0f, -8.0f), &out);
    assert(out.state == TUNL_LOW && !out.chime);
    assert(out.cents < -TUNER_IN_TUNE_CENTS);
    assert(st.lock_cnt == 0 && st.lock_armed);
    frame(&st, TUNER_MODE_CHROMATIC, shifted(110.0f, 8.0f), &out);
    assert(out.state == TUNL_HIGH && !out.chime);
    assert(out.cents > TUNER_IN_TUNE_CENTS);
    for (int i = 0; i < 5; i++) frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(st.lock_cnt == 5);
    frame(&st, TUNER_MODE_CHROMATIC, shifted(110.0f, -8.0f), &out);
    assert(out.state == TUNL_LOW && st.lock_cnt == 0);
    printf("logic: low/high grades + one-frame count reset ok\n");

    // Out of the zone re-arms the chime: back in tune locks and chimes again.
    for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(out.state == TUNL_INTUNE && out.chime);
    frame(&st, TUNER_MODE_CHROMATIC, shifted(110.0f, 8.0f), &out);
    assert(out.state == TUNL_HIGH && st.lock_armed);
    for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(out.state == TUNL_INTUNE && out.chime);
    printf("logic: re-lock after out-of-zone re-arms chime ok\n");

    // Guitar: lock advances to the next string, marks the old one done,
    // and strings_changed is true only on that frame.
    tuner_logic_reset(&st);
    tuner_logic_step_string(&st, TUNER_MODE_GUITAR, 1);   // A2, 110 Hz
    assert(st.strings.index == 1 && st.lock_cnt == 0 && !st.ema_valid &&
           st.lock_armed);
    for (int i = 0; i < 7; i++) {
        frame(&st, TUNER_MODE_GUITAR, 110.0f, &out);
        assert(out.note == 45);                  // the target string's name
        assert(!out.strings_changed && !out.chime);
    }
    frame(&st, TUNER_MODE_GUITAR, 110.0f, &out);   // frame 8: lock + advance
    assert(out.state == TUNL_INTUNE && out.chime && out.strings_changed);
    assert(st.strings.done_mask == 0x02 && st.strings.index == 2);
    assert(st.lock_cnt == 0 && st.lock_armed && !st.ema_valid);
    frame(&st, TUNER_MODE_GUITAR, 110.0f, &out);   // target is now D3
    assert(!out.strings_changed && !out.chime);
    assert(out.note == 50 && out.state == TUNL_LOW);   // 110 Hz vs 146.8 Hz
    printf("logic: string advance + done bit ok\n");

    // Manual string step: keeps the done bits, resets the lock; free modes
    // ignore stepping entirely.
    tuner_logic_step_string(&st, TUNER_MODE_GUITAR, 1);   // index 2 -> 3
    assert(st.strings.index == 3 && st.strings.done_mask == 0x02);
    assert(st.lock_cnt == 0 && !st.ema_valid && st.lock_armed);
    st.lock_cnt = 4;
    st.lock_armed = false;
    st.ema_valid = true;
    tuner_logic_step_string(&st, TUNER_MODE_CHROMATIC, 1);
    assert(st.lock_cnt == 4 && !st.lock_armed && st.ema_valid);
    printf("logic: manual step keeps done bits ok\n");

    // Screen break (leaving the picker / settings): frames were discarded
    // while another screen was up, so a stale 7-frame run must not lock on
    // the first green frame back. Only the lock count and the EMA seed are
    // dropped; done bits, string, chime arming, freeze and needle survive.
    tuner_logic_reset(&st);
    tuner_logic_step_string(&st, TUNER_MODE_GUITAR, 1);   // A2 target
    for (int i = 0; i < 7; i++) {
        frame(&st, TUNER_MODE_GUITAR, shifted(110.0f, 3.0f), &out);
    }
    assert(st.lock_cnt == 7 && st.ema_valid);
    assert(st.cents_ema > 2.0f && st.cents_ema < 4.0f);
    st.frozen = true;
    st.lock_armed = false;
    tuner_logic_break(&st);
    assert(st.lock_cnt == 0 && !st.ema_valid);
    assert(st.frozen && !st.lock_armed);                  // untouched
    assert(st.strings.index == 1 && st.strings.done_mask == 0);
    assert(st.cents_ema > 2.0f && st.cents_ema < 4.0f);   // needle kept
    frame(&st, TUNER_MODE_GUITAR, shifted(110.0f, 3.0f), &out);
    assert(out.state == TUNL_NONE && !out.chime && st.lock_cnt == 1);
    for (int i = 0; i < 7; i++) {
        frame(&st, TUNER_MODE_GUITAR, shifted(110.0f, 3.0f), &out);
    }
    assert(out.state == TUNL_INTUNE && !out.chime);       // arming untouched
    printf("logic: screen break drops lock, keeps progress ok\n");

    // All six guitar strings done: the last lock reports ALLDONE once.
    tuner_logic_reset(&st);
    for (int s = 0; s < 6; s++) {
        float f = tuner_note_freq(
            tuner_mode_string_midi(TUNER_MODE_GUITAR, s));
        for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_GUITAR, f, &out);
        if (s < 5) {
            assert(out.state == TUNL_INTUNE);
        } else {
            assert(out.state == TUNL_ALLDONE);
        }
        assert(out.chime && out.strings_changed);
    }
    assert(st.strings.done_mask == 0x3F && st.strings.index == 0);
    assert(tuner_strings_all_done(&st.strings, TUNER_MODE_GUITAR));
    frame(&st, TUNER_MODE_GUITAR,
          tuner_note_freq(tuner_mode_string_midi(TUNER_MODE_GUITAR, 0)), &out);
    assert(out.state == TUNL_NONE && !out.chime && !out.strings_changed);
    printf("logic: all-done ok\n");

    // Free modes never touch the string progress.
    tuner_logic_reset(&st);
    for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(out.state == TUNL_INTUNE && !out.strings_changed);
    assert(st.strings.index == 0 && st.strings.done_mask == 0);
    printf("logic: free mode never advances strings ok\n");

    // Voice mode: every voiced frame feeds the session range tracker.
    tuner_logic_reset(&st);
    frame(&st, TUNER_MODE_VOICE, tuner_note_freq(48), &out);
    assert(out.note == 48);
    frame(&st, TUNER_MODE_VOICE, tuner_note_freq(69), &out);
    assert(out.note == 69);
    frame(&st, TUNER_MODE_VOICE, tuner_note_freq(55), &out);
    assert(out.note == 55);
    assert(st.range.lowest == 48 && st.range.highest == 69);
    frame(&st, TUNER_MODE_VOICE, 0.0f, &out);          // unvoiced: no update
    assert(st.range.lowest == 48 && st.range.highest == 69);
    printf("logic: voice range ok\n");

    // Needle EMA: seeded from the first cents, then converges toward them.
    tuner_logic_reset(&st);
    frame(&st, TUNER_MODE_CHROMATIC, shifted(110.0f, 8.0f), &out);
    assert(out.state == TUNL_HIGH && st.ema_valid);
    assert(out.marker_cents == st.cents_ema);
    assert(st.cents_ema > 7.0f && st.cents_ema < 9.0f);
    float prev_marker = out.marker_cents;
    for (int i = 0; i < 8; i++) {                      // raw cents = 0
        frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
        assert(out.marker_cents < prev_marker);
        prev_marker = out.marker_cents;
    }
    assert(prev_marker > -1.0f && prev_marker < 1.0f);
    printf("logic: ema seed + convergence ok\n");

    // EMA coefficient, exact: the second frame's marker is exactly
    // prev + 0.35 * (cents - prev), the same float ops the module runs
    // (the convergence test above only bounds the coefficient).
    tuner_logic_reset(&st);
    frame(&st, TUNER_MODE_CHROMATIC, shifted(110.0f, 10.0f), &out);
    float ema_prev = out.marker_cents;
    frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    float ema_cents = out.cents;
    assert(out.marker_cents == ema_prev + 0.35f * (ema_cents - ema_prev));
    printf("logic: ema coefficient exact ok\n");

    // Instrument lock + advance re-seeds the needle: the next frame's
    // marker equals the raw cents (fresh seed, no blend with the old run).
    tuner_logic_reset(&st);
    tuner_logic_step_string(&st, TUNER_MODE_GUITAR, 1);   // A2, 110 Hz
    for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_GUITAR, 110.0f, &out);
    assert(out.state == TUNL_INTUNE && out.strings_changed);
    frame(&st, TUNER_MODE_GUITAR, 110.0f, &out);          // graded vs D3 now
    assert(out.marker_cents == out.cents);
    printf("logic: advance re-seeds the needle ok\n");

    // Banjo (five strings): the final lock reports ALLDONE like the guitar.
    tuner_logic_reset(&st);
    int banjo_n = tuner_mode_string_count(TUNER_MODE_BANJO);
    assert(banjo_n == 5);
    for (int s = 0; s < banjo_n; s++) {
        float f = tuner_note_freq(tuner_mode_string_midi(TUNER_MODE_BANJO, s));
        for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_BANJO, f, &out);
        if (s < banjo_n - 1) {
            assert(out.state == TUNL_INTUNE);
        } else {
            assert(out.state == TUNL_ALLDONE);
        }
        assert(out.chime && out.strings_changed);
    }
    assert(st.strings.done_mask == 0x1F);
    assert(tuner_strings_all_done(&st.strings, TUNER_MODE_BANJO));
    printf("logic: banjo all-done ok\n");

    // Voice mode locks with a single chime and never advances any string.
    tuner_logic_reset(&st);
    for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_VOICE, 110.0f, &out);
    assert(out.state == TUNL_INTUNE && out.chime && !out.strings_changed);
    frame(&st, TUNER_MODE_VOICE, 110.0f, &out);           // still green
    assert(out.state == TUNL_INTUNE && !out.chime && !out.strings_changed);
    assert(st.strings.index == 0 && st.strings.done_mask == 0);
    printf("logic: voice lock never advances ok\n");

    // Free modes: an unvoiced frame after a lock clears the lock counter,
    // so the note must gather a fresh green run before showing "in tune".
    tuner_logic_reset(&st);
    for (int i = 0; i < 8; i++) frame(&st, TUNER_MODE_CHROMATIC, 110.0f, &out);
    assert(st.lock_cnt == 8);
    frame(&st, TUNER_MODE_CHROMATIC, 0.0f, &out);
    assert(st.lock_cnt == 0 && st.lock_armed);
    printf("logic: unvoiced clears a free-mode lock ok\n");

    // NaN hz (defensive: the detector never emits it) takes the unvoiced
    // branch too - NaN fails every comparison, so "<= 0" would miss it.
    float nan_hz = 0.0f / 0.0f;
    frame(&st, TUNER_MODE_CHROMATIC, nan_hz, &out);
    assert(!out.voiced && out.note == -1 && st.lock_cnt == 0);
    printf("logic: NaN hz treated as unvoiced ok\n");

    // conf rides through to the output untouched (stage 2 will use it).
    tuner_logic_in_t in = { 110.0f, 0.42f };
    tuner_logic_frame(&st, TUNER_MODE_CHROMATIC, &in, &out);
    assert(out.conf == 0.42f);
    in.hz = 0.0f;
    in.conf = 0.10f;
    tuner_logic_frame(&st, TUNER_MODE_CHROMATIC, &in, &out);
    assert(out.conf == 0.10f);
    printf("logic: conf passthrough ok\n");
    return 0;
}
