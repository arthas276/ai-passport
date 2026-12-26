// main.c - BREATHE entry: BSP init -> UI boot -> input/audio dispatch.
// The input task runs a ~100 ms poll beat: each iteration handles one
// queued event (key events carry their driver-report instant so the
// breath_keys.h recovery judges on report times, not handling times),
// then advances the key-chain long-press recovery (breath_ui_poll) and
// only then releases the LVGL lock.
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_pins.h"
#include "breath_ui.h"
#include "breath_audio.h"
#include "key_guard.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdio.h>

static const char *TAG = "main";

// One app event = a key press, an audio worker event, or the 1 Hz tick.
// The input task owns all UI mutation under bsp_lvgl_lock; nothing else
// touches LVGL objects.
typedef enum { APP_EV_KEY = 0, APP_EV_AUDIO, APP_EV_SEC } app_ev_kind_t;

typedef struct {
    app_ev_kind_t kind;
    bsp_btn_t btn;               // APP_EV_KEY
    bsp_btn_ev_t ev;             // APP_EV_KEY
    int64_t when_us;             // APP_EV_KEY: driver-report instant
    breath_audio_event_t audio;  // APP_EV_AUDIO
} app_event_t;

static QueueHandle_t s_app_q;
static QueueHandle_t s_audio_q;
static volatile bool s_input_ready;
static esp_timer_handle_t s_sec_timer;   // 1 Hz tick; stopped at sleep entry

// Deep-sleep key-wake guard (see key_guard.h; contract-tested upstream).
// Since v1.5 BREATHE does enter deep sleep: after 10 idle minutes, or 2
// minutes after a screen-off session (enter_deep_sleep below). Waking is a
// reset with the wake key still held, and the guard swallows its actions
// until release so no phantom long-press reaches the app.
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
static key_guard_t s_key_guard;

// Refusal warnings are rate-limited: a refused sleep is re-reported by the
// next 1 Hz tick, so an unguarded warning would spam one line per second.
static void log_sleep_refusal(const char *why) {
    static int64_t last_refuse_us;
    int64_t now = esp_timer_get_time();
    if (last_refuse_us == 0 || now - last_refuse_us >= 10LL * 1000 * 1000) {
        ESP_LOGW(TAG, "%s; refusing deep sleep", why);
        last_refuse_us = now;
    }
}

// Log a non-fatal deep-sleep step failure and keep going (same shape as the
// tuner's enter_deep_sleep, proven on hardware).
static void log_sleep_step(const char *what, esp_err_t err) {
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "deep sleep continues; %s failed: %s", what,
                 esp_err_to_name(err));
    }
}

// Deep-sleep entry in the fixed v1.5 order. Runs on the input task with the
// LVGL lock already released (breath_ui_sleep_due just returned true); it
// takes the lock itself before turning the panel off.
static void enter_deep_sleep(void) {
    // A held key would assert the low-level wake condition the instant we
    // fall asleep, so refuse while the button is still down.
    int mv = bsp_button_read_mv();
    if (mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN) {
        char why[40];
        snprintf(why, sizeof(why), "key held (%d mV)", mv);
        log_sleep_refusal(why);
        return;
    }

    // Policy: a running session must never be cut off mid-chime; this is a
    // belt-and-braces check (the UI never reaches the sleep limit during a
    // session), kept cheap on the input task.
    if (breath_audio_session_active()) {
        log_sleep_refusal("audio session active");
        return;
    }

    ESP_LOGI(TAG, "BREATHE sleep (idle)");
    // Not running is fine (first tick after boot); only a stale error
    // matters. A missing handle means the tick never started, so there is
    // nothing to stop (esp_timer_stop asserts on NULL).
    if (s_sec_timer) {
        (void)esp_timer_stop(s_sec_timer);
    }

    // Hand the button back to a plain digital input + pull-up. Terminal:
    // once the handover starts, failure can only be recovered by restart.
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

    // Any key pulls the shared GPIO low, so arm low-level wake; the first
    // argument is a bitmask, not a pin number. The button is already handed
    // back, so the wake source is the only way out of this run: a failure
    // restarts, like the handover step above.
    err = esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO,
                                            ESP_GPIO_WAKEUP_GPIO_LOW);
    log_sleep_step("gpio wakeup arm", err);
    if (err != ESP_OK) {
        esp_restart();
    }

    // CW2017 and the codec share I2C: suspend the fuel gauge first, then
    // audio, then release the I2S pins and finally the shared I2C pins.
    // The audio worker idles blocked on its job queue between sessions and
    // no session is active here (checked above), so no audio data is in
    // flight while the codec goes down.
    log_sleep_step("battery suspend", bsp_battery_sleep());
    log_sleep_step("audio suspend", bsp_audio_sleep());
    // Even if codec register writes failed, clocks and pins must still go.
    log_sleep_step("I2S pin release", bsp_audio_prepare_deep_sleep());
    log_sleep_step("shared I2C pin release", bsp_i2c_prepare_deep_sleep());

    // Keep LVGL from drawing after the panel is off.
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

