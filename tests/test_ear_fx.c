// test_ear_fx.c - host lifecycle test for main/ear_fx.c, compiled against
// the minimal LVGL stand-in in tests/lvgl_stubs (real LVGL is firmware-only).
// Pins the lifecycle paths the v2.2 review called out (review B-1):
//   S1 screen deleted WITHOUT ear_fx_stop() - stars, pet image and a sparkle
//      in flight: no callback may touch a deleted object, and no animation
//      or running timer may survive the delete;
//   S2 ear_fx_stop() twice, then the screen delete: clean; plus stop on a
//      fresh module before anything was created;
//   S3 ear_fx_stars() twice on one screen: no stacked twinkle animations
//      and no orphaned objects;
//   S4 pet image deleted without stop: the record is dropped and the blink
//      timer pauses; a later pet_live re-arms it without stacking handlers;
//   S5 blink timing: first blink within the 2.4..4.8 s gap, frame 1 held
//      ~150 ms;
//   S6 sparkle completes by itself and cleans its dots up.
#include <assert.h>
#include <stdio.h>
#include "lvgl.h"
#include "ear_fx.h"
#include "ear_fx_layout.h"
#include "ear_assets.h"

// Stand-in sprites: id encodes stage*10 + frame so the tests can read back
// exactly which stage/frame ear_fx.c last put on screen.
const lv_image_dsc_t EAR_PET_IMG[EAR_STAGE_COUNT][4] = {
    {{0, 0, 0},  {0, 0, 1},  {0, 0, 2},  {0, 0, 3}},
    {{0, 0, 10}, {0, 0, 11}, {0, 0, 12}, {0, 0, 13}},
    {{0, 0, 20}, {0, 0, 21}, {0, 0, 22}, {0, 0, 23}},
    {{0, 0, 30}, {0, 0, 31}, {0, 0, 32}, {0, 0, 33}},
    {{0, 0, 40}, {0, 0, 41}, {0, 0, 42}, {0, 0, 43}},
    {{0, 0, 50}, {0, 0, 51}, {0, 0, 52}, {0, 0, 53}},
    {{0, 0, 60}, {0, 0, 61}, {0, 0, 62}, {0, 0, 63}},
    {{0, 0, 70}, {0, 0, 71}, {0, 0, 72}, {0, 0, 73}},
};

static void check_no_dead_images(void)
{
    assert(fx_fake_image_sets_on_dead() == 0);
}

static void check_no_dead_access(void)
{
    check_no_dead_images();
    assert(fx_fake_anim_count() == 0);
}

