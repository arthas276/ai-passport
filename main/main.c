// main.c - TUNER entry: BSP init -> UI boot -> input/audio dispatch with
// 100 ms idle polling; deep sleep after 10 idle minutes.
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_pins.h"
#include "tuner_ui.h"
#include "tuner_audio.h"
#include "tuner_settings.h"
#include "tuner_store.h"
#include "tuner_pitch.h"
#include "key_guard.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "main";

// One app event = a key press or an audio worker event. The input task owns
// all UI mutation; audio events arrive on their own queue and are unwrapped
// here, so tuner_ui handlers always run from one task (under bsp_lvgl_lock).
typedef struct {
    bool is_key;
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
    // Key events only: the driver-report instant, taken in on_key right
    // before the event is enqueued. The input task may wait for the LVGL
    // lock for 100 ms before handling the event, so the processing instant
    // must not be used for key timing (tuner_keys.h judges on report
    // times). Audio events leave it 0.
    int64_t when_us;
    tuner_event_t audio;
} app_event_t;

static QueueHandle_t s_key_q;
static QueueHandle_t s_audio_q;
static volatile bool s_input_ready;

// Deep-sleep key-wake guard (see key_guard.h; contract-tested by
// tests/test_key_wake_contract.py). Since v1.4 the tuner does enter deep
// sleep after 10 idle minutes (enter_deep_sleep below); waking resets the
// chip with the wake key still held, and the guard swallows its actions
// until release so no phantom long-press reaches the app.
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
static key_guard_t s_key_guard;

// Log a non-fatal deep-sleep step failure and keep going (mirrors the
// deep-sleep branch of main/demo_low_power.c).
static void log_sleep_step(const char *what, esp_err_t err) {
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "deep sleep continues; %s failed: %s", what,
                 esp_err_to_name(err));
    }
}

// Deep-sleep entry in the fixed v1.4 order (the deep-sleep branch of
// main/demo_low_power.c, plus the audio-worker stop that the demo gets for
// free because its other peripheral users are gone before the page opens).
// Runs on the input task with the LVGL lock released; it takes the lock
// itself before turning the panel off.
static void enter_deep_sleep(void) {
    // A held key would assert the low-level wake condition the instant we
    // fall asleep, so refuse while the button is still down. sleep_due was
    // already consumed by the caller; the next due tick retries (~100 ms),
    // so the refusal warning is rate-limited to one line per 10 s.
    static int64_t last_refuse_us;
    int mv = bsp_button_read_mv();
    if (mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN) {
        int64_t now = esp_timer_get_time();
        if (last_refuse_us == 0 || now - last_refuse_us >= 10LL * 1000 * 1000) {
            ESP_LOGW(TAG, "key held (%d mV); refusing deep sleep", mv);
            last_refuse_us = now;
        }
        return;
    }

    // No timer wakeup source: only the key wakes the device.

    // Hand the button back to a plain digital input + pull-up. Terminal:
    // once the handover starts, failure can only be recovered by restart
    // (see bsp_button.h).
    int level = 0;
    esp_err_t err = bsp_button_prepare_deep_sleep(&level);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "button handover failed; restarting: %s",
                 esp_err_to_name(err));
        esp_restart();
    }
    if (level != 1) {
        // The voltage check passed, so this is the short handover race; the
        // wake condition may hold at once and the device wakes right back.
        ESP_LOGW(TAG, "key held at handover; deep sleep may return at once");
    }

    // Any key pulls the shared GPIO0 low, so arm low-level wake; the first
    // argument is a bitmask, not a pin number. The button is already handed
    // back here, so the wake source is the only way out of this run: a
    // failure restarts, like the handover step above.
    err = esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO,
                                            ESP_GPIO_WAKEUP_GPIO_LOW);
    log_sleep_step("gpio wakeup arm", err);
    if (err != ESP_OK) {
        esp_restart();
    }

    // The audio worker is the only task that moves audio data. It must be
    // gone before the steps below touch the codec: bsp_audio_sleep() deletes
    // the codec device, and a worker still inside bsp_audio_read() then
    // reads the freed device object and panics (device test 2026-12-21:
    // instruction access fault every 10 idle minutes). Nothing is
    // suspended yet at this point, so a restart after a timeout brings
    // every peripheral back untouched.
    err = tuner_audio_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "audio worker did not stop (%s); restarting",
                 esp_err_to_name(err));
        esp_restart();
    }

    // CW2017 and ES8311 share I2C: suspend the fuel gauge first, then the
    // codec, then release the I2S pins and finally the shared I2C pins.
    // The audio worker is gone, so no audio read is in flight any more.
    log_sleep_step("battery suspend", bsp_battery_sleep());
    log_sleep_step("audio suspend", bsp_audio_sleep());
    // Even if codec register writes failed, clocks and pins must still go.
    log_sleep_step("I2S pin release", bsp_audio_prepare_deep_sleep());
    log_sleep_step("shared I2C pin release", bsp_i2c_prepare_deep_sleep());

    // Wait for the flush in flight, then keep LVGL from drawing after the
    // panel is off.
    if (!bsp_lvgl_lock(1000)) {
        ESP_LOGE(TAG, "could not stop LVGL before deep sleep; restarting");
        esp_restart();
    }
    log_sleep_step("panel suspend", bsp_display_prepare_deep_sleep());

    // Wake-up is a reset; the key guard in app_main swallows the wake key.
    esp_deep_sleep_start();
    // After the prepare calls the buses are unusable for this run.
    ESP_LOGE(TAG, "esp_deep_sleep_start returned unexpectedly; restarting");
    esp_restart();
}

