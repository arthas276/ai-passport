// main.c - BLE CONSOLE entry: BSP init -> UI boot -> input/BLE dispatch.
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "cc_ble.h"
#include "cc_ui.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "key_guard.h"
#include "lvgl.h"
#include "nvs_flash.h"

static const char *TAG = "main";

// One app event = a key press, a BLE engine event, or the 1 Hz tick.
// The dispatch task owns all UI mutation under bsp_lvgl_lock; the NimBLE
// host task and button callbacks only enqueue.
typedef enum { APP_EV_KEY = 0, APP_EV_BLE, APP_EV_SEC } app_ev_kind_t;

typedef struct {
    app_ev_kind_t kind;
    bsp_btn_t btn;             // APP_EV_KEY
    bsp_btn_ev_t ev;           // APP_EV_KEY
    cc_ble_ev_t ble;           // APP_EV_BLE
} app_event_t;

static QueueHandle_t s_app_q;
static QueueHandle_t s_ble_q;
static volatile bool s_input_ready;

// Deep-sleep key-wake guard (contract-tested upstream): a held wake key
// must never leak a phantom long-press into the app after deep sleep.
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
static key_guard_t s_key_guard;

// BSP terminal-shutdown order (contract of demo_low_power.c). Every step
// tolerates failure with a log; sleep proceeds regardless.
static void enter_deep_sleep(void) {
    int level = 0;
    if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) esp_restart();
    esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO,
                                      ESP_GPIO_WAKEUP_GPIO_LOW);
    bsp_battery_sleep();
    bsp_audio_sleep();
    bsp_audio_prepare_deep_sleep();
    bsp_i2c_prepare_deep_sleep();
    bsp_display_prepare_deep_sleep();
    esp_deep_sleep_start();
    esp_restart();
}

static void input_task(void *arg) {
    (void)arg;
    app_event_t e;
    for (;;) {
        if (xQueueReceive(s_app_q, &e, portMAX_DELAY) != pdTRUE) continue;
        while (!bsp_lvgl_lock(500)) {
            // keep waiting: a dequeued event is never dropped
        }
        switch (e.kind) {
        case APP_EV_KEY:   cc_ui_handle_key(e.btn, e.ev); break;
        case APP_EV_BLE:   cc_ui_handle_ble(&e.ble); break;
        case APP_EV_SEC:
            cc_ui_on_second();
            if (cc_ui_scan_idle_deep_sleep()) enter_deep_sleep();
            break;
        default: break;
        }
        bsp_lvgl_unlock();
    }
}

// Pump BLE engine events into the app queue on its own task. It waits rather
// than drops, so backpressure lands on the response chunks cc_ble posts
// without waiting, where the loss is counted.
static void ble_bridge_task(void *arg) {
    (void)arg;
    cc_ble_ev_t ev;
    for (;;) {
        if (xQueueReceive((QueueHandle_t)arg, &ev, portMAX_DELAY) == pdTRUE) {
            app_event_t e = { .kind = APP_EV_BLE, .ble = ev };
            xQueueSend(s_app_q, &e, portMAX_DELAY);
        }
    }
}

static void sec_timer_cb(void *arg) {
    (void)arg;
    app_event_t e = { .kind = APP_EV_SEC };
    (void)xQueueSend(s_app_q, &e, 0);
}

// Button callbacks run on the shared esp_timer task; enqueue only.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    // Consume before the readiness check so a wake-release that lands
    // before dispatch starts cannot leave the guard armed.
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE,
                          esp_timer_get_time())) {
        return;
    }
    if (!s_input_ready || !s_app_q) return;
    app_event_t e = { .kind = APP_EV_KEY, .btn = btn, .ev = ev };
    (void)xQueueSend(s_app_q, &e, 0);
}

void app_main(void) {
    ESP_LOGI(TAG, "BLECONSOLE boot");

    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "key wake: swallowing key actions until release");
    }

    bsp_i2c_init();

    // Battery gauge (CW2017) is optional hardware: on failure the header
    // shows "--%" and the app carries on.
    if (bsp_battery_init() != ESP_OK) {
        ESP_LOGW(TAG, "battery gauge init failed (header will show --%%)");
    } else {
        ESP_LOGI(TAG, "battery: soc=%d%% vcell=%dmV", bsp_battery_soc(),
                 bsp_battery_mv());
    }

    // Display is mandatory: without it there is no app. Fail loudly.
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display/LVGL init failed (MOSI=%d SCLK=%d CS=%d DC=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC);
        return;
    }
    bsp_display_backlight(100);

    // 32 items each: room for a burst of 96-byte response chunks.
    s_app_q = xQueueCreate(32, sizeof(app_event_t));
    s_ble_q = xQueueCreate(32, sizeof(cc_ble_ev_t));
    if (!s_app_q || !s_ble_q) {
        ESP_LOGE(TAG, "queue alloc failed");
        return;
    }

    if (xTaskCreate(input_task, "cc_input", 4096, NULL, 5, NULL) != pdPASS ||
        xTaskCreate(ble_bridge_task, "cc_bridge", 2048, s_ble_q, 4, NULL) !=
            pdPASS) {
        ESP_LOGE(TAG, "dispatch task create failed");
        return;
    }

    if (bsp_button_init(on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "button init failed");
        return;
    }
    if (s_key_guard.armed) {
        key_guard_sync_released(
            &s_key_guard,
            bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
    }

    // The LVGL task is already refreshing, and every label passes through a
    // text == NULL window inside lv_label_set_text; a layout update landing
    // in that window spins forever in LV_ASSERT_NULL. Build the first screen
    // under the lock like every later mutation.
    if (!bsp_lvgl_lock(5000)) {
        ESP_LOGE(TAG, "LVGL lock timeout; cannot build the first screen");
        return;
    }
    cc_ui_init();
    bsp_lvgl_unlock();

    // NVS before the BLE controller bring-up (radio calibration data).
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES ||
        nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs = nvs_flash_init();
    }
    if (nvs != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed; BLE controller may fail");
    }

    cc_ble_init(s_ble_q);
    cc_ble_boot();   // after cc_ui_init: on_sync can post SCAN events at once
    s_input_ready = true;

    esp_timer_create_args_t sec_args = {
        .callback = sec_timer_cb, .name = "cc_sec",
    };
    esp_timer_handle_t sec_timer;
    if (esp_timer_create(&sec_args, &sec_timer) == ESP_OK) {
        esp_timer_start_periodic(sec_timer, 1000000);
    }

    ESP_LOGI(TAG, "BLECONSOLE ready");
}
