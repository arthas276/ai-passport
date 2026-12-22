// tuner_pitch.c - integer-domain autocorrelation pitch detection. PURE C.
// Ported from feature/ear-buddy main/ear_pitch.c (same repository; device
// proven 2026-09-29, octave-safety hardened 2026-10-11) with the range and
// note naming extended for a chromatic tuner. v1.4 runs two paths through
// the SAME algorithm (pitch_scan below): the main 16 kHz scan over
// TUNER_PITCH_FMIN..TUNER_PITCH_FMAX on the newest TUNER_PITCH_FRAME
// samples, and - when that comes back empty or below
// TUNER_PITCH_LOW_SPLIT - a decimated low/bass scan over
// TUNER_PITCH_FMIN_LOW..TUNER_PITCH_FMAX_LOW on the whole window.
// ESP32-C3 has no FPU: the correlation scan is int64 math (M extension),
// float is used only for the final hz/cents conversion.
#include "tuner_pitch.h"
#include <math.h>
#include <stdio.h>

// Voice/noise gates: RMS^2 * FRAME energy floor and minimum autocorrelation
// peak quality. A sustained instrument note at near-field mic is comfortably
// above these; set conservatively low.
#define TUNER_RMS_GATE   300.0f
#define TUNER_MIN_CONF   0.30f
// Octave safety: a periodic tone peaks at its true period L0 AND at 2L0,
// 3L0...; the chosen lag is the earliest local peak whose value is at least
// this ratio of the global peak, i.e. the fundamental, not a subharmonic.
#define TUNER_PEAK_RATIO 0.80f
// Divisor refinement: shimmer/jitter can smear L0 off a local maximum so the
// earliest-peak scan still lands on 2L0/3L0. Whatever lag wins, its integer
// divisors L/2..L/4 are re-tested at this slightly lower ratio.
#define TUNER_DIV_RATIO  0.72f

// Autocorrelation at one lag, mean removed. Integer accumulation.
static int64_t lag_corr(const int16_t *x, int n, int32_t m, int L) {
    int64_t acc = 0;
    for (int i = 0; i + L < n; i++) {
        int32_t a = x[i] - m;
        acc += (int64_t)a * (int64_t)(x[i + L] - m);
    }
    return acc;
}

// ---- Low-path windowed correlation ----
// The rectangular-window autocorrelation of the decimated signal carries a
// truncation term that rides on the fundamental's own cosine with a phase
// offset; at bass periods it is worth up to ~8% of the peak (B0) and slides
// the parabola vertex 1-3 samples depending on where the note sits in the
// window (measured: E1 errors wander 1.3..13.1 cents over window phases).
// A Hann window on the decimated samples removes the boundary term, and
// dividing each lag by the window autocorrelation g(L) = sum w[i]*w[i+L]
// removes the triangular envelope, so peak thresholds keep their meaning.
// conf = Rn(best)/sum(y[i]^2). Tables build once per decimated length; the
// float cos runs there, never per frame.
#define LOW_SR      (TUNER_PITCH_SR / TUNER_PITCH_LOW_DECIM)  // 8000
/* Bass lag bounds: LOW_SR / TUNER_PITCH_FMAX_LOW = 8000/170 = 47 and
 * LOW_SR / TUNER_PITCH_FMIN_LOW + 1 = 8000/30 + 1 = 267 (parabola upper
 * bound). Kept as literals: the float-division forms are not integer
 * constant expressions, so they cannot size these static arrays; the
 * asserts below pin the literals to those derivations. */
#define LOW_LAG_MIN 47
#define LOW_LAG_TOP 267
#define LOW_RL_N    (LOW_LAG_TOP + 1)                         // 268
#define LOW_RN_N    (LOW_LAG_TOP - LOW_LAG_MIN + 2)           // 222
#define LOW_RL_SHIFT 20
/* Main-path lag bounds: TUNER_PITCH_SR / TUNER_PITCH_FMAX = 16000/1000 = 16
 * and TUNER_PITCH_SR / TUNER_PITCH_FMIN = 16000/70 = 228 (LOW_LAG_TOP-style
 * parabola bound 229). Same literal-with-assert scheme as the bass bounds. */