int main(void)
{
    // S0: ear_fx_stop() before anything exists must be a harmless no-op.
    fx_fake_reset();
    ear_fx_stop();
    ear_fx_stop();
    fx_fake_run(100);
    check_no_dead_access();
    assert(fx_fake_live_objs() == 0);

    // S1: screen deleted WITHOUT ear_fx_stop(), with stars + pet image +
    // a sparkle still in flight. Every record must drop on LV_EVENT_DELETE.
    fx_fake_reset();
    {
        lv_obj_t *scr = lv_obj_create(NULL);
        lv_obj_t *img = lv_obj_create(scr);
        ear_fx_stars(scr);
        ear_fx_pet_live(img, EAR_STAGE_EGG);
        ear_fx_sparkle(scr, 120, 60, 0xFFFFFF);
        fx_fake_run(200);          // sparkle mid-flight, blink not yet due
        lv_obj_delete(scr);        // the UI forgot ear_fx_stop()
        fx_fake_run(6000);         // blink gaps and twinkles would all fire
        check_no_dead_access();
        assert(fx_fake_active_timers() == 0);   // blink timer rested
        assert(fx_fake_live_objs() == 0);       // nothing survived
    }

    // S2: the normal path - stop, stop again, then delete the screen.
    fx_fake_reset();
    {
        lv_obj_t *scr = lv_obj_create(NULL);
        lv_obj_t *img = lv_obj_create(scr);
        ear_fx_stars(scr);
        ear_fx_pet_live(img, EAR_STAGE_CHICK);
        ear_fx_sparkle(scr, 50, 50, 1);
        fx_fake_run(300);
        ear_fx_stop();
        ear_fx_stop();                          // repeated call is a no-op
        check_no_dead_access();
        assert(fx_fake_active_timers() == 0);
        assert(fx_fake_live_objs() == 2);       // screen + pet image (UI-owned)
        lv_obj_delete(scr);
        fx_fake_run(6000);
        check_no_dead_access();
        assert(fx_fake_live_objs() == 0);
    }

    // S3: rebuilding the star field on the same screen must not stack
    // twinkle animations or leak the previous stars.
    fx_fake_reset();
    {
        lv_obj_t *scr = lv_obj_create(NULL);
        ear_fx_star_t pos[EAR_FX_STARS_MAX];
        uint8_t n = ear_fx_star_layout(pos, EAR_FX_STARS_MAX);
        uint8_t size3 = 0;
        for (uint8_t i = 0; i < n; i++) {
            if (pos[i].size == 3) size3++;
        }
        assert(n > 0 && size3 > 0);
        ear_fx_stars(scr);
        assert(fx_fake_live_objs() == 1 + n);
        assert(fx_fake_anim_count() == size3);
        ear_fx_stars(scr);                      // same screen, second call
        assert(fx_fake_live_objs() == 1 + n);   // old stars deleted first
        assert(fx_fake_anim_count() == size3);  // old twinkles deleted first
        fx_fake_run(7000);                      // twinkles keep pulsing
        check_no_dead_images();
        ear_fx_stop();
        assert(fx_fake_anim_count() == 0);
        assert(fx_fake_live_objs() == 1);       // only the screen is left
    }

    // S4: pet image deleted mid-blink WITHOUT stop - the record drops and
    // the blink timer pauses; a later pet_live re-arms it (no handler pileup).
    fx_fake_reset();
    {
        lv_obj_t *scr = lv_obj_create(NULL);
        lv_obj_t *img = lv_obj_create(scr);
        ear_fx_stars(scr);
        ear_fx_pet_live(img, EAR_STAGE_EGG);
        fx_fake_run(2500);          // first blink starts at ~2400 ms
        assert(fx_fake_last_image_id() == (int)EAR_STAGE_EGG * 10 + 1);
        lv_obj_delete(img);         // still showing frame 1: worst case
        assert(fx_fake_active_timers() == 0);   // handler rested the timer
        fx_fake_run(6000);          // (the star field keeps twinkling on)
        check_no_dead_images();
        lv_obj_t *img2 = lv_obj_create(scr);
        ear_fx_pet_live(img2, EAR_STAGE_CHICK);
        assert(fx_fake_active_timers() == 1);   // re-armed, not duplicated
        fx_fake_run(10000);
        assert(fx_fake_image_sets_on_dead() == 0);
        int id = fx_fake_last_image_id();       // only ever the new image
        assert(id / 10 == (int)EAR_STAGE_CHICK);
        ear_fx_stop();
    }

    // S5: blink cadence - first frame 1 inside the 2.4..4.8 s gap, held for
    // the 150 ms target, then back to the idle frame.
    fx_fake_reset();
    {
        lv_obj_t *scr = lv_obj_create(NULL);
        lv_obj_t *img = lv_obj_create(scr);
        ear_fx_pet_live(img, EAR_STAGE_EGG);
        int t_on = -1;
        int t_off = -1;
        for (int t = 0; t < 6000 && t_off < 0; t += 10) {
            fx_fake_run(10);
            if (fx_fake_last_image_id() == 1 && t_on < 0) t_on = t + 10;
            if (t_on >= 0 && fx_fake_last_image_id() == 0 && t_off < 0) {
                t_off = t + 10;
            }
        }
        assert(t_on >= 2400 && t_on <= 4800);
        assert(t_off - t_on == 150);
        ear_fx_stop();
    }

    // S6: a sparkle left alone finishes and deletes its own dots.
    fx_fake_reset();
    {
        lv_obj_t *scr = lv_obj_create(NULL);
        ear_fx_sparkle(scr, 10, 10, 1);
        fx_fake_run(600);           // flight lasts 400 ms
        assert(fx_fake_live_objs() == 1);       // only the screen
        assert(fx_fake_anim_count() == 0);
    }

    printf("fx: lifecycle paths ok vs. the LVGL stubs (v2.2)\n");
    return 0;
}
