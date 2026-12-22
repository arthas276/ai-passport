// tuner_logic.c - per-frame tuning decisions for TUNER. PURE C.
// Judgement logic moved verbatim out of tuner_ui.c's tuner_ui_handle_audio:
// the UI calls tuner_logic_frame() per audio event and draws tuner_logic_out_t;
// it renders, it does not decide. Freeze remains a UI concern - the module
// stores the flag but never acts on it. The needle is EMA-smoothed; the
// lock judgement uses the raw cents, exactly as in v1.3.
#include "tuner_logic.h"
#include "tuner_pitch.h"

// Mode change: the same resets the v1.3 OK-long handler did (it also unfroze
// the readout), plus fresh string progress and voice range.
void tuner_logic_reset(tuner_logic_t *st) {
    st->frozen = false;
    st->lock_cnt = 0;
    st->lock_armed = true;
    st->cents_ema = 0.0f;
    st->ema_valid = false;
    tuner_strings_reset(&st->strings);
    tuner_range_reset(&st->range);
}

// Back from the picker or settings screen: audio frames were discarded while
// another screen was up, so the stale lock count (up to LOCK-1) could lock on
// the first frame back and chime + advance on a broken run. Drop the lock
// progress and the EMA seed; everything else (done bits, string selection,
// voice range, chime arming, freeze, needle value) stays as it was.
void tuner_logic_break(tuner_logic_t *st) {
    st->lock_cnt = 0;
    st->ema_valid = false;
}

// UP/DOWN click in an instrument mode: step the target string and reset the
// lock so the new string is judged from scratch. No-op in free modes, like
// the v1.3 key handler.
void tuner_logic_step_string(tuner_logic_t *st, tuner_mode_t mode, int delta) {
    if (tuner_mode_string_count(mode) == 0) return;
    tuner_strings_step(&st->strings, mode, delta);
    st->lock_cnt = 0;
    st->lock_armed = true;
    st->ema_valid = false;
}

// One audio event: update the readout fields, track the lock state, chime on
// lock, and in string modes advance to the next string after a lock.
void tuner_logic_frame(tuner_logic_t *st, tuner_mode_t mode,
                       const tuner_logic_in_t *in, tuner_logic_out_t *out) {
    out->voiced = false;
    out->note = -1;
    out->hz = 0.0f;
    out->cents = 0.0f;
    out->state = TUNL_NONE;
    out->marker_cents = 0.0f;
    out->chime = false;
    out->strings_changed = false;
    out->conf = in->conf;

    if (!(in->hz > 0.0f)) {
        // NaN fails every comparison, so a plain "<= 0" test would let it
        // through as voiced; this form routes NaN and any non-positive hz
        // to the unvoiced branch (the detector never emits either).
        st->lock_cnt = 0;
        st->lock_armed = true;
        st->ema_valid = false;
        return;
    }

    out->voiced = true;
    out->hz = in->hz;

    int16_t midi = -1;
    float nearest_cents = tuner_note_cents(in->hz, &midi);
    if (mode == TUNER_MODE_VOICE) {
        tuner_range_update(&st->range, midi);
    }

    int count = tuner_mode_string_count(mode);
    int16_t note;
    float cents;
    if (count > 0) {
        // String modes grade against the target string and show its name
        // (sounding pitch; transpose never applies to string targets).
        note = tuner_mode_string_midi(mode, st->strings.index);
        cents = tuner_pitch_cents(in->hz, tuner_note_freq(note));
    } else {
        // Free modes show the nearest semitone.
        note = midi;
        cents = nearest_cents;
    }
    out->note = note;
    out->cents = cents;

    if (!st->ema_valid) {
        st->cents_ema = cents;
        st->ema_valid = true;
    } else {
        st->cents_ema = tuner_ema(st->cents_ema, cents, 0.35f);
    }
    out->marker_cents = st->cents_ema;

    if (cents < -TUNER_IN_TUNE_CENTS) {
        out->state = TUNL_LOW;
        st->lock_cnt = 0;
        st->lock_armed = true;
    } else if (cents > TUNER_IN_TUNE_CENTS) {
        out->state = TUNL_HIGH;
        st->lock_cnt = 0;
        st->lock_armed = true;
    } else if (st->lock_cnt < TUNER_LOCK_FRAMES) {
        st->lock_cnt++;
        if (st->lock_cnt == TUNER_LOCK_FRAMES) {
            out->state = TUNL_INTUNE;
            if (st->lock_armed) {
                out->chime = true;
                st->lock_armed = false;   // one chime per lock
            }
            if (count > 0) {
                // String tuned: mark it done and move to the next one.
                tuner_strings_advance(&st->strings, mode);
                st->lock_cnt = 0;
                st->lock_armed = true;
                st->ema_valid = false;
                out->strings_changed = true;
                if (tuner_strings_all_done(&st->strings, mode)) {
                    out->state = TUNL_ALLDONE;
                }
            }
        }
        // Fewer than TUNER_LOCK_FRAMES green frames so far: TUNL_NONE.
    } else {
        // Already locked (free modes, still green): the v1.3 UI left the
        // status untouched there, which keeps showing "in tune".
        out->state = TUNL_INTUNE;
    }
}