#define MAIN_LAG_MIN 16
#define MAIN_LAG_TOP 229
/* Shared raw-correlation table for the unwindowed scans (see pitch_scan).
 * Indexed by absolute lag; 288 covers every lag the tree scans (the deepest
 * is the bass ceiling 266 + parabola bound 1). */
#define MAIN_TBL_N 288
_Static_assert(LOW_LAG_MIN == (int)(LOW_SR / TUNER_PITCH_FMAX_LOW),
               "LOW_LAG_MIN must track sr/decim and the low-path ceiling");
_Static_assert(LOW_LAG_TOP - 1 == (int)(LOW_SR / TUNER_PITCH_FMIN_LOW),
               "LOW_LAG_TOP-1 must track sr/decim and the low-path floor");
_Static_assert(MAIN_LAG_MIN == (int)(TUNER_PITCH_SR / TUNER_PITCH_FMAX),
               "MAIN_LAG_MIN must track sr and the main-path ceiling");
_Static_assert(MAIN_LAG_TOP - 1 == (int)(TUNER_PITCH_SR / TUNER_PITCH_FMIN),
               "MAIN_LAG_TOP-1 must track sr and the main-path floor");
static int16_t low_w[TUNER_PITCH_LOW_WINDOW / TUNER_PITCH_LOW_DECIM];
static int16_t low_y[TUNER_PITCH_LOW_WINDOW / TUNER_PITCH_LOW_DECIM];
static int64_t low_rl[LOW_RL_N];
static int64_t low_rn_tbl[LOW_RN_N];
static int low_ready_n = 0;
static int64_t main_corr_tbl[MAIN_TBL_N];
static int main_tbl_lo = 0, main_tbl_hi = -1;   // empty until first build

static void low_window_init(int n, int top)
{
    for (int i = 0; i <= n / 2; i++) {
        int v = (int)(32767.0 * 0.5
                * (1.0 - cos(6.2831853 / (n - 1) * i)) + 0.5);
        low_w[i] = (int16_t)v;
        low_w[n - 1 - i] = (int16_t)v;
    }
    int64_t g0 = 0;
    for (int i = 0; i < n; i++) g0 += (int64_t)low_w[i] * low_w[i];
    // g(L) > 0 over the whole table range (L <= lag_max + 1 << n - 2).
    for (int L = 0; L <= top; L++) {
        int64_t g = 0;
        for (int i = 0; i + L < n; i++)
            g += (int64_t)low_w[i] * low_w[i + L];
        low_rl[L] = (g0 << LOW_RL_SHIFT) / g;
    }
    low_ready_n = n;
}

// Build the windowed frame and the shared normalized-autocorrelation
// table. Rn(L) is computed exactly once per lag into low_rn_tbl, so Pass A
// and Pass B (plus divisor refinement and the parabola) just index it -
// on the target core each integer MAC costs ~100x the host's, and sharing
// the table halves the bass path per-frame cost versus recomputing the
// Pass A and Pass B correlations. Table covers lags lag_min-1..lag_max+1
// (the extra ends feed the parabola).
static void low_build_tbl(const int16_t *pcm, int n, int32_t mean,
                          int lag_min, int lag_max)
{
    if (low_ready_n != n) low_window_init(n, lag_max + 1);
    for (int i = 0; i < n; i++) {
        low_y[i] = (int16_t)(((int32_t)(pcm[i] - mean) * low_w[i]) >> 15);
    }
    for (int L = lag_min - 1; L <= lag_max + 1; L++) {
        int64_t r = lag_corr(low_y, n, 0, L);
        low_rn_tbl[L - LOW_LAG_MIN + 1] = (r * low_rl[L]) >> LOW_RL_SHIFT;
    }
}

