// Host test for the v1.4 low-pitch path (design section 3, "pitch" group,
// extended 2026-12-17 by the coordinator, 2026-12-20 after the detector
// review):
//   - bass sweep and weak-fundamental accuracy on the 1536-sample window,
//   - octave safety, silence/noise gates, 440 Hz main-path guard,
//   - legacy n == TUNER_PITCH_FRAME call agreement, incl. the v1.3
//     440.1905 Hz reference value (bit-exact main path, +/- 0.1 Hz),
//   - escape regression: no 30-70 Hz frame may ever report >= 170 Hz,
//   - high-frequency anti-hijack: no 280-1000 Hz frame may ever report a
//     subharmonic reading,
//   - pick-rule pins: a main path read at 2x f0 (voiced) whose bass result
//     wins through the low.hz < 0.75*main.hz clause, and a vibrato-smeared
//     bass note whose octave is restored by the low path's divisor recheck
//     (without it the frame reads f0/2),
//   - expression cases on 285-1000 Hz (vibrato, onset, decay, low SNR):
//     strict scenarios allow no voiced frame beyond 50 cents of the true
//     pitch; wide vibrato (+/-100 cents) and deep noise (0/3 dB SNR) keep
//     floors instead (see the group comments for the measured residuals),
//   - two-tone E1 + equal-amplitude pure tone: no f/k subharmonic reading,
//   - low-pass noise streamed through median-3 and the logic module: no
//   - 8-frame in-tune lock may ever fire,
//   - a precision table (clean + 20 dB) for the report.
//
// Tolerance basis (documented in patches/pitch/report.md): the bass path
// runs the windowed, lag-normalized correlation adopted for v1.4. Measured
// over 16 fixed seeds x 4 window phases at 20 dB SNR the worst errors are
// B0 5.46, C1 3.76 and <= 2.96 cents for every other 30-170 Hz frequency
// (70-170 via the real entry: 0.72..1.89), so the sweep asserts use the
// calibrated bands B0 <= 8 / C1 <= 6 / rest <= 5, octave safety <= 8, and
// a dedicated 70-170 group asserts <= 3 cents through the real entry.
// Weak fundamental keeps its draft <= 5 cent band (measured worst 4.6),
// 440 Hz keeps <= 3 cents (measured 0.7), and the legacy agreement asserts
// |f - 440| <= 0.3 Hz (measured 0.18 at the fixed seed). 10 dB frames are
// only asserted for octave correctness, never for cents.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "tuner.h"
#include "tuner_pitch.h"
#include "tuner_logic.h"

#define TWO_PI 6.2831853f

// Mirrors TUNER_MIN_CONF (private to tuner_pitch.c): the confidence gate
// every valid reading must clear.
#define TEST_MIN_CONF 0.30f

static unsigned lcg_state = 20261217u;
static float lcg_uniform(void)
{
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return (float)((lcg_state >> 8) & 0xFFFFu) / 65535.0f;
}

// Instrument-like tone: partials 1.0/0.6/0.4/0.25 (variant 1) or a pure
// sine (variant 0), plus white noise at the requested SNR (noise RMS =
// signal RMS / 10^(snr/20); snr >= 90 means clean). `phase` signal samples
// AND noise draws are skipped before the window starts, so each phase is a
// different note-to-window alignment. Fixed seed per case keeps everything
// host-reproducible.
static void fill_signal(int16_t *buf, int n, float hz, int variant,
                        float snr_db, int phase)
{
    float s_rms = variant == 0 ? 0.7071f : 0.3950f;
    float amp = 12000.0f;
    float den = variant == 0 ? 1.0f : 2.25f;
    float nk = s_rms * amp / powf(10.0f, snr_db / 20.0f) * 3.4641016f;
    for (int i = 0; i < phase; i++) (void)lcg_uniform();
    for (int i = 0; i < n; i++) {
        float t = TWO_PI * hz * (float)(i + phase) / 16000.0f;
        float v;
        if (variant == 0) {
            v = sinf(t);
        } else {
            v = sinf(t) + 0.6f * sinf(2.0f * t) + 0.4f * sinf(3.0f * t)
                    + 0.25f * sinf(4.0f * t);
        }
        float noise = snr_db < 90.0f ? (lcg_uniform() - 0.5f) * nk : 0.0f;
        buf[i] = (int16_t)(amp / den * v + noise);
    }
}

// Phase-1 (first-round) generator, kept verbatim: the v1.3 detector's
// 440.1905 Hz reading was recorded against exactly this synthesis, so the
// regression below must keep using it (fill_signal is a different signal).
static void fill_noisy_tone(int16_t *buf, int n, float hz, float amp)
{
    for (int i = 0; i < n; i++) {
        float t = TWO_PI * hz * (float)i / 16000.0f;
        float v = sinf(t) + 0.6f * sinf(2.0f * t) + 0.4f * sinf(3.0f * t)
                + 0.25f * sinf(4.0f * t);
        buf[i] = (int16_t)(amp / 2.25f * v
                           + (lcg_uniform() - 0.5f) * amp * 0.1368f);
    }
}

