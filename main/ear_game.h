// ear_game.h - shared types/constants for EAR BUDDY (pocket ear trainer).
// Pure C header: no IDF/LVGL includes so [PURE] modules can compile on host.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// ---------------------------------------------------------------------------
// Pet stages & XP economy (PRD 4.1)
// ---------------------------------------------------------------------------
// Cumulative XP thresholds to REACH each stage. XP never decreases.
#define EAR_XP_HATCHLING   10u   // Egg -> Hatchling
#define EAR_XP_CHICK       30u   // Hatchling -> Chick
#define EAR_XP_FLEDGLING   80u   // Chick -> Fledgling
#define EAR_XP_SONGBIRD   160u   // Fledgling -> Songbird
// v1.7 endgame ranks: growth no longer stops at Songbird - long-term
// practice keeps paying with three virtuoso ranks (PRD 4.1).
#define EAR_XP_VIRTUOSO   320u   // Songbird -> Virtuoso
#define EAR_XP_MASTER     640u   // Virtuoso -> Master
#define EAR_XP_LEGEND    1280u   // Master -> Legend (final stage)
#define EAR_STAGE_COUNT    8u

typedef enum {
    EAR_STAGE_EGG = 0,
    EAR_STAGE_HATCHLING,
    EAR_STAGE_CHICK,
    EAR_STAGE_FLEDGLING,
    EAR_STAGE_SONGBIRD,
    EAR_STAGE_VIRTUOSO,   // v1.7 endgame ranks (thresholds above).
    EAR_STAGE_MASTER,
    EAR_STAGE_LEGEND,
} ear_stage_t;

// XP awards (PRD 4.1): book + persist at the moment of each correct answer.
#define EAR_XP_CORRECT      1u   // per correct quiz answer
#define EAR_XP_PERFECT      3u   // bonus when session ends 10/10
// Note: no per-day caps: no RTC, no date features (PRD 2).
#define EAR_XP_SING_PASS    2u   // per PASSed sing attempt
#define EAR_XP_DUET          3u   // per performed duet round (v1.3)
#define EAR_XP_DICT_CORRECT  1u   // per fully-correct melody, first try (v1.4)
#define EAR_XP_DICT_PERFECT  2u   // extra when the melody was exact (v1.4)
#define EAR_XP_DICT_PARTIAL  1u   // half the melody right, keeps practice going
#define EAR_XP_RHY_PASS      1u   // rhythm pattern with >= 2/3 onsets hit (v1.8)
#define EAR_XP_RHY_PERFECT   2u   // every onset hit, no extra taps (v1.8)

// ---------------------------------------------------------------------------
// Quiz model
// ---------------------------------------------------------------------------
#define EAR_QUESTIONS_PER_SESSION 10u
#define EAR_LEVEL_MIN 1u
// v1.9: INTERVAL/CHORD quizzes grow to five levels (wider intervals at L4,
// seventh chords + chord inversions at L5). The pitch-flow modes (sing,
// dictation, rhythm, sightsing) keep their own three-level scale.
#define EAR_QUIZ_LEVEL_MAX 5u
#define EAR_LEVEL_MAX 3u   // pitch-flow modes (dictation/rhythm/sightsing)

typedef enum {
    EAR_MODE_INTERVAL = 0,
    EAR_MODE_CHORD,
    EAR_MODE_SING,
    // v2.2 listen modes: the question plays a sequence (scale run or chord
    // progression) before the choice; EAR_LISTEN_LEVEL_MAX levels each.
    EAR_MODE_SCALE,
    EAR_MODE_CADENCE,
    EAR_MODE_COUNT,
} ear_mode_t;
#define EAR_LISTEN_LEVEL_MAX 3u   // SCALE / CADENCE levels (v2.2)

