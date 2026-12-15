// ear_audio.h - audio worker: playback + mic pitch pipeline.
#pragma once
#include "ear_game.h"
#include "ear_duet.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Events posted to the app queue by the worker.
typedef enum {
    EAR_AUDIO_EV_PLAY_DONE = 0,
    EAR_AUDIO_EV_PLAY_START,    // rhythm bar starts: timestamp taps from here
    EAR_AUDIO_EV_PITCH,      // live frame: hz/conf/cents valid
    EAR_AUDIO_EV_SING_PASS,
    EAR_AUDIO_EV_SING_FAIL,
    EAR_AUDIO_EV_DUET_PHRASE, // duet capture done: pct = confirmed notes;
                              // read the phrase via ear_audio_duet_phrase()
    EAR_AUDIO_EV_DUET_NOTE,   // duet playback tick: pct = note index + 1
} ear_audio_event_kind_t;

typedef struct {
    ear_audio_event_kind_t kind;
    float hz;       // EV_PITCH: detected f0 (0 = unvoiced)
    float cents;    // EV_PITCH: octave-equivalent deviation from target
    float conf;     // ear_pitch_detect confidence
    uint8_t pct;    // sing attempt progress 0..100 (time or hold);
                    // EV_PLAY_DONE: EAR_AUDIO_DONE_* source id instead
    int8_t oct;     // EV_PITCH: folded octaves (0 = same octave, -1 = low)
} ear_audio_event_t;

// ---- PLAY_DONE sources (v2.2) ----
// Every EAR_AUDIO_EV_PLAY_DONE carries the kind of playback that ended in
// ev.pct, so the UI can wait for a specific one (e.g. advance only after
// the wrong-answer teach replay) and ignore unrelated or truncated
// playbacks. Values are shared with the worker: ear_audio.c derives its
// CMD_* job codes from these macros, so the two can never drift apart.
#define EAR_AUDIO_DONE_QUESTION 1   // interval/chord question playback
#define EAR_AUDIO_DONE_TARGET   2   // sing target preview / answer demo
#define EAR_AUDIO_DONE_CUE      3   // jingle cue (correct/wrong/evolve/happy)
#define EAR_AUDIO_DONE_DUET     7   // duet playback (melody + harmony)
#define EAR_AUDIO_DONE_MELODY   8   // dictation melody playback
#define EAR_AUDIO_DONE_RHYTHM   9   // rhythm pattern playback
#define EAR_AUDIO_DONE_LISTEN   10  // scale / cadence sequence playback
#define EAR_AUDIO_DONE_TEACH    11  // wrong-answer cue + question replay

// Create the worker task. event_q receives ear_audio_event_t.
esp_err_t ear_audio_init(QueueHandle_t event_q);

// ---- playback requests (queued, non-blocking) ----
// dir selects the interval presentation (v1.6): UP/DOWN = two notes in
// turn, HARM = both together. Chords ignore it. inv (v1.9) rotates the
// lowest chord tone (inversions, CHORD L5); 0 = root position.
void ear_audio_play_question(uint8_t root_midi, ear_kind_t kind,
                             ear_dir_t dir, uint8_t inv);
// v2.2 listen modes: play a SCALE / CADENCE question (level picks the
// progression length; review passes 2). Posts PLAY_DONE at the end.
void ear_audio_play_listen(uint8_t root_midi, ear_kind_t kind, ear_dir_t dir,
                           uint8_t level);
// v2.2 wrong-answer teach job, one queued job: wrong-answer cue, a short
// pause, then the question replay (interval/chord through the question
// mixer, scale/cadence through the listen sequence). Posts exactly ONE
// PLAY_DONE (source EAR_AUDIO_DONE_TEACH) at the very end, so the UI can
// advance only after the player has heard the answer again.
void ear_audio_play_teach(uint8_t root_midi, ear_kind_t kind, ear_dir_t dir,
                          uint8_t inv, uint8_t level);
void ear_audio_play_target(uint8_t midi);
void ear_audio_play_cue(int cue_id);   // 0=correct 1=wrong 2=evolve 3=happy
// ---- sing mode ----
void ear_audio_sing_start(float target_hz, float tol_cents);
void ear_audio_sing_cancel(void);
// v2.2: abort the in-flight playback and drop every still-queued playback
// job (exit to HOME, answer grading truncating the old question). s_cancel
// is set BEFORE the queue reset on purpose: the reset only clears jobs still
// waiting, the job the worker is already inside ends only through the
// s_cancel flag that its render loops check - resetting first would leave
// the current sound playing.
void ear_audio_stop_all(void);

// ---- duet mode (v1.3) ----
// Capture one phrase (same 16 kHz chain as sing). The transcription lands
// in worker-owned storage and is valid until the next capture starts.
void ear_audio_duet_capture(void);
// Play melody + harmony as one job; posts EAR_AUDIO_EV_DUET_NOTE per note
// (for the pet hop) and PLAY_DONE at the end.
void ear_audio_duet_play(const ear_duet_phrase_t *p,
                         const uint8_t harmony[EAR_DUET_MAX_NOTES]);
// Phrase captured by the last ear_audio_duet_capture() (worker-owned).
const ear_duet_phrase_t *ear_audio_duet_phrase(void);

// ---- dictation mode (v1.4, PRD 3.4) ----
// Play a melody sequence at uniform tempo (note_ms per note, 140 ms
// gap). Posts EAR_AUDIO_EV_DUET_NOTE per note (pct = index + 1, for the
// pet hop) and EAR_AUDIO_EV_PLAY_DONE at the end.
void ear_audio_play_melody(const uint8_t *notes, uint8_t count,
                            uint16_t note_ms);
// Capture a sung-back melody: same live-segmentation chain as duet, so
// the transcription lands in the same worker-owned storage (read it with
// ear_audio_dict_phrase()) and EAR_AUDIO_EV_DUET_PHRASE ends the capture.
// expect_notes = melody length: the capture then keeps listening through a
// thinking pause instead of stopping on the first 0.8 s of silence.
void ear_audio_dict_capture(uint8_t expect_notes);
const ear_duet_phrase_t *ear_audio_dict_phrase(void);

// ---- rhythm mode (v1.8, PRD 3.6) ----
// Play one rhythm pattern: bar 1 = four count-in ticks, bar 2 = the
// pattern onsets (accent clicks) over soft quarter-note backing ticks.
// EV_PLAY_START posts right at the bar-2 start (after the count-in) so
// the UI can timestamp button taps; EV_PLAY_DONE ends exactly at the
// bar-2 end.
void ear_audio_play_rhythm(uint16_t onsets, uint16_t beat_ms);
