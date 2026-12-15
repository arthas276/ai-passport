// Host test for the additive synth: envelope, silence tail, mixing.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "ear_game.h"

// Device frequencies (what ear_note_freq() returns on the ESP32-C3): C4
// 261.6256, C3 130.8128, G3 195.9977, E3 164.8138. The boost endpoints must
// land exactly on C4/C3 so the lifted gains are exact there.

int main(void)
{
    ear_tone_voice_t v;
    int16_t buf[1600];   // 100 ms at 16000 Hz
    for (int i = 0; i < 1600; i++) buf[i] = 0;

    // A 440 Hz note renders non-silent audio: silent at sample 0 (attack
    // ramp starts at 0), non-zero in the body, and exactly 0 after total.
    ear_tone_start(&v, 440.0f, 0.8f, 1300);
    ear_tone_render(&v, buf, 1600);
    assert(buf[0] == 0);
    int nonzero = 0;
    for (int i = 100; i < 650; i++) {
        if (buf[i] != 0) nonzero++;
    }
    assert(nonzero > 450);
    for (int i = 1300; i < 1600; i++) assert(buf[i] == 0);

    // Saturating mix: 30000+30000 clamps to 32767.
    int16_t a[4] = {30000, 30000, -30000, -30000};
    int16_t b[4] = {30000, -30000, 30000, -30000};
    int16_t d[4] = {0, 0, 0, 0};
    ear_tone_mix(d, a, 4);
    ear_tone_mix(d, b, 4);
    assert(d[0] == 32767 && d[1] == 0 && d[2] == 0 && d[3] == -32768);

    // Low-note compensation: nothing changes at C4 and above, C3 and below
    // get the full lift (2.5x) and the low partial mix, and the ramp in
    // between is one straight, falling line shared by both.
    assert(ear_tone_level_boost(440.0f) == 1.0f);
    assert(ear_tone_level_boost(261.6256f) == 1.0f);
    assert(ear_tone_level_boost(130.8128f) == 2.5f);
    assert(ear_tone_level_boost(65.4f) == 2.5f);
    float a3 = ear_tone_level_boost(220.0f) - 1.4772f;
    assert(a3 < 0.001f && a3 > -0.001f);
    assert(ear_tone_low_mix(261.6256f) == 0.0f);
    assert(ear_tone_low_mix(130.8128f) == 1.0f);
    float g3 = ear_tone_low_mix(195.9977f) - 0.5017f;
    assert(g3 < 0.001f && g3 > -0.001f);
    for (float hz = 130.8128f; hz < 261.6256f; hz += 5.0f) {
        assert(ear_tone_level_boost(hz) > ear_tone_level_boost(hz + 5.0f));
    }

    // The compensation reaches the voice, and at the exact endpoints the
    // result is exact: at C4 the gain equals the un-lifted base bit for bit
    // and the partial weights are the normal ones; at C3 the gain is
    // exactly 2.5x the base with the low partial mix (the fundamental still
    // the strongest partial); at G3 both sit in between. A single low note
    // keeps headroom below full scale (the mixer never has to clamp).
    ear_tone_start(&v, 261.6256f, 0.9f, 1600);
    assert(v.gain == 7650 && v.gain == v.base);
    assert(v.w1 == 32767 && v.w2 == 13107 && v.w3 == 5898);
    ear_tone_render(&v, buf, 1600);
    int32_t peak_mid = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_mid) peak_mid = s;
    }
    // Pin the waveform peak factor at <= 1.251x gain: raising the partial
    // weights would collide with the 23000 gain cap here.
    assert(peak_mid <= 7650 * 1251 / 1000);
    ear_tone_start(&v, 130.8128f, 0.9f, 1600);
    assert(v.gain == 19125);
    assert(v.w1 >= 27851 && v.w1 <= 27853);
    assert(v.w2 >= 14744 && v.w2 <= 14746);
    assert(v.w3 >= 6552 && v.w3 <= 6554);
    assert(v.w1 > v.w2 && v.w2 > v.w3);
    ear_tone_render(&v, buf, 1600);
    int32_t peak_low = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_low) peak_low = s;
    }
    assert(peak_mid > 8000);
    assert(peak_low > peak_mid * 2);
    // the low partial mix peaks at <= 1.201x gain (same cap argument)
    assert(peak_low <= 19125 * 1201 / 1000);
    assert(peak_low < 32767);
    ear_tone_start(&v, 195.9977f, 0.9f, 1600);
    assert(v.gain * 100 > v.base * 174 && v.gain * 100 < v.base * 176);
    assert(v.w1 < 32767 && v.w1 > 27852);
    assert(v.w2 > 13107 && v.w2 < 14745);
    // halfway along the ramp the peak factor is still within the normal pin
    ear_tone_render(&v, buf, 1600);
    int32_t peak_g3 = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_g3) peak_g3 = s;
    }
    assert(peak_g3 > 0 && peak_g3 <= v.gain * 1251 / 1000);

    // The melody amplitude (1.2, v2.2) cannot clip: a fully lifted melody
    // note is held at the single-voice ceiling and stays below full scale.
    ear_tone_start(&v, 130.8128f, 1.2f, 1600);
    assert(v.base == 10200 && v.gain == 25500);
    ear_tone_render(&v, buf, 1600);
    int32_t peak_melody = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_melody) peak_melody = s;
    }
    // the low partial mix peaks at <= 1.201x gain (same cap argument)
    assert(peak_melody <= 25500 * 1201 / 1000);
    assert(peak_melody < 32767);
    // a louder request is held at the single-voice ceiling
    ear_tone_start(&v, 130.8128f, 1.5f, 1600);
    assert(v.base == 12750 && v.gain == EAR_TONE_VOICE_GAIN_MAX);
    // the device rounds C4 a few ulp below the endpoint literal: such a
    // note is still not lifted at all
    ear_tone_start(&v, 261.6255f, 1.2f, 1600);
    assert(v.gain == 10200 && v.gain == v.base);
    assert(v.w1 == 32767 && v.w2 == 13107 && v.w3 == 5898);

    // A chord with a lifted bass, capped the way play_together does it
    // before rendering: the three voices at C4 and above keep their exact
    // gain, the sum fits under the cap, nothing reaches full scale.
    const float chord[] = {130.8128f, 261.6256f, 329.63f, 392.0f};
    ear_tone_voice_t vo4[4];
    for (int n = 0; n < 4; n++) ear_tone_start(&vo4[n], chord[n], 0.55f, 1600);
    assert(vo4[0].gain == 11687);
    ear_tone_cap_gains(vo4, 4, EAR_TONE_GAIN_CAP);
    assert(vo4[1].gain == 4675 && vo4[2].gain == 4675 && vo4[3].gain == 4675);
    assert(vo4[0].gain > 4675 && vo4[0].gain < 11687);
    int32_t sum4 = vo4[0].gain + vo4[1].gain + vo4[2].gain + vo4[3].gain;
    assert(sum4 <= EAR_TONE_GAIN_CAP && sum4 > EAR_TONE_GAIN_CAP - 4);
    for (int i = 0; i < 1600; i++) buf[i] = 0;
    for (int n = 0; n < 4; n++) {
        int16_t part[1600];
        ear_tone_render(&vo4[n], part, 1600);
        ear_tone_mix(buf, part, 1600);
    }
    int32_t peak_chord = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_chord) peak_chord = s;
    }
    assert(peak_chord < 32767);

    // A mix of lifted voices is capped by giving the lift away: the duet
    // playback of a singer below C3 lifts the melody and the harmony (the
    // octave double stays at C4 and is never lifted) and would overshoot
    // full scale. Under the cap the unlifted voice keeps its exact gain,
    // every lifted voice stays above its base but below its pre-cap gain,
    // the sum fits, and a mix that already fits (a plain chord) is left
    // untouched.
    ear_tone_voice_t trio[3];
    const float sung[] = {110.0f, 130.8128f, 261.6256f};
    const float share[] = {0.9f, 0.6f, 0.45f};
    for (int n = 0; n < 3; n++) {
        ear_tone_start(&trio[n], sung[n], share[n], 1600);
    }
    int32_t before = trio[0].gain + trio[1].gain + trio[2].gain;
    int32_t pre0 = trio[0].gain, pre1 = trio[1].gain, pre2 = trio[2].gain;
    assert(before > EAR_TONE_GAIN_CAP);
    ear_tone_cap_gains(trio, 3, EAR_TONE_GAIN_CAP);
    int32_t after = trio[0].gain + trio[1].gain + trio[2].gain;
    assert(after <= EAR_TONE_GAIN_CAP && after > EAR_TONE_GAIN_CAP - 10);
    // the C4 octave double was not lifted: gain unchanged
    assert(trio[2].gain == pre2);
    // the lifted voices give way, but never below their base
    assert(trio[0].gain > trio[0].base && trio[0].gain < pre0);
    assert(trio[1].gain > trio[1].base && trio[1].gain < pre1);
    // balance kept: melody still 1.5x the harmony
    assert(trio[0].gain * 100 > trio[1].gain * 149);
    assert(trio[0].gain * 100 < trio[1].gain * 151);
    for (int i = 0; i < 1600; i++) buf[i] = 0;
    for (int n = 0; n < 3; n++) {
        int16_t part[1600];
        ear_tone_render(&trio[n], part, 1600);
        ear_tone_mix(buf, part, 1600);
    }
    int32_t peak_duet = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_duet) peak_duet = s;
    }
    assert(peak_duet < 32767);
    ear_tone_voice_t plain[2];
    ear_tone_start(&plain[0], 261.6256f, 0.55f, 1600);
    ear_tone_start(&plain[1], 329.63f, 0.55f, 1600);
    int32_t g0 = plain[0].gain, g1 = plain[1].gain;
    ear_tone_cap_gains(plain, 2, EAR_TONE_GAIN_CAP);
    assert(plain[0].gain == g0 && plain[1].gain == g1);

    // An inverted seventh chord (C minor 7th, third inversion: Bb4 over
    // C3 Eb3 G3) lifts the three low voices at once; the cap must leave
    // the C4-and-above voice exactly at its base while the lifted ones
    // share what room is left.
    ear_tone_voice_t inv7[EAR_TONE_MAX_VOICES];
    const float inverted[] = {466.1638f, 130.8128f, 164.8138f, 195.9977f};
    int32_t pre7[4];
    for (int n = 0; n < 4; n++) {
        ear_tone_start(&inv7[n], inverted[n], 0.55f, 1600);
        pre7[n] = inv7[n].gain;
    }
    assert(inv7[0].gain == 4675 && inv7[0].gain == inv7[0].base);
    ear_tone_cap_gains(inv7, 4, EAR_TONE_GAIN_CAP);
    int32_t sum7 = inv7[0].gain + inv7[1].gain + inv7[2].gain + inv7[3].gain;
    assert(inv7[0].gain == 4675 && inv7[0].gain == inv7[0].base);
    for (int n = 1; n < 4; n++) {
        assert(inv7[n].gain > inv7[n].base && inv7[n].gain < pre7[n]);
    }
    assert(sum7 <= EAR_TONE_GAIN_CAP);
    for (int i = 0; i < 1600; i++) buf[i] = 0;
    for (int n = 0; n < 4; n++) {
        int16_t part[1600];
        ear_tone_render(&inv7[n], part, 1600);
        ear_tone_mix(buf, part, 1600);
    }
    int32_t peak_inv7 = 0;
    for (int i = 0; i < 1600; i++) {
        int32_t s = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (s > peak_inv7) peak_inv7 = s;
    }
    assert(peak_inv7 < 32767);

    // ear_tone_cap_gains edge cases (hand-filled base/gain, no rendering).
    ear_tone_voice_t edge[2];
    ear_tone_cap_gains(edge, 0, EAR_TONE_GAIN_CAP);   // n = 0: no-op, no crash

    // sum exactly at the cap (with lift): untouched
    edge[0].base = 15000; edge[0].gain = 16000;
    edge[1].base = 5000;  edge[1].gain = 7000;
    ear_tone_cap_gains(edge, 2, EAR_TONE_GAIN_CAP);
    assert(edge[0].gain == 16000 && edge[1].gain == 7000);

    // sum = cap + 1: scaled back, sum fits again
    edge[0].base = 15000; edge[0].gain = 16000;
    edge[1].base = 5001;  edge[1].gain = 7001;
    ear_tone_cap_gains(edge, 2, EAR_TONE_GAIN_CAP);
    assert(edge[0].gain == 15999 && edge[1].gain == 7000);
    assert(edge[0].gain + edge[1].gain <= EAR_TONE_GAIN_CAP);

    // bases alone exceed the cap: every voice returns to its base
    ear_tone_voice_t over;
    over.base = 30000; over.gain = 31000;
    ear_tone_cap_gains(&over, 1, EAR_TONE_GAIN_CAP);
    assert(over.gain == 30000);

    // negative gains come back untouched
    ear_tone_voice_t neg;
    neg.base = -5; neg.gain = -5;
    ear_tone_cap_gains(&neg, 1, EAR_TONE_GAIN_CAP);
    assert(neg.gain == -5 && neg.base == -5);

    // largest scaled product still fits int32: a voice at the single-voice
    // ceiling (26000) alone is brought down to the mix cap
    ear_tone_voice_t big;
    big.base = 0; big.gain = 26000;
    ear_tone_cap_gains(&big, 1, EAR_TONE_GAIN_CAP);
    assert(big.gain == 23000);

    printf("tone: envelope + mix + low-note boost ok (C4 %d, C3 %d, chord %d,"
           " capped duet %d, capped inv7 %d)\n", (int)peak_mid, (int)peak_low,
           (int)peak_chord, (int)peak_duet, (int)peak_inv7);
    return 0;
}
