// test_cheer_cards.c - host tests for the CHEER praise library + bag.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cheer_cards.h"

static int seen_all_once(void) {
    cheer_bag_t bag;
    uint8_t seen[CHEER_BAG_MAX] = { 0 };
    cheer_bag_init(&bag, 12345u, (uint8_t)CHEER_CARD_COUNT);
    for (size_t i = 0; i < CHEER_CARD_COUNT; i++) {
        int c = cheer_bag_draw(&bag);
        if (c < 0 || c >= (int)CHEER_CARD_COUNT) return 0;
        if (seen[c]) return 0;          // duplicate within one bag
        seen[c] = 1;
    }
    for (size_t i = 0; i < CHEER_CARD_COUNT; i++) {
        if (!seen[i]) return 0;         // missing card
    }
    return 1;
}

static int no_repeat_across_reshuffle(void) {
    for (uint32_t seed = 1; seed <= 64; seed++) {
        cheer_bag_t bag;
        cheer_bag_init(&bag, seed, (uint8_t)CHEER_CARD_COUNT);
        int last = -1;
        for (size_t i = 0; i < CHEER_CARD_COUNT * 3; i++) {   // 3 bags
            int c = cheer_bag_draw(&bag);
            if (c == last) return 0;    // immediate repeat across boundary
            last = c;
        }
    }
    return 1;
}