// HOME mode card order (v2.2): new listen modes follow CHORD so the three
// listen-then-choose families sit together. Persisted data does not depend
// on these indices.
typedef enum {
    EAR_HOME_INTERVAL = 0, EAR_HOME_CHORD, EAR_HOME_SCALE, EAR_HOME_CADENCE,
    EAR_HOME_SING, EAR_HOME_DUET, EAR_HOME_DICTATION, EAR_HOME_VS,
    EAR_HOME_RHY, EAR_HOME_SIGHTSING, EAR_HOME_PLAY, EAR_HOME_REVIEW,
    EAR_HOME_STATS, EAR_HOME_SETUP,
    EAR_HOME_COUNT
} ear_home_t;

// Answer kinds. First 6 = intervals (ascending semitones), then chords.
// Index order is fixed: ear_model level tables and asset gen depend on it.
typedef enum {
    EAR_KIND_MIN2 = 0, EAR_KIND_MAJ2,
    EAR_KIND_MIN3, EAR_KIND_MAJ3,
    EAR_KIND_P4, EAR_KIND_P5,
    EAR_KIND_DIM, EAR_KIND_MIN, EAR_KIND_MAJ, EAR_KIND_AUG,
    EAR_KIND_MAJ7, EAR_KIND_DOM7,
    // v1.9 L4/L5 kinds appended AFTER the existing set: kind indices are
    // persisted in the NVS miss-count blob, so earlier indices must not move.
    EAR_KIND_MIN6, EAR_KIND_MAJ6,      // wider intervals (8/9 semitones)
    EAR_KIND_MIN7I, EAR_KIND_MAJ7I,    // 10/11 semitones (the I = interval;
                                        // MAJ7 alone is the chord kind)
    EAR_KIND_OCT,                      // perfect octave (12)
    EAR_KIND_MIN7C,                    // minor seventh chord (0,3,7,10)
    // v2.2 listen modes: appended AFTER the existing set (kind indices persist
    // in the NVS miss-count blob). The pre-v2.2 set is 0..17 (18 kinds;
    // EAR_KIND_COUNT was 18), so these land at 18..27.
    EAR_KIND_SCL_MAJ,    // 18 major scale            0 2 4 5 7 9 11
    EAR_KIND_SCL_MIN,    // 19 natural minor          0 2 3 5 7 8 10
    EAR_KIND_SCL_HARM,   // 20 harmonic minor         0 2 3 5 7 8 11
    EAR_KIND_SCL_PMAJ,   // 21 major pentatonic       0 2 4 7 9
    EAR_KIND_SCL_PMIN,   // 22 minor pentatonic       0 3 5 7 10
    EAR_KIND_SCL_BLUES,  // 23 blues                  0 3 5 6 7 10
    EAR_KIND_CAD_AUTH,   // 24 authentic  V-I
    EAR_KIND_CAD_PLAG,   // 25 plagal     IV-I
    EAR_KIND_CAD_HALF,   // 26 half       IV-V (ends on V)
    EAR_KIND_CAD_DECEP,  // 27 deceptive  V-vi
    EAR_KIND_COUNT
} ear_kind_t;

// Answer kind table. semis = interval semitones (0xFF for chords);
// chord[] = semitone offsets from root; len = chord tone count (0 = interval).
typedef struct {
    const char *label;   // option text shown on screen ("m3", "maj", ...)
    uint8_t semis;       // interval size in semitones (0xFF = chord kind)
    uint8_t len;         // chord tone count (0 = interval)
    uint8_t chord[4];    // chord semitone offsets from root
} ear_kind_info_t;

// Indexed by ear_kind_t; order matches the enum above.
extern const ear_kind_info_t EAR_KINDS[EAR_KIND_COUNT];

// Level option tables: EAR_LEVELS[mode][level-1] = list of ear_kind_t values.
// Quiz modes use 5 rows (v1.9); the SING row is unused (kept zeroed).
#define EAR_OPTS_MAX 6
extern const uint8_t EAR_LEVELS[EAR_MODE_COUNT][EAR_QUIZ_LEVEL_MAX][EAR_OPTS_MAX];
extern const uint8_t EAR_LEVEL_OPT_COUNT[EAR_MODE_COUNT][EAR_QUIZ_LEVEL_MAX];

