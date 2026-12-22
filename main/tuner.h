// tuner.h - shared types/constants for TUNER. Pure C header: no IDF/LVGL
// includes so [PURE] modules compile on host.
// Pitch detection (v1.4) runs two paths through one algorithm: the main
// 16 kHz scan (TUNER_PITCH_FMIN..TUNER_PITCH_FMAX) over the newest
// TUNER_PITCH_FRAME samples, and - when that comes back empty, below
// TUNER_PITCH_LOW_SPLIT, flagged as a scan-edge artefact (far-period
// support check), or rejected just BELOW its floor - a decimated low/bass
// scan (TUNER_PITCH_FMIN_LOW..TUNER_PITCH_FMAX_LOW) over a
// TUNER_PITCH_LOW_WINDOW history. Estimates rejected ABOVE the ceiling
// keep v1.3's empty readout. See tuner_pitch_detect().
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// ---- pitch capture (tuner_pitch.c, pure) ----
#define TUNER_PITCH_FRAME 1024          // samples per detection frame
#define TUNER_PITCH_SR 16000u           // capture rate
#define TUNER_PITCH_FMIN 70.0f          // below low guitar E2 (82.4 Hz)
#define TUNER_PITCH_FMAX 1000.0f        // above violin E5 (659 Hz)
#define TUNER_IN_TUNE_CENTS 5.0f        // green-zone width (+/-)
#define TUNER_LOCK_FRAMES 8             // consecutive in-tune frames for LOCK

// Low-pitch path (v1.4): bass notes (E1 41 Hz, 5-string B0 31 Hz) sit below
// the main scan's 70 Hz floor. The low path runs the same detector on the
// whole window decimated by TUNER_PITCH_LOW_DECIM (adjacent-pair average),
// Hann-windowed with lag-normalized correlations, over the bass range at
// sr/DECIM. It runs only on a trigger: the main path is unvoiced, reports
// below the split, fails the far-period support check, or is rejected just
// BELOW its floor (a rejection ABOVE the ceiling keeps the empty readout).
// Its divisor recheck reaches below the bass floor, so an aliased mid/high
// note is vetoed (returns empty) instead of hijacking the readout.
#define TUNER_PITCH_LOW_WINDOW 1536    // samples handed to the detector (96 ms)
#define TUNER_PITCH_FMIN_LOW   30.0f   // low-path floor (5-string bass B0 = 30.87 Hz)
#define TUNER_PITCH_FMAX_LOW   170.0f  // low-path ceiling
#define TUNER_PITCH_LOW_SPLIT  170.0f  // main-path results below this are re-checked
#define TUNER_PITCH_LOW_DECIM  2

typedef struct { float hz; float conf; } tuner_pitch_result_t;

// A4 reference calibration range (Hz). Historical / non-440 ensembles.
#define TUNER_A4_MIN 415u
#define TUNER_A4_MAX 466u
#define TUNER_A4_DEF 440u

// Exponential smoothing for the needle display: prev blended toward x by
// factor a (0..1). Pure, host-testable.
static inline float tuner_ema(float prev, float x, float a) {
    return prev + a * (x - prev);
}
