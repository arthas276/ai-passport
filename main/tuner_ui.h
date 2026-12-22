// tuner_ui.h - single-screen tuner UI.
#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "bsp_button.h"
#include "tuner_settings.h"
#include <stdbool.h>
#include <stdint.h>

// Boot the screen. *saved carries the persisted settings (already
// sanitised by the caller); mode/transpose take effect here, A4 and volume
// are applied by main.c via the module setters. app_q reserved for future
// deferred events.
void tuner_ui_init(QueueHandle_t app_q, const tuner_settings_t *saved);
// Key handler: must be called under bsp_lvgl_lock. when_us is the event's
// driver-report instant (taken when on_key enqueued it), NOT the instant of
// this call: waiting for the LVGL lock can take 100 ms, and that processing
// delay must not take part in the key timing (tuner_keys.h judges on the
// report times passed here).
void tuner_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev, int64_t when_us);
// Worker-event handler: must be called under bsp_lvgl_lock. No-ops until
// tuner_ui_init (the audio worker can boot, and fail, first).
void tuner_ui_handle_audio(const void *event);
// Called by the input task under bsp_lvgl_lock on every loop iteration
// (event or 100 ms timeout): advances the idle policy (dim, battery), and
// also drives the picker hold-to-scroll repeat and the key-chain long-press
// recovery (tuner_keys_long_due). No-ops until tuner_ui_init.
//
// keys_pending says the application queue already holds a key event that
// was reported before this poll ran (main.c peeks the queue). That event -
// it may be the RELEASE that ends the current press - must be fed first:
// judging the press here on the poll instant would preempt it and can turn
// a chain press of just under 500 ms into a LONG by up to the release's
// processing delay (the wait for the LVGL lock). The long-press recovery
// is therefore skipped for this beat; the scroll stepping, the idle timing
// and the battery refresh run as usual.
void tuner_ui_poll(bool keys_pending);
// Read-and-clear: true once the deep-sleep idle threshold was reached.
// Always false until tuner_ui_init.
bool tuner_ui_sleep_due(void);