// Weak-fundamental variant from the design: partials 0.2/1.0/0.8/0.6.
static void fill_noisy_weak(int16_t *buf, int n, float hz, float amp,
                            int phase)
{
    float nk = amp * 0.3885f / 10.0f * 3.4641016f;
    for (int i = 0; i < phase; i++) (void)lcg_uniform();
    for (int i = 0; i < n; i++) {
        float t = TWO_PI * hz * (float)(i + phase) / 16000.0f;
        float v = 0.2f * sinf(t) + sinf(2.0f * t) + 0.8f * sinf(3.0f * t)
                + 0.6f * sinf(4.0f * t);
        buf[i] = (int16_t)(amp / 2.6f * v + (lcg_uniform() - 0.5f) * nk);
    }
}

// Near-missing fundamental: a whisper of f0 (0.05) over a dominant 2nd
// harmonic (1.0/0.5/0.25). The main path voices such frames at 2x f0 (its
// earliest qualifying peak is the 2f0-period lag), so the final bass result
// can only come from the low.hz < 0.75*main.hz pick clause.
static void fill_near_missing(int16_t *buf, int n, float hz, int phase)
{
    float amp = 12000.0f;
    float nk = amp * 0.4082f / 10.0f * 3.4641016f;
    for (int i = 0; i < phase; i++) (void)lcg_uniform();
    for (int i = 0; i < n; i++) {
        float t = TWO_PI * hz * (float)(i + phase) / 16000.0f;
        float v = 0.05f * sinf(t) + sinf(2.0f * t) + 0.5f * sinf(3.0f * t)
                + 0.25f * sinf(4.0f * t);
        buf[i] = (int16_t)(amp / 1.8f * v + (lcg_uniform() - 0.5f) * nk);
    }
}

// Piano-style stretched partials: f_k = k*f0*sqrt(1 + B*k^2), B = 0.0005,
// amplitudes 1.0/0.6/0.4/0.25, plus 20 dB SNR noise.
static void fill_stretched(int16_t *buf, int n, float hz, int phase)
{
    float amp = 12000.0f;
    float nk = amp * 0.3950f / 10.0f * 3.4641016f;
    const float A[4] = { 1.0f, 0.6f, 0.4f, 0.25f };
    for (int i = 0; i < phase; i++) (void)lcg_uniform();
    for (int i = 0; i < n; i++) {
        float v = 0.0f;
        for (int k = 1; k <= 4; k++) {
            float fk = (float)k * hz * sqrtf(1.0f + 0.0005f * k * k);
            v += A[k - 1] * sinf(TWO_PI * fk * (float)(i + phase) / 16000.0f);
        }
        buf[i] = (int16_t)(amp / 2.25f * v + (lcg_uniform() - 0.5f) * nk);
    }
}

// Expression tone: phase-accumulated vibrato (vc cents at vh Hz), optional
// exponential decay (decay_db per 1024 samples, oldest samples quietest),
// optional linear onset ramp over the newest TUNER_PITCH_FRAME samples
// (onset_ms), white noise at snr_db (>= 90 means clean). Harmonic timbre
// 1.0/0.6/0.4/0.25 throughout.
static void fill_scenario(int16_t *buf, int n, float f0, float vib_c,
                          float vib_hz, float decay_db, int onset_ms,
                          float snr_db)
{
    static float tmp[2048];
    float ph = 0.0f, acc = 0.0f;
    for (int i = 0; i < n; i++) {
        float t = (float)i / 16000.0f;
        float fm = powf(2.0f, vib_c / 1200.0f * sinf(TWO_PI * vib_hz * t));
        ph += TWO_PI * f0 * fm / 16000.0f;
        float v = sinf(ph) + 0.6f * sinf(2.0f * ph) + 0.4f * sinf(3.0f * ph)
                + 0.25f * sinf(4.0f * ph);
        if (decay_db > 0.0f)
            v *= powf(10.0f, -decay_db * (float)(n - i) / 1024.0f / 20.0f);
        if (onset_ms > 0) {
            float r = (float)(i - (n - TUNER_PITCH_FRAME))
                    / ((float)onset_ms * 16.0f);
            r = r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
            v *= r;
        }
        tmp[i] = v;
        acc += v * v;
    }
    float nk = sqrtf(acc / (float)n) / powf(10.0f, snr_db / 20.0f)
             * 3.4641016f;
    for (int i = 0; i < n; i++) {
        float o = tmp[i] / 2.25f * 12000.0f
                + (snr_db < 90.0f
                   ? (lcg_uniform() - 0.5f) * nk / 2.25f * 12000.0f : 0.0f);
        if (o > 32767.0f) o = 32767.0f;
        if (o < -32768.0f) o = -32768.0f;
        buf[i] = (int16_t)o;
    }
}