// Interval playback direction (PRD 3.1, v1.6). Chord questions ignore it.
// L1 draws UP only; L2 mixes UP/DOWN; L3 adds HARMONIC (both notes at
// once). The answer is the interval itself either way - direction is not
// graded, it only changes how the question sounds.
typedef enum {
    EAR_DIR_UP = 0,   // root first, then root+semis (the pre-v1.6 behavior)
    EAR_DIR_DOWN,     // higher note first, then root
    EAR_DIR_HARM,     // both notes simultaneously (chord mixer path)
    EAR_DIR_COUNT
} ear_dir_t;

// One quiz question.
typedef struct {
    uint8_t root;             // MIDI root note 60..69 (C4..A4)
    ear_kind_t answer;        // correct kind (index into EAR_KINDS)
    ear_dir_t dir;            // interval playback direction (v1.6)
    uint8_t inv;              // chord inversion rotation (v1.9 L5; 0 = root
                              // position). Grading is quality-only either way.
    uint8_t options[EAR_OPTS_MAX];  // presented kinds (may repeat values
                              // across questions, never within one question)
} ear_question_t;

// Quiz session state (10 questions per session).
typedef struct {
    ear_mode_t mode;          // quiz mode: INTERVAL/CHORD/SCALE/CADENCE
    uint8_t level;            // 1..EAR_QUIZ_LEVEL_MAX (listen modes clamp to
                              // 1..EAR_LISTEN_LEVEL_MAX, see session_init)
    uint8_t index;            // 0-based current question
    uint8_t score;            // correct answers so far
    uint8_t combo;            // consecutive correct (display only)
    uint8_t best_combo;       // max combo this session
    uint8_t prev_kind;        // ear_kind_t of previous answer (anti-repeat)
} ear_session_t;

// --- quiz model API (ear_model.c, pure) ---
// Fill a fresh session. mode must be a quiz mode (INTERVAL/CHORD, v2.2 also
// SCALE/CADENCE; SING has no quiz). The level is clamped per mode: quiz
// modes to 1..EAR_QUIZ_LEVEL_MAX, listen modes to 1..EAR_LISTEN_LEVEL_MAX;
// SING is not clamped.
void ear_model_session_init(ear_session_t *s, ear_mode_t mode, uint8_t level);
// Weakness-weighted question draw (v1.8): miss counts per kind (indexed by
// ear_kind_t, from the persisted store) bias the answer toward kinds the
// user gets wrong; NULL resets to uniform drawing.
void ear_model_set_miss(const uint32_t *miss_per_kind);
// Generate the NEXT question into *q. Draws a root in 60..69 and an answer
// from the level option table; never repeats the previous answer kind, and
// shuffles the option list so the answer position is random.
void ear_model_next_question(ear_session_t *s, ear_question_t *q);
// Grade the user's choice (index into q->options). Returns true when the
// choice is the answer. Updates score/combo/best_combo in *s.
bool ear_model_grade(ear_session_t *s, const ear_question_t *q, uint8_t choice);
// Level adjust at session end: >=8 correct -> +1 (max level_max); <=4 -> -1
// (min 1). Quiz modes pass EAR_QUIZ_LEVEL_MAX, pitch-flow modes pass
// EAR_LEVEL_MAX. Returns the new level; *level_changed set accordingly.
uint8_t auto_level_adjust(uint8_t old_level, uint8_t score, uint8_t level_max,
                          bool *changed);
// Session perfect bonus eligibility.
bool ear_model_perfect(const ear_session_t *s);

