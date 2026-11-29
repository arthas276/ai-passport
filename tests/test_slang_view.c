#include "slang_core.h"
#include "slang_nav.h"
#include "slang_ui_text.h"
#include "slang_view.h"

#include <stdio.h>
#include <string.h>

#define W16(s) slang_view_text_w((s), SLANG_EM_16)
#define W20(s) slang_view_text_w((s), SLANG_EM_20)

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

static const char *const CLOSING[] = {"，", "。", "：", "、", "；", "！", "？", "」", "）"};
static const char *const OPENING[] = {"（", "「", "《", "【"};
#define CLOSING_COUNT (sizeof CLOSING / sizeof CLOSING[0])
#define OPENING_COUNT (sizeof OPENING / sizeof OPENING[0])

static bool starts_with(const char *text, const char *const *marks, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (strncmp(text, marks[i], strlen(marks[i])) == 0) return true;
    }
    return false;
}

static bool ends_with(const char *text, const char *const *marks, size_t count) {
    const size_t len = strlen(text);
    for (size_t i = 0; i < count; ++i) {
        const size_t mark = strlen(marks[i]);
        if (len >= mark && strncmp(text + len - mark, marks[i], mark) == 0) return true;
    }
    return false;
}

/* 字宽来自字体生成的步宽表：汉字整字宽，ASCII 查表，整串宽度是逐码点之和。 */
static void test_widths(void) {
    expect(slang_view_cp("中文a") == 3u && slang_view_cp(NULL) == 0u && slang_view_cp("") == 0u, "code point count");
    expect(W16("") == 0u && W16(NULL) == 0u, "empty strings have no width");
    expect(slang_view_char_w(0x4E2Du, SLANG_EM_16) == SLANG_EM_16 && slang_view_char_w(0x4E2Du, SLANG_EM_20) == SLANG_EM_20,
           "a CJK character advances one em");
    const char *mixed = "梗词典 · 275/275";
    uint16_t sum = 0u;
    size_t at = 0u;
    while (mixed[at]) {
        const unsigned char *p = (const unsigned char *)mixed + at;
        uint32_t cp = p[0];
        size_t step = 1u;
        if ((*p & 0xE0u) == 0xC0u) {
            cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu);
            step = 2u;
        } else if ((*p & 0xF0u) == 0xE0u) {
            cp = ((uint32_t)(p[0] & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
            step = 3u;
        }
        sum = (uint16_t)(sum + slang_view_char_w(cp, SLANG_EM_16));
        at += step;
    }
    expect(W16(mixed) == sum, "text width is the sum of its code point widths");
    expect(W16("275/275") == 66u, "the page position is 66px wide in this font");
    expect(slang_view_char_w('0', SLANG_EM_16) == slang_view_char_w('9', SLANG_EM_16), "digits share one width");
    expect(W16("·") < SLANG_EM_16, "the middle dot is narrower than a CJK character");
}

static void test_bands(void) {
    expect(slang_view_bands_ok(), "every text band stays on screen with at least the minimum gap");
}

/* 折行：短句原样；放不下的在字符边界断、标点后优先、两行等长、行首不留收尾标点。 */
static void test_wrap_rules(void) {
    char out[80];
    char tiny[2];
    expect(slang_view_wrap("短句。", SLANG_GLOSS_W, out, sizeof out) == 0u && strcmp(out, "短句。") == 0, "short text is copied unchanged");
    expect(slang_view_wrap("短句。", SLANG_GLOSS_W, NULL, 0u) == 0u, "a NULL output is safe");
    expect(slang_view_wrap(NULL, SLANG_GLOSS_W, out, sizeof out) == 0u && out[0] == '\0', "NULL text yields an empty string");
    expect(slang_view_wrap("短句。", SLANG_GLOSS_W, tiny, sizeof tiny) == 0u && tiny[0] == '\0', "a buffer that is too small yields an empty string");

    expect(slang_view_wrap("一二三四五六七八九十一二三四五", SLANG_GLOSS_W, out, sizeof out) == 1u, "a long line is folded");
    expect(strcmp(out, "一二三四五六七八\n九十一二三四五") == 0, "a line without punctuation folds near the middle");

    expect(slang_view_wrap("一二三四五六七八九，零一二三四五。", SLANG_GLOSS_W, out, sizeof out) == 1u, "a marked line is folded");
    expect(strcmp(out, "一二三四五六七八九，\n零一二三四五。") == 0, "a fold prefers the position after a comma");

    expect(slang_view_wrap("一二三四五六七八九十零一。", SLANG_GLOSS_W, out, sizeof out) == 1u, "a line one unit too wide is folded");
    expect(strstr(out, "\n。") == NULL, "a full stop never starts the second line");

    expect(slang_view_wrap("一二三四五六七八九）。零一二三四五。", SLANG_GLOSS_W, out, sizeof out) == 1u, "text with doubled punctuation is folded");
    expect(strcmp(out, "一二三四五六七八九）。\n零一二三四五。") == 0, "a fold skips a break that would leave a full stop at the start of the second line");

    expect(slang_view_wrap("（（（（（（（（（（（（（（（", SLANG_GLOSS_W, out, sizeof out) == 0u, "text with no legal fold point is copied unchanged");
}

static void test_every_entry_fits(void) {
    char out[80];
    uint16_t folded = 0u;
    for (uint16_t i = 0; i < slang_count(); ++i) {
        const slang_entry_t *entry = slang_at(i);
        expect(W20(entry->title) <= SLANG_TEXT_W, "title fits one 20px line");

        char meta[48];
        expect(W16(slang_meta_text(entry, meta, sizeof meta)) <= SLANG_TEXT_W, "the meta line fits");

        const uint16_t chip = (uint16_t)(2 * SLANG_CHIP_PAD + W16(slang_cat_name(entry->cat)));
        uint16_t row = chip;
        if (slang_short_adds(entry)) row = (uint16_t)(row + SLANG_ROW_GAP + W16(entry->short_gloss));
        expect(row <= SLANG_ROW_W, "the tag row fits");

        const uint8_t breaks = slang_view_wrap(entry->gloss, SLANG_GLOSS_W, out, sizeof out);
        expect(breaks == (W16(entry->gloss) > SLANG_GLOSS_W ? 1u : 0u), "a gloss folds exactly when it is too wide");
        const char *second = strchr(out, '\n');
        if (second) {
            char first[80];
            const size_t first_len = (size_t)(second - out);
            memcpy(first, out, first_len);
            first[first_len] = '\0';
            expect(!starts_with(second + 1, CLOSING, CLOSING_COUNT), "the second gloss line never starts with closing punctuation");
            expect(!ends_with(first, OPENING, OPENING_COUNT), "the first gloss line never ends with opening punctuation");
            expect(W16(first) <= SLANG_GLOSS_W && W16(second + 1) <= SLANG_GLOSS_W, "each folded line fits the gloss width");
            folded = (uint16_t)(folded + 1u);
        } else {
            expect(W16(out) <= SLANG_GLOSS_W, "an unfolded gloss fits one line");
        }
    }
    expect(folded > 0u, "some glosses need two lines");
}

static void test_ui_text_fits(void) {
    const uint16_t sep = W16(SLANG_T_SEPARATOR);
    const uint16_t position = W16("275/275");
    expect(W16(SLANG_T_HINT_BROWSE) <= SLANG_HINT1_W, "the browse hint fits the upper footer row");
    expect(W16(SLANG_T_PICK_LETTER) <= SLANG_HINT1_W && W16(SLANG_T_PICK_CATEGORY) <= SLANG_HINT1_W, "the picker hints fit the upper footer row");
    expect(W16(SLANG_T_HINT_LETTER) <= SLANG_HINT2_W && W16(SLANG_T_HINT_CATEGORY) <= SLANG_HINT2_W &&
           W16(SLANG_T_HINT_JUMP) <= SLANG_HINT2_W && W16(SLANG_T_PICK_BACK) <= SLANG_HINT2_W, "the long-press hints fit the lower footer row");
    expect(W16("100%") <= SLANG_BATTERY_INK_W && W16("100%") <= SLANG_TOP_RIGHT_W, "the battery readout fits its slot");

    uint16_t top = (uint16_t)(W16(SLANG_T_APP) + sep + position);
    expect(top <= SLANG_TOP_LEFT_W, "the app title with the position fits the top bar");
    expect((uint16_t)(W16("W") + sep + position) <= SLANG_TOP_LEFT_W, "an initial with the position fits the top bar");
    for (uint8_t cat = 0u; cat < SLANG_CAT_COUNT; ++cat) {
        const slang_cat_info_t *info = slang_cat_at(cat);
        top = (uint16_t)(W16(info->name) + sep + position);
        expect(top <= SLANG_TOP_LEFT_W, "a category name with the position fits the top bar");
        top = (uint16_t)(W16(info->name) + sep + W16("999") + W16(SLANG_T_UNIT));
        expect(top <= SLANG_TOP_LEFT_W, "a category name with a count fits the top bar");
        expect(W20(info->name) <= SLANG_TEXT_W, "a category name fits the picker headline");
        expect(W16(info->hint) <= SLANG_TEXT_W, "a category hint fits the picker");
    }
    expect((uint16_t)(W16("W") + sep + W16("999") + W16(SLANG_T_UNIT)) <= SLANG_TOP_LEFT_W, "an initial with a count fits the top bar");
    expect(W16(SLANG_T_LETTER_SUB) <= SLANG_TEXT_W, "the letter-page hint fits the picker");
    expect(SLANG_SAMPLE_CP * SLANG_EM_16 <= SLANG_TEXT_W, "the sample line budget fits the picker");
}

int main(void) {
    test_widths();
    test_bands();
    test_wrap_rules();
    test_every_entry_fits();
    test_ui_text_fits();
    if (failures) {
        fprintf(stderr, "%d slang view tests failed\n", failures);
        return 1;
    }
    puts("Slang view tests: PASS");
    return 0;
}
