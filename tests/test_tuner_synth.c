// Host tests for the reference-tone synthesizer (tuner_synth.h): the 32-bit
// phase step must reproduce every MIDI 21..96 note within 2 cents of its
// equal-tempered frequency, the bass notes v1.3's 1024-level accumulator
// detuned must land within 0.1% of their targets, and the wave-table index
// must stay in 0..1023 with row 0 at zero phase. Pure headers, no SDK.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>

#include "tuner.h"
#include "tuner_pitch.h"
#include "tuner_synth.h"

// Frequency a step actually sounds: step * SR / 2^32.
static double step_hz(uint32_t step) {
    return (double)step * (double)TUNER_PITCH_SR / 4294967296.0;
}

static double cents_between(double got, double want) {
    return 1200.0 * log2(got / want);
}

int main(void) {
    tuner_pitch_set_a4(440);

    // Every playable note of the tuner (A0 27.5 Hz .. C7 ~2093 Hz): the
    // quantized step stays within 2 cents of the target frequency.
    for (int16_t midi = 21; midi <= 96; midi++) {
        float want = tuner_note_freq(midi);
        assert(want > 0.0f);
        uint32_t step = tuner_synth_step(want);
        assert(step != 0);
        double cents = cents_between(step_hz(step), (double)want);
        if (fabs(cents) > 2.0) {
            printf("synth: midi %d off by %.4f cents\n", midi, cents);
        }
        assert(fabs(cents) <= 2.0);
    }
    printf("synth: midi 21..96 within 2 cents ok\n");

    // The notes the review called out for v1.3 (B0, E1, C2, E2): well
    // inside 0.1% relative error now.
    const int16_t bass[] = {23, 28, 36, 40};   // B0 E1 C2 E2
    for (size_t i = 0; i < sizeof(bass) / sizeof(bass[0]); i++) {
        float want = tuner_note_freq(bass[i]);
        double got = step_hz(tuner_synth_step(want));
        double rel = fabs(got - (double)want) / (double)want;
        if (rel >= 0.001) {
            printf("synth: midi %d relative error %.6f\n", bass[i], rel);
        }
        assert(rel < 0.001);
    }
    printf("synth: B0/E1/C2/E2 within 0.1%% ok\n");

    // Degenerate inputs are silent, never garbage steps.
    assert(tuner_synth_step(0.0f) == 0);
    assert(tuner_synth_step(-1.0f) == 0);

    // The table index stays within 0..1023 for assorted phases.
    const uint32_t phases[] = {
        0x00000001u, 0x00000400u, 0x003fffffu, 0x00400000u,
        0x12345678u, 0x7fffffffu, 0x80000000u, 0xdeadbeefu,
        0xabcd0000u, 0xffffffffu,
    };
    for (size_t i = 0; i < sizeof(phases) / sizeof(phases[0]); i++) {
        int idx = tuner_synth_index(phases[i]);
        assert(idx >= 0 && idx <= 1023);
    }

    // Zero top bits address row 0 (a quarter cycle reaches row 1).
    assert(tuner_synth_index(0) == 0);
    assert(tuner_synth_index(1) == 0);
    assert(tuner_synth_index(0x003fffffu) == 0);
    assert(tuner_synth_index(0x00400000u) == 1);

    // Phases whose low ten bits are clear ((phase << 22) == 0) are
    // ordinary table rows, not special cases.
    assert((0x40000000u << 22) == 0);
    assert(tuner_synth_index(0x40000000u) == 256);
    assert((0x80000000u << 22) == 0);
    assert(tuner_synth_index(0x80000000u) == 512);

    printf("tuner synth tests: PASS\n");
    return 0;
}
