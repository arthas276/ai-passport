// tuner_audio.c - single audio worker: continuous 16 kHz capture, pitch
// detection per frame, and a serial lock chime. Mirrors the ear-buddy
// worker ownership pattern: the audio data path (bsp_audio_read/write,
// the sleep and format calls) belongs to this task, and to the caller only
// after tuner_audio_stop() has joined it. The one exception is the output
// volume: tuner_audio_set_volume() runs on the input task (app_main once
// at boot), which shares no mutable state with the read path.
// v1.4: capture keeps a TUNER_PITCH_LOW_WINDOW sample history and feeds the
// whole window to tuner_pitch_detect, which scans a low/bass path (down to
// B0, 31 Hz) in addition to the main path. Readout smoothing (median-3) is
// unchanged.
#include "tuner_audio.h"
#include "tuner_pitch.h"
#include "tuner_stats.h"
#include "tuner_synth.h"
#include "bsp_audio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "tuner_audio";

#define CHUNK 512
#define CUE_NOTE_MS 120

typedef struct { int cmd; int16_t midi; uint16_t ms; } tuner_job_t;
#define CMD_CUE 1
#define CMD_TONE 2

static QueueHandle_t s_job_q;
static QueueHandle_t s_event_q;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_stopped;  // given once the capture loop has exited
static volatile bool s_stop;         // set by tuner_audio_stop, read by audio_task
static uint8_t s_vol = 80;

#define TUNER_AUDIO_STOP_MS 3000   // a 1.2 s reference tone must still finish

// Render one triangle-wave note (integer synth: audible on the tiny
// speaker, no float/FPU cost on the ESP32-C3). amp scales the ±512
// triangle; 24 matches the original chime level. The phase runs on a
// 32-bit accumulator (tuner_synth.h): v1.3 stepped a 1024-level
// accumulator with a truncated step, which put the bass reference tones
// badly out of tune (B0 sounded 15.6 Hz instead of 30.87 Hz, E2 ~92 cents
// flat) and even the E5/A5 lock cue 8-10 cents low.
static void play_note_midi(int16_t midi, uint16_t ms, int amp) {
    float hz = tuner_note_freq(midi);
    uint32_t step = tuner_synth_step(hz);
    uint32_t phase = 0;
    static int16_t buf[CHUNK];
    int left = TUNER_PITCH_SR * ms / 1000u;
    while (left > 0) {
        int n = left < CHUNK ? left : CHUNK;
        for (int i = 0; i < n; i++) {
            int32_t ph = tuner_synth_index(phase);
            int32_t tri = ph < 512 ? ph * 2 - 512 : 1536 - ph * 2;
            buf[i] = (int16_t)(tri * amp);
            phase += step;
        }
        if (bsp_audio_write(buf, n * 2) != ESP_OK) return;
        left -= n;
    }
}

// The lock chime: two quick rising notes (E5 -> A5).
static void play_cue(void) {
    play_note_midi(76, CUE_NOTE_MS, 24);
    play_note_midi(81, CUE_NOTE_MS, 24);
    tuner_event_t ev = { .kind = TUNER_EV_CUE_DONE };
    xQueueSend(s_event_q, &ev, 0);
}

// Sustained reference tone for the target string (v1.2).
static void play_tone(const tuner_job_t *job) {
    if (job->midi < 0) return;
    play_note_midi(job->midi, job->ms, 24);
    tuner_event_t ev = { .kind = TUNER_EV_CUE_DONE };
    xQueueSend(s_event_q, &ev, 0);
}

// Capture/detect one frame and post the event. Returns false on read error.
static bool capture_frame(void) {
    // v1.4: detection runs on a sliding TUNER_PITCH_LOW_WINDOW history so
    // bass notes down to B0 (31 Hz) get a 96 ms window: shift out the oldest
    // TUNER_PITCH_FRAME samples, read the new frame into the tail, and hand
    // the whole window to the detector (its main path still uses only the
    // newest TUNER_PITCH_FRAME samples of it).
    static int16_t win[TUNER_PITCH_LOW_WINDOW];
    memmove(win, win + TUNER_PITCH_FRAME,
            (TUNER_PITCH_LOW_WINDOW - TUNER_PITCH_FRAME) * sizeof(int16_t));
    if (bsp_audio_read(win + TUNER_PITCH_LOW_WINDOW - TUNER_PITCH_FRAME,
                       TUNER_PITCH_FRAME * 2) != ESP_OK) return false;
    // Detector timing and voicing per 60 s window: worst frame, frame count,
    // the frames that reached the 64 ms budget (the read then no longer
    // blocks, the idle task starves and samples are lost), and the frames
    // the detector called voiced with the best confidence - a noisy room
    // (fan) keeps re-arming the idle timer, and this line shows whether
    // ambient noise reads as sound. One line per window at most, and only
    // when a frame took at least half the budget or the detector voiced
    // something; frames that overlap UI initialisation at boot are not
    // counted. Detection that reached the budget yields once so the idle
    // task still gets to run.
    int64_t t0 = esp_timer_get_time();
    tuner_pitch_result_t pr =
        tuner_pitch_detect(win, TUNER_PITCH_LOW_WINDOW);
    int64_t detect_us = esp_timer_get_time() - t0;
    if (detect_us >= TUNER_FRAME_BUDGET_US) vTaskDelay(pdMS_TO_TICKS(2));
    static tuner_frame_stats_t stats;
    tuner_frame_summary_t fs;
    if (tuner_frame_stats_feed(&stats, detect_us, t0 + detect_us,
                               pr.conf, pr.hz > 0.0f, &fs)
        && (fs.worst_ms * 1000 >= TUNER_FRAME_HEAVY_US || fs.voiced > 0)) {
        ESP_LOG_LEVEL(fs.over ? ESP_LOG_WARN : ESP_LOG_INFO, TAG,
                      "detect: worst frame %d ms, %u frames, %u over %d ms, "
                      "voiced %u conf %u.%02u (60 s)",
                      (int)fs.worst_ms, (unsigned)fs.frames, (unsigned)fs.over,
                      (int)(TUNER_FRAME_BUDGET_US / 1000), (unsigned)fs.voiced,
                      (unsigned)(fs.conf_x100 / 100u),
                      (unsigned)(fs.conf_x100 % 100u));
    }
    static float f1 = 0.0f, f2 = 0.0f;
    static int hist = 0;
    float f0 = pr.hz;
    if (hist >= 2) f0 = tuner_pitch_median3(f1, f2, pr.hz);
    f1 = f2;
    f2 = pr.hz;
    if (hist < 2) hist++;
    int16_t midi = -1;
    float cents = f0 > 0.0f ? tuner_note_cents(f0, &midi) : 0.0f;
    tuner_event_t ev = {
        .kind = TUNER_EV_PITCH, .hz = f0, .conf = pr.conf,
        .midi = midi, .cents = cents,
    };
    xQueueSend(s_event_q, &ev, 0);
    return true;
}