// Shared-table accessor for the windowed low path; L within
// [lag_min - 1, lag_max + 1].
static int64_t low_rn_at(int L)
{
    return low_rn_tbl[L - LOW_LAG_MIN + 1];
}

// Correlation accessor for one scan lag: the main path uses the raw
// rectangular estimate, the windowed low path indexes the shared table.
// Both read their per-frame table whenever the lag is covered by it;
// anything outside (the sub-octave divisor lags below lag_min - 1 on the
// low path) is computed fresh.
static int64_t scan_corr(const int16_t *pcm, int n, int32_t m, int L,
                         int windowed)
{
    if (!windowed) {
        if (L >= main_tbl_lo && L <= main_tbl_hi) return main_corr_tbl[L];
        return lag_corr(pcm, n, m, L);
    }
    if (L >= LOW_LAG_MIN - 1 && L <= LOW_LAG_TOP) return low_rn_at(L);
    // Windowed, below the shared table: same normalization as the table.
    return (lag_corr(low_y, n, 0, L) * low_rl[L]) >> LOW_RL_SHIFT;
}

// Core scan shared by both paths: mean -> energy gate -> octave-safe
// earliest-peak + divisor lag scan -> far-period support -> parabolic
// interpolation. `sr` and [fmin, fmax] parameterize the sample rate and lag
// range so the main path and the decimated low path run identical logic
// with identical constants. Out-params (may be NULL), both computed before
// the range judgement and carried through every return path:
//   *edge  - set when the winning lag fails the far-period support check,
//            i.e. it is the lag_min shoulder of a much lower fundamental,
//            not a real period;
//   *range - why an estimate was rejected: 0 = valid or confidence-
//            insufficient, 1 = estimate above fmax, -1 = below fmin.
// `windowed` switches the LOW path to the Hann-windowed, g(L)-normalized
// correlation with its shared per-lag table; the main path always runs
// unwindowed (v1.3 unchanged).
static tuner_pitch_result_t pitch_scan(const int16_t *pcm, int n, int sr,
                                       float fmin, float fmax, int *edge,
                                       int *range, int windowed) {
    tuner_pitch_result_t r = {0.0f, 0.0f};
    if (edge) *edge = 0;
    if (range) *range = 0;
    // 1) Mean + energy gate (e0 == n * rms^2, so the gate is an RMS test).
    int32_t m = 0;
    double msum = 0.0;
    for (int i = 0; i < n; i++) msum += pcm[i];
    m = (int32_t)(msum / n + (msum >= 0 ? 0.5 : -0.5));
    int64_t e0 = 0;
    for (int i = 0; i < n; i++) {
        int32_t d = pcm[i] - m;
        e0 += (int64_t)d * d;
    }
    if (e0 < (int64_t)(TUNER_RMS_GATE * TUNER_RMS_GATE) * n) return r;
    const int lag_min = (int)(sr / fmax);
    const int lag_max = (int)(sr / fmin);
    // 2) Pass A: global peak value. Pass B: earliest local peak >= ratio.
    if (lag_max >= n) return r;
    // Shared per-lag tables, built after the lag_max >= n guard: every
    // correlation below (Pass A, Pass B, fallback, divisor recheck,
    // far-support window, parabola) then reads a value that was computed
    // exactly once this frame. The windowed low path refreshes its
    // normalized table (the gate above still ran on the unwindowed signal);
    // the raw path fills main_corr_tbl over lag_min-1..lag_max+1.
    if (windowed) {
        low_build_tbl(pcm, n, m, lag_min, lag_max);
    } else if (lag_max + 1 < MAIN_TBL_N) {
        main_tbl_lo = lag_min - 1;
        main_tbl_hi = lag_max + 1;
        for (int L = main_tbl_lo; L <= main_tbl_hi; L++)
            main_corr_tbl[L] = lag_corr(pcm, n, m, L);
    } else {
        main_tbl_hi = -1;   // span too wide for the table: compute fresh
    }
    int64_t peak_val = 0;
    for (int L = lag_min; L <= lag_max; L++) {
        int64_t a = scan_corr(pcm, n, m, L, windowed);
        if (a > peak_val) peak_val = a;
    }
    if (peak_val <= 0) return r;
    const int64_t peak_thr = (int64_t)(TUNER_PEAK_RATIO * (double)peak_val);
    int best = -1;
    int64_t best_acc = 0;
    // No left-edge special case: at FMAX the raw correlation is still in its
    // small-angle near-max zone for low tones, so lag_min itself must not be
    // treated as a peak. The first TRUE local maximum of a low tone is its
    // fundamental period (corr falls to the half-period valley, then rises).
    int64_t prev = scan_corr(pcm, n, m, lag_min, windowed);
    int64_t cur = scan_corr(pcm, n, m, lag_min + 1, windowed);
    for (int L = lag_min + 1; L < lag_max; L++) {
        int64_t next = scan_corr(pcm, n, m, L + 1, windowed);
        if (cur >= prev && cur >= next && cur >= peak_thr) {
            best = L;              // earliest qualifying local maximum
            best_acc = cur;
            break;
        }
        prev = cur;
        cur = next;
    }
    if (best < 0) {                // no early peak qualified: global argmax
        for (int L = lag_min; L <= lag_max; L++) {
            int64_t a = scan_corr(pcm, n, m, L, windowed);
            if (a > best_acc) { best_acc = a; best = L; }
        }
    }
    if (best < 0 || best_acc <= 0) return r;
    // 2b) Divisor refinement: re-test L/2..L/4 of the winner (v1.3 rule).
    // The windowed low path re-tests L/2..L/8 and descends to Ld >= 6
    // (~1333 Hz at the decimated rate): a mid/high note the low path
    // aliased onto a k-th multiple of its period has a >= TUNER_DIV_RATIO
    // correlation peak at best/k, so the recheck walks the winner below the
    // bass floor - and such a "period" is not a note the low path may
    // report (veto below). A true bass note has a negative half-period
    // valley at best/2..best/3, so it never moves. Every divisor step must
    // also be a local maximum (Pass B's own peak convention): a pure tone's
    // correlation rises monotonically toward lag 0, and stepping onto that
    // slope - its L/8 value sits within ~1% of the ratio cut - would walk a
    // real bass note to the floor and veto it.
    const int div_top = windowed ? 8 : 4;
    const int div_floor = windowed ? 6 : lag_min;
    for (int div = 2; div <= div_top; div++) {
        int Ld = best / div;
        if (Ld < div_floor) break;
        int64_t ad = scan_corr(pcm, n, m, Ld, windowed);
        if (ad > 0
            && (!windowed
                || (ad >= scan_corr(pcm, n, m, Ld - 1, windowed)
                    && ad >= scan_corr(pcm, n, m, Ld + 1, windowed)))
            && (float)ad >= TUNER_DIV_RATIO * (float)best_acc) {
            best = Ld;
            best_acc = ad;
            div = 1;   // recheck divisors against the new, shorter lag
        }
    }
    if (windowed && best < lag_min) {
        // Sub-octave veto: the recheck moved the winner below the bass
        // floor, so the frame is an aliased higher note, not a bass note.
        // Invalidate outright - no parabola, no confidence.
        return r;
    }
    // 2c) Far-period support: a true period L also peaks at 5*L (4*L when
    // 5*L leaves the scan range), within +/-2 samples for non-integer
    // periods; a lag_min shoulder pick of a much lower fundamental does not
    // (ratio < 0.65 there). Without this check a 30-70 Hz frame can come
    // back as a bogus in-range note near FMAX instead of handing over to
    // the low path. The ratio is taken between overlap-length-normalized
    // values: the raw correlation decays like (n - L), which left only ~2%
    // steady-state headroom on the raw ratio (measured 0.80-0.87 for clean
    // tones, 0.42 under wide vibrato) and flagged legal mid/high notes as
    // edge artefacts. 0.80 = 4/5 exactly, so the test stays in integers:
    // 5*a_far*(n - best) < 4*best_acc*(n - far). Worst case a ~ 2^41 and
    // n <= 1536 < 2^11, so each product stays below 2^55 - no overflow.
    if (edge) {
        int far = 5 * best;
        if (far + 2 > lag_max) far = 4 * best;
        if (far + 2 <= lag_max) {
            int64_t a_far = 0;
            for (int L = far - 2; L <= far + 2; L++) {
                int64_t a = scan_corr(pcm, n, m, L, windowed);
                if (a > a_far) a_far = a;
            }
            if (5 * a_far * (n - best) < 4 * best_acc * (n - far)) {
                *edge = 1;
            }
        }
    }
    // 3) Parabolic interpolation around the best lag for sub-sample precision.
    int64_t aL = scan_corr(pcm, n, m, best - 1, windowed);
    int64_t aC = scan_corr(pcm, n, m, best, windowed);
    int64_t aR = scan_corr(pcm, n, m, best + 1, windowed);
    float denom = (float)(aL - 2 * aC + aR);
    float shift = 0.0f;
    if (denom < 0.0f) {   // concave peak only; otherwise keep integer lag
        shift = 0.5f * (float)(aL - aR) / denom;
    }
    float lag = (float)best + shift;
    float hz = (float)sr / lag;
    float conf;
    if (windowed) {
        // normalized peak quality against the windowed frame energy
        int64_t y0 = lag_corr(low_y, n, 0, 0);
        conf = y0 > 0 ? (float)((double)best_acc / (double)y0) : 0.0f;
    } else {
        conf = (float)((double)best_acc / (double)e0);
    }
    if (conf < TUNER_MIN_CONF || hz < fmin ||
        hz > fmax) {
        if (range) {
            *range = hz > fmax ? 1 : (hz < fmin ? -1 : 0);
        }
        return (tuner_pitch_result_t){0.0f, conf};
    }
    r.hz = hz;
    r.conf = conf;
    return r;
}

