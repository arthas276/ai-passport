// ear_store.h - NVS persistence for EAR BUDDY progress.
#pragma once
#include "ear_game.h"

// Persisted progress. Levels clamp per mode (INTERVAL/CHORD 1..5 since
// v1.9, the other leveled modes 1..3), vol to 0..100 (PRD 7).
typedef struct {
    uint32_t xp;      // cumulative XP
    uint8_t ilvl;     // INTERVAL level 1..5 (v1.9)
    uint8_t clvl;     // CHORD level 1..5 (v1.9)
    uint8_t slvl;     // SING level 1..3
    uint8_t dlvl;     // DICTATION level 1..3 (v1.4)
    uint8_t rlvl;     // RHYTHM level 1..3 (v1.8, key "rl")
    uint8_t vlvl;     // SIGHTSING level 1..3 (v1.8, key "vl")
    uint8_t vol;      // volume 0..100
    uint32_t answered;   // lifetime correct quiz answers (v1.2)
    uint32_t sing_pass;  // lifetime sing passes (v1.2)
    uint32_t duets;      // lifetime duets performed (v1.3, key "du")
    uint32_t melodies;   // lifetime melodies with every note OK (v1.4, key
                         // "mel"; partial credit earns XP but not this)
    uint8_t best_combo;  // lifetime best combo (v1.2)
    uint32_t treats;      // treat bank (v2.1, key "tr"; +1 per perfect quiz
                         // run, cap 9, spent on the PLAY screen)
    uint32_t kind_miss[EAR_KIND_COUNT];  // wrong answers per kind (v1.8,
                         // blob "km"; biases question draws to weaknesses)
    uint8_t sclvl;   // SCALE level 1..3 (v2.2, key "scl")
    uint8_t cdlvl;   // CADENCE level 1..3 (v2.2, key "cdl")
    // Solo quiz accuracy per mode (v2.2, blob "pa"): [mode][0] = answered,
    // [mode][1] = correct. The SING row stays zero.
    uint32_t acc[EAR_MODE_COUNT][2];
} ear_save_t;

// Load progress; on any failure fills defaults (new pet). Never fails hard.
void ear_store_load(ear_save_t *out);

// Persist. Returns ESP_OK or the NVS error (logged by caller; non-fatal).
void ear_store_save(const ear_save_t *s);
