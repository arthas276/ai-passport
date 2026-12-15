// fake_lvgl.c - implementation of the minimal LVGL stand-in (see lvgl.h for
// the semantics this mirrors from LVGL 9.5). Objects are never freed before
// fx_fake_reset so a dangling module pointer reads as a dead object instead
// of undefined memory; that keeps failures loud and reproducible.
#include "lvgl.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define MAX_OBJS 1024
struct lv_obj_t {
    int alive;
    struct lv_obj_t *parent;
    struct lv_obj_t *children[64];
    int n_children;
    struct {
        void (*cb)(lv_event_t *e);
        void *ud;
    } ev[8];
    int n_ev;
};
struct lv_timer_t {
    void (*cb)(lv_timer_t *timer);
    uint32_t period;
    uint32_t last_run;
    int paused;
    void *ud;
};

static lv_obj_t *objs[MAX_OBJS];
static int n_objs;
static struct lv_timer_t timers[8];
static int n_timers;
static lv_anim_t *anims[256];
static int n_anims;
static uint32_t now;
static uint32_t rnd_seq;
static int dead_image_sets;
static int last_image_id;

#define LIVE(obj) do { \
    assert((obj) && (obj)->alive && "use of deleted object"); \
} while (0)

void fx_fake_reset(void)
{
    /* Objects and animations are simply dropped from the registries (the
     * memory stays allocated until the process ends: a dangling pointer from
     * a leaked record must stay readable-as-dead). Timers survive: the real
     * blink timer is created once per boot and ear_fx.c keeps its handle. */
    n_objs = 0;
    n_anims = 0;
    now = 0;
    rnd_seq = 0;
    dead_image_sets = 0;
    last_image_id = -1;
    for (int i = 0; i < n_timers; i++) timers[i].last_run = 0;
}

static void child_detach(lv_obj_t *parent, lv_obj_t *child)
{
    for (int i = 0; i < parent->n_children; i++) {
        if (parent->children[i] == child) {
            parent->children[i] = parent->children[--parent->n_children];
            return;
        }
    }
}

static void delete_core(lv_obj_t *obj)
{
    if (!obj->alive) return;
    /* LV_EVENT_DELETE handlers fire first (lv_obj_tree.c obj_delete_core). */
    for (int i = 0; i < obj->n_ev; i++) {
        lv_event_t e = { obj };
        obj->ev[i].cb(&e);
    }
    while (obj->n_children > 0) delete_core(obj->children[0]);
    /* Destructor: lv_anim_delete(obj, NULL) (lv_obj.c lv_obj_destructor). */
    lv_anim_delete(obj, NULL);
    if (obj->parent) child_detach(obj->parent, obj);
    obj->alive = 0;
}

void *lv_event_get_target(lv_event_t *e) { return e->target; }

lv_color_t lv_color_hex(uint32_t c) { return c & 0xFFFFFFu; }

lv_obj_t *lv_obj_create(lv_obj_t *parent)
{
    assert(n_objs < MAX_OBJS);
    lv_obj_t *obj = calloc(1, sizeof(*obj));
    assert(obj);
    obj->alive = 1;
    obj->parent = parent;
    if (parent) {
        LIVE(parent);
        assert(parent->n_children < 64);
        parent->children[parent->n_children++] = obj;
    }
    objs[n_objs++] = obj;
    return obj;
}

void lv_obj_remove_style_all(lv_obj_t *obj) { LIVE(obj); }
void lv_obj_set_size(lv_obj_t *obj, int32_t w, int32_t h) { LIVE(obj); (void)w; (void)h; }
void lv_obj_set_pos(lv_obj_t *obj, int32_t x, int32_t y) { LIVE(obj); (void)x; (void)y; }
void lv_obj_set_style_radius(lv_obj_t *obj, int32_t v, int32_t sel) { LIVE(obj); (void)v; (void)sel; }
void lv_obj_set_style_bg_color(lv_obj_t *obj, lv_color_t c, int32_t sel) { LIVE(obj); (void)c; (void)sel; }
void lv_obj_set_style_bg_opa(lv_obj_t *obj, lv_opa_t v, int32_t sel) { LIVE(obj); (void)v; (void)sel; }
void lv_obj_set_style_opa(lv_obj_t *obj, lv_opa_t v, int32_t sel) { LIVE(obj); (void)v; (void)sel; }
void lv_obj_remove_flag(lv_obj_t *obj, uint32_t flag) { LIVE(obj); (void)flag; }

void lv_obj_add_event_cb(lv_obj_t *obj, void (*cb)(lv_event_t *e),
                         int32_t code, void *user_data)
{
    LIVE(obj);
    (void)code;
    (void)user_data;
    assert(obj->n_ev < 8);
    obj->ev[obj->n_ev].cb = cb;
    obj->ev[obj->n_ev].ud = user_data;
    obj->n_ev++;
}

bool lv_obj_remove_event_cb(lv_obj_t *obj, void (*cb)(lv_event_t *e))
{
    LIVE(obj);
    /* LVGL removes the most recently added match (lv_obj_event.c). */
    for (int i = obj->n_ev - 1; i >= 0; i--) {
        if (obj->ev[i].cb == cb) {
            for (int j = i; j < obj->n_ev - 1; j++) obj->ev[j] = obj->ev[j + 1];
            obj->n_ev--;
            return true;
        }
    }
    return false;
}

void lv_obj_delete(lv_obj_t *obj)
{
    LIVE(obj);
    delete_core(obj);
}

