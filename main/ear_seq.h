// ear_seq.h - SCALE / CADENCE playback plans (v2.2, PRD 3.1). PURE C.
// Host-testable: no IDF/LVGL includes; the audio worker just renders the
// steps this module lays out.
#pragma once
#include <stdint.h>
#include "ear_game.h"

// Longest playback plan: the widest scale run is 8 notes (7 tones + octave).
#define EAR_SEQ_MAX_STEPS 8u

// One playback step: 1..4 notes played together (a scale note is 1, a
// cadence chord is 3).
typedef struct {
    uint8_t n;
    uint8_t midi[4];
} ear_seq_step_t;

// Answer-kind category (v2.2): review distractors and playback routing
// branch on this instead of the old semis == 0xFF chord marker.
typedef enum {
    EAR_CAT_INTERVAL = 0, EAR_CAT_CHORD, EAR_CAT_SCALE, EAR_CAT_CADENCE
} ear_kind_cat_t;
ear_kind_cat_t ear_kind_cat(ear_kind_t k);

// Playback plan for a SCALE / CADENCE question. Returns the step count
// (0 for every other kind; out must hold EAR_SEQ_MAX_STEPS). dir reverses
// a scale run (EAR_DIR_DOWN = high octave down to the root; cadences ignore
// it). level picks the progression length (1..3, else 2 - review passes 2).
uint8_t ear_seq_build(ear_kind_t kind, uint8_t root, ear_dir_t dir, uint8_t level,
                      ear_seq_step_t *out);

// Per-step length and the gap after each step except the last. Non-sequence
// kinds report the scale timing (callers only use this after a non-zero
// ear_seq_build).
void ear_seq_timing(ear_kind_t kind, uint16_t *step_ms, uint16_t *gap_ms);
#define EAR_SEQ_SCALE_NOTE_MS 300u
#define EAR_SEQ_SCALE_GAP_MS  60u
#define EAR_SEQ_CAD_CHORD_MS  420u
#define EAR_SEQ_CAD_GAP_MS    90u
