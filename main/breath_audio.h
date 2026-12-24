// breath_audio.h - session-clock audio worker for BREATHE.
#pragma once
#include "breath.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Events posted to the app queue by the worker (10 Hz during a session).
typedef enum {
    BREATH_AUDIO_EV_TICK = 0,   // live state snapshot for the UI
    BREATH_AUDIO_EV_DONE,       // session finished (stop + end chime played)
} breath_audio_ev_kind_t;

typedef struct {
    breath_audio_ev_kind_t kind;
    breath_state_t st;          // TICK: live; DONE: final (authoritative)
} breath_audio_event_t;

// Create the worker task. event_q receives breath_audio_event_t.
esp_err_t breath_audio_init(QueueHandle_t event_q);

// Start a session for BREATH_PATTERNS[pattern_idx]. dur_min 0 = free
// length; otherwise the worker ends the session at the first inhale start
// once the guided part reaches dur_min minutes (always on a completed
// breath cycle). UI contract: START only when idle; OK long-press is the
// only in-session control and sends STOP.
void breath_audio_session_start(uint8_t pattern_idx, uint8_t dur_min);

// Stop the running session: silence, end chime, then one EV_DONE.
void breath_audio_session_stop(void);

// True while a session is playing (set at run_session entry, cleared right
// after each EV_DONE is posted). main.c refuses deep sleep while set so the
// end chime can never be cut off by releasing the codec.
bool breath_audio_session_active(void);

// Volume 0..100, applied at the next session start (never mid-playback).
void breath_audio_set_volume(uint8_t percent);