void lv_image_set_src(lv_obj_t *obj, const void *src)
{
    /* Counted instead of asserted: this is the call a dangling pet pointer
     * would make, and the count is the assertion the tests read. */
    if (!obj || !obj->alive) {
        dead_image_sets++;
        return;
    }
    last_image_id = ((const lv_image_dsc_t *)src)->id;
}

void lv_anim_init(lv_anim_t *a)
{
    memset(a, 0, sizeof(*a));
    a->duration = 500;
    a->repeat_cnt = 1;
    a->early_apply = 1;
}
void lv_anim_set_var(lv_anim_t *a, void *var) { a->var = var; }
void lv_anim_set_exec_cb(lv_anim_t *a, void (*cb)(void *var, int32_t v)) { a->exec_cb = cb; }
void lv_anim_set_values(lv_anim_t *a, int32_t start, int32_t end)
{
    a->start_value = start;
    a->end_value = end;
}
void lv_anim_set_duration(lv_anim_t *a, uint32_t duration) { a->duration = duration; }
void lv_anim_set_reverse_duration(lv_anim_t *a, uint32_t duration) { a->reverse_duration = duration; }
void lv_anim_set_repeat_count(lv_anim_t *a, uint32_t count) { a->repeat_cnt = count; }
void lv_anim_set_completed_cb(lv_anim_t *a, void (*cb)(lv_anim_t *an)) { a->completed_cb = cb; }

lv_anim_t *lv_anim_start(lv_anim_t *a)
{
    assert(n_anims < 256);
    lv_anim_t *copy = malloc(sizeof(*copy));
    assert(copy);
    *copy = *a;
    copy->act_time = 0;
    anims[n_anims++] = copy;
    /* LVGL applies the start value right away (early apply). */
    if (copy->early_apply && copy->exec_cb) copy->exec_cb(copy->var, copy->start_value);
    return copy;
}

bool lv_anim_delete(void *var, void *exec_cb)
{
    bool any = false;
    for (int i = 0; i < n_anims; ) {
        if ((var == NULL || anims[i]->var == var) &&
            (exec_cb == NULL || (void *)anims[i]->exec_cb == exec_cb)) {
            free(anims[i]);
            anims[i] = anims[--n_anims];
            any = true;
        } else {
            i++;
        }
    }
    return any;
}

uint32_t lv_tick_get(void) { return now; }
uint32_t lv_tick_elaps(uint32_t tick) { return now - tick; }
/* Deterministic: lo + a cycling small offset, so gaps land right next to lo. */
uint32_t lv_rand(uint32_t lo, uint32_t hi) { (void)hi; return lo + (rnd_seq++ % 3u); }

lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *timer), uint32_t period,
                            void *user_data)
{
    assert(n_timers < 8);
    struct lv_timer_t *t = &timers[n_timers++];
    t->cb = cb;
    t->period = period;
    t->last_run = now;
    t->paused = 0;
    t->ud = user_data;
    return t;
}
void lv_timer_pause(lv_timer_t *timer) { timer->paused = 1; }
void lv_timer_resume(lv_timer_t *timer) { timer->paused = 0; }
void lv_timer_set_period(lv_timer_t *timer, uint32_t period) { timer->period = period; }
void lv_timer_reset(lv_timer_t *timer) { timer->last_run = now; }

void fx_fake_run(uint32_t ms)
{
    for (uint32_t step = 0; step < ms; step += 10) {
        now += 10;
        for (int i = 0; i < n_timers; i++) {
            struct lv_timer_t *t = &timers[i];
            if (t->paused || now - t->last_run < t->period) continue;
            t->last_run = now;   /* stamped before the callback (lv_timer_exec) */
            if (t->cb) t->cb(t);
        }
        for (int i = 0; i < n_anims; ) {
            lv_anim_t *a = anims[i];
            a->act_time += 10;
            int32_t dur = (a->duration > 0) ? (int32_t)a->duration : 1;
            if (a->act_time < dur) {
                int32_t span = a->end_value - a->start_value;
                if (a->exec_cb) {
                    a->exec_cb(a->var, a->start_value + span * a->act_time / dur);
                }
                i++;
                continue;
            }
            if (a->repeat_cnt == LV_ANIM_REPEAT_INFINITE && a->reverse_duration > 0) {
                /* Yoyo cycle: swap the endpoints (and the two durations) and
                 * restart the clock. */
                int32_t v = a->start_value;
                a->start_value = a->end_value;
                a->end_value = v;
                uint32_t d = a->duration;
                a->duration = a->reverse_duration;
                a->reverse_duration = d;
                a->act_time = 0;
                continue;
            }
            /* One-shot finished: removed from the list BEFORE completed_cb
             * runs (lv_anim.c anim_completed_handler), so a callback that
             * deletes objects - and with them animations - is safe. */
            anims[i] = anims[--n_anims];
            if (a->completed_cb) a->completed_cb(a);
            free(a);
        }
    }
}

int fx_fake_live_objs(void)
{
    int n = 0;
    for (int i = 0; i < n_objs; i++) {
        if (objs[i]->alive) n++;
    }
    return n;
}
int fx_fake_anim_count(void) { return n_anims; }
int fx_fake_active_timers(void)
{
    int n = 0;
    for (int i = 0; i < n_timers; i++) {
        if (!timers[i].paused) n++;
    }
    return n;
}
int fx_fake_last_image_id(void) { return last_image_id; }
int fx_fake_image_sets_on_dead(void) { return dead_image_sets; }
