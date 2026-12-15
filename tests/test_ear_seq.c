// Host test for the v2.2 sequence builder: scale runs, cadence progressions,
// category mapping, timings. PURE C, no IDF/LVGL.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ear_game.h"
#include "ear_seq.h"

// Ascending scale tone sets per the v2.2 table, octave top included.
static const uint8_t SCL_MAJ[8] = {0, 2, 4, 5, 7, 9, 11, 12};
static const uint8_t SCL_MIN[8] = {0, 2, 3, 5, 7, 8, 10, 12};
static const uint8_t SCL_HARM[8] = {0, 2, 3, 5, 7, 8, 11, 12};
static const uint8_t SCL_PMAJ[6] = {0, 2, 4, 7, 9, 12};
static const uint8_t SCL_PMIN[6] = {0, 3, 5, 7, 10, 12};
static const uint8_t SCL_BLUES[7] = {0, 3, 5, 6, 7, 10, 12};

// Compare a built run note-by-note against ascending offsets from root.
static void expect_run(ear_kind_t k, uint8_t root, const uint8_t *off,
                       uint8_t n) {
    ear_seq_step_t steps[EAR_SEQ_MAX_STEPS];
    uint8_t got = ear_seq_build(k, root, EAR_DIR_UP, 1, steps);
    assert(got == n && got <= EAR_SEQ_MAX_STEPS);
    for (uint8_t i = 0; i < n; i++) {
        assert(steps[i].n == 1);
        assert(steps[i].midi[0] == (uint8_t)(root + off[i]));
    }
}

// DOWN plays the same list in reverse: high octave down to the root.
static void expect_run_down(ear_kind_t k, uint8_t root, const uint8_t *off,
                            uint8_t n) {
    ear_seq_step_t steps[EAR_SEQ_MAX_STEPS];
    uint8_t got = ear_seq_build(k, root, EAR_DIR_DOWN, 2, steps);
    assert(got == n && got <= EAR_SEQ_MAX_STEPS);
    for (uint8_t i = 0; i < n; i++) {
        assert(steps[i].n == 1);
        assert(steps[i].midi[0] == (uint8_t)(root + off[n - 1u - i]));
    }
}

// Triad step expectation: degree root + its third + fifth above the tonic.
static void expect_chord(const ear_seq_step_t *st, uint8_t root,
                         uint8_t deg, const uint8_t *deg_off,
                         const uint8_t *deg_third) {
    assert(st->n == 3);
    assert(st->midi[0] == (uint8_t)(root + deg_off[deg]));
    assert(st->midi[1] == (uint8_t)(root + deg_off[deg] + deg_third[deg]));
    assert(st->midi[2] == (uint8_t)(root + deg_off[deg] + 7));
}

static bool same_steps(const ear_seq_step_t *a, const ear_seq_step_t *b) {
    if (a->n != b->n) return false;
    return memcmp(a->midi, b->midi, sizeof(a->midi)) == 0;
}

