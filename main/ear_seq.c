// ear_seq.c - SCALE / CADENCE playback plans (v2.2, PRD 3.1). PURE C.
// Host-testable: no IDF/LVGL includes (AGENTS rule: testable logic decoupled).
#include "ear_seq.h"

ear_kind_cat_t ear_kind_cat(ear_kind_t k) {
    if (k >= EAR_KIND_SCL_MAJ && k <= EAR_KIND_SCL_BLUES) return EAR_CAT_SCALE;
    if (k >= EAR_KIND_CAD_AUTH && k < EAR_KIND_COUNT) return EAR_CAT_CADENCE;
    if (k >= EAR_KIND_COUNT) return EAR_CAT_INTERVAL;   // defensive
    // Frozen 0..17 kinds: chord kinds carry tone offsets (len > 0),
    // intervals carry a semitone span only.
    return (EAR_KINDS[k].len > 0) ? EAR_CAT_CHORD : EAR_CAT_INTERVAL;
}

// Ascending scale pitch offsets above the root, octave repeat (+12) closing
// every ascent. EAR_DIR_DOWN plays the same list in reverse. Six scales per
// the v2.2 table (PRD 3.1); row = kind - EAR_KIND_SCL_MAJ.
static const uint8_t SCL_OFF[6][8] = {
    {0, 2, 4, 5, 7, 9, 11, 12},   // major
    {0, 2, 3, 5, 7, 8, 10, 12},   // natural minor
    {0, 2, 3, 5, 7, 8, 11, 12},   // harmonic minor
    {0, 2, 4, 7, 9, 12},          // major pentatonic
    {0, 3, 5, 7, 10, 12},         // minor pentatonic
    {0, 3, 5, 6, 7, 10, 12},      // blues
};
static const uint8_t SCL_N[6] = {8, 8, 8, 6, 6, 7};

// Chord progression per cadence kind and level as degree codes
// (1=I 2=ii 3=iii 4=IV 5=V 6=vi). The last two chords are the cadence's
// definition: AUTH V-I, PLAG IV-I, HALF IV-V, DECEP V-vi at every level.
// Unused trailing slots of a progression stay 0 (rows hold 3/4/5 chords).
static const uint8_t CAD_PROG[4][3][5] = {
    // EAR_KIND_CAD_AUTH (V-I)
    {{1, 5, 1}, {1, 4, 5, 1}, {1, 6, 4, 5, 1}},
    // EAR_KIND_CAD_PLAG (IV-I)
    {{1, 4, 1}, {1, 6, 4, 1}, {1, 6, 2, 4, 1}},
    // EAR_KIND_CAD_HALF (IV-V)
    {{1, 4, 5}, {1, 6, 4, 5}, {1, 6, 2, 4, 5}},
    // EAR_KIND_CAD_DECEP (V-vi)
    {{1, 5, 6}, {1, 4, 5, 6}, {1, 4, 1, 5, 6}},
};
static const uint8_t CAD_PROG_N[3] = {3, 4, 5};

// Root offset of each degree above the tonic (major scale) and its third
// (I/IV/V major triads, ii/iii/vi minor triads); the fifth is always +7.
static const uint8_t DEG_OFF[6] = {0, 2, 4, 5, 7, 9};
static const uint8_t DEG_THIRD[6] = {4, 3, 3, 4, 4, 3};

// One triad step: degree code 1..6 voiced on the tonic root.
static ear_seq_step_t cad_chord(uint8_t root, uint8_t deg) {
    ear_seq_step_t st;
    st.n = 3;
    st.midi[0] = (uint8_t)(root + DEG_OFF[deg - 1]);
    st.midi[1] = (uint8_t)(root + DEG_OFF[deg - 1] + DEG_THIRD[deg - 1]);
    st.midi[2] = (uint8_t)(root + DEG_OFF[deg - 1] + 7);
    return st;
}

uint8_t ear_seq_build(ear_kind_t kind, uint8_t root, ear_dir_t dir, uint8_t level,
                      ear_seq_step_t *out) {
    ear_kind_cat_t cat = ear_kind_cat(kind);
    if (cat == EAR_CAT_SCALE) {
        uint8_t row = (uint8_t)(kind - EAR_KIND_SCL_MAJ);
        uint8_t n = SCL_N[row];
        for (uint8_t i = 0; i < n; i++) {
            uint8_t j = (dir == EAR_DIR_DOWN) ? (uint8_t)(n - 1u - i) : i;
            out[i].n = 1;
            out[i].midi[0] = (uint8_t)(root + SCL_OFF[row][j]);
        }
        return n;
    }
    if (cat == EAR_CAT_CADENCE) {
        if (level < 1u || level > 3u) level = 2u;   // review plays level 2
        uint8_t row = (uint8_t)(kind - EAR_KIND_CAD_AUTH);
        const uint8_t *prog = CAD_PROG[row][level - 1u];
        uint8_t n = CAD_PROG_N[level - 1u];
        for (uint8_t i = 0; i < n; i++) out[i] = cad_chord(root, prog[i]);
        return n;
    }
    return 0;   // intervals and chords keep ear_audio_play_question
}

void ear_seq_timing(ear_kind_t kind, uint16_t *step_ms, uint16_t *gap_ms) {
    if (ear_kind_cat(kind) == EAR_CAT_CADENCE) {
        *step_ms = EAR_SEQ_CAD_CHORD_MS;
        *gap_ms = EAR_SEQ_CAD_GAP_MS;
    } else {
        *step_ms = EAR_SEQ_SCALE_NOTE_MS;
        *gap_ms = EAR_SEQ_SCALE_GAP_MS;
    }
}
