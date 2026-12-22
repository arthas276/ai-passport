// tuner_synth.h - reference-tone phase stepping for TUNER (PURE C, static
// inline, modelled on tuner_idle.h so the constants are host-testable; no
// IDF/FreeRTOS includes). The note player in tuner_audio.c runs a 32-bit
// phase accumulator through these helpers. v1.3 stepped a 1024-level
// accumulator with a truncated per-sample step instead, which left the low
// reference tones badly out of tune (B0 sounded 15.6 Hz instead of
// 30.87 Hz, E1 31.25 Hz instead of 41.2 Hz, E2 about 92 cents flat) and
// even the E5/A5 lock cue a few cents low. With the full 2^32 phase range
// the pitch error of every MIDI note is a fraction of a cent; the 1024-entry
// triangle table limits harmonic distortion only.
#pragma once

#include <math.h>
#include <stdint.h>

#include "tuner.h"

// Per-sample phase increment for a tone of hz Hz on the 32-bit accumulator
// (phase units: 1/2^32 of a cycle), rounded to nearest. Returns 0 for
// hz <= 0 or non-finite input (silence); saturates instead of wrapping for
// absurdly high hz (unreachable for real notes).
static inline uint32_t tuner_synth_step(float hz) {
    if (!isfinite(hz) || hz <= 0.0f) return 0;
    double steps = (double)hz * 4294967296.0 / (double)TUNER_PITCH_SR;
    if (steps >= 4294967295.0) return 4294967295u;
    return (uint32_t)(steps + 0.5);
}

// Wave-table row for the current phase: the top 10 bits of the accumulator
// address the 1024-entry triangle table. Table resolution limits harmonic
// distortion only - frequency accuracy comes from the whole 32-bit phase.
static inline int tuner_synth_index(uint32_t phase) {
    return (int)((phase >> 22) & 1023u);
}
