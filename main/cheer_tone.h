// cheer_tone.h - Q15 integer wavetable synth, ported from ear_tone.c. PURE C.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cheer.h"

#define CHEER_TONE_SR 16000

// v1.3 growth-scale chimes: root note and note set for a growth stage.
// PURE so host tests can pin monotonicity and bounds.
uint8_t cheer_chime_root(int stage);
int cheer_chime_notes(int stage, bool fanfare, uint8_t *out, int cap);

// v1.4 glow-up run: 6 rising notes [r+4, r+6, r+8, r+11, r+13, r+16]
// with r = cheer_chime_root(stage) (a rising scale, distinct from the
// arpeggio fanfare, same r+16 top note; all <= MIDI 96 for every stage).
// Returns 0 when out is NULL or cap < 6.
int cheer_chime_glow_notes(int stage, uint8_t *out, int cap);

typedef struct {
    uint32_t phase;      // 1.31 phase accumulator
    uint32_t step;       // phase increment per sample
    int32_t gain;        // Q15 target level * amp
    int32_t env;         // Q15 envelope (attack/decay/release)
    int32_t decay;       // Q15 per-sample decay factor
    int32_t atk_step;
    int32_t rel_step;
    uint32_t t;          // samples rendered
    uint32_t total;      // note length in samples
} cheer_tone_voice_t;

void cheer_tone_start(cheer_tone_voice_t *v, float hz, float amp,
                      uint32_t total_samples);
void cheer_tone_render(cheer_tone_voice_t *v, int16_t *out, int n);
void cheer_tone_mix(int16_t *dst, const int16_t *src, int n);
float cheer_tone_freq(uint8_t midi);