// --- REVIEW mode (mistake trainer, v2.0) ---
// Kinds with miss > 0 (mixed intervals + chords). Returns pool size.
uint8_t ear_model_review_pool(const uint32_t *miss, uint8_t *out);
// Total misses left across all kinds.
uint32_t ear_model_review_total(const uint32_t *miss);
// A review correct answer graduates the kind (miss floor 0); returns new.
uint32_t ear_model_review_graduate(uint32_t *miss, ear_kind_t k);
// One review question: miss-weighted answer from pool, 3 same-category
// distractors, shuffled options. prev_kind suppresses repeats.
void ear_model_review_question(const uint32_t *miss, const uint8_t *pool,
                               uint8_t pool_n, uint8_t prev_kind,
                               ear_question_t *q);

// Combo milestones (v2.0 streak rewards): bonus XP at these combo sizes.
#define EAR_COMBO_BRONZE 5u    // +1 XP status flash
#define EAR_COMBO_GOLD  10u    // +2 XP and the evolve fanfare

// ---------------------------------------------------------------------------
// Dictation (melody echo) mode - v1.4 (PRD 3.4)
// ---------------------------------------------------------------------------
#define EAR_DICTATION_MAX_NOTES 5u     // notes per melody at level 3
#define EAR_DICTATION_MIN_NOTES 2u     // fewer confirmed notes -> TOO SHORT
// Playback tempo per level (ms per note); EAR_DICTATION_GAP_MS between notes.
extern const uint16_t EAR_DICTATION_NOTE_MS[EAR_LEVEL_MAX];
#define EAR_DICTATION_GAP_MS 140u

// --- pet API (ear_pet.c, pure) ---
// Stage from cumulative XP (thresholds in ear_game.h).
ear_stage_t ear_pet_stage(uint32_t xp);
// XP still needed to next stage; 0 when already final stage.
uint32_t ear_pet_xp_to_next(uint32_t xp);
// XP floor of current stage (for progress bar normalization).
uint32_t ear_pet_stage_floor(uint32_t xp);
// XP ceiling of current stage (= next threshold; final stage -> same as floor,
// bar shows full).
uint32_t ear_pet_stage_ceiling(uint32_t xp);

// v2.2 post-LEGEND tiers: growth keeps paying after the final stage.
#define EAR_XP_TIER1 1600u   // LEGEND II
#define EAR_XP_TIER2 2000u   // LEGEND III
#define EAR_XP_TIER3 2560u   // LEGEND IV
#define EAR_XP_TIER4 3200u   // LEGEND V (final)
// Rank ladder over stages + tiers: tier 0 = the eight stages ("EGG"..
// "LEGEND"), 1..4 = LEGEND II..V. The rank_* helpers cover both, so the
// HOME bar and XP line keep rolling once XP passes EAR_XP_LEGEND.
uint8_t ear_pet_tier(uint32_t xp);            // 0 below 1600 .. 4 at 3200 and above
const char *ear_pet_rank_name(uint32_t xp);   // "EGG".."LEGEND", "LEGEND II".."LEGEND V"
uint32_t ear_pet_rank_floor(uint32_t xp);     // XP floor of the current stage or tier
uint32_t ear_pet_rank_ceiling(uint32_t xp);   // next floor; == floor at LEGEND V
// HOME XP line: "XP <n>  next <n>" through the stages, "XP <n>  <next rank>
// <its floor>" across the tiers, "XP <n>  LEGEND V MAX" at the final tier.
// snprintf return semantics; never overruns cap.
int ear_pet_xp_line(char *out, size_t cap, uint32_t xp);

// --- pet interactions: mood + treats (v2.1) ---
// Mood is session-scoped RAM state (no persistence: without an RTC a stored
// "last mood" would age wrongly across power cycles). joy 0..100;
// interactions and quiz answers move it, idle time decays it.
#define EAR_PET_TREATS_MAX 9u      // treat bank cap (earned on perfect runs)
#define EAR_MOOD_GRACE_MS 30000u   // idle time before joy starts decaying
#define EAR_MOOD_DECAY_MS 2000u    // then -1 joy per further 2 s of idle

