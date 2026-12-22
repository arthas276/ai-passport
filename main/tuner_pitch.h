// tuner_pitch.h - full-range pitch detection for TUNER. PURE C.
#pragma once
#include "tuner.h"

// Detect F0 of one buffer (n >= TUNER_PITCH_FRAME @ TUNER_PITCH_SR).
// v1.4: the main path scans only the newest TUNER_PITCH_FRAME samples over
// TUNER_PITCH_FMIN..TUNER_PITCH_FMAX; when it is unvoiced, reports below
// TUNER_PITCH_LOW_SPLIT, its winning lag fails the far-period support
// check (lag_min shoulder of a much lower fundamental), or it is rejected
// just BELOW its floor, the whole window is decimated by
// TUNER_PITCH_LOW_DECIM and re-scanned - windowed (Hann), lag-normalized -
// over the bass range TUNER_PITCH_FMIN_LOW..TUNER_PITCH_FMAX_LOW (at most
// the newest TUNER_PITCH_LOW_WINDOW samples take part). Estimates rejected
// ABOVE the ceiling keep the v1.3 empty readout. The bass path's divisor
// recheck reaches below its own floor, so a mid/high note aliased onto one
// of its period multiples is vetoed (empty) instead of hijacking the
// readout. Pick rule: the low result
// wins when it is valid and the main path is empty, or the main path
// landed well above it (a harmonic), or the two agree within 3% (then the
// windowed bass scan is the more precise one).
// Returns hz (0 when unvoiced/uncertain) + confidence of the chosen path.
tuner_pitch_result_t tuner_pitch_detect(const int16_t *pcm, int n);
// Median of the last three raw detections (display/judgement smoothing).
float tuner_pitch_median3(float a, float b, float c);
// Cents deviation between two frequencies.
float tuner_pitch_cents(float f0, float target_hz);
// Nearest MIDI note (1..127) for a frequency.
int16_t tuner_note_from_hz(float hz);
// Cents deviation from the NEAREST semitone; *midi receives that note
// (-1 when hz <= 0).
float tuner_note_cents(float hz, int16_t *midi);
// Note name "E2".."B5" style for any MIDI 21..108 (static storage).
const char *tuner_note_name(int16_t midi);
// Equal-tempered frequency of a MIDI note.
float tuner_note_freq(int16_t midi);
// A4 reference calibration (clamped to TUNER_A4_MIN..MAX, default 440).
// Affects note naming and note frequencies; cents between two notes are
// unchanged (a uniform log-domain shift).
void tuner_pitch_set_a4(uint16_t a4_hz);
uint16_t tuner_pitch_a4(void);