static int stages_ok(void) {
    struct { uint32_t n; int want; } cases[] = {
        { 0, 0 }, { 9, 0 }, { 10, 1 }, { 29, 1 }, { 30, 2 }, { 79, 2 },
        { 80, 3 }, { 159, 3 }, { 160, 4 }, { 319, 4 }, { 320, 5 },
        { 100000, 5 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (cheer_stage_of(cases[i].n) != cases[i].want) return 0;
    }
    if (cheer_stage_floor(1) != 10 || cheer_stage_floor(5) != 320 ||
        cheer_stage_floor(0) != 0) return 0;
    return 1;
}

// WCAG relative luminance / contrast of an 0xRRGGBB color on `bg`.
static double chan_lum(unsigned v) {
    double c = (double)v / 255.0;
    return c <= 0.03928 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double contrast_on_paper(uint32_t rgb) {
    double fg = 0.2126 * chan_lum((rgb >> 16) & 0xFF) +
                0.7152 * chan_lum((rgb >> 8) & 0xFF) +
                0.0722 * chan_lum(rgb & 0xFF);
    double bg = 0.2126 * chan_lum((CHEER_CARD_PAPER >> 16) & 0xFF) +
                0.7152 * chan_lum((CHEER_CARD_PAPER >> 8) & 0xFF) +
                0.0722 * chan_lum(CHEER_CARD_PAPER & 0xFF);
    if (fg < bg) return (bg + 0.05) / (fg + 0.05);
    return (fg + 0.05) / (bg + 0.05);
}

static int chips_ok(void) {
    for (int g = 0; g < CHEER_GRP_COUNT; g++) {
        const char *chip = cheer_grp_chip(g);
        size_t len = strlen(chip);
        if (len == 0 || len > 5) return 0;      // short ASCII chip labels
        for (const char *p = chip; *p; p++) {
            if ((unsigned char)*p < 32 || (unsigned char)*p > 126) return 0;
        }
        if (contrast_on_paper(cheer_grp_color(g)) < 5.0) return 0;
        for (int h = 0; h < g; h++) {
            if (strcmp(chip, cheer_grp_chip(h)) == 0) return 0;   // unique
        }
    }
    return 1;
}

static int library_ok(void) {
    if (CHEER_CARD_COUNT < 60 || CHEER_CARD_COUNT > CHEER_BAG_MAX) return 0;
    if (CHEER_BAG_MAX > 255 || CHEER_CARD_COUNT > 255) return 0;   // u8 math
    uint8_t per_grp[CHEER_GRP_COUNT] = { 0 };
    for (size_t i = 0; i < CHEER_CARD_COUNT; i++) {
        const cheer_card_t *c = &CHEER_CARDS[i];
        if (!c->text || !c->text[0]) return 0;
        if (strlen(c->text) >= CHEER_TEXT_MAX) return 0;
        if (c->grp >= CHEER_GRP_COUNT) return 0;
        if (strchr(c->text, '\n')) {
            size_t line = 0;
            for (const char *p = c->text; ; p++) {
                if (*p == '\n' || *p == '\0') {
                    if (line > CHEER_TEXT_COLS * 3) return 0;   // CJK glyph = 3 bytes
                    if (*p == '\0') break;
                    line = 0;
                } else {
                    line++;
                }
            }
        }
        per_grp[c->grp]++;
    }
    for (int g = 0; g < CHEER_GRP_COUNT; g++) {
        if (per_grp[g] < 15) return 0;  // every group well stocked
    }
    return 1;
}

// Line balance over the whole library (v1.4), modeled on LVGL's wrap:
// the 186 px label fits 6 CJK glyphs at 28 px; LVGL breaks between any two
// CJK characters and has no kinsoku rule, so a text without explicit
// breaks must survive that simulation: no wrapped line may open with
// closing punctuation, at most 3 lines, last line at least 3 glyphs.
// Explicit breaks put 3..6 glyphs on every line (at most 3 lines, same
// punctuation rule), and no text exceeds 18 glyphs in total.
static const uint32_t BAD_LEAD[] = {
    0xFF0C,   // ，
    0x3002,   // 。
    0x3001,   // 、
    0x300D,   // 」
    0x300F,   // 』
    0xFF09,   // ）
    0xFF01,   // ！
    0xFF1F,   // ？
    0xFF1A,   // ：
    0xFF1B,   // ；
    0x2026,   // …
    0x2014,   // —
};

// Decode one UTF-8 glyph (cards hold 3-byte CJK plus plain ASCII) and
// advance *p past it.
static uint32_t next_glyph(const char **p) {
    const unsigned char *q = (const unsigned char *)*p;
    uint32_t cp;
    int len;
    if (*q < 0x80) {
        cp = *q;
        len = 1;
    } else if ((*q & 0xE0) == 0xC0) {
        cp = *q & 0x1Fu;
        len = 2;
    } else if ((*q & 0xF0) == 0xE0) {
        cp = *q & 0x0Fu;
        len = 3;
    } else {
        cp = *q & 0x07u;
        len = 4;
    }
    for (int i = 1; i < len; i++) cp = (cp << 6) | (q[i] & 0x3Fu);
    *p += len;
    return cp;
}

static int is_bad_lead(uint32_t cp) {
    for (size_t i = 0; i < sizeof(BAD_LEAD) / sizeof(BAD_LEAD[0]); i++) {
        if (cp == BAD_LEAD[i]) return 1;
    }
    return 0;
}

static int line_ok(size_t glyphs) {
    return glyphs >= 3 && glyphs <= CHEER_TEXT_COLS;
}

static int lines_balanced(void) {
    for (size_t i = 0; i < CHEER_CARD_COUNT; i++) {
        const char *t = CHEER_CARDS[i].text;
        size_t total = 0;
        for (const char *p = t; *p;) {
            (void)next_glyph(&p);
            total++;
        }
        if (total > 3 * CHEER_TEXT_COLS) return 0;   // (c) fits 3 lines
        if (strchr(t, '\n')) {
            // (b) explicit breaks
            int lines = 0;
            const char *p = t;
            while (*p) {
                const char *line = p;
                size_t glyphs = 0;
                while (*p && *p != '\n') {
                    (void)next_glyph(&p);
                    glyphs++;
                }
                lines++;
                if (lines > 3) return 0;
                if (!line_ok(glyphs)) return 0;
                if (line != t) {
                    const char *q = line;
                    if (is_bad_lead(next_glyph(&q))) return 0;
                }
                if (*p) p++;
            }
        } else {
            // (a) auto-wrap simulation at 6 glyphs per line
            size_t lines =
                (total + CHEER_TEXT_COLS - 1) / CHEER_TEXT_COLS;
            if (lines > 3) return 0;
            if (lines > 1 &&
                total - (lines - 1) * CHEER_TEXT_COLS < 3) return 0;
            for (size_t k = 1; k < lines; k++) {
                const char *p = t;
                for (size_t g = 0; g < k * CHEER_TEXT_COLS; g++) {
                    (void)next_glyph(&p);
                }
                if (is_bad_lead(next_glyph(&p))) return 0;
            }
        }
    }
    return 1;
}

static int groups_and_extents_ok(void) {
    if (CHEER_GRP_COUNT != 9) return 0;
    uint8_t per_grp[CHEER_GRP_COUNT] = { 0 };
    for (size_t i = 0; i < CHEER_CARD_COUNT; i++) per_grp[CHEER_CARDS[i].grp]++;
    int prev_end = -1, total = 0;
    for (int g = 0; g < CHEER_GRP_COUNT; g++) {
        int start = -1, cnt = -1;
        cheer_grp_extent(g, &start, &cnt);
        if (cnt != per_grp[g] || cnt < 15) return 0;
        if (start != prev_end + 1) return 0;   // contiguous & ordered
        prev_end = start + cnt - 1;
        total += cnt;
    }
    return total == (int)CHEER_CARD_COUNT;
}

// v1.4 pins the v1.3 layout: favorites store absolute card indices, so the
// first six groups must keep their exact start/count (31/31/31/31/20/20).
static int legacy_extents_ok(void) {
    static const int want_start[6] = { 0, 31, 62, 93, 124, 144 };
    static const int want_cnt[6] = { 31, 31, 31, 31, 20, 20 };
    for (int g = 0; g < 6; g++) {
        int start = -1, cnt = -1;
        cheer_grp_extent(g, &start, &cnt);
        if (start != want_start[g] || cnt != want_cnt[g]) return 0;
    }
    return 1;
}

static int scene_bag_ok(void) {
    for (int g = 0; g < CHEER_GRP_COUNT; g++) {
        int start = 0, cnt = 0;
        cheer_grp_extent(g, &start, &cnt);
        cheer_bag_t bag;
        cheer_bag_init_window(&bag, 77u + (uint32_t)g, (uint8_t)start,
                              (uint8_t)cnt);
        uint8_t seen[CHEER_BAG_MAX] = { 0 };
        int last = -1;
        for (int i = 0; i < cnt * 2; i++) {   // a full bag + a reshuffle
            int c = cheer_bag_draw(&bag);
            if (c < start || c >= start + cnt) return 0;   // stays in scene
            if (i < cnt) {
                if (seen[c - start]) return 0;
                seen[c - start] = 1;
            }
            if (c == last) return 0;   // no immediate repeat, any boundary
            last = c;
        }
    }
    return 1;
}

static int rng_never_sticks(void) {
    uint32_t s = 0;
    for (int i = 0; i < 100; i++) {
        uint32_t v = cheer_rng_next(&s);
        if (v == 0 && s == 0 && i < 99) return 0;
    }
    return 1;
}

int main(void) {
    assert(library_ok());
    assert(chips_ok());
    assert(lines_balanced());
    assert(seen_all_once());
    assert(no_repeat_across_reshuffle());
    assert(stages_ok());
    assert(groups_and_extents_ok());
    assert(legacy_extents_ok());
    assert(scene_bag_ok());
    assert(rng_never_sticks());
    printf("cheer cards: library/bag/stages/scenes/chips/balance/rng ok"
           " (%zu cards)\n", CHEER_CARD_COUNT);
    return 0;
}