typedef enum {
    EAR_MOOD_SLEEPY = 0,           // joy < 20: neglected
    EAR_MOOD_CONTENT,              // joy < 45
    EAR_MOOD_HAPPY,                // joy < 75
    EAR_MOOD_JOY,                  // everything above
    EAR_MOOD_COUNT
} ear_mood_t;

typedef struct {
    int16_t joy;                   // 0..100
    uint32_t idle_ms;              // ms since the last mood event
} ear_pet_mood_t;

typedef enum {
    EAR_MOOD_EV_PET = 0,           // petting on the PLAY screen (+10)
    EAR_MOOD_EV_FEED,              // feeding a treat (+20)
    EAR_MOOD_EV_CORRECT,           // correct quiz answer (+5)
    EAR_MOOD_EV_WRONG,             // wrong quiz answer (-6)
} ear_mood_ev_t;

void ear_pet_mood_init(ear_pet_mood_t *m);            // starts CONTENT (30)
void ear_pet_mood_event(ear_pet_mood_t *m, ear_mood_ev_t ev);
// Advance idle time by dt_ms; beyond the grace window joy decays 1 per
// EAR_MOOD_DECAY_MS. Call with real elapsed ms, any cadence.
void ear_pet_mood_tick(ear_pet_mood_t *m, uint32_t dt_ms);
ear_mood_t ear_pet_mood_get(const ear_pet_mood_t *m);
const char *ear_pet_mood_name(ear_mood_t mood);       // "SLEEPY"..
const char *ear_pet_stage_name(ear_stage_t st);       // "EGG".."LEGEND"
// Treats bank: earn is capped at EAR_PET_TREATS_MAX (returns the new
// count); feed fails (false, no change) when the bank is empty.
uint32_t ear_pet_treat_earn(uint32_t *treats);
bool ear_pet_treat_feed(uint32_t *treats);

// --- pitch (ear_pitch.c, pure) ---
#define EAR_PITCH_FRAME 1024          // samples per detection frame
#define EAR_PITCH_SR 16000u           // capture rate for pitch detection
#define EAR_PITCH_FMIN 65.0f          // Hz, below low male F0
#define EAR_PITCH_FMAX 600.0f         // C4-A4 targets live well inside this
// Detect F0 of one frame. Returns hz (0 when unvoiced/uncertain) + confidence.
typedef struct { float hz; float conf; } ear_pitch_result_t;
ear_pitch_result_t ear_pitch_detect(const int16_t *pcm, int n);
// Median of the last three raw detections (sing smoothing, PRD 3.2).
float ear_pitch_median3(float a, float b, float c);
// Octave-equivalent cents: wraps into [-600, +600); *octaves = folded count
// (negative = sung below the target octave). v1.1 sing grading.
float ear_pitch_octave_cents(float cents, int8_t *octaves);
// Cents deviation from target. |cents| <= tol defines "in tune".
float ear_pitch_cents(float f0, float target_hz);
// Nearest MIDI note number for a frequency (rounds to nearest semitone).
uint8_t ear_note_from_hz(float hz);
// Note name "C4".."A4" for MIDI 60..69 (static storage, no allocation).
const char *ear_note_name(uint8_t midi);
// Note frequency in Hz from MIDI number.
float ear_note_freq(uint8_t midi);

// --- tone synth (ear_tone.c, pure) ---
#define EAR_TONE_SR 16000u            // quiz playback rate = board-validated
                                      // demo/xiaozhi rate (22050 distorts)
