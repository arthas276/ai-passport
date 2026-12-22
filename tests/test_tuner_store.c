// Host test for tuner NVS persistence: fresh defaults, partial keys,
// full round-trip (including a v1.4 mode index), save-mode writing only
// "md", invalid-mode rejection, write failure reporting, the
// init -> erase -> re-init recovery path, a stuck nvs_flash_init failure,
// and a failed nvs_set_u8 skipping commit. Runs against the in-memory
// fake NVS in tests/nvs_stubs.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tuner.h"
#include "tuner_modes.h"
#include "tuner_settings.h"
#include "tuner_store.h"
#include "fake_nvs.h"
#include "nvs.h"

static void expect_defaults(const tuner_settings_t *s) {
    assert(s->mode == TUNER_MODE_CHROMATIC);
    assert(s->vol == TUNER_VOL_DEF);
    assert(s->a4 == TUNER_A4_DEF);
    assert(s->tp == TUNER_TP_OFF);
}

static bool key_u8_is(const char *key, uint8_t want) {
    uint8_t v = 0;
    return fnvs_get(key, &v, sizeof(v)) && v == want;
}

static bool key_u16_is(const char *key, uint16_t want) {
    uint16_t v = 0;
    return fnvs_get(key, &v, sizeof(v)) && v == want;
}

int main(void)
{
    // Fresh load on an empty partition: every field defaults.
    fnvs_reset();
    tuner_settings_t s;
    assert(tuner_store_load(&s) == ESP_OK);
    expect_defaults(&s);

    // A partition that cannot be opened degrades to the same defaults,
    // reported as an error (load fills the struct either way).
    fnvs_reset();
    fnvs_set_open_fail(true);
    assert(tuner_store_load(&s) != ESP_OK);
    fnvs_set_open_fail(false);
    expect_defaults(&s);
    printf("store: fresh defaults ok\n");

    // Partial keys: only "md" present (a v1.3 save, mode = violin). The
    // missing keys keep their defaults instead of stale struct values.
    fnvs_reset();
    tuner_settings_t dirty;
    memset(&dirty, 0x5A, sizeof(dirty));
    fnvs_put_u8("md", (uint8_t)TUNER_MODE_VIOLIN);
    assert(tuner_store_load(&dirty) == ESP_OK);
    assert(dirty.mode == TUNER_MODE_VIOLIN);
    assert(dirty.vol == TUNER_VOL_DEF && dirty.a4 == TUNER_A4_DEF);
    assert(dirty.tp == TUNER_TP_OFF);
    printf("store: missing keys default ok\n");

    // Save -> load round-trip of every field, with the mode set to a value
    // that only exists since v1.4.
    fnvs_reset();
    s.mode = (uint8_t)TUNER_MODE_BANJO;
    s.vol = 33;
    s.a4 = 442;
    s.tp = TUNER_TP_EB;
    assert(tuner_store_save(&s) == ESP_OK);
    assert(fnvs_has("md") && key_u8_is("md", (uint8_t)TUNER_MODE_BANJO));
    assert(fnvs_has("vl") && key_u8_is("vl", 33));
    assert(fnvs_has("a4") && key_u16_is("a4", 442));
    assert(fnvs_has("tp") && key_u8_is("tp", TUNER_TP_EB));
    tuner_settings_t r;
    assert(tuner_store_load(&r) == ESP_OK);
    assert(r.mode == (uint8_t)TUNER_MODE_BANJO);
    assert(r.vol == 33 && r.a4 == 442 && r.tp == TUNER_TP_EB);
    printf("store: round-trip ok\n");

    // save_mode writes only "md": the other keys keep their stored values.
    fnvs_reset();
    fnvs_put_u8("md", (uint8_t)TUNER_MODE_GUITAR);
    fnvs_put_u8("vl", 50);
    fnvs_put_u16("a4", 443);
    fnvs_put_u8("tp", TUNER_TP_F);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_CELLO) == ESP_OK);
    assert(key_u8_is("md", (uint8_t)TUNER_MODE_CELLO));
    assert(key_u8_is("vl", 50));
    assert(key_u16_is("a4", 443));
    assert(key_u8_is("tp", TUNER_TP_F));
    assert(tuner_store_load(&r) == ESP_OK);
    assert(r.mode == (uint8_t)TUNER_MODE_CELLO);
    assert(r.vol == 50 && r.a4 == 443 && r.tp == TUNER_TP_F);
    printf("store: save_mode writes md only ok\n");

    // Invalid mode: rejected without writing. Both past the end of the
    // enum and far beyond it; an existing "md" must survive untouched.
    fnvs_reset();
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_COUNT) ==
           ESP_ERR_INVALID_ARG);
    assert(tuner_store_save_mode(200) == ESP_ERR_INVALID_ARG);
    assert(!fnvs_has("md"));
    fnvs_put_u8("md", (uint8_t)TUNER_MODE_UKULELE);
    assert(tuner_store_save_mode(200) == ESP_ERR_INVALID_ARG);
    assert(key_u8_is("md", (uint8_t)TUNER_MODE_UKULELE));
    printf("store: invalid mode rejected ok\n");

    // Write failures: a failing partition open and a failing commit both
    // surface as errors from save_mode.
    fnvs_reset();
    fnvs_set_open_fail(true);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_BASS) != ESP_OK);
    fnvs_set_open_fail(false);
    assert(!fnvs_has("md"));
    fnvs_set_commit_fail(true);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_BASS) != ESP_OK);
    fnvs_set_commit_fail(false);
    printf("store: write failures report errors ok\n");

    // Rebuild path: nvs_flash_init reports NO_FREE_PAGES (full partition),
    // load erases and re-inits, then reads the empty table as defaults.
    fnvs_reset();
    fnvs_set_flash_init_fail(ESP_ERR_NVS_NO_FREE_PAGES);
    assert(tuner_store_load(&s) == ESP_OK);
    expect_defaults(&s);
    printf("store: init erase re-init recovery ok\n");

    // A flash-init failure that the erase-retry path does not clear keeps
    // failing: save_mode reports it and writes nothing, commits nothing.
    fnvs_reset();
    fnvs_set_flash_init_fail(ESP_ERR_NVS_NOT_INITIALIZED);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_GUITAR) ==
           ESP_ERR_NVS_NOT_INITIALIZED);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_UKULELE) != ESP_OK);
    assert(!fnvs_has("md"));
    assert(fnvs_commit_count() == 0);
    fnvs_set_flash_init_fail(ESP_OK);
    printf("store: failing flash init blocks save ok\n");

    // A failing nvs_set_u8 skips commit and leaves the stored mode as-is.
    fnvs_reset();
    fnvs_put_u8("md", (uint8_t)TUNER_MODE_GUITAR);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_UKULELE) == ESP_OK);
    assert(fnvs_commit_count() == 1);   // healthy path commits exactly once
    assert(key_u8_is("md", (uint8_t)TUNER_MODE_UKULELE));
    fnvs_set_write_fail(true);
    assert(tuner_store_save_mode((uint8_t)TUNER_MODE_BASS) == ESP_FAIL);
    assert(fnvs_commit_count() == 1);   // the failed set_u8 skipped commit
    assert(key_u8_is("md", (uint8_t)TUNER_MODE_UKULELE));
    fnvs_set_write_fail(false);
    printf("store: write fail skips commit ok\n");
    return 0;
}