// Detect F0 of one buffer: the main path scans only the newest
// TUNER_PITCH_FRAME samples (v1.3 behaviour, constants untouched); it hands
// over to the low path when it is unvoiced or below TUNER_PITCH_LOW_SPLIT,
// when its winning lag fails the far-period support check (lag_min shoulder
// of a much lower fundamental), or when it was rejected BELOW the main
// floor. A main estimate rejected ABOVE the ceiling keeps v1.3's empty
// readout: running the low path there would alias a strong ~800-2000 Hz
// note down to ~167 Hz. The low path itself runs windowed (Hann) with
// lag-normalized correlations, and its divisor recheck reaches below the
// bass floor: an aliased mid/high note fails that sub-octave veto and the
// low result comes back empty, so the main readout survives. Below the
// split the better of the two results wins (see the pick rule below).
tuner_pitch_result_t tuner_pitch_detect(const int16_t *pcm, int n) {
    tuner_pitch_result_t none = {0.0f, 0.0f};
    if (!pcm || n < TUNER_PITCH_FRAME) return none;
    int edge = 0, range = 0;
    tuner_pitch_result_t main_r =
        pitch_scan(pcm + n - TUNER_PITCH_FRAME, TUNER_PITCH_FRAME,
                   (int)TUNER_PITCH_SR, TUNER_PITCH_FMIN, TUNER_PITCH_FMAX,
                   &edge, &range, 0);
    if (main_r.hz >= TUNER_PITCH_LOW_SPLIT && edge == 0) return main_r;
    if (range == 1 && edge == 0) return main_r;
    // Low path: decimate the whole window by adjacent-pair average. Only
    // the newest TUNER_PITCH_LOW_WINDOW samples take part (capture never
    // hands the detector more than that today). Static buffer: one audio
    // task owns this module on the device.
    int w = n < TUNER_PITCH_LOW_WINDOW ? n : TUNER_PITCH_LOW_WINDOW;
    const int16_t *src = pcm + (n - w);
    static int16_t decim[TUNER_PITCH_LOW_WINDOW / TUNER_PITCH_LOW_DECIM];
    int m = w / TUNER_PITCH_LOW_DECIM;
    for (int i = 0; i < m; i++) {
        decim[i] = (int16_t)(((int32_t)src[2 * i]
                              + (int32_t)src[2 * i + 1]) >> 1);
    }
    tuner_pitch_result_t low =
        pitch_scan(decim, m, (int)(TUNER_PITCH_SR / TUNER_PITCH_LOW_DECIM),
                   TUNER_PITCH_FMIN_LOW, TUNER_PITCH_FMAX_LOW, NULL, NULL, 1);
    // Pick: the low result must itself be valid (pitch_scan already enforces
    // conf >= TUNER_MIN_CONF and FMIN_LOW..FMAX_LOW) AND either the main
    // path was unvoiced, or it landed well above the low result, i.e. on a
    // harmonic of it, or the two paths agree closely and the low path's
    // windowed scan is the more precise of the two. `conf` travels with
    // whichever path is returned.
    if (low.hz != 0.0f
        && (main_r.hz == 0.0f || low.hz < 0.75f * main_r.hz
            || (main_r.hz > 0.0f
                && fabsf(low.hz - main_r.hz) <= 0.03f * main_r.hz))) {
        return low;
    }
    return main_r;
}

