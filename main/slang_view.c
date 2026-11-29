#include "slang_view.h"

#include <string.h>

#include "slang_font_metrics.h"

#define SLANG_VIEW_MARK_CP(cp) cp,
static const uint32_t MARK_CP[] = {
    SLANG_METRICS_MARKS(SLANG_VIEW_MARK_CP)
};
#undef SLANG_VIEW_MARK_CP
#define MARK_COUNT (sizeof(MARK_CP) / sizeof(MARK_CP[0]))

_Static_assert(sizeof(SLANG_ADV_MARKS_16) / sizeof(SLANG_ADV_MARKS_16[0]) == MARK_COUNT,
               "metrics header: 16px mark table must match the mark list");
_Static_assert(sizeof(SLANG_ADV_MARKS_20) / sizeof(SLANG_ADV_MARKS_20[0]) == MARK_COUNT,
               "metrics header: 20px mark table must match the mark list");

static uint32_t next_code_point(const char *text, size_t *at) {
    const unsigned char *p = (const unsigned char *)text + *at;
    if (p[0] < 0x80u) {
        *at += 1u;
        return p[0];
    }
    if ((p[0] & 0xE0u) == 0xC0u) {
        *at += 2u;
        return ((uint32_t)(p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu);
    }
    *at += 3u;
    return ((uint32_t)(p[0] & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
}

static bool is_closing(uint32_t cp) {
    return cp == 0xFF0Cu /* ， */ || cp == 0x3002u /* 。 */ || cp == 0xFF1Au /* ： */ ||
           cp == 0x3001u /* 、 */ || cp == 0xFF1Bu /* ； */ || cp == 0xFF01u /* ！ */ ||
           cp == 0xFF1Fu /* ？ */ || cp == 0x300Du /* 」 */ || cp == 0xFF09u /* ） */;
}

static bool is_opening(uint32_t cp) {
    return cp == 0xFF08u /* （ */ || cp == 0x300Cu /* 「 */ || cp == 0x300Au /* 《 */ ||
           cp == 0x3010u /* 【 */;
}

uint16_t slang_view_cp(const char *text) {
    uint16_t n = 0u;
    if (!text) return 0u;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if ((*p & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

uint16_t slang_view_char_w(uint32_t code_point, uint16_t em_px) {
    if (code_point >= SLANG_METRICS_ASCII_FIRST &&
        code_point < SLANG_METRICS_ASCII_FIRST + SLANG_METRICS_ASCII_COUNT) {
        const uint16_t *table = em_px >= SLANG_EM_20 ? SLANG_ADV_ASCII_20 : SLANG_ADV_ASCII_16;
        return (uint16_t)(table[code_point - SLANG_METRICS_ASCII_FIRST] / 16u);
    }
    for (size_t i = 0; i < MARK_COUNT; ++i) {
        if (MARK_CP[i] == code_point) {
            const uint16_t adv = em_px >= SLANG_EM_20 ? SLANG_ADV_MARKS_20[i] : SLANG_ADV_MARKS_16[i];
            return (uint16_t)(adv / 16u);
        }
    }
    return em_px;
}

uint16_t slang_view_text_w(const char *text, uint16_t em_px) {
    uint16_t w = 0u;
    if (!text) return 0u;
    size_t at = 0u;
    while (text[at]) {
        w = (uint16_t)(w + slang_view_char_w(next_code_point(text, &at), em_px));
    }
    return w;
}

bool slang_view_bands_ok(void) {
    const int top_ink_bottom = SLANG_TOP_Y + SLANG_INK_H_16;
    const int card_top = SLANG_CARD_Y;
    const int card_in = SLANG_CARD_Y + SLANG_CARD_BORDER;
    const int card_bottom = SLANG_CARD_Y + SLANG_CARD_H;
    const int title_ink_top = card_in + SLANG_TITLE_Y;
    const int title_ink_bottom = title_ink_top + SLANG_INK_H_20;
    const int meta_ink_top = card_in + SLANG_META_Y;
    const int meta_ink_bottom = meta_ink_top + SLANG_INK_H_16;
    const int well_top = card_in + SLANG_WELL_Y;
    const int well_bottom = well_top + SLANG_WELL_H;
    const int gloss_two_bottom = well_top + SLANG_CARD_BORDER + SLANG_GLOSS_Y_TWO + 2 * SLANG_LINE_H_16;
    const int gloss_one_bottom = well_top + SLANG_CARD_BORDER + SLANG_GLOSS_Y_ONE + SLANG_LINE_H_16;
    const int chip_top = card_in + SLANG_CHIP_Y;
    const int chip_bottom = chip_top + SLANG_CHIP_H;
    const int pick_big_bottom = card_in + SLANG_PICK_BIG_Y + SLANG_INK_H_20;
    const int pick_sub_top = card_in + SLANG_PICK_SUB_Y;
    const int pick_sub_bottom = pick_sub_top + SLANG_INK_H_16;
    const int pick_samples_top = card_in + SLANG_PICK_SAMPLES_Y;
    const int pick_samples_bottom = pick_samples_top + SLANG_INK_H_16;
    const int hint1_bottom = SLANG_HINT1_Y + SLANG_INK_H_16;
    const int hint2_bottom = SLANG_HINT2_Y + SLANG_INK_H_16;
    const int card_inner_w = SLANG_CARD_W - 2 * SLANG_CARD_BORDER;
    const int well_inner_w = SLANG_WELL_W - 2 * SLANG_CARD_BORDER;

    return SLANG_TOP_Y >= 0 && card_top - top_ink_bottom >= SLANG_LINE_GAP &&
           meta_ink_top - title_ink_bottom >= SLANG_LINE_GAP &&
           well_top - meta_ink_bottom >= SLANG_LINE_GAP &&
           gloss_two_bottom <= well_bottom - SLANG_CARD_BORDER &&
           gloss_one_bottom <= well_bottom - SLANG_CARD_BORDER &&
           chip_top - well_bottom >= SLANG_LINE_GAP &&
           chip_bottom <= card_bottom - SLANG_CARD_BORDER &&
           pick_sub_top - pick_big_bottom >= SLANG_LINE_GAP &&
           pick_samples_top - pick_sub_bottom >= SLANG_LINE_GAP &&
           pick_samples_bottom <= card_bottom - SLANG_CARD_BORDER &&
           SLANG_HINT1_Y - card_bottom >= SLANG_LINE_GAP &&
           SLANG_HINT2_Y - hint1_bottom >= SLANG_LINE_GAP &&
           hint2_bottom <= SLANG_SCREEN_H &&
           SLANG_PAD_X + SLANG_TEXT_W <= card_inner_w &&
           SLANG_PAD_X + SLANG_ROW_W <= card_inner_w &&
           SLANG_WELL_X + SLANG_WELL_W <= card_inner_w &&
           SLANG_WELL_PAD_X + SLANG_GLOSS_W <= well_inner_w &&
           SLANG_TOP_LEFT_X + SLANG_TOP_LEFT_W <= SLANG_TOP_RIGHT_EDGE - SLANG_BATTERY_INK_W &&
           SLANG_HINT_X + SLANG_HINT1_W <= SLANG_SCREEN_W - SLANG_TOP_LEFT_X &&
           SLANG_HINT_X + SLANG_HINT2_W <= SLANG_SCREEN_W - SLANG_TOP_LEFT_X &&
           SLANG_CARD_X + SLANG_CARD_W <= SLANG_SCREEN_W;
}

uint8_t slang_view_wrap(const char *text, uint16_t max_w, char *out, size_t cap) {
    if (!out || cap < 1u) return 0u;
    out[0] = '\0';
    if (!text) return 0u;
    const size_t len = strlen(text);
    if (len + 1u > cap) return 0u;

    size_t at[SLANG_WRAP_MAX_CP + 1u];
    uint32_t cps[SLANG_WRAP_MAX_CP];
    uint16_t width[SLANG_WRAP_MAX_CP];
    size_t i = 0u;
    uint16_t n = 0u;
    while (i < len && n < SLANG_WRAP_MAX_CP) {
        at[n] = i;
        cps[n] = next_code_point(text, &i);
        width[n] = slang_view_char_w(cps[n], SLANG_EM_16);
        ++n;
    }
    if (i < len) {
        memcpy(out, text, len + 1u);
        return 0u;
    }
    at[n] = len;

    uint32_t total = 0u;
    for (uint16_t k = 0u; k < n; ++k) total += width[k];
    if (total <= max_w) {
        memcpy(out, text, len + 1u);
        return 0u;
    }

    int best = -1;
    bool best_natural = false;
    uint32_t best_diff = 0u;
    uint32_t before = 0u;
    for (uint16_t k = 1u; k < n; ++k) {
        before += width[k - 1u];
        const uint32_t after = total - before;
        if (before > max_w || after > max_w) continue;
        if (is_closing(cps[k]) || is_opening(cps[k - 1u])) continue;
        const bool natural = is_closing(cps[k - 1u]);
        const uint32_t diff = before > after ? before - after : after - before;
        if (best < 0 || (natural && !best_natural) || (natural == best_natural && diff <= best_diff)) {
            best = k;
            best_natural = natural;
            best_diff = diff;
        }
    }
    if (best < 0 || len + 2u > cap) {
        memcpy(out, text, len + 1u);
        return 0u;
    }
    memcpy(out, text, at[best]);
    out[at[best]] = '\n';
    memcpy(out + at[best] + 1u, text + at[best], len - at[best] + 1u);
    return 1u;
}
