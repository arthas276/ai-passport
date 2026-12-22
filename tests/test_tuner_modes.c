// Host tests for tuner modes: tables, cycling, string stepping, range.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "tuner.h"
#include "tuner_modes.h"
#include "tuner_settings.h"
#include "tuner_strings.h"

int main(void)
{
    // Mode set and cycle order (names are the generated Chinese labels).
    // The first five indices are the persisted "md" values and must not move;
    // the v1.4 instruments are appended after VOICE.
    assert(TUNER_MODE_CHROMATIC == 0);
    assert(TUNER_MODE_GUITAR == 1);
    assert(TUNER_MODE_UKULELE == 2);
    assert(TUNER_MODE_VIOLIN == 3);
    assert(TUNER_MODE_VOICE == 4);
    assert(TUNER_MODE_COUNT == 10);
    static const char *NAMES[TUNER_MODE_COUNT] = {
        STR_MODE_CHROMATIC, STR_MODE_GUITAR, STR_MODE_UKULELE,
        STR_MODE_VIOLIN, STR_MODE_VOICE, STR_MODE_BASS,
        STR_MODE_BASS5, STR_MODE_CELLO, STR_MODE_VIOLA, STR_MODE_BANJO,
    };
    for (int m = 0; m < TUNER_MODE_COUNT; m++) {
        assert(strcmp(tuner_mode_name((tuner_mode_t)m), NAMES[m]) == 0);
    }
    assert(strcmp(tuner_mode_name((tuner_mode_t)TUNER_MODE_COUNT), "?") == 0);
    assert(tuner_mode_next(TUNER_MODE_CHROMATIC) == TUNER_MODE_GUITAR);
    assert(tuner_mode_next(TUNER_MODE_GUITAR) == TUNER_MODE_UKULELE);
    assert(tuner_mode_next(TUNER_MODE_VOICE) == TUNER_MODE_BASS);
    assert(tuner_mode_next(TUNER_MODE_BANJO) == TUNER_MODE_CHROMATIC);
    // Cycling from any mode visits every mode exactly once, then wraps.
    for (int start = 0; start < TUNER_MODE_COUNT; start++) {
        tuner_mode_t m = (tuner_mode_t)start;
        for (int i = 0; i < TUNER_MODE_COUNT; i++) {
            assert((int)m == (start + i) % TUNER_MODE_COUNT);
            m = tuner_mode_next(m);
        }
        assert((int)m == start);   // full wrap back to the start
    }
    printf("modes: set + cycle ok\n");

    // String counts: free modes have none.
    assert(tuner_mode_string_count(TUNER_MODE_CHROMATIC) == 0);
    assert(tuner_mode_string_count(TUNER_MODE_VOICE) == 0);
    assert(tuner_mode_string_count(TUNER_MODE_GUITAR) == 6);
    assert(tuner_mode_string_count(TUNER_MODE_UKULELE) == 4);
    assert(tuner_mode_string_count(TUNER_MODE_VIOLIN) == 4);
    assert(tuner_mode_string_count(TUNER_MODE_BASS) == 4);
    assert(tuner_mode_string_count(TUNER_MODE_BASS5) == 5);
    assert(tuner_mode_string_count(TUNER_MODE_CELLO) == 4);
    assert(tuner_mode_string_count(TUNER_MODE_VIOLA) == 4);
    assert(tuner_mode_string_count(TUNER_MODE_BANJO) == 5);
    printf("modes: counts ok\n");

    // Tunings: guitar E2..E4, ukulele reentrant G4 first, violin G3..E5;
    // v1.4 adds bass E1..G2, 5-string B0..G2, cello C2..A3, viola C3..A4
    // and banjo D3..G4.
    static const int16_t GUITAR[] = { 40, 45, 50, 55, 59, 64 };
    static const int16_t UKULELE[] = { 69, 60, 64, 69 };
    static const int16_t VIOLIN[] = { 55, 62, 69, 76 };
    static const int16_t BASS[] = { 28, 33, 38, 43 };
    static const int16_t BASS5[] = { 23, 28, 33, 38, 43 };
    static const int16_t CELLO[] = { 36, 43, 50, 57 };
    static const int16_t VIOLA[] = { 48, 55, 62, 69 };
    static const int16_t BANJO[] = { 50, 55, 59, 62, 67 };
    for (int i = 0; i < 6; i++) {
        assert(tuner_mode_string_midi(TUNER_MODE_GUITAR, i) == GUITAR[i]);
    }
    for (int i = 0; i < 4; i++) {
        assert(tuner_mode_string_midi(TUNER_MODE_UKULELE, i) == UKULELE[i]);
        assert(tuner_mode_string_midi(TUNER_MODE_VIOLIN, i) == VIOLIN[i]);
        assert(tuner_mode_string_midi(TUNER_MODE_BASS, i) == BASS[i]);
        assert(tuner_mode_string_midi(TUNER_MODE_CELLO, i) == CELLO[i]);
        assert(tuner_mode_string_midi(TUNER_MODE_VIOLA, i) == VIOLA[i]);
    }
    for (int i = 0; i < 5; i++) {
        assert(tuner_mode_string_midi(TUNER_MODE_BASS5, i) == BASS5[i]);
        assert(tuner_mode_string_midi(TUNER_MODE_BANJO, i) == BANJO[i]);
    }
    assert(tuner_mode_string_midi(TUNER_MODE_GUITAR, -1) == -1);
    assert(tuner_mode_string_midi(TUNER_MODE_GUITAR, 6) == -1);
    assert(tuner_mode_string_midi(TUNER_MODE_BASS5, -1) == -1);
    assert(tuner_mode_string_midi(TUNER_MODE_BASS5, 5) == -1);
    assert(tuner_mode_string_midi(TUNER_MODE_CHROMATIC, 0) == -1);
    printf("modes: tunings ok\n");

    // String stepper: step/advance wrap and clear the locked flag.
    tuner_strings_t s;
    tuner_strings_reset(&s);
    assert(s.index == 0 && !s.locked);
    s.locked = true;
    tuner_strings_step(&s, TUNER_MODE_GUITAR, 1);
    assert(s.index == 1 && !s.locked);
    tuner_strings_step(&s, TUNER_MODE_GUITAR, -2);   // 1-2 -> wraps to 5
    assert(s.index == 5);
    tuner_strings_step(&s, TUNER_MODE_GUITAR, 1);    // 5+1 -> 0
    assert(s.index == 0);
    tuner_strings_advance(&s, TUNER_MODE_GUITAR);
    assert(s.index == 1);
    s.index = 5;
    tuner_strings_advance(&s, TUNER_MODE_GUITAR);
    assert(s.index == 0);
    tuner_strings_step(&s, TUNER_MODE_CHROMATIC, 1);
    assert(s.index == 0);
    printf("modes: strings stepper ok\n");

    // String progress mask: advance marks the string left behind, manual
    // stepping keeps it, reset clears, all_done needs every bit.
    tuner_strings_reset(&s);
    assert(s.done_mask == 0);
    assert(!tuner_strings_all_done(&s, TUNER_MODE_GUITAR));
    tuner_strings_advance(&s, TUNER_MODE_GUITAR);
    assert(s.done_mask == 0x01 && s.index == 1);
    tuner_strings_step(&s, TUNER_MODE_GUITAR, 1);
    assert(s.done_mask == 0x01);                  // step keeps done bits
    tuner_strings_reset(&s);
    for (int i = 0; i < 6; i++) tuner_strings_advance(&s, TUNER_MODE_GUITAR);
    assert(s.done_mask == 0x3F);
    assert(tuner_strings_all_done(&s, TUNER_MODE_GUITAR));
    tuner_strings_step(&s, TUNER_MODE_GUITAR, 1);
    assert(tuner_strings_all_done(&s, TUNER_MODE_GUITAR));
    tuner_strings_reset(&s);
    for (int i = 0; i < 3; i++) tuner_strings_advance(&s, TUNER_MODE_UKULELE);
    assert(s.done_mask == 0x07);
    assert(!tuner_strings_all_done(&s, TUNER_MODE_UKULELE));
    tuner_strings_advance(&s, TUNER_MODE_UKULELE);
    assert(tuner_strings_all_done(&s, TUNER_MODE_UKULELE));

    // 5-string mode (BASS5): stepping keeps done bits, reset clears them,
    // all_done needs exactly the low five bits.
    tuner_strings_reset(&s);
    tuner_strings_advance(&s, TUNER_MODE_BASS5);      // 0 -> 1, bit 0 set
    assert(s.done_mask == 0x01 && s.index == 1);
    tuner_strings_step(&s, TUNER_MODE_BASS5, 2);      // 1 -> 3, bits kept
    assert(s.done_mask == 0x01 && s.index == 3);
    tuner_strings_advance(&s, TUNER_MODE_BASS5);      // 3 -> 4, bit 3 set
    assert(s.done_mask == 0x09 && s.index == 4);
    tuner_strings_reset(&s);
    assert(s.done_mask == 0);
    assert(!tuner_strings_all_done(&s, TUNER_MODE_BASS5));
    for (int i = 0; i < 4; i++) tuner_strings_advance(&s, TUNER_MODE_BASS5);
    assert(s.done_mask == 0x0F);
    assert(!tuner_strings_all_done(&s, TUNER_MODE_BASS5));
    tuner_strings_advance(&s, TUNER_MODE_BASS5);
    assert(s.done_mask == 0x1F);
    assert(tuner_strings_all_done(&s, TUNER_MODE_BASS5));
    // The 5-string mask is not "all done" for the 6-string guitar.
    assert(!tuner_strings_all_done(&s, TUNER_MODE_GUITAR));
    tuner_strings_reset(&s);
    assert(!tuner_strings_all_done(&s, TUNER_MODE_CHROMATIC));
    printf("modes: string progress ok\n");

    // Transpose display: written = sounding + offset, clamped to 21..108.
    assert(tuner_transpose_midi(60, TUNER_TP_BB) == 62);
    assert(tuner_transpose_midi(60, TUNER_TP_EB) == 69);
    assert(tuner_transpose_midi(60, TUNER_TP_F) == 67);
    assert(tuner_transpose_midi(100, TUNER_TP_EB) == 108);
    assert(tuner_transpose_midi(15, TUNER_TP_OFF) == 21);   // clamped low
    assert(tuner_transpose_midi(-1, TUNER_TP_BB) == -1);
    // B0 (MIDI 23, the 5-string bass low string) stays unclamped for every
    // transpose offset.
    assert(tuner_transpose_midi(23, TUNER_TP_OFF) == 23);
    assert(tuner_transpose_midi(23, TUNER_TP_BB) == 25);
    assert(tuner_transpose_midi(23, TUNER_TP_EB) == 32);
    assert(tuner_transpose_midi(23, TUNER_TP_F) == 30);

    // Needle EMA: halves the gap at 0.5, approaches the target monotonic.
    assert(tuner_ema(0.0f, 10.0f, 0.5f) == 5.0f);
    float v = 0.0f;
    for (int i = 0; i < 8; i++) v = tuner_ema(v, 10.0f, 0.35f);
    assert(v > 5.0f && v < 10.0f);
    printf("modes: transpose + ema ok\n");

    // Voice-range tracker.
    tuner_range_t r;
    tuner_range_reset(&r);
    assert(r.lowest == -1 && r.highest == -1);
    tuner_range_update(&r, 60);
    assert(r.lowest == 60 && r.highest == 60);
    tuner_range_update(&r, 50);
    tuner_range_update(&r, 70);
    assert(r.lowest == 50 && r.highest == 70);
    tuner_range_update(&r, -1);                      // unvoiced: no-op
    assert(r.lowest == 50 && r.highest == 70);
    printf("modes: voice range ok\n");
    return 0;
}
