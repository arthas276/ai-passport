// Host test for NVS persistence: fresh defaults, the v2.1 legacy save
// migration, full round-trip, level clamping, and blob-length tolerance for
// the v2.2 fields (km / pa). Runs against the in-memory fake NVS in
// tests/nvs_stubs, which mirrors the real ESP-IDF nvs_get_blob contract
// (components/nvs_flash/src/nvs_api.cpp): a buffer smaller than the stored
// value returns ESP_ERR_NVS_INVALID_LENGTH and writes nothing.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ear_game.h"
#include "ear_store.h"
#include "fake_nvs.h"

// Historical v2.1 table size: 18 kinds (indices 0..17), so the legacy miss
// blob is 72 bytes. EAR_KIND_COUNT only ever grows past this.
#define KM_V21_ENTRIES 18u

// Canary wrapper: catches any write beyond ear_save_t's own fields.
typedef struct {
    unsigned char pre[32];
    ear_save_t s;
    unsigned char post[32];
} guard_t;

static void guard_arm(guard_t *g) { memset(g, 0xA5, sizeof(*g)); }

static bool guard_ok(const guard_t *g) {
    for (size_t i = 0; i < sizeof(g->pre); i++) {
        if (g->pre[i] != 0xA5 || g->post[i] != 0xA5) return false;
    }
    return true;
}

static void expect_defaults(const ear_save_t *s) {
    assert(s->xp == 0);
    assert(s->ilvl == 1 && s->clvl == 1 && s->slvl == 1);
    assert(s->dlvl == 1 && s->rlvl == 1 && s->vlvl == 1);
    assert(s->sclvl == 1 && s->cdlvl == 1);
    assert(s->vol == 80);
    assert(s->answered == 0 && s->sing_pass == 0 && s->duets == 0);
    assert(s->melodies == 0 && s->best_combo == 0 && s->treats == 0);
    for (unsigned k = 0; k < (unsigned)EAR_KIND_COUNT; k++) {
        assert(s->kind_miss[k] == 0);
    }
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(s->acc[m][0] == 0 && s->acc[m][1] == 0);
    }
}