int main(void)
{
    assert(EAR_SEQ_MAX_STEPS == 8u);

    // ---- category mapping covers every kind ----
    static const ear_kind_t INTERVALS[] = {
        EAR_KIND_MIN2, EAR_KIND_MAJ2, EAR_KIND_MIN3, EAR_KIND_MAJ3,
        EAR_KIND_P4, EAR_KIND_P5, EAR_KIND_MIN6, EAR_KIND_MAJ6,
        EAR_KIND_MIN7I, EAR_KIND_MAJ7I, EAR_KIND_OCT,
    };
    static const ear_kind_t CHORDS[] = {
        EAR_KIND_DIM, EAR_KIND_MIN, EAR_KIND_MAJ, EAR_KIND_AUG,
        EAR_KIND_MAJ7, EAR_KIND_DOM7, EAR_KIND_MIN7C,
    };
    static const ear_kind_t SCALES[] = {
        EAR_KIND_SCL_MAJ, EAR_KIND_SCL_MIN, EAR_KIND_SCL_HARM,
        EAR_KIND_SCL_PMAJ, EAR_KIND_SCL_PMIN, EAR_KIND_SCL_BLUES,
    };
    static const ear_kind_t CADS[] = {
        EAR_KIND_CAD_AUTH, EAR_KIND_CAD_PLAG, EAR_KIND_CAD_HALF,
        EAR_KIND_CAD_DECEP,
    };
    for (size_t i = 0; i < sizeof(INTERVALS) / sizeof(INTERVALS[0]); i++)
        assert(ear_kind_cat(INTERVALS[i]) == EAR_CAT_INTERVAL);
    for (size_t i = 0; i < sizeof(CHORDS) / sizeof(CHORDS[0]); i++)
        assert(ear_kind_cat(CHORDS[i]) == EAR_CAT_CHORD);
    for (size_t i = 0; i < sizeof(SCALES) / sizeof(SCALES[0]); i++)
        assert(ear_kind_cat(SCALES[i]) == EAR_CAT_SCALE);
    for (size_t i = 0; i < sizeof(CADS) / sizeof(CADS[0]); i++)
        assert(ear_kind_cat(CADS[i]) == EAR_CAT_CADENCE);

    // ---- six ascending scale runs, note lists exactly as designed ----
    expect_run(EAR_KIND_SCL_MAJ, 60, SCL_MAJ, 8);
    expect_run(EAR_KIND_SCL_MIN, 61, SCL_MIN, 8);
    expect_run(EAR_KIND_SCL_HARM, 62, SCL_HARM, 8);
    expect_run(EAR_KIND_SCL_PMAJ, 63, SCL_PMAJ, 6);
    expect_run(EAR_KIND_SCL_PMIN, 64, SCL_PMIN, 6);
    expect_run(EAR_KIND_SCL_BLUES, 65, SCL_BLUES, 7);
    // ...and the descending form is the same list in reverse.
    expect_run_down(EAR_KIND_SCL_MAJ, 66, SCL_MAJ, 8);
    expect_run_down(EAR_KIND_SCL_MIN, 67, SCL_MIN, 8);
    expect_run_down(EAR_KIND_SCL_HARM, 68, SCL_HARM, 8);
    expect_run_down(EAR_KIND_SCL_PMAJ, 69, SCL_PMAJ, 6);
    expect_run_down(EAR_KIND_SCL_PMIN, 60, SCL_PMIN, 6);
    expect_run_down(EAR_KIND_SCL_BLUES, 61, SCL_BLUES, 7);

    // Intervals and chords keep ear_audio_play_question: no plan at all.
    ear_seq_step_t steps[EAR_SEQ_MAX_STEPS];
    assert(ear_seq_build(EAR_KIND_MIN3, 60, EAR_DIR_UP, 1, steps) == 0);
    assert(ear_seq_build(EAR_KIND_MAJ, 60, EAR_DIR_UP, 1, steps) == 0);
    assert(ear_seq_build(EAR_KIND_OCT, 60, EAR_DIR_HARM, 1, steps) == 0);
    assert(ear_seq_build(EAR_KIND_MIN7C, 60, EAR_DIR_UP, 1, steps) == 0);

    // ---- the twelve progressions, spelled out per the v2.2 table ----
    // Degree codes 0..5 = I ii iii IV V vi; 0xFF = unused slot.
    static const uint8_t DEG_OFF[6] = {0, 2, 4, 5, 7, 9};
    static const uint8_t DEG_THIRD[6] = {4, 3, 3, 4, 4, 3};
    static const uint8_t PROG[4][3][5] = {
        // AUTH (V-I): I V I | I IV V I | I vi IV V I
        {{0, 4, 0, 0xFF, 0xFF}, {0, 3, 4, 0, 0xFF}, {0, 5, 3, 4, 0}},
        // PLAG (IV-I): I IV I | I vi IV I | I vi ii IV I
        {{0, 3, 0, 0xFF, 0xFF}, {0, 5, 3, 0, 0xFF}, {0, 5, 1, 3, 0}},
        // HALF (IV-V): I IV V | I vi IV V | I vi ii IV V
        {{0, 3, 4, 0xFF, 0xFF}, {0, 5, 3, 4, 0xFF}, {0, 5, 1, 3, 4}},
        // DECEP (V-vi): I V vi | I IV V vi | I IV I V vi
        {{0, 4, 5, 0xFF, 0xFF}, {0, 3, 4, 5, 0xFF}, {0, 3, 0, 4, 5}},
    };
    static const uint8_t PROG_N[3] = {3, 4, 5};
    // The cadence definition = its final two chords (same at every level).
    static const uint8_t DEFIN[4][2] = {
        {4, 0},   // AUTH: V-I
        {3, 0},   // PLAG: IV-I
        {3, 4},   // HALF: IV-V
        {4, 5},   // DECEP: V-vi
    };
    ear_seq_step_t all[4][3][EAR_SEQ_MAX_STEPS];
    for (int k = 0; k < 4; k++) {
        for (int lvl = 1; lvl <= 3; lvl++) {
            uint8_t n = ear_seq_build(CADS[k], 60, EAR_DIR_UP, (uint8_t)lvl,
                                      all[k][lvl - 1]);
            assert(n == PROG_N[lvl - 1] && n <= EAR_SEQ_MAX_STEPS);
            for (uint8_t i = 0; i < n; i++) {
                uint8_t deg = PROG[k][lvl - 1][i];
                expect_chord(&all[k][lvl - 1][i], 60, deg, DEG_OFF, DEG_THIRD);
            }
            // opens on I ...
            expect_chord(&all[k][lvl - 1][0], 60, 0, DEG_OFF, DEG_THIRD);
            // ... and closes on the defining pair.
            expect_chord(&all[k][lvl - 1][n - 2], 60, DEFIN[k][0], DEG_OFF,
                         DEG_THIRD);
            expect_chord(&all[k][lvl - 1][n - 1], 60, DEFIN[k][1], DEG_OFF,
                         DEG_THIRD);
        }
    }
    // No progression ends with another cadence kind's definition (the final
    // two chords identify the answer).
    for (int a = 0; a < 4; a++) {
        for (int b = a + 1; b < 4; b++) {
            for (int lvl = 1; lvl <= 3; lvl++) {
                uint8_t n = PROG_N[lvl - 1];
                const ear_seq_step_t *ta = &all[a][lvl - 1][n - 2];
                const ear_seq_step_t *tb = &all[b][lvl - 1][n - 2];
                bool same_tail = same_steps(ta, tb) &&
                                 same_steps(ta + 1, tb + 1);
                assert(!same_tail);
            }
        }
    }

    // level outside 1..3 plays the level-2 progression (review passes 2).
    for (int k = 0; k < 4; k++) {
        ear_seq_step_t l2[EAR_SEQ_MAX_STEPS], l0[EAR_SEQ_MAX_STEPS],
            l4[EAR_SEQ_MAX_STEPS], l200[EAR_SEQ_MAX_STEPS];
        uint8_t n2 = ear_seq_build(CADS[k], 64, EAR_DIR_UP, 2, l2);
        uint8_t n0 = ear_seq_build(CADS[k], 64, EAR_DIR_UP, 0, l0);
        uint8_t n4 = ear_seq_build(CADS[k], 64, EAR_DIR_UP, 4, l4);
        uint8_t n200 = ear_seq_build(CADS[k], 64, EAR_DIR_UP, 200, l200);
        assert(n2 == 4 && n0 == n2 && n4 == n2 && n200 == n2);
        for (uint8_t i = 0; i < n2; i++) {
            assert(same_steps(&l0[i], &l2[i]));
            assert(same_steps(&l4[i], &l2[i]));
            assert(same_steps(&l200[i], &l2[i]));
        }
    }

    // ---- every sequence kind keeps every MIDI note in 60..86 ----
    for (int k = EAR_KIND_SCL_MAJ; k < EAR_KIND_COUNT; k++) {
        for (int root = 60; root <= 69; root++) {
            for (int lvl = 0; lvl <= 4; lvl++) {   // 0 and 4 exercise the clamp
                for (int d = 0; d < (int)EAR_DIR_HARM; d++) {
                    ear_seq_step_t st[EAR_SEQ_MAX_STEPS];
                    uint8_t n = ear_seq_build((ear_kind_t)k, (uint8_t)root,
                                              (ear_dir_t)d, (uint8_t)lvl, st);
                    assert(n >= 1 && n <= EAR_SEQ_MAX_STEPS);
                    for (uint8_t i = 0; i < n; i++) {
                        assert(st[i].n >= 1 && st[i].n <= 4);
                        for (uint8_t j = 0; j < st[i].n; j++) {
                            assert(st[i].midi[j] >= 60);
                            assert(st[i].midi[j] <= 86);
                        }
                    }
                }
            }
        }
    }

    // ---- timings ----
    assert(EAR_SEQ_SCALE_NOTE_MS == 300u && EAR_SEQ_SCALE_GAP_MS == 60u);
    assert(EAR_SEQ_CAD_CHORD_MS == 420u && EAR_SEQ_CAD_GAP_MS == 90u);
    uint16_t ms = 0, gap = 0;
    ear_seq_timing(EAR_KIND_SCL_MAJ, &ms, &gap);
    assert(ms == 300 && gap == 60);
    ear_seq_timing(EAR_KIND_SCL_BLUES, &ms, &gap);
    assert(ms == 300 && gap == 60);
    ear_seq_timing(EAR_KIND_CAD_AUTH, &ms, &gap);
    assert(ms == 420 && gap == 90);
    ear_seq_timing(EAR_KIND_CAD_DECEP, &ms, &gap);
    assert(ms == 420 && gap == 90);

    printf("seq: scales + progressions + categories + timing ok\n");
    return 0;
}
