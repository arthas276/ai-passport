// ear_fx.h - HOME motion effects for EAR BUDDY (design v2.2 s4): background
// stars, answer sparkles and the pet blink. Lifecycle contract: every object
// this module creates carries an LV_EVENT_DELETE handler that drops the
// module's record; ear_fx_stop() disarms everything, so after it returns no
// module callback runs again. Call ear_fx_stop() before deleting a screen
// that owns FX objects. Handlers run in the LVGL task (bsp_lvgl_lock held).
#pragma once
#include "lvgl.h"
#include "ear_game.h"

// Star field on the HOME free zones (deterministic layout, a few stars
// twinkle). Safe to call again: a previous sky is deleted first.
void ear_fx_stars(lv_obj_t *parent);

// One burst of 8 dots flying out from (x, y) and fading; cleans itself up.
// Parent-relative px. Skipped when every burst slot is still in flight.
void ear_fx_sparkle(lv_obj_t *parent, int32_t x, int32_t y, uint32_t color);

// Idle blink for a pet image showing EAR_PET_IMG[stage]: frame 1 for ~150 ms
// every 2.4..4.8 s, frame 0 otherwise. Call again whenever the UI puts a
// different stage on the same image: the blink end reverts to the stage
// stored here, so without a re-call the image falls back to the old stage's
// idle frame. The image may also be deleted without ear_fx_stop(); the
// delete guard attached here then clears the record and pauses the timer.
void ear_fx_pet_live(lv_obj_t *img, ear_stage_t stage);

// Call before deleting a screen that owns FX objects, and on every other
// screen change: stops the blink timer and deletes every animation and
// callback the module registered. After it returns no FX callback runs.
// Safe to call repeatedly, and safe when nothing was ever created.
void ear_fx_stop(void);