// A wait for the LVGL lock delays key handling on this task (up to 101 ms
// measured on a device). The key-chain recovery (tuner_keys.h) judges on the
// driver's report times, which travel with the events, so the wait only says
// how late an action can be. Log each new maximum wait of 30 ms or more
// once: a device session then shows its real spread in a few lines.
static void log_lvgl_wait(int64_t waited_us) {
    static int32_t max_ms;
    int32_t ms = (int32_t)(waited_us / 1000);
    if (ms >= 30 && ms > max_ms) {
        max_ms = ms;
        ESP_LOGI(TAG, "LVGL lock wait %d ms (new maximum)", ms);
    }
}

static void input_task(void *arg) {
    (void)arg;
    app_event_t e;
    for (;;) {
        // 100 ms wait: idle time is measured here, so the UI dims and
        // sleeps on timeout wakeups as well as on events (tuner_idle.h).
        bool have_event = xQueueReceive(s_key_q, &e, pdMS_TO_TICKS(100))
                          == pdTRUE;
        int64_t lock_from = esp_timer_get_time();
        if (bsp_lvgl_lock(500)) {
            log_lvgl_wait(esp_timer_get_time() - lock_from);
            if (have_event) {
                if (e.is_key) {
                    tuner_ui_handle_key(e.btn, e.ev, e.when_us);
                } else {
                    tuner_ui_handle_audio(&e.audio);
                }
            }
            // A key event already queued was reported before this poll ran
            // (the queue is FIFO): hand it to the recovery first - it may
            // be the RELEASE that ends the press - instead of letting the
            // long-press recovery judge that press on the poll instant.
            app_event_t next;
            bool key_pending = xQueuePeek(s_key_q, &next, 0) == pdTRUE && next.is_key;
            tuner_ui_poll(key_pending);
            bsp_lvgl_unlock();
        }
        if (tuner_ui_sleep_due()) {
            enter_deep_sleep();
        }
    }
}

// Pump audio worker events into the app queue (is_key=false wrapper).
static void audio_bridge_task(void *arg) {
    (void)arg;
    tuner_event_t ev;
    for (;;) {
        if (xQueueReceive(s_audio_q, &ev, portMAX_DELAY) == pdTRUE) {
            app_event_t e = { .is_key = false };
            e.audio = ev;
            xQueueSend(s_key_q, &e, pdMS_TO_TICKS(100));
        }
    }
}

// Button callbacks run on the shared esp_timer task; enqueue only and return
// immediately (BSP rule).
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    // The driver-report instant, taken once at the top: it stamps the event
    // (when_us below) and consumes the wake guard on the same clock.
    const int64_t now = esp_timer_get_time();
    // Consume the guard before the readiness check: a release can arrive
    // after the post-init voltage sample but before input dispatch is ready,
    // and dropping it here would leave the guard armed to swallow the next
    // real press.
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, now)) {
        return;
    }
    if (!s_input_ready || !s_key_q) return;
    app_event_t e = { .is_key = true, .btn = btn, .ev = ev, .when_us = now };
    (void)xQueueSend(s_key_q, &e, 0);
}

void app_main(void) {
    ESP_LOGI(TAG, "TUNER boot");

    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "key wake: swallowing key actions until release");
    }

    bsp_i2c_init();

    // Settings first: A4 calibration and volume apply before any tone is
    // played and the UI boots straight into the remembered mode.
    tuner_settings_t set;
    esp_err_t serr = tuner_store_load(&set);
    if (serr != ESP_OK) {
        ESP_LOGW(TAG, "settings load: %s (defaults in use)",
                 esp_err_to_name(serr));
    }
    tuner_pitch_set_a4(set.a4);

    // Battery gauge (CW2017, I2C 0x63) is optional hardware: on init failure
    // bsp_battery_soc() keeps returning -1 and the header shows "--%".
    if (bsp_battery_init() != ESP_OK) {
        ESP_LOGW(TAG, "battery gauge init failed (header will show --%%)");
    } else {
        ESP_LOGI(TAG, "battery: soc=%d%% vcell=%dmV",
                 bsp_battery_soc(), bsp_battery_mv());
    }

    // Display is mandatory: without it there is no app. Fail loudly.
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display/LVGL init failed (MOSI=%d SCLK=%d CS=%d DC=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC);
        return;
    }
    bsp_display_backlight(100);

    s_key_q = xQueueCreate(8, sizeof(app_event_t));
    s_audio_q = xQueueCreate(8, sizeof(tuner_event_t));
    if (!s_key_q || !s_audio_q) {
        ESP_LOGE(TAG, "queue alloc failed");
        return;
    }

    // Single UI-mutation task: keys and audio events serialize here.
    if (xTaskCreate(input_task, "tuner_input", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "input task create failed");
        return;
    }
    if (xTaskCreate(audio_bridge_task, "tuner_bridge", 2048, NULL, 4, NULL)
        != pdPASS) {
        ESP_LOGE(TAG, "bridge task create failed");
        return;
    }

    if (tuner_audio_init(s_audio_q) != ESP_OK) {
        ESP_LOGE(TAG, "audio worker init failed (tuner unavailable)");
        return;
    }
    tuner_audio_set_volume(set.vol);

    if (bsp_button_init(on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "button init failed");
        return;   // three-key device without keys is unusable
    }
    if (s_key_guard.armed) {
        // The wake key may have been released before the button driver came
        // up, in which case no release event will ever arrive: sync once on
        // the sampled physical level.
        key_guard_sync_released(
            &s_key_guard,
            bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
    }

    if (bsp_lvgl_lock(1000)) {
        tuner_ui_init(s_key_q, &set);
        bsp_lvgl_unlock();
        s_input_ready = true;
    }
    ESP_LOGI(TAG, "TUNER ready");
}
