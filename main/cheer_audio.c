// cheer_audio.c - chime worker: all bsp_audio calls serialize here
// (BSP rule: PCM IO blocks; button callbacks and the LVGL task never wait).
#include "cheer_audio.h"
#include "cheer_tone.h"
#include "bsp_audio.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <string.h>

#define CHUNK 512
#define CHEER_AUDIO_VOL 80

#define JOB_CHIME 1
#define JOB_FANFARE 2
#define JOB_GLOW 3

typedef struct {
    uint8_t job;
    uint8_t stage;
} audio_job_t;

static QueueHandle_t s_job_q;
static TaskHandle_t s_task;
static volatile bool s_muted;   // v1.4 mute switch (worker-side guard)

static void play_note(uint8_t midi, int ms, float amp) {
    cheer_tone_voice_t v;
    uint32_t total = (uint32_t)CHEER_TONE_SR * ms / 1000u;
    cheer_tone_start(&v, cheer_tone_freq(midi), amp, total);
    static int16_t buf[CHUNK];
    uint32_t left = total;
    while (left > 0) {
        uint32_t n = left < CHUNK ? left : CHUNK;
        cheer_tone_render(&v, buf, (int)n);
        if (bsp_audio_write(buf, (size_t)n * 2) != ESP_OK) return;
        left -= n;
    }
}

static void play_gap(int ms) {
    static int16_t buf[CHUNK];
    memset(buf, 0, sizeof(buf));
    uint32_t left = (uint32_t)CHEER_TONE_SR * ms / 1000u;
    while (left > 0) {
        uint32_t n = left < CHUNK ? left : CHUNK;
        bsp_audio_write(buf, (size_t)n * 2);
        left -= n;
    }
}

static void play_seq(const uint8_t *notes, int count, int note_ms,
                     int gap_ms, float amp) {
    for (int i = 0; i < count; i++) {
        if (s_muted) return;   // mute mid-sequence: drop the rest silently
        play_note(notes[i], note_ms, amp);
        if (i + 1 < count) play_gap(gap_ms);
    }
}

static void audio_task(void *arg) {
    (void)arg;
    bsp_audio_set_format(CHEER_TONE_SR, 16, 1);
    bsp_audio_set_volume(CHEER_AUDIO_VOL);
    audio_job_t job;
    for (;;) {
        if (xQueueReceive(s_job_q, &job, portMAX_DELAY) == pdTRUE) {
            if (s_muted) continue;   // mute: never start a queued sequence
            uint8_t notes[8];
            int n;
            if (job.job == JOB_GLOW) {
                n = cheer_chime_glow_notes(job.stage, notes,
                                           (int)sizeof(notes));
            } else {
                n = cheer_chime_notes(job.stage, job.job == JOB_FANFARE,
                                      notes, (int)sizeof(notes));
            }
            if (n > 0) {
                // glow shares the celebration fanfare's note timing
                bool party = job.job != JOB_CHIME;
                play_seq(notes, n, party ? 170 : 150,
                         party ? 25 : 30, party ? 0.85f : 0.8f);
            }
        }
    }
}

esp_err_t cheer_audio_init(void) {
    // The queue item size must be audio_job_t (it was sizeof(int) before
    // v1.4): a smaller item makes xQueueReceive write past &job.
    s_job_q = xQueueCreate(4, sizeof(audio_job_t));
    if (!s_job_q) return ESP_ERR_NO_MEM;
    if (xTaskCreate(audio_task, "cheer_audio", 3072, NULL, 4, &s_task) != pdPASS) {
        vQueueDelete(s_job_q);
        s_job_q = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void cheer_audio_play_chime(bool fanfare, int stage) {
    if (!s_job_q) return;
    audio_job_t job = {
        .job = fanfare ? JOB_FANFARE : JOB_CHIME,
        .stage = (uint8_t)stage,
    };
    (void)xQueueSend(s_job_q, &job, 0);
}

void cheer_audio_play_glow(int stage) {
    if (!s_job_q) return;
    audio_job_t job = {
        .job = JOB_GLOW,
        .stage = (uint8_t)stage,
    };
    (void)xQueueSend(s_job_q, &job, 0);
}

void cheer_audio_set_mute(bool muted) {
    s_muted = muted;
}