// Median of three: one glitchy or unvoiced frame between two good ones must
// not flicker the readout.
float tuner_pitch_median3(float a, float b, float c) {
    float lo = a < b ? a : b;
    float hi = a < b ? b : a;
    if (c < lo) return lo;
    if (c > hi) return hi;
    return c;
}

float tuner_pitch_cents(float f0, float target_hz) {
    if (f0 <= 0.0f || target_hz <= 0.0f) return 0.0f;
    return 1200.0f * log2f(f0 / target_hz);
}

// Equal-tempered: midi = 69 + 12*log2(hz/a4), rounded to nearest semitone.
static float s_a4 = 440.0f;

void tuner_pitch_set_a4(uint16_t a4_hz) {
    float a4 = (float)a4_hz;
    if (a4 < (float)TUNER_A4_MIN) a4 = (float)TUNER_A4_MIN;
    if (a4 > (float)TUNER_A4_MAX) a4 = (float)TUNER_A4_MAX;
    s_a4 = a4;
}

uint16_t tuner_pitch_a4(void) {
    return (uint16_t)(s_a4 + 0.5f);
}

int16_t tuner_note_from_hz(float hz) {
    if (hz <= 0.0f) return -1;
    float midi = 69.0f + 12.0f * log2f(hz / s_a4);
    float rounded = floorf(midi + 0.5f);
    if (rounded < 21.0f) rounded = 21.0f;    // A0
    if (rounded > 108.0f) rounded = 108.0f;  // C8
    return (int16_t)rounded;
}

// Deviation from the NEAREST semitone (what a tuner displays).
float tuner_note_cents(float hz, int16_t *midi) {
    int16_t n = tuner_note_from_hz(hz);
    if (midi) *midi = n;
    if (n < 0) return 0.0f;
    return tuner_pitch_cents(hz, tuner_note_freq(n));
}

// Full-range note names: sharps, scientific octave (C4 = middle C).
const char *tuner_note_name(int16_t midi) {
    static char buf[4];
    static const char *NAMES[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B",
    };
    if (midi < 21 || midi > 108) return "--";
    snprintf(buf, sizeof(buf), "%s%d", NAMES[midi % 12], midi / 12 - 1);
    return buf;
}

// Equal-tempered frequency of a MIDI note.
float tuner_note_freq(int16_t midi) {
    return s_a4 * exp2f((midi - 69) / 12.0f);
}
