// ear_fx.c - HOME motion effects: background stars (size 3 ones twinkle),
// answer sparkles (8 dots fly out and fade) and the pet blink timer.
// Lifecycle hard rules (design v2.2 s4):
//   - every object created here carries fx_obj_deleted (LV_EVENT_DELETE)
//     which drops the module's record for it; ear_fx_pet_live attaches the
//     same handler to the UI-created pet image;
//   - every timer/anim callback re-checks its record first and returns when
//     it is gone, so a screen deleted without ear_fx_stop() cannot crash;
//   - ear_fx_stop() disarms the module (s_fx.armed = false) before deleting
//     anything, killing every animation it owns; afterwards no callback of
//     this module does anything. Repeated calls are no-ops.
#include "ear_fx.h"
#include "ear_fx_layout.h"
#include "ear_assets.h"
#include <string.h>

// Palette family of ear_ui.c (no new hues): soft white dots on the navy bg.
#define FX_STAR_COLOR 0xFFFFFF

#define FX_TICK_MS          50u   // blink timer period while frame 1 shows
                                  // (150 ms lands on a tick, not 200 ms)
#define FX_BLINK_MS        150u   // frame 1 target (~1-2 ticks of FX_TICK_MS)
#define FX_GAP_MIN_MS      2400u  // idle gap between blinks (2.4 s)
#define FX_GAP_MAX_MS      4800u  // .. 4.8 s
#define FX_SPARK_MS        400u   // sparkle flight duration
#define FX_DOT_SIZE        3      // sparkle dot edge px
#define FX_TWINKLE_MIN_OPA 110    // dim end of the size-3 star pulse
#define FX_BURSTS          4      // concurrent sparkle bursts
#define FX_SPARK_DOTS      8      // dots per burst (fixed by design)

// Twinkle cycle lengths (ms), all distinct, inside 1.8..3.2 s. The layout
// never yields more than 6 size-3 stars, so every twinkle gets its own.
static const uint32_t TWINKLE_MS[6] = { 1800, 2050, 2300, 2600, 2900, 3200 };

// One sparkle dot: its object plus the flight vector. Lives in the static
// registry below, so animation callbacks never touch freed memory.
typedef struct {
    lv_obj_t *obj;        // NULL once deleted (by us, ear_fx_stop or screen)
    int16_t x0, y0;       // start position (parent px, top-left of the dot)
    int16_t dx, dy;       // total flight offset
} fx_dot_t;

// Everything the module created on the current screen. armed == false means
// every callback becomes a no-op (set by ear_fx_stop before any teardown).
static struct {
    bool armed;
    // Pet blink: exactly one timer for the whole app, created once, never
    // deleted; paused while no screen owns FX.
    lv_obj_t *pet_img;
    ear_stage_t pet_stage;
    lv_timer_t *pet_timer;
    bool pet_blink;              // frame 1 currently shown
    uint32_t pet_tick;           // lv_tick stamp when frame 1 appeared
    lv_obj_t *stars[EAR_FX_STARS_MAX];
    uint8_t star_cnt;
    fx_dot_t burst[FX_BURSTS][FX_SPARK_DOTS];
} s_fx;

// ---- registry guards (the "is the record still there" checks) ----

// True while obj is still a tracked star of the current sky.
static bool fx_star_tracked(lv_obj_t *obj)
{
    if (!s_fx.armed) return false;
    for (uint8_t i = 0; i < s_fx.star_cnt; i++) {
        if (s_fx.stars[i] == obj) return true;
    }
    return false;
}

// Shared LV_EVENT_DELETE handler for every object the module tracks (its own
// dots and the pet image): drop the record so no later callback touches a
// dead pointer. LVGL 9's lv_obj_destructor (lv_obj.c ~614) already deletes
// animations whose var is the object itself, so the star twinkles would be
// cleaned up anyway; what genuinely needs the lv_anim_delete call here is
// the sparkle flight - its animation var is a static record the destructor
// cannot match. Deleting the twinkles again is redundant but harmless.
static void fx_obj_deleted(lv_event_t *e)
{
    lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
    for (uint8_t i = 0; i < s_fx.star_cnt; i++) {
        if (s_fx.stars[i] == obj) {
            lv_anim_delete(obj, NULL);            // twinkle: var = the star
            s_fx.stars[i] = NULL;
        }
    }
    for (uint8_t b = 0; b < FX_BURSTS; b++) {
        for (uint8_t k = 0; k < FX_SPARK_DOTS; k++) {
            if (s_fx.burst[b][k].obj == obj) {
                lv_anim_delete(&s_fx.burst[b][k], NULL);   // var = the record
                s_fx.burst[b][k].obj = NULL;
            }
        }
    }
    if (s_fx.pet_img == obj) {
        s_fx.pet_img = NULL;
        // No image left to blink: rest the timer instead of letting it keep
        // ticking (or firing) with the record gone.
        if (s_fx.pet_timer) lv_timer_pause(s_fx.pet_timer);
    }
}

