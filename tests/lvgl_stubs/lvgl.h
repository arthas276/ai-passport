// Minimal LVGL 9.5 stand-in for exercising main/ear_fx.c on the host (the
// firmware build uses the real LVGL; this header only exists for host tests).
// Semantics mirror the LVGL sources this module depends on:
//   - lv_obj_delete: LV_EVENT_DELETE handlers first, then children, then the
//     destructor's lv_anim_delete(obj, NULL)
//     (lv_obj_tree.c obj_delete_core, lv_obj.c lv_obj_destructor);
//   - lv_anim_delete only touches the animation list, never objects;
//   - a finished one-shot is removed from the list BEFORE completed_cb runs
//     (lv_anim.c anim_completed_handler);
//   - lv_timer_resume keeps last_run, lv_timer_reset restamps it, and
//     lv_timer_set_period leaves it alone (lv_timer.c).
// Deleted objects stay allocated (alive = 0) so a dangling pointer fails a
// check instead of crashing the stub; every API except lv_image_set_src
// asserts that its object is alive.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct lv_obj_t lv_obj_t;
typedef struct lv_timer_t lv_timer_t;
typedef struct lv_event_t { void *target; } lv_event_t;
typedef uint8_t lv_opa_t;
typedef uint32_t lv_color_t;
typedef struct { int w, h, id; } lv_image_dsc_t;

typedef struct lv_anim_t {
    void *var;
    void (*exec_cb)(void *var, int32_t v);
    void (*completed_cb)(struct lv_anim_t *a);
    int32_t start_value, end_value;
    int32_t act_time;
    uint32_t duration, reverse_duration, repeat_cnt;
    // stub bookkeeping (not part of the real struct)
    int early_apply;
} lv_anim_t;

#define LV_RADIUS_CIRCLE        0x7FFF
#define LV_OPA_COVER            255
#define LV_OBJ_FLAG_SCROLLABLE  1u
#define LV_OBJ_FLAG_CLICKABLE   2u
#define LV_EVENT_DELETE         0
#define LV_ANIM_REPEAT_INFINITE 0xFFFFFFFFu

void *lv_event_get_target(lv_event_t *e);
lv_color_t lv_color_hex(uint32_t c);
lv_obj_t *lv_obj_create(lv_obj_t *parent);
void lv_obj_remove_style_all(lv_obj_t *obj);
void lv_obj_set_size(lv_obj_t *obj, int32_t w, int32_t h);
void lv_obj_set_pos(lv_obj_t *obj, int32_t x, int32_t y);
void lv_obj_set_style_radius(lv_obj_t *obj, int32_t v, int32_t sel);
void lv_obj_set_style_bg_color(lv_obj_t *obj, lv_color_t c, int32_t sel);
void lv_obj_set_style_bg_opa(lv_obj_t *obj, lv_opa_t v, int32_t sel);
void lv_obj_set_style_opa(lv_obj_t *obj, lv_opa_t v, int32_t sel);
void lv_obj_remove_flag(lv_obj_t *obj, uint32_t flag);
void lv_obj_add_event_cb(lv_obj_t *obj, void (*cb)(lv_event_t *e),
                         int32_t code, void *user_data);
bool lv_obj_remove_event_cb(lv_obj_t *obj, void (*cb)(lv_event_t *e));
void lv_obj_delete(lv_obj_t *obj);
void lv_image_set_src(lv_obj_t *obj, const void *src);

void lv_anim_init(lv_anim_t *a);
void lv_anim_set_var(lv_anim_t *a, void *var);
void lv_anim_set_exec_cb(lv_anim_t *a, void (*cb)(void *var, int32_t v));
void lv_anim_set_values(lv_anim_t *a, int32_t start, int32_t end);
void lv_anim_set_duration(lv_anim_t *a, uint32_t duration);
void lv_anim_set_reverse_duration(lv_anim_t *a, uint32_t duration);
void lv_anim_set_repeat_count(lv_anim_t *a, uint32_t count);
void lv_anim_set_completed_cb(lv_anim_t *a, void (*cb)(lv_anim_t *an));
lv_anim_t *lv_anim_start(lv_anim_t *a);
bool lv_anim_delete(void *var, void *exec_cb);

uint32_t lv_tick_get(void);
uint32_t lv_tick_elaps(uint32_t tick);
uint32_t lv_rand(uint32_t lo, uint32_t hi);
lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *timer), uint32_t period,
                            void *user_data);
void lv_timer_pause(lv_timer_t *timer);
void lv_timer_resume(lv_timer_t *timer);
void lv_timer_set_period(lv_timer_t *timer, uint32_t period);
void lv_timer_reset(lv_timer_t *timer);

// ---- test helpers (not LVGL) ----
void fx_fake_reset(void);
// Advance the fake tick in 10 ms steps, running timers and animations.
void fx_fake_run(uint32_t ms);
int fx_fake_live_objs(void);
int fx_fake_anim_count(void);
int fx_fake_active_timers(void);     // timers that are not paused
int fx_fake_last_image_id(void);     // id of the last src given to lv_image_set_src
int fx_fake_image_sets_on_dead(void); // lv_image_set_src calls on deleted objects