// Chords reach 4 simultaneous notes (seventh chords since v1.9), so the
// mixer voice count must cover them: with 3 voices the fourth one was
// written past the voice array and, in the v2.2 build, onto the saved
// return address (device crash 2026-12-15, first chord question at L5).
#define EAR_TONE_MAX_VOICES 4
// One synth voice: integer wavetable (the FPU-less ESP32-C3 ran the float
// version at 0.66x real time on device; integer keeps >10x headroom).
// 3 partials share one phase accumulator; integer Q15 envelope.
typedef struct {
    uint32_t phase;    // 1.31 fixed-point sine phase accumulator
    uint32_t step;     // per-sample phase increment (2^32 x hz / SR)
    int32_t gain;      // output scale (amp x low-note boost x EAR_TONE_LEVEL)
    int32_t base;      // output scale before the low-note lift
    int32_t w1, w2, w3; // partial weights Q15 (tilted toward 2f/3f when low)
    int32_t env;       // Q15 envelope (attack / decay / release)
    int32_t decay;     // Q15 per-sample decay multiplier
    int32_t atk_step;  // Q15 attack increment per sample
    int32_t rel_step;  // Q15 release decrement per sample
    uint32_t t;        // sample index since note start
    uint32_t total;    // note length in samples (envelope lifetime)
} ear_tone_voice_t;
// Low-register compensation. The tiny speaker reproduces notes below middle
// C weakly, so dictation / sightsing melodies there (levels 2-3 go down to
// G3 / C3) and the bass of inverted chords sounded markedly quieter than
// the quiz tones (device test 2026-12-15; a first +6 dB lift was judged "a
// little louder, not obvious"). Two pieces share one ramp:
//   ear_tone_low_mix(hz)   0.0 at C4 and above, 1.0 at C3 and below;
//   ear_tone_level_boost   1.0 .. EAR_TONE_LOW_BOOST_MAX (+8 dB);
//   partial mix            blends to a little more 2f/3f (see ear_tone.c),
//                          gently: the fundamental must stay clearly the
//                          strongest partial, or the lowest dictation notes
//                          pass for the octave above.
#define EAR_TONE_LOW_BOOST_MAX 2.5f
float ear_tone_low_mix(float hz);
float ear_tone_level_boost(float hz);
// Ceiling for one voice's gain: the waveform peaks at about 1.25x its gain
// (1.2x with the low partial mix), so a single lifted note stays below
// ~31k of full scale (32767).
#define EAR_TONE_VOICE_GAIN_MAX 26000
// Arm a voice. amp 0..1 (melody playback uses 1.2); total = note length in
// samples @ EAR_TONE_SR.
void ear_tone_start(ear_tone_voice_t *v, float hz, float amp, uint32_t total);
// Render n samples into out. Silent after total reached (ends at ~45% env,
// released to zero over the final 8 ms).
void ear_tone_render(ear_tone_voice_t *v, int16_t *out, int n);
// Mix helper: out[i] += in[i] with saturation (chord voices sum).
void ear_tone_mix(int16_t *dst, const int16_t *src, int n);
// Sum of voice gains allowed in one mix. A voice's waveform peaks at about
// 1.26x its gain at most, so a summed gain of 23000 still peaks below full
// scale (32767) and the saturating mixer is never reached.
#define EAR_TONE_GAIN_CAP 23000
// Cap only the low-note lift when the summed gains of n voices exceed cap:
// every voice keeps its base and its lift (gain - base) is scaled by
// k = (cap - sum of base) / (sum of lift), so voices that were not lifted
// (C4 and above) keep their exact gain. Call it after arming the voices of
// a chord or a duet note.
void ear_tone_cap_gains(ear_tone_voice_t *vo, int n, int32_t cap);
// Jingle constants: short synthesized cues.
#define EAR_JINGLE_NOTE_MS 90        // per-note duration of feedback cues
#define EAR_JINGLE_GAP_MS 15         // gap between cue notes
// Feedback cue note lists (MIDI numbers, 0-terminated).
extern const uint8_t EAR_CUE_CORRECT[];
extern const uint8_t EAR_CUE_WRONG[];
extern const uint8_t EAR_CUE_EVOLVE[];
extern const uint8_t EAR_CUE_HAPPY[];    // v2.1 feed sparkle (G5 C6 E6)