// Plain colored dot: no border, no shadow, one filled circle (cheap redraw).
static lv_obj_t *fx_dot_create(lv_obj_t *parent, int32_t x, int32_t y,
                               uint32_t color, int32_t size)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, size, size);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(obj, fx_obj_deleted, LV_EVENT_DELETE, NULL);
    return obj;
}

// ---- stars ----

static void fx_twinkle_exec(void *var, int32_t v)
{
    lv_obj_t *obj = (lv_obj_t *)var;
    if (!fx_star_tracked(obj)) return;   // star gone: nothing to pulse
    lv_obj_set_style_bg_opa(obj, (lv_opa_t)v, 0);
}

// Attach a dim<->bright opacity pulse to one size-3 star. Period = forward +
// reverse duration so the cycle reads as a smooth glow.
static void fx_twinkle_start(lv_obj_t *obj, uint8_t idx)
{
    uint32_t half = TWINKLE_MS[idx % 6] / 2;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, fx_twinkle_exec);
    lv_anim_set_values(&a, FX_TWINKLE_MIN_OPA, LV_OPA_COVER);
    lv_anim_set_duration(&a, half);
    lv_anim_set_reverse_duration(&a, half);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

// Delete the current sky, if any (re-entry or teardown).
static void fx_stars_clear(void)
{
    for (uint8_t i = 0; i < s_fx.star_cnt; i++) {
        if (s_fx.stars[i]) {
            lv_anim_delete(s_fx.stars[i], NULL);   // twinkle animations
            lv_obj_delete(s_fx.stars[i]);          // handler drops the record
        }
    }
    s_fx.star_cnt = 0;
    memset(s_fx.stars, 0, sizeof(s_fx.stars));
}

void ear_fx_stars(lv_obj_t *parent)
{
    if (!parent) return;
    fx_stars_clear();
    s_fx.armed = true;

    ear_fx_star_t pos[EAR_FX_STARS_MAX];
    uint8_t n = ear_fx_star_layout(pos, EAR_FX_STARS_MAX);
    uint8_t twk = 0;
    for (uint8_t i = 0; i < n; i++) {
        lv_obj_t *obj = fx_dot_create(parent, pos[i].x, pos[i].y,
                                      FX_STAR_COLOR, pos[i].size);
        s_fx.stars[s_fx.star_cnt++] = obj;
        if (pos[i].size == 3) fx_twinkle_start(obj, twk++);
    }
}

// ---- sparkle ----

static void fx_spark_exec(void *var, int32_t v)
{
    fx_dot_t *d = (fx_dot_t *)var;       // static record, never freed
    if (!s_fx.armed || !d->obj) return;  // stopped or screen already gone
    lv_obj_set_pos(d->obj, d->x0 + (int16_t)((d->dx * v) / 100),
                    d->y0 + (int16_t)((d->dy * v) / 100));
    lv_obj_set_style_opa(d->obj,
                         (lv_opa_t)(LV_OPA_COVER - (LV_OPA_COVER * v) / 100), 0);
}

static void fx_spark_done(lv_anim_t *a)
{
    fx_dot_t *d = (fx_dot_t *)a->var;
    if (!s_fx.armed || !d->obj) return;  // screen deleted mid-flight
    lv_obj_delete(d->obj);               // self-cleanup; DELETE drops the record
}

void ear_fx_sparkle(lv_obj_t *parent, int32_t x, int32_t y, uint32_t color)
{
    if (!parent) return;
    fx_dot_t *grp = NULL;   // first burst whose dots are all gone
    for (uint8_t b = 0; b < FX_BURSTS; b++) {
        bool busy = false;
        for (uint8_t k = 0; k < FX_SPARK_DOTS; k++) {
            if (s_fx.burst[b][k].obj) { busy = true; break; }
        }
        if (!busy) { grp = s_fx.burst[b]; break; }
    }
    if (!grp) return;   // every burst in flight: skip this one

    s_fx.armed = true;
    // 8 directions, radius 16 px (cos/sin 45 deg rounded to 11).
    static const int16_t VX[FX_SPARK_DOTS] = { 16, 11, 0, -11, -16, -11, 0, 11 };
    static const int16_t VY[FX_SPARK_DOTS] = { 0, 11, 16, 11, 0, -11, -16, -11 };
    for (uint8_t k = 0; k < FX_SPARK_DOTS; k++) {
        fx_dot_t *d = &grp[k];
        d->obj = fx_dot_create(parent, x - 1, y - 1, color, FX_DOT_SIZE);
        d->x0 = (int16_t)(x - 1);
        d->y0 = (int16_t)(y - 1);
        d->dx = VX[k];
        d->dy = VY[k];
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, d);              // static record, screen-safe
        lv_anim_set_exec_cb(&a, fx_spark_exec);
        lv_anim_set_values(&a, 0, 100);
        lv_anim_set_duration(&a, FX_SPARK_MS);
        lv_anim_set_completed_cb(&a, fx_spark_done);
        lv_anim_start(&a);
    }
}