// Bass tone with phase-accumulated vibrato, 20 dB SNR-ish noise: wide
// vibrato smears the true-period peak enough that the earliest-peak scan
// lands on 2*L0; the divisor recheck walks the winner back down to L0.
static float g_vib_phase;
static void fill_vib_bass(int16_t *buf, int n, float hz, float vib_c,
                          float vib_hz)
{
    static float tmp[2048];
    float ph = 0.0f;
    for (int i = 0; i < n; i++) {
        float t = (float)i / 16000.0f;
        float fm = powf(2.0f, vib_c / 1200.0f
                * sinf(TWO_PI * vib_hz * t + g_vib_phase));
        ph += TWO_PI * hz * fm / 16000.0f;
        float v = sinf(ph) + 0.6f * sinf(2.0f * ph) + 0.4f * sinf(3.0f * ph)
                + 0.25f * sinf(4.0f * ph);
        tmp[i] = v;
    }
    for (int i = 0; i < n; i++)
        buf[i] = (int16_t)(tmp[i] / 2.25f * 12000.0f
                           + (lcg_uniform() - 0.5f) * 1641.5f);
}

// Bass E1 (partials 1.0/0.6/0.4/0.25, random phases) plus one pure tone at
// the fundamental's amplitude ("equal amplitude"), ~20 dB SNR.
static void fill_two_tone(int16_t *buf, int n, float f2)
{
    float p[5];
    for (int h = 0; h < 5; h++) p[h] = TWO_PI * lcg_uniform();
    for (int i = 0; i < n; i++) {
        float t = (float)i / 16000.0f;
        float v = sinf(TWO_PI * 41.2f * t + p[0])
                + 0.6f * sinf(TWO_PI * 82.4f * t + p[1])
                + 0.4f * sinf(TWO_PI * 123.6f * t + p[2])
                + 0.25f * sinf(TWO_PI * 164.8f * t + p[3])
                + sinf(TWO_PI * f2 * t + p[4]);
        float o = v / 2.25f * 12000.0f + (lcg_uniform() - 0.5f) * 1641.5f;
        if (o > 32767.0f) o = 32767.0f;
        if (o < -32768.0f) o = -32768.0f;
        buf[i] = (int16_t)o;
    }
}

// Pure white noise at a given RMS. Above the RMS gate (300), so rejection
// must come from the autocorrelation peak-quality gate, not the level gate.
static void fill_noise(int16_t *buf, int n, float rms)
{
    for (int i = 0; i < n; i++) {
        buf[i] = (int16_t)((lcg_uniform() - 0.5f) * rms * 3.4641016f);
    }
}

// One-pole low-pass filtered noise (rumble / wind class), exact RMS rescale
// to `rms`, cutoff fc.
static void fill_lpnoise(int16_t *buf, int n, float rms, float fc)
{
    static float t[TUNER_PITCH_LOW_WINDOW];
    float a = expf(-TWO_PI * fc / 16000.0f);
    float y = 0.0f, acc = 0.0f, k;
    for (int i = 0; i < 400; i++)
        y = a * y + (1.0f - a) * (lcg_uniform() - 0.5f);
    for (int i = 0; i < n; i++) {
        y = a * y + (1.0f - a) * (lcg_uniform() - 0.5f);
        t[i] = y;
    }
    for (int i = 0; i < n; i++) acc += t[i] * t[i];
    k = rms / sqrtf(acc / (float)n);
    for (int i = 0; i < n; i++) {
        float v = t[i] * k;
        if (v > 32767.0f) v = 32767.0f;
        if (v < -32768.0f) v = -32768.0f;
        buf[i] = (int16_t)v;
    }
}

static float cents_off(float hz, float target)
{
    return fabsf(tuner_pitch_cents(hz, target));
}

// 1 when hz sits within 3% of f2/k for some k = 2..8, i.e. in the aliased
// sub-multiple zone of the pure tone (146.7 Hz for f2 = 440 and friends).
static int fk_zone(float hz, float f2)
{
    for (int k = 2; k <= 8; k++) {
        float fk = f2 / (float)k;
        if (fabsf(hz - fk) <= 0.03f * fk) return 1;
    }
    return 0;
}