// Single UI-mutation loop. The 100 ms wait gives the loop its poll beat:
// idle time and the key-chain long-press recovery (breath_ui_poll) advance
// on timeout wakeups as well as on events, so a held chain press is judged
// within ~100 ms even when nothing else is happening.
static void input_task(void *arg) {
    (void)arg;
    app_event_t e;
    for (;;) {
        bool have_event = xQueueReceive(s_app_q, &e, pdMS_TO_TICKS(100))
                          == pdTRUE;
        if (!bsp_lvgl_lock(500)) continue;
        if (have_event) {
            switch (e.kind) {
            case APP_EV_KEY:
                breath_ui_handle_key(e.btn, e.ev, e.when_us);
                break;
            case APP_EV_AUDIO: breath_ui_handle_audio(&e.audio); break;
            case APP_EV_SEC:   breath_ui_on_second(); break;
            default: break;
            }
        }
        // A key event already queued was reported before this poll ran
        // (the queue is FIFO): hand it to the recovery first - it may be
        // the RELEASE that ends the press - instead of letting the
        // long-press recovery judge that press on the poll instant.
        app_event_t next;
        bool keys_pending = xQueuePeek(s_app_q, &next, 0) == pdTRUE
                            && next.kind == APP_EV_KEY;
        breath_ui_poll(keys_pending);
        bsp_lvgl_unlock();
        // Idle policy (breath_idle.h): sleep is decided outside the lock so
        // enter_deep_sleep can take it again on its own terms.
        if (breath_ui_sleep_due()) enter_deep_sleep();
    }
}

// Pump audio worker events into the app queue.
static void audio_bridge_task(void *arg) {
    (void)arg;
    breath_audio_event_t ev;
    for (;;) {
        if (xQueueReceive(s_audio_q, &ev, portMAX_DELAY) == pdTRUE) {
            app_event_t e = { .kind = APP_EV_AUDIO, .audio = ev };
            xQueueSend(s_app_q, &e, pdMS_TO_TICKS(100));
        }
    }
}

// 1 Hz housekeeping tick (battery refresh + idle dim) via the app queue,
// so the callback itself only enqueues (esp_timer task, no LVGL access).
static void sec_timer_cb(void *arg) {
    (void)arg;
    app_event_t e = { .kind = APP_EV_SEC };
    (void)xQueueSend(s_app_q, &e, 0);
}

// Button callbacks run on the shared esp_timer task; enqueue only.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    // The driver-report instant, taken once at the top: it stamps the
    // event (when_us below) and consumes the wake guard on the same
    // clock. breath_keys.h judges press/release gaps on these stamps, so
    // the input task's later handling delay stays out of the key timing.
    const int64_t now = esp_timer_get_time();
    // Consume the guard before the readiness check: a release can arrive
    // after the post-init voltage sample but before input dispatch is
    // ready, and dropping it here would leave the guard armed to swallow
    // the next real press.
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, now)) {
        return;
    }
    if (!s_input_ready || !s_app_q) return;
    app_event_t e = { .kind = APP_EV_KEY, .btn = btn, .ev = ev,
                      .when_us = now };
    (void)xQueueSend(s_app_q, &e, 0);
}

void app_main(void) {
    ESP_LOGI(TAG, "BREATHE boot");

    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "key wake: swallowing key actions until release");
    }

    bsp_i2c_init();

    // Battery gauge (CW2017, I2C 0x63) is optional hardware: on init
    // failure bsp_battery_soc() keeps returning -1 and the header shows
    // "--%".
    if (bsp_battery_init() != ESP_OK) {
        ESP_LOGW(TAG, "battery gauge init failed (header will show --%%)");
    } else {
        ESP_LOGI(TAG, "battery: soc=%d%% vcell=%dmV",
                 bsp_battery_soc(), bsp_battery_mv());
    }

    // Stats/volume persistence; store calls degrade gracefully on failure.
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES ||
        nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs = nvs_flash_init();
    }
    if (nvs != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: stats/volume won't persist");
    }

    // Display is mandatory: without it there is no app. Fail loudly.
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display/LVGL init failed (MOSI=%d SCLK=%d CS=%d DC=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC);
        return;
    }
    bsp_display_backlight(100);

    s_app_q = xQueueCreate(8, sizeof(app_event_t));
    s_audio_q = xQueueCreate(8, sizeof(breath_audio_event_t));
    if (!s_app_q || !s_audio_q) {
        ESP_LOGE(TAG, "queue alloc failed");
        return;
    }

    // Single UI-mutation task: keys, audio events and the second tick all
    // serialize here.
    if (xTaskCreate(input_task, "breath_input", 4096, NULL, 5, NULL) != pdPASS
        ||
        xTaskCreate(audio_bridge_task, "breath_bridge", 2048, NULL, 4, NULL)
            != pdPASS) {
        ESP_LOGE(TAG, "dispatch task create failed");
        return;
    }

    if (breath_audio_init(s_audio_q) != ESP_OK) {
        ESP_LOGE(TAG, "audio worker init failed (sessions unavailable)");
        return;
    }

    if (bsp_button_init(on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "button init failed");
        return;   // three-key device without keys is unusable
    }
    if (s_key_guard.armed) {
        // The wake key may have been released before the button driver
        // came up, in which case no release event will ever arrive: sync
        // once on the sampled physical level.
        key_guard_sync_released(
            &s_key_guard,
            bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
    }

    esp_timer_create_args_t sec_args = {
        .callback = sec_timer_cb, .name = "breath_sec",
    };
    if (esp_timer_create(&sec_args, &s_sec_timer) == ESP_OK) {
        esp_timer_start_periodic(s_sec_timer, 1000000);
    }

    if (bsp_lvgl_lock(1000)) {
        breath_ui_init();
        bsp_lvgl_unlock();
        s_input_ready = true;
    }
    ESP_LOGI(TAG, "BREATHE ready");
#if defined(BREATH_LANG_EN) && BREATH_LANG_EN
    ESP_LOGI(TAG, "BREATHE ui: English default build (BREATH_LANG=en)");
#endif
}
