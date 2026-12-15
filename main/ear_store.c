// ear_store.c - NVS persistence. All failures degrade to defaults/log only.
#include "ear_store.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <string.h>

static const char *NS = "earbuddy";

// Clamp helper for loaded values (NVS could hold stale/foreign data).
// Quiz levels (INTERVAL/CHORD) reach 5 (v1.9); pitch-flow modes stay 1..3.
static uint8_t clamp_lvl(uint8_t v, uint8_t max) {
    return v < 1 ? 1 : (v > max ? max : v);
}

void ear_store_load(ear_save_t *out) {
    out->xp = 0;
    out->ilvl = out->clvl = out->slvl = 1;
    out->dlvl = 1;
    out->rlvl = 1;
    out->vlvl = 1;
    out->vol = 80;
    out->answered = 0;
    out->sing_pass = 0;
    out->duets = 0;
    out->best_combo = 0;
    out->melodies = 0;
    out->treats = 0;
    out->sclvl = 1;
    out->cdlvl = 1;
    memset(out->kind_miss, 0, sizeof(out->kind_miss));
    memset(out->acc, 0, sizeof(out->acc));
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;   // first boot or partition issue: fresh pet
    }
    uint32_t xp = 0;
    uint32_t cnt = 0;
    uint8_t v = 0;
    if (nvs_get_u32(h, "xp", &xp) == ESP_OK) out->xp = xp;
    if (nvs_get_u8(h, "ilvl", &v) == ESP_OK) out->ilvl = clamp_lvl(v, 5);
    if (nvs_get_u8(h, "clvl", &v) == ESP_OK) out->clvl = clamp_lvl(v, 5);
    if (nvs_get_u8(h, "slvl", &v) == ESP_OK) out->slvl = clamp_lvl(v, 3);
    if (nvs_get_u8(h, "dl", &v) == ESP_OK) out->dlvl = clamp_lvl(v, 3);
    if (nvs_get_u8(h, "rl", &v) == ESP_OK) out->rlvl = clamp_lvl(v, 3);
    if (nvs_get_u8(h, "vl", &v) == ESP_OK) out->vlvl = clamp_lvl(v, 3);
    if (nvs_get_u8(h, "scl", &v) == ESP_OK) out->sclvl = clamp_lvl(v, 3);
    if (nvs_get_u8(h, "cdl", &v) == ESP_OK) out->cdlvl = clamp_lvl(v, 3);
    if (nvs_get_u8(h, "vol", &v) == ESP_OK && v <= 100) out->vol = v;
    if (nvs_get_u32(h, "ans", &cnt) == ESP_OK) out->answered = cnt;
    if (nvs_get_u32(h, "sng", &cnt) == ESP_OK) out->sing_pass = cnt;
    if (nvs_get_u32(h, "du", &cnt) == ESP_OK) out->duets = cnt;
    if (nvs_get_u32(h, "mel", &cnt) == ESP_OK) out->melodies = cnt;
    if (nvs_get_u8(h, "cmb", &v) == ESP_OK) out->best_combo = v;
    if (nvs_get_u32(h, "tr", &cnt) == ESP_OK) {
        out->treats = cnt > EAR_PET_TREATS_MAX ? EAR_PET_TREATS_MAX : cnt;
    }
    size_t blob = 0;
    if (nvs_get_blob(h, "km", NULL, &blob) == ESP_OK) {
        if (blob >= sizeof(out->kind_miss)) {
            // v2.2 grows the table to 28 kinds: a stored blob can be LONGER
            // than this build's array, so the read length must be clamped.
            size_t n = sizeof(out->kind_miss);
            nvs_get_blob(h, "km", out->kind_miss, &n);
        } else if (blob > 0 && blob % sizeof(uint32_t) == 0) {
            // v1.8 blob had 12 kinds; v1.9 grows the table to 18. Take the
            // legacy prefix (kind indices are append-stable) and zero the rest.
            uint32_t tmp[EAR_KIND_COUNT] = {0};
            if (nvs_get_blob(h, "km", tmp, &blob) == ESP_OK) {
                memcpy(out->kind_miss, tmp, blob);
            }
        }
    }
    size_t pa = 0;
    if (nvs_get_blob(h, "pa", NULL, &pa) == ESP_OK && pa > 0 &&
        pa % (2 * sizeof(uint32_t)) == 0) {
        // Accuracy rows: [mode][answered, correct]. Missing / empty / not a
        // whole row count stays zeroed; a short blob loads as a prefix; a
        // longer one (future modes) is clamped to this build's array.
        size_t n = pa < sizeof(out->acc) ? pa : sizeof(out->acc);
        if (nvs_get_blob(h, "pa", out->acc, &n) != ESP_OK) {
            memset(out->acc, 0, sizeof(out->acc));
        }
    }
    nvs_close(h);
}

void ear_store_save(const ear_save_t *s) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, "xp", s->xp);
    nvs_set_u8(h, "ilvl", s->ilvl);
    nvs_set_u8(h, "clvl", s->clvl);
    nvs_set_u8(h, "slvl", s->slvl);
    nvs_set_u8(h, "dl", s->dlvl);
    nvs_set_u8(h, "rl", s->rlvl);
    nvs_set_u8(h, "vl", s->vlvl);
    nvs_set_u8(h, "vol", s->vol);
    nvs_set_u32(h, "ans", s->answered);
    nvs_set_u32(h, "sng", s->sing_pass);
    nvs_set_u32(h, "du", s->duets);
    nvs_set_u32(h, "mel", s->melodies);
    nvs_set_u8(h, "cmb", s->best_combo);
    nvs_set_u32(h, "tr", s->treats);
    nvs_set_u8(h, "scl", s->sclvl);
    nvs_set_u8(h, "cdl", s->cdlvl);
    nvs_set_blob(h, "km", s->kind_miss, sizeof(s->kind_miss));
    nvs_set_blob(h, "pa", s->acc, sizeof(s->acc));
    nvs_commit(h);
    nvs_close(h);
}
