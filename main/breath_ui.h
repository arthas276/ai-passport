// breath_ui.h - LVGL screens for BREATHE.
#pragma once
#include <stdint.h>
#include "breath_audio.h"
#include "bsp_button.h"

// Build the HOME screen and load persisted settings. Runs under
// bsp_lvgl_lock from app_main.
void breath_ui_init(void);

// All handlers run on the single input task under bsp_lvgl_lock.
// when_us is the driver-report instant stamped at enqueue (main.c); the
// wait for the LVGL lock before this call must not take part in the key
// timing (breath_keys.h judges on the report times passed here). UP/DOWN
// go through the breath_keys.h recovery first (one action per physical
// press); OK keeps its raw driver semantics.
void breath_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev, int64_t when_us);
void breath_ui_handle_audio(const breath_audio_event_t *ev);

// Called by the input task under bsp_lvgl_lock on every loop iteration
// (event or 100 ms timeout): drives the key-chain long-press recovery
// (breath_keys_long_due) for both UP/DOWN keys. keys_pending tells it a
// key event is already queued behind the one just handled: the evaluation
// is therefore skipped for this beat, because that event - possibly the
// RELEASE ending the press - must be fed before the still-held press is
// judged on the poll instant.
void breath_ui_poll(bool keys_pending);

// 1 Hz housekeeping: battery refresh + the idle policy (breath_idle.h):
// the dim step runs here and the sleep decision is read by main.c through
// breath_ui_sleep_due(). Routed through the app queue by main.c (no LVGL
// access from timer callbacks).
void breath_ui_on_second(void);

// True once per idle stretch when the sleep limit is reached (10 idle
// minutes, or 2 minutes after a screen-off session). Reading it clears the
// pending flag; main.c calls this right after releasing the LVGL lock and
// enters deep sleep on true.
bool breath_ui_sleep_due(void);