static void audio_task(void *arg) {
    (void)arg;
    for (;;) {
        if (s_stop) break;
        tuner_job_t job;
        if (xQueueReceive(s_job_q, &job, 0) == pdTRUE) {
            if (job.cmd == CMD_CUE) play_cue();
            else if (job.cmd == CMD_TONE) play_tone(&job);
            continue;   // drain queued jobs before resuming capture
        }
        if (!capture_frame()) {
            ESP_LOGW(TAG, "capture read failed; retrying");
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    // Stop handshake (demo_low_power.c pattern): this task is the only one
    // on the audio data path, so the codec may only be deleted or put to
    // sleep after this acknowledgement - bsp_audio_sleep() frees the codec
    // device, and a task still inside bsp_audio_read() would read the freed
    // object. No bsp_audio_* call or shared-state access after the give;
    // the task stays parked so a timed-out stop can safely retry, and only
    // the owner deletes it (an old worker must never clear s_task itself -
    // it could race a new worker's handle).
    xSemaphoreGive(s_stopped);
    for (;;) vTaskSuspend(NULL);
}

esp_err_t tuner_audio_init(QueueHandle_t event_q) {
    if (s_task) return ESP_OK;   // idempotent
    s_event_q = event_q;
    esp_err_t bsp = bsp_audio_init();
    if (bsp != ESP_OK) {
        ESP_LOGE(TAG, "bsp_audio_init failed: %s", esp_err_to_name(bsp));
        // keep going: worker still runs, capture will keep failing loudly
    }
    if (bsp_audio_set_format(TUNER_PITCH_SR, 16, 1) != ESP_OK) {
        ESP_LOGE(TAG, "set_format 16k failed");
    }
    bsp_audio_set_volume(s_vol);
    if (s_job_q) {   // leftover job queue from a previously stopped run
        vQueueDelete(s_job_q);
        s_job_q = NULL;
    }
    s_job_q = xQueueCreate(2, sizeof(tuner_job_t));
    if (!s_job_q) return ESP_ERR_NO_MEM;
    if (s_stopped) {   // leftover semaphore from a stop that timed out
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
    }
    s_stopped = xSemaphoreCreateBinary();
    if (!s_stopped) {
        vQueueDelete(s_job_q);
        s_job_q = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_stop = false;
    if (xTaskCreate(audio_task, "tuner_audio", 6144, NULL, 4, &s_task)
        != pdPASS) {
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
        vQueueDelete(s_job_q);
        s_job_q = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t tuner_audio_stop(void) {
    TaskHandle_t task = s_task;
    if (!task) {
        if (s_stopped) {   // stale semaphore, no task left to wait for
            vSemaphoreDelete(s_stopped);
            s_stopped = NULL;
        }
        return ESP_OK;
    }
    s_stop = true;
    if (!s_stopped ||
        xSemaphoreTake(s_stopped, pdMS_TO_TICKS(TUNER_AUDIO_STOP_MS)) != pdTRUE) {
        // The task is still finishing (it may be playing a 1.2 s reference
        // tone or parked in a blocking read). The handle stays valid; the
        // caller retries tuner_audio_stop() instead of tearing I2S down
        // under a live capture task.
        return ESP_ERR_TIMEOUT;
    }
    vTaskDelete(task);
    s_task = NULL;
    vSemaphoreDelete(s_stopped);
    s_stopped = NULL;
    return ESP_OK;
}

void tuner_audio_set_volume(uint8_t vol) {
    if (vol > 100) vol = 100;
    s_vol = vol;
    bsp_audio_set_volume(vol);
}

void tuner_audio_cue(void) {
    tuner_job_t job = { .cmd = CMD_CUE, .midi = 0, .ms = 0 };
    xQueueSend(s_job_q, &job, 0);   // drop when busy: capture is the priority
}

void tuner_audio_tone(int16_t midi, uint16_t ms) {
    tuner_job_t job = { .cmd = CMD_TONE, .midi = midi, .ms = ms };
    xQueueSend(s_job_q, &job, 0);   // drop when busy: capture is the priority
}