static const unsigned SEEDS[16] = {
    20261217u, 1u, 2u, 3u, 42u, 777u, 12345u, 98765u,
    20261011u, 555u, 8640u, 31337u, 7u, 99u, 424242u, 314159u,
};
static const int PHASES[4] = { 0, 300, 777, 1234 };

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);   // keep per-case lines on abort
    static int16_t pcm[TUNER_PITCH_LOW_WINDOW];

    // ---- Bass sweep, fixed seed: B0..E3 within the calibrated per-note
    // bands (a wrong octave is ~1200 cents off, so this pins the octave).
    const float lows[] = { 30.87f, 32.70f, 41.20f, 55.0f,
                           65.41f, 82.41f, 110.0f, 164.81f };
    for (int f = 0; f < 8; f++) {
        lcg_state = 20261217u;
        fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, lows[f], 1, 20.0f, 0);
        tuner_pitch_result_t r =
            tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
        printf("  sweep %7.2f Hz -> %8.3f Hz (%+.2f cents, conf %.2f)\n",
               lows[f], r.hz, tuner_pitch_cents(r.hz, lows[f]), r.conf);
        float band = lows[f] < 32.0f ? 8.0f
                   : (lows[f] < 42.0f ? 6.0f : 5.0f);
        assert(cents_off(r.hz, lows[f]) <= band);
        assert(r.conf > 0.4f);
    }
    printf("tuner pitch low: bass sweep ok\n");

    // ---- Weak fundamental (0.2 vs 1.0/0.8/0.6 partials): voiced at gate
    // confidence and within 5 cents. (Without the hz/conf asserts a silent
    // frame would pass: tuner_pitch_cents(0, ...) returns 0.)
    const float weaks[] = { 41.20f, 30.87f };
    for (int f = 0; f < 2; f++) {
        lcg_state = 20261217u;
        fill_noisy_weak(pcm, TUNER_PITCH_LOW_WINDOW, weaks[f], 12000.0f, 0);
        tuner_pitch_result_t r =
            tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
        printf("  weak %7.2f Hz -> %8.3f Hz (%+.2f cents, conf %.2f)\n",
               weaks[f], r.hz, tuner_pitch_cents(r.hz, weaks[f]), r.conf);
        assert(r.hz > 0.0f);
        assert(r.conf >= TEST_MIN_CONF);
        assert(cents_off(r.hz, weaks[f]) <= 5.0f);
    }
    printf("tuner pitch low: weak fundamental ok\n");

    // ---- Octave safety: 82.41 must not report 41.20, 41.20 must not
    // report 82.41, 123.47 must not report 61.74.
    const float octs[] = { 82.41f, 41.20f, 123.47f };
    const float ghosts[] = { 41.20f, 82.41f, 61.74f };
    for (int f = 0; f < 3; f++) {
        lcg_state = 20261217u;
        fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, octs[f], 1, 20.0f, 0);
        tuner_pitch_result_t r =
            tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
        assert(cents_off(r.hz, octs[f]) <= 8.0f);
        assert(cents_off(r.hz, ghosts[f]) > 600.0f);
    }
    printf("tuner pitch low: octave safety ok\n");

    // ---- Pick-rule pins. With the near-missing fundamental the MAIN path
    // voices the frame at 2x f0 (measured: 122.3-123.6 Hz conf 0.53+ for
    // 61.74), so the final bass reading can only arrive through the
    // low.hz < 0.75*main.hz clause of the pick rule.
    const float pinneds[] = { 61.74f, 65.41f };
    for (int f = 0; f < 2; f++) {
        for (int ph = 0; ph < 4; ph++) {
            lcg_state = 20261217u;
            fill_near_missing(pcm, TUNER_PITCH_LOW_WINDOW, pinneds[f],
                              PHASES[ph]);
            tuner_pitch_result_t r =
                tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
            assert(r.hz > 0.0f);
            assert(r.conf >= TEST_MIN_CONF);
            assert(cents_off(r.hz, pinneds[f]) <= 5.0f);
        }
    }
    printf("tuner pitch low: 0.75 pick-clause pin ok (61.74/65.41)\n");

    // ---- Divisor-recheck pin: wide vibrato smears the true-period peak of
    // a 164.81 Hz bass note so the earliest-peak scan lands on 2*L0. With
    // the low path's divisor recheck the frame reads f0 (vibrato-smeared,
    // up to ~50 cents sharp); with the recheck disabled it reads f0/2
    // (measured 84.5 Hz). The > 120 Hz assert makes the octave explicit.
    for (int sd = 0; sd < 4; sd++) {
        lcg_state = SEEDS[sd];
        g_vib_phase = 0.0f;
        fill_vib_bass(pcm, TUNER_PITCH_LOW_WINDOW, 164.81f, 50.0f, 5.5f);
        tuner_pitch_result_t r =
            tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
        printf("  recheck pin %7.2f Hz -> %8.3f Hz (%+.2f cents)\n",
               164.81f, r.hz, tuner_pitch_cents(r.hz, 164.81f));
        assert(r.hz > 120.0f);
        assert(cents_off(r.hz, 164.81f) <= 60.0f);
    }
    printf("tuner pitch low: divisor-recheck pin ok (164.81 vibrato)\n");

    // ---- 70-170 Hz through the REAL entry (coordinator): both paths
    // usually voice here and the agreement pick rule hands the note to the
    // windowed bass scan; worst error over 16 seeds x 4 phases must stay
    // within 3 cents.
    const float mid[] = { 65.41f, 73.42f, 82.41f, 98.00f,
                          110.0f, 123.47f, 146.83f, 164.81f };
    for (int f = 0; f < 8; f++) {
        float worst = 0.0f;
        int unvoiced = 0;
        for (int sd = 0; sd < 16; sd++) {
            for (int ph = 0; ph < 4; ph++) {
                lcg_state = SEEDS[sd];
                fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, mid[f], 1, 20.0f,
                            PHASES[ph]);
                tuner_pitch_result_t r =
                    tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                if (r.hz <= 0.0f) { unvoiced++; continue; }
                float c = cents_off(r.hz, mid[f]);
                assert(c <= 3.0f);
                if (c > worst) worst = c;
            }
        }
        printf("  mid %7.2f Hz: worst |%.2f|c, unvoiced %d/64\n",
               mid[f], worst, unvoiced);
    }
    printf("tuner pitch low: 70-170 real-entry ok\n");

    // ---- Silence and pure noise gate to hz == 0 (noise sits above the RMS
    // gate, so the peak-quality gate must reject it on both paths).
    for (int i = 0; i < TUNER_PITCH_LOW_WINDOW; i++) pcm[i] = 0;
    tuner_pitch_result_t rs =
        tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
    assert(rs.hz == 0.0f && rs.conf == 0.0f);
    lcg_state = 20261217u;
    fill_noise(pcm, TUNER_PITCH_LOW_WINDOW, 474.0f);
    assert(tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW).hz == 0.0f);
    lcg_state = 20261217u;
    fill_noise(pcm, TUNER_PITCH_LOW_WINDOW, 1400.0f);
    assert(tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW).hz == 0.0f);
    printf("tuner pitch low: gates ok\n");

    // ---- 440 Hz never takes the low result: the main path reports above
    // the split, so the low path must not even run.
    lcg_state = 20261217u;
    fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, 440.0f, 1, 20.0f, 0);
    tuner_pitch_result_t r440 =
        tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
    assert(cents_off(r440.hz, 440.0f) <= 3.0f);
    assert(r440.hz > TUNER_PITCH_LOW_SPLIT);
    printf("tuner pitch low: 440 stays main-path ok\n");

    // ---- Legacy call agreement: an n == TUNER_PITCH_FRAME call over the
    // same samples as the n == TUNER_PITCH_LOW_WINDOW main path must return
    // the identical result, within 0.3 Hz of 440 Hz. (The pre-change
    // per-bit reference was 440.1905 Hz; the unnormalized estimator sits
    // ~+0.2 Hz sharp on this synthesis, so the absolute band is 0.3 Hz.)
    static int16_t win[TUNER_PITCH_LOW_WINDOW];
    lcg_state = 20261217u;
    fill_signal(win, TUNER_PITCH_LOW_WINDOW, 440.0f, 1, 20.0f, 0);
    tuner_pitch_result_t r1 = tuner_pitch_detect(win, TUNER_PITCH_LOW_WINDOW);
    tuner_pitch_result_t r2 =
        tuner_pitch_detect(win + TUNER_PITCH_LOW_WINDOW - TUNER_PITCH_FRAME,
                           TUNER_PITCH_FRAME);
    assert(r1.hz == r2.hz);
    assert(fabsf(r1.hz - 440.0f) <= 0.3f);
    printf("tuner pitch low: legacy n=1024 call ok (%.4f Hz, both windows "
           "equal)\n", r1.hz);

    // ---- v1.3 value regression (first-round reference): the phase-1 test
    // recorded 440.1905 Hz (conf 0.9489) for this exact synthesis and seed;
    // the main path is bit-exact against v1.3, so the number is pinned.
    static int16_t phase1[TUNER_PITCH_FRAME];
    lcg_state = 20261217u;
    fill_noisy_tone(phase1, TUNER_PITCH_FRAME, 440.0f, 12000.0f);
    tuner_pitch_result_t rv13 =
        tuner_pitch_detect(phase1, TUNER_PITCH_FRAME);
    printf("  phase-1 signal: %.4f Hz (ref 440.1905, conf %.4f)\n",
           rv13.hz, rv13.conf);
    assert(fabsf(rv13.hz - 440.1905f) <= 0.1f);
    printf("tuner pitch low: v1.3 440.1905 regression ok\n");

    // ---- Shorter-than-frame buffers still return all zeros.
    tuner_pitch_result_t rt = tuner_pitch_detect(win, 100);
    assert(rt.hz == 0.0f && rt.conf == 0.0f);
    assert(tuner_pitch_detect(NULL, TUNER_PITCH_FRAME).hz == 0.0f);
    printf("tuner pitch low: short-buffer contract ok\n");

    // ---- Escape regression (coordinator test 1): 30-70 Hz notes, sine and
    // harmonic partials, 20 dB and 10 dB SNR, 16 seeds x 4 window phases.
    // No frame may report >= 170 Hz; voiced 20 dB frames must sit within
    // 50 cents, voiced 10 dB frames within the right octave.
    const float esc[] = { 30.87f, 32.70f, 41.20f, 55.00f, 61.74f };
    int esc_total = 0, esc_hits = 0;
    for (int v = 0; v < 2; v++) {
        for (int s = 0; s < 2; s++) {
            float snr = s == 0 ? 20.0f : 10.0f;
            for (int f = 0; f < 5; f++) {
                float worst = 0.0f;
                int unvoiced = 0;
                for (int sd = 0; sd < 16; sd++) {
                    for (int ph = 0; ph < 4; ph++) {
                        lcg_state = SEEDS[sd];
                        fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, esc[f], v,
                                    snr, PHASES[ph]);
                        tuner_pitch_result_t r =
                            tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                        esc_total++;
                        if (r.hz >= TUNER_PITCH_LOW_SPLIT) esc_hits++;
                        if (r.hz <= 0.0f) { unvoiced++; continue; }
                        assert(r.hz < TUNER_PITCH_LOW_SPLIT);
                        float c = cents_off(r.hz, esc[f]);
                        assert(snr > 10.0f ? c <= 50.0f : c < 600.0f);
                        if (c > worst) worst = c;
                    }
                }
                printf("  esc var=%d snr=%4.1f %6.2f Hz: voiced %d/64, "
                       "worst |%.1f|c\n", v, snr, esc[f], 64 - unvoiced,
                       worst);
            }
        }
    }
    assert(esc_hits == 0);
    printf("tuner pitch low: escape regression ok (%d frames, 0 >= 170 Hz)\n",
           esc_total);

    // ---- High-frequency anti-hijack (coordinator test 2): 280-1000 Hz
    // notes, sine / harmonic / stretched partials, 20 dB SNR, 8 seeds x 4
    // phases. No subharmonic readings: voiced results stay within 10 cents
    // and above 0.9 x f0.
    const float highs[] = { 286.0f, 320.0f, 440.0f, 660.0f,
                            880.0f, 970.0f, 987.77f, 1000.0f };
    int high_total = 0, high_voiced = 0;
    float high_worst = 0.0f;
    for (int v = 0; v < 3; v++) {
        for (int f = 0; f < 8; f++) {
            for (int sd = 0; sd < 8; sd++) {
                for (int ph = 0; ph < 4; ph++) {
                    lcg_state = SEEDS[sd];
                    if (v == 2) {
                        fill_stretched(pcm, TUNER_PITCH_LOW_WINDOW, highs[f],
                                       PHASES[ph]);
                    } else {
                        fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, highs[f], v,
                                    20.0f, PHASES[ph]);
                    }
                    tuner_pitch_result_t r =
                        tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                    high_total++;
                    if (r.hz <= 0.0f) continue;
                    high_voiced++;
                    assert(r.hz >= 0.9f * highs[f]);
                    float c = cents_off(r.hz, highs[f]);
                    assert(c <= 10.0f);
                    if (c > high_worst) high_worst = c;
                }
            }
        }
    }
    printf("tuner pitch low: high anti-hijack ok (%d frames, %d voiced, "
           "worst |%.2f|c)\n", high_total, high_voiced, high_worst);

    // ---- Expression anti-hijack (review follow-up): 285-1000 Hz notes
    // under vibrato, onset ramps, per-frame decay and low SNR. Strict
    // scenarios (vibrato +-30c, onsets, decays, 6 dB SNR): no voiced frame
    // may sit beyond 50 cents of the true pitch (empty frames are allowed).
    // Wide vibrato (+-100c sweeps the instantaneous pitch a full semitone)
    // and deep noise (3/0 dB) keep percentage floors instead; measured
    // residuals and the v1.3 comparison are in patches/pitch/report.md.
    const float mids[] = { 293.66f, 329.63f, 349.23f, 392.00f,
                           440.00f, 659.26f, 880.00f };
    struct {
        const char *name; float vib_c, vib_hz, decay_db, snr_db;
        int onset_ms, band; int floor_pct;   // % of voiced frames in band
    } scn[] = {
        { "vib +-30c 5.5 Hz", 30.0f, 5.5f, 0, 90, 0, 50, 100 },
        { "onset 16 ms",       0.0f, 0.0f, 0, 90, 16, 50, 100 },
        { "onset 32 ms",       0.0f, 0.0f, 0, 90, 32, 50, 100 },
        { "onset 48 ms",       0.0f, 0.0f, 0, 90, 48, 50, 100 },
        { "onset 64 ms",       0.0f, 0.0f, 0, 90, 64, 50, 100 },
        { "decay 4 dB/frame",  0.0f, 0.0f, 4, 90, 0, 50, 100 },
        { "decay 8 dB/frame",  0.0f, 0.0f, 8, 90, 0, 50, 100 },
        { "decay 12 dB/frame", 0.0f, 0.0f, 12, 90, 0, 50, 100 },
        { "snr 6 dB",          0.0f, 0.0f, 0, 6, 0, 50, 100 },
        { "vib +-100c 6 Hz", 100.0f, 6.0f, 0, 90, 0, 130, 65 },
        { "snr 3 dB",          0.0f, 0.0f, 0, 3, 0, 50, 85 },
        { "snr 0 dB",          0.0f, 0.0f, 0, 0, 0, 50, 55 },
    };
    int nscn = (int)(sizeof scn / sizeof *scn);
    for (int s = 0; s < nscn; s++) {
        int total = 0, voiced = 0, inband = 0;
        for (int f = 0; f < 7; f++) {
            for (int sd = 0; sd < 8; sd++) {
                for (int ph = 0; ph < 4; ph++) {
                    lcg_state = SEEDS[sd];
                    for (int i = 0; i < PHASES[ph]; i++)
                        (void)lcg_uniform();
                    fill_scenario(pcm, TUNER_PITCH_LOW_WINDOW, mids[f],
                                  scn[s].vib_c, scn[s].vib_hz,
                                  scn[s].decay_db, scn[s].onset_ms,
                                  scn[s].snr_db);
                    tuner_pitch_result_t r =
                        tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                    total++;
                    if (r.hz <= 0.0f) continue;
                    voiced++;
                    float c = cents_off(r.hz, mids[f]);
                    if (c <= (float)scn[s].band) inband++;
                    else if (scn[s].floor_pct == 100) {
                        printf("  STRICT MISS %s: %7.2f Hz -> %.2f Hz "
                               "(%.1fc)\n", scn[s].name, mids[f], r.hz, c);
                        assert(c <= (float)scn[s].band);
                    }
                }
            }
        }
        if (voiced > 0)
            assert(100 * inband >= scn[s].floor_pct * voiced);
        printf("  expr %-18s: voiced %4d/%4d, within %3dc %4d (%3.0f%%)\n",
               scn[s].name, voiced, total, scn[s].band, inband,
               voiced ? 100.0f * inband / (float)voiced : 0.0f);
    }
    printf("tuner pitch low: expression anti-hijack ok\n");

    // ---- Two-tone (review follow-up): bass E1 plus ONE pure tone at the
    // fundamental's amplitude. The reading must be the bass component, the
    // pure tone, or silence - never an aliased sub-multiple of the pure
    // tone (~147 Hz = 440/3 was the pre-fix misread).
    const float f2s[] = { 440.0f, 880.0f };
    for (int k = 0; k < 2; k++) {
        int voiced = 0, bass = 0, high = 0, other = 0;
        for (int sd = 0; sd < 8; sd++) {
            lcg_state = SEEDS[sd];
            fill_two_tone(pcm, TUNER_PITCH_LOW_WINDOW, f2s[k]);
            tuner_pitch_result_t r =
                tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
            printf("  two-tone %6.1f Hz sd %u -> %8.3f Hz\n", f2s[k], sd,
                   r.hz);
            if (r.hz <= 0.0f) continue;
            voiced++;
            assert(!fk_zone(r.hz, f2s[k]));   // never the f/k alias zone
            if (cents_off(r.hz, 41.2f) <= 130.0f) bass++;
            else if (cents_off(r.hz, f2s[k]) <= 50.0f) high++;
            else other++;
        }
        assert(other == 0);
        printf("  two-tone %6.1f Hz: voiced %d/8, bass %d, pure %d, "
               "other %d\n", f2s[k], voiced, bass, high, other);
    }
    printf("tuner pitch low: two-tone ok\n");

    // ---- Low-pass noise (rumble / wind) streamed through median-3 and the
    // per-frame logic module in free mode: an 8-frame in-tune lock must
    // never fire. Voiced fraction is informational (real mics sit well
    // below RMS 3000; the gate check is the point).
    const float cuts[] = { 200.0f, 300.0f, 500.0f };
    for (int ci = 0; ci < 3; ci++) {
        tuner_logic_t st;
        tuner_logic_out_t out;
        float f1 = 0.0f, f2 = 0.0f;
        int hist = 0;
        tuner_logic_reset(&st);
        int voiced = 0, green_run = 0, worst_run = 0, locked = 0;
        for (int f = 0; f < 2000; f++) {
            lcg_state = 99991u * (unsigned)(f + 1) + 7u;
            fill_lpnoise(pcm, TUNER_PITCH_LOW_WINDOW, 3000.0f, cuts[ci]);
            tuner_pitch_result_t pr =
                tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
            float f0 = pr.hz;
            if (hist >= 2) f0 = tuner_pitch_median3(f1, f2, pr.hz);
            f1 = f2;
            f2 = pr.hz;
            if (hist < 2) hist++;
            tuner_logic_in_t in = { f0, pr.conf };
            tuner_logic_frame(&st, TUNER_MODE_CHROMATIC, &in, &out);
            if (out.voiced) {
                voiced++;
                if (out.state == TUNL_INTUNE) locked++;
                if (fabsf(out.cents) <= TUNER_IN_TUNE_CENTS) {
                    green_run++;
                    if (green_run > worst_run) worst_run = green_run;
                    continue;
                }
            }
            green_run = 0;
        }
        assert(locked == 0);
        assert(worst_run < TUNER_LOCK_FRAMES);
        printf("  lp-noise %3.0f Hz cutoff: voiced %d/2000 (%.1f%%), "
               "longest green run %d\n", cuts[ci], voiced,
               100.0f * voiced / 2000.0f, worst_run);
    }
    printf("tuner pitch low: low-pass noise ok (no lock)\n");

    // ---- Above-ceiling guard (coordinator test 5): 1005-1050 Hz tones sit
    // just past the main scan's range; the decimated low path must never
    // alias them into the bass zone. Pre-existing v1.3 legacy behaviour on
    // this synthesis (recorded as baseline in patches/pitch/report.md, all
    // 128 frames per case deterministic): 1005/1010 Hz read 1000.0 Hz or
    // "--"; 1020/1050 Hz misread as ~510/525 Hz (main-path 2x-period pick,
    // untouched by this patch and out of scope). Only NEW v1.4 readings -
    // the low-path alias zone - are forbidden here.
    const float overs[] = { 1005.0f, 1010.0f, 1020.0f, 1050.0f };
    for (int v = 0; v < 2; v++) {
        for (int f = 0; f < 4; f++) {
            for (int sd = 0; sd < 8; sd++) {
                for (int ph = 0; ph < 4; ph++) {
                    lcg_state = SEEDS[sd];
                    fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, overs[f], v,
                                20.0f, PHASES[ph]);
                    tuner_pitch_result_t r =
                        tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                    assert(!(r.hz > 140.0f && r.hz < 200.0f));
                }
            }
        }
    }
    printf("tuner pitch low: above-ceiling guard ok\n");

    // ---- Precision table (coordinator test 3): error range per frequency,
    // noise-free and 20 dB SNR. Report data only; bands are asserted above.
    printf("precision table (worst |cents|, seeds x phases):\n");
    for (int f = 0; f < 8; f++) {
        float wc = 0.0f, wn = 0.0f;
        for (int sd = 0; sd < 16; sd++) {
            for (int ph = 0; ph < 4; ph++) {
                lcg_state = SEEDS[sd];
                fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, lows[f], 1, 20.0f,
                            PHASES[ph]);
                tuner_pitch_result_t r =
                    tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                float c = cents_off(r.hz, lows[f]);
                if (c > wc) wc = c;
                lcg_state = SEEDS[sd];
                fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, lows[f], 1, 99.0f,
                            PHASES[ph]);
                r = tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                c = cents_off(r.hz, lows[f]);
                if (c > wn) wn = c;
            }
        }
        printf("  %7.2f Hz: clean %.2f | 20 dB %.2f\n", lows[f], wn, wc);
    }
    for (int f = 0; f < 8; f++) {
        float wc = 0.0f, wn = 0.0f;
        for (int sd = 0; sd < 8; sd++) {
            for (int ph = 0; ph < 4; ph++) {
                lcg_state = SEEDS[sd];
                fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, highs[f], 1, 20.0f,
                            PHASES[ph]);
                tuner_pitch_result_t r =
                    tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                float c = r.hz > 0.0f ? cents_off(r.hz, highs[f]) : 0.0f;
                if (c > wc) wc = c;
                lcg_state = SEEDS[sd];
                fill_signal(pcm, TUNER_PITCH_LOW_WINDOW, highs[f], 1, 99.0f,
                            PHASES[ph]);
                r = tuner_pitch_detect(pcm, TUNER_PITCH_LOW_WINDOW);
                c = r.hz > 0.0f ? cents_off(r.hz, highs[f]) : 0.0f;
                if (c > wn) wn = c;
            }
        }
        printf("  %7.2f Hz: clean %.2f | 20 dB %.2f\n", highs[f], wn, wc);
    }
    printf("tuner pitch low: precision table done\n");
    return 0;
}
