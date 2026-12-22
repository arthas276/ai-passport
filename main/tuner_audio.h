// tuner_audio.h - audio worker: continuous capture -> pitch -> event queue.
#pragma once
#include "tuner.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Events posted to the app queue by the worker.
typedef enum {
    TUNER_EV_PITCH = 0,    // live frame: hz/conf/midi/cents valid
    TUNER_EV_CUE_DONE,     // lock chime finished
} tuner_event_kind_t;

typedef struct {
    tuner_event_kind_t kind;
    float hz;      // EV_PITCH: median-3 smoothed f0 (0 = unvoiced)
    float conf;    // detector confidence
    int16_t midi;  // EV_PITCH: nearest note (-1 when unvoiced)
    float cents;   // EV_PITCH: deviation from the nearest note
} tuner_event_t;

// Create the worker. event_q receives tuner_event_t.
esp_err_t tuner_audio_init(QueueHandle_t event_q);

// Stop the worker and join it. Ownership: the audio data path (read/write,
// sleep and format) belongs to the capture task while it runs, so once
// tuner_audio_stop() has returned ESP_OK the caller may call
// bsp_audio_sleep() / bsp_audio_prepare_deep_sleep() (bsp_audio_sleep()
// frees the codec device; a task still inside bsp_audio_read() would then
// read the freed object). The output volume is the one call made from the
// input task (tuner_audio_set_volume, and app_main once at boot); it
// shares no mutable state with the data path and must stay on that task.
// The task confirms within TUNER_AUDIO_STOP_MS; on ESP_ERR_TIMEOUT the
// task handle stays valid and a later retry is safe. Returns ESP_OK when
// no task is running (never started or already stopped).
esp_err_t tuner_audio_stop(void);

// Play the lock chime (queues; capture pauses until TUNER_EV_CUE_DONE).
void tuner_audio_cue(void);

// Set the speaker volume (0..100, clamped); applies immediately to the
// bsp output and is used by every later cue/tone.
void tuner_audio_set_volume(uint8_t vol);

// Play a sustained reference tone for a note (queues; capture pauses
// until the next TUNER_EV_CUE_DONE). v1.2: instrument modes hold UP to
// hear the current target string.
void tuner_audio_tone(int16_t midi, uint16_t ms);