int main(void)
{
    // Fresh load on an empty partition: every field defaults (new pet).
    fnvs_reset();
    guard_t g;
    guard_arm(&g);
    ear_store_load(&g.s);
    assert(guard_ok(&g));
    expect_defaults(&g.s);

    // A partition that cannot be opened degrades to the same fresh pet.
    fnvs_reset();
    fnvs_set_open_fail(true);
    ear_store_load(&g.s);
    fnvs_set_open_fail(false);
    expect_defaults(&g.s);

    // v2.1 save: no scl/cdl/pa keys, km holds exactly the v2.1 table
    // (18 kinds = 72 bytes). Progress and miss counts must survive
    // untouched; new fields stay at defaults.
    fnvs_reset();
    fnvs_put_u32("xp", 300);
    fnvs_put_u8("ilvl", 3);
    fnvs_put_u8("clvl", 2);
    fnvs_put_u8("slvl", 2);
    fnvs_put_u8("dl", 2);
    fnvs_put_u8("rl", 1);
    fnvs_put_u8("vl", 1);
    fnvs_put_u8("vol", 80);
    fnvs_put_u32("ans", 120);
    fnvs_put_u32("sng", 12);
    fnvs_put_u32("du", 5);
    fnvs_put_u32("mel", 8);
    fnvs_put_u8("cmb", 6);
    fnvs_put_u32("tr", 3);
    uint32_t km_v21[KM_V21_ENTRIES] = {0};
    km_v21[EAR_KIND_MIN3] = 5;
    km_v21[EAR_KIND_MAJ3] = 2;
    km_v21[EAR_KIND_P4] = 1;
    km_v21[EAR_KIND_MIN] = 1;
    fnvs_put_blob("km", km_v21, sizeof(km_v21));
    ear_store_load(&g.s);
    assert(g.s.xp == 300);
    assert(g.s.ilvl == 3 && g.s.clvl == 2 && g.s.slvl == 2);
    assert(g.s.dlvl == 2 && g.s.rlvl == 1 && g.s.vlvl == 1);
    assert(g.s.vol == 80);
    assert(g.s.answered == 120 && g.s.sing_pass == 12 && g.s.duets == 5);
    assert(g.s.melodies == 8 && g.s.best_combo == 6 && g.s.treats == 3);
    for (unsigned k = 0; k < (unsigned)EAR_KIND_COUNT; k++) {
        uint32_t want = k < KM_V21_ENTRIES ? km_v21[k] : 0;   // append-stable
        assert(g.s.kind_miss[k] == want);
    }
    assert(g.s.sclvl == 1 && g.s.cdlvl == 1);   // v2.2 levels default to 1
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);   // no pa yet
    }

    // Save -> load round-trip of every field, including the v2.2 ones.
    fnvs_reset();
    ear_save_t s;
    memset(&s, 0, sizeof(s));
    s.xp = 1234;
    s.ilvl = 5; s.clvl = 4; s.slvl = 3;
    s.dlvl = 2; s.rlvl = 3; s.vlvl = 2;
    s.sclvl = 2; s.cdlvl = 3;
    s.vol = 33;
    s.answered = 456; s.sing_pass = 78; s.duets = 9;
    s.melodies = 10; s.best_combo = 12; s.treats = 4;
    for (unsigned k = 0; k < (unsigned)EAR_KIND_COUNT; k++) {
        s.kind_miss[k] = (uint32_t)k * 7u + 1u;
    }
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        s.acc[m][0] = 10u * (m + 1u);
        s.acc[m][1] = 7u * (m + 1u) + 1u;
    }
    ear_store_save(&s);
    assert(fnvs_has("scl") && fnvs_has("cdl"));
    assert(fnvs_size("km") == sizeof(s.kind_miss));
    assert(fnvs_size("pa") == sizeof(s.acc));
    assert(fnvs_size("pa") % (2 * sizeof(uint32_t)) == 0);
    ear_save_t r;
    memset(&r, 0xFF, sizeof(r));   // no leftover state may mask a miss
    ear_store_load(&r);
    assert(r.xp == s.xp);
    assert(r.ilvl == 5 && r.clvl == 4 && r.slvl == 3);
    assert(r.dlvl == 2 && r.rlvl == 3 && r.vlvl == 2);
    assert(r.sclvl == 2 && r.cdlvl == 3);
    assert(r.vol == 33);
    assert(r.answered == 456 && r.sing_pass == 78 && r.duets == 9);
    assert(r.melodies == 10 && r.best_combo == 12 && r.treats == 4);
    for (unsigned k = 0; k < (unsigned)EAR_KIND_COUNT; k++) {
        assert(r.kind_miss[k] == s.kind_miss[k]);
    }
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(r.acc[m][0] == s.acc[m][0] && r.acc[m][1] == s.acc[m][1]);
    }

    // Level clamping on load: out-of-range NVS values fold into 1..max.
    fnvs_reset();
    fnvs_put_u8("scl", 0);   fnvs_put_u8("cdl", 0);
    fnvs_put_u8("ilvl", 0);  fnvs_put_u8("clvl", 99);
    fnvs_put_u8("vol", 101);   // > 100 keeps the default
    ear_store_load(&g.s);
    assert(g.s.sclvl == 1 && g.s.cdlvl == 1);
    assert(g.s.ilvl == 1 && g.s.clvl == 5);
    assert(g.s.vol == 80);
    fnvs_reset();
    fnvs_put_u8("scl", 200);  fnvs_put_u8("cdl", 9);
    ear_store_load(&g.s);
    assert(g.s.sclvl == 3 && g.s.cdlvl == 3);

    // km blob LONGER than this build's table: the read length must be
    // clamped to the array. A real NVS refuses a too-small buffer outright
    // (nothing written), so the table stays at its zeroed default and no
    // byte lands outside kind_miss.
    fnvs_reset();
    uint8_t km_big[sizeof(uint32_t) * ((unsigned)EAR_KIND_COUNT + 2u)];
    memset(km_big, 0xEE, sizeof(km_big));
    fnvs_put_blob("km", km_big, sizeof(km_big));
    guard_arm(&g);
    ear_store_load(&g.s);
    assert(guard_ok(&g));
    for (unsigned k = 0; k < (unsigned)EAR_KIND_COUNT; k++) {
        assert(g.s.kind_miss[k] == 0);
    }
    assert(g.s.sclvl == 1 && g.s.cdlvl == 1);

    // pa: an empty blob and a half-row blob (not a whole [answered, correct]
    // pair count) both read as "nothing answered".
    fnvs_reset();
    fnvs_put_blob("pa", "", 0);
    ear_store_load(&g.s);
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);
    }
    uint8_t pa_half[12];
    memset(pa_half, 0xFF, sizeof(pa_half));
    fnvs_reset();
    fnvs_put_blob("pa", pa_half, sizeof(pa_half));
    ear_store_load(&g.s);
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);
    }

    // pa: one full row (8 bytes) loads as the prefix; the rest stays zero.
    fnvs_reset();
    static const uint32_t pa_row[2] = {120, 100};
    fnvs_put_blob("pa", pa_row, sizeof(pa_row));
    ear_store_load(&g.s);
    assert(g.s.acc[0][0] == 120 && g.s.acc[0][1] == 100);
    for (unsigned m = 1; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);
    }

    // pa: a short multi-row blob fills the leading rows, zero-fills the last.
    fnvs_reset();
    uint32_t pa_short[((unsigned)EAR_MODE_COUNT - 1u) * 2u];
    for (unsigned i = 0; i < (unsigned)EAR_MODE_COUNT - 1u; i++) {
        pa_short[2 * i] = 100u + 2u * i;
        pa_short[2 * i + 1] = 90u + 2u * i;
    }
    fnvs_put_blob("pa", pa_short, sizeof(pa_short));
    ear_store_load(&g.s);
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT - 1u; m++) {
        assert(g.s.acc[m][0] == 100u + 2u * m);
        assert(g.s.acc[m][1] == 90u + 2u * m);
    }
    assert(g.s.acc[EAR_MODE_COUNT - 1][0] == 0);
    assert(g.s.acc[EAR_MODE_COUNT - 1][1] == 0);

    // pa longer than the array: clamped read is refused by a real NVS, so
    // accuracy stays zeroed and nothing leaks past acc (canary check).
    fnvs_reset();
    uint8_t pa_big[sizeof(g.s.acc) + 8u];
    memset(pa_big, 0x77, sizeof(pa_big));
    fnvs_put_blob("pa", pa_big, sizeof(pa_big));
    guard_arm(&g);
    ear_store_load(&g.s);
    assert(guard_ok(&g));
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);
    }

    // v2.2 stores five rows (INTERVAL/CHORD/SING/SCALE/CADENCE). A build
    // with all five reads them back; a build with fewer modes gets the
    // clamped-read refusal (all zeros) until its enum grows.
    fnvs_reset();
    static const uint32_t pa5[5][2] = {
        {120, 100}, {60, 30}, {0, 0}, {0, 0}, {20, 16},
    };
    fnvs_put_blob("pa", pa5, sizeof(pa5));
    ear_store_load(&g.s);
    if (EAR_MODE_COUNT >= 5) {
        for (unsigned m = 0; m < 5u; m++) {
            assert(g.s.acc[m][0] == pa5[m][0]);
            assert(g.s.acc[m][1] == pa5[m][1]);
        }
    } else {
        for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
            assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);
        }
    }

    // Failure injection: a failing blob/u8 read keeps that field at its
    // default without disturbing the rest of the load.
    fnvs_reset();
    fnvs_put_u32("xp", 999);
    fnvs_put_u8("ilvl", 4);
    uint32_t km_seed[KM_V21_ENTRIES] = {0};
    km_seed[EAR_KIND_MIN3] = 5;
    fnvs_put_blob("km", km_seed, sizeof(km_seed));
    assert(fnvs_fail_next_get("km"));
    ear_store_load(&g.s);
    assert(g.s.xp == 999 && g.s.ilvl == 4);
    for (unsigned k = 0; k < (unsigned)EAR_KIND_COUNT; k++) {
        assert(g.s.kind_miss[k] == 0);
    }
    fnvs_reset();
    fnvs_put_u32("xp", 42);
    fnvs_put_blob("pa", pa_row, sizeof(pa_row));
    assert(fnvs_fail_next_get("pa"));
    ear_store_load(&g.s);
    assert(g.s.xp == 42);
    for (unsigned m = 0; m < (unsigned)EAR_MODE_COUNT; m++) {
        assert(g.s.acc[m][0] == 0 && g.s.acc[m][1] == 0);
    }

    printf("store: defaults + v2.1 migration + round-trip + clamps + blob tolerance ok\n");
    return 0;
}