// ---- pet blink ----

static void fx_pet_tick(lv_timer_t *timer)
{
    (void)timer;
    if (!s_fx.armed || !s_fx.pet_img || !s_fx.pet_timer) return;
    if (s_fx.pet_blink) {
        // Frame 1 for ~150 ms (first tick past the target reverts to idle).
        if (lv_tick_elaps(s_fx.pet_tick) >= FX_BLINK_MS) {
            s_fx.pet_blink = false;
            lv_image_set_src(s_fx.pet_img, &EAR_PET_IMG[s_fx.pet_stage][0]);
            // Idle gap: the 100 ms ticking rests until the next blink.
            lv_timer_set_period(s_fx.pet_timer,
                                lv_rand(FX_GAP_MIN_MS, FX_GAP_MAX_MS));
        }
    } else {
        s_fx.pet_blink = true;
        s_fx.pet_tick = lv_tick_get();
        lv_image_set_src(s_fx.pet_img, &EAR_PET_IMG[s_fx.pet_stage][1]);
        lv_timer_set_period(s_fx.pet_timer, FX_TICK_MS);
    }
}

void ear_fx_pet_live(lv_obj_t *img, ear_stage_t stage)
{
    if (!img || (unsigned)stage >= EAR_STAGE_COUNT) return;
    s_fx.armed = true;
    s_fx.pet_img = img;
    // The image belongs to the UI, so the delete guard is attached here.
    // Remove first: re-entering with the same image must not stack handlers.
    lv_obj_remove_event_cb(img, fx_obj_deleted);
    lv_obj_add_event_cb(img, fx_obj_deleted, LV_EVENT_DELETE, NULL);
    s_fx.pet_stage = stage;
    s_fx.pet_blink = false;
    s_fx.pet_tick = 0;
    lv_image_set_src(img, &EAR_PET_IMG[stage][0]);   // idle frame while waiting
    if (!s_fx.pet_timer) {
        s_fx.pet_timer = lv_timer_create(fx_pet_tick, FX_TICK_MS, NULL);
    }
    lv_timer_resume(s_fx.pet_timer);
    // First (and each following) blink after a 2.4..4.8 s gap. lv_timer_resume
    // keeps the old last_run, so an old stamp would fire on the next handler
    // call; reset makes the first blink wait the full gap every time.
    lv_timer_set_period(s_fx.pet_timer, lv_rand(FX_GAP_MIN_MS, FX_GAP_MAX_MS));
    lv_timer_reset(s_fx.pet_timer);
}

// ---- teardown ----

void ear_fx_stop(void)
{
    s_fx.armed = false;   // from here on, every module callback is a no-op

    // Kill the animations first so none can complete while we tear down.
    for (uint8_t i = 0; i < s_fx.star_cnt; i++) {
        if (s_fx.stars[i]) lv_anim_delete(s_fx.stars[i], NULL);
    }
    for (uint8_t b = 0; b < FX_BURSTS; b++) {
        for (uint8_t k = 0; k < FX_SPARK_DOTS; k++) {
            lv_anim_delete(&s_fx.burst[b][k], NULL);
        }
    }

    // Delete the objects; each LV_EVENT_DELETE handler clears its record on
    // the way out, so the bookkeeping below only catches slots whose object
    // was already gone before the stop.
    for (uint8_t i = 0; i < s_fx.star_cnt; i++) {
        if (s_fx.stars[i]) lv_obj_delete(s_fx.stars[i]);
    }
    for (uint8_t b = 0; b < FX_BURSTS; b++) {
        for (uint8_t k = 0; k < FX_SPARK_DOTS; k++) {
            if (s_fx.burst[b][k].obj) lv_obj_delete(s_fx.burst[b][k].obj);
        }
    }

    // Drop whatever is left and rest the blink timer (kept for reuse).
    s_fx.pet_img = NULL;
    s_fx.pet_blink = false;
    s_fx.star_cnt = 0;
    memset(s_fx.stars, 0, sizeof(s_fx.stars));
    memset(s_fx.burst, 0, sizeof(s_fx.burst));
    if (s_fx.pet_timer) lv_timer_pause(s_fx.pet_timer);
}
