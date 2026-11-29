#include "slang_core.h"

#include <stdio.h>
#include <string.h>

#include "slang_ui_text.h"

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

static void test_catalog(void) {
    expect(slang_count() == 275u, "curated catalog size");
    expect(slang_count() <= SLANG_MATCH_MAX, "the catalog fits one match list");
    for (uint16_t i = 0; i < slang_count(); ++i) {
        const slang_entry_t *entry = slang_at(i);
        expect(entry && entry->title[0] && entry->pinyin[0] && entry->gloss[0] && entry->short_gloss[0], "complete entry");
        expect(entry->pinyin[0] >= 'a' && entry->pinyin[0] <= 'z', "lowercase initial");
        expect(entry->cat < SLANG_CAT_COUNT, "every entry names a valid category");
    }
    expect(slang_at(slang_count()) == NULL, "reject out of range");
}

static int utf8_len(const char *s) {
    int n = 0;
    for (; *s; ++s) {
        if (((unsigned char)*s & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

/* 布局契约：单行槽/两行槽的像素预算依赖这些字数上限（见 PRD 版式预算与 slang_view.h） */
static void test_field_caps(void) {
    for (uint16_t i = 0; i < slang_count(); ++i) {
        const slang_entry_t *entry = slang_at(i);
        expect(utf8_len(entry->title) <= 8, "title fits one 20px line");
        expect(utf8_len(entry->reading) <= 8, "reading fits the meta line");
        expect(utf8_len(entry->pinyin) <= 8, "pinyin fits the meta line");
        expect(utf8_len(entry->gloss) <= 16, "gloss fits two 16px lines");
        expect(strlen(entry->gloss) >= 3 && strcmp(entry->gloss + strlen(entry->gloss) - 3, "\xE3\x80\x82") == 0, "gloss ends with a full stop");
        expect(utf8_len(entry->short_gloss) <= 6, "short gloss fits one 16px line");
    }
}

/* 条目表按分类成段：分类号只增不减，每段和 slang_by_cat 的结果逐项一致，各段合起来正好是整张表。 */
static void test_categories(void) {
    uint16_t found[SLANG_MATCH_MAX];
    uint32_t total = 0u;
    for (uint16_t i = 0; i + 1u < slang_count(); ++i) {
        expect(slang_at(i)->cat <= slang_at(i + 1u)->cat, "entries are grouped by category");
    }
    for (uint8_t cat = 0u; cat < SLANG_CAT_COUNT; ++cat) {
        const slang_cat_info_t *info = slang_cat_at(cat);
        expect(info && info->name[0] && info->hint[0], "every category has a name and a hint");
        expect(utf8_len(info->name) <= 3 && utf8_len(info->hint) <= 8, "category name and hint fit their slots");
        const uint16_t n = slang_by_cat(cat, found, SLANG_MATCH_MAX);
        expect(n > 0u && n == slang_cat_size(cat), "every category is non-empty and counted once");
        expect(strcmp(slang_cat_name(cat), info->name) == 0, "cat_name matches the category table");
        total += n;
        for (uint16_t k = 0; k < n; ++k) expect(slang_at(found[k])->cat == cat, "by_cat returns only its own entries");
        for (uint16_t k = 0; k + 1u < n; ++k) expect(found[k] < found[k + 1u], "by_cat keeps catalog order");
    }
    expect(total == slang_count(), "the categories partition the catalog");
    expect(slang_cat_at(SLANG_CAT_COUNT) == NULL, "reject an out-of-range category");
    expect(slang_by_cat(SLANG_CAT_COUNT, found, SLANG_MATCH_MAX) == 0u, "by_cat rejects an out-of-range category");
    expect(slang_by_cat(0, NULL, SLANG_MATCH_MAX) == 0u && slang_by_cat(0, found, 0u) == 0u, "by_cat needs a buffer and a capacity");
}

static void test_initials_and_search(void) {
    uint16_t found[SLANG_MATCH_MAX];
    uint16_t count = slang_by_initial('Y', found, SLANG_MATCH_MAX);
    expect(count > 0u && count == slang_initial_size('y') && count == slang_initial_size('Y'), "Y bucket size matches by_initial");
    const slang_entry_t *first = slang_at(found[0]);
    expect(first && first->pinyin[0] == 'y', "Y maps to lowercase");
    expect(slang_by_initial('1', found, SLANG_MATCH_MAX) == 0u && slang_initial_size('1') == 0u, "a digit is not a letter");
    for (uint16_t k = 0; k < count; ++k) expect(slang_at(found[k])->pinyin[0] == 'y', "every Y match starts with y");
    uint16_t seen = 0u;
    for (char c = 'a'; c <= 'z'; ++c) seen = (uint16_t)(seen + slang_initial_size(c));
    expect(seen == slang_count(), "every entry belongs to exactly one initial bucket");

    count = slang_search("yyds", found, SLANG_MATCH_MAX);
    expect(count == 1u && strcmp(slang_at(found[0])->title, "YYDS") == 0, "pinyin lookup");
    count = slang_search("永远", found, SLANG_MATCH_MAX);
    expect(count >= 1u, "Chinese substring");
    expect(slang_search("", found, SLANG_MATCH_MAX) == 0u, "empty query");
    expect(!slang_query_ok("this query is definitely too long"), "query limit");
}

static void test_short_gloss(void) {
    uint16_t shown = 0u;
    for (uint16_t i = 0; i < slang_count(); ++i) {
        const slang_entry_t *entry = slang_at(i);
        const bool differs = strcmp(entry->short_gloss, entry->title) != 0 &&
                             strcmp(entry->short_gloss, entry->reading) != 0;
        expect(slang_short_adds(entry) == differs, "a short gloss adds information iff it differs from title and reading");
        if (differs) ++shown;
    }
    expect(shown > 0u && shown < slang_count(), "some entries carry a short gloss and others repeat the word");
    expect(!slang_short_adds(NULL), "a NULL entry is safe");
}

static const slang_entry_t *by_title(const char *title) {
    for (uint16_t i = 0; i < slang_count(); ++i) {
        if (strcmp(slang_at(i)->title, title) == 0) return slang_at(i);
    }
    return NULL;
}

static int same_ci(const char *a, const char *b) {
    while (*a && *b) {
        const char x = (char)(*a >= 'a' && *a <= 'z' ? *a - 'a' + 'A' : *a);
        const char y = (char)(*b >= 'a' && *b <= 'z' ? *b - 'a' + 'A' : *b);
        if (x != y) return 0;
        ++a;
        ++b;
    }
    return *a == *b;
}

static void test_meta_text(void) {
    char buf[48];
    expect(slang_meta_text(NULL, buf, sizeof buf)[0] == '\0', "a NULL entry yields an empty meta line");
    const slang_entry_t *same = by_title("破防");
    expect(same && strcmp(slang_meta_text(same, buf, sizeof buf), "pf") == 0, "a reading equal to the title shows the pinyin alone");
    const slang_entry_t *abbr = by_title("xswl");
    expect(abbr && strcmp(slang_meta_text(abbr, buf, sizeof buf), "笑死我了") == 0, "a pinyin equal to the title shows the reading alone");
    const slang_entry_t *upper = by_title("YYDS");
    expect(upper && strcmp(slang_meta_text(upper, buf, sizeof buf), "永远的神") == 0, "the title's case does not matter");
    const slang_entry_t *both = by_title("社恐");
    expect(both && strcmp(slang_meta_text(both, buf, sizeof buf), "社交恐惧 · sk") == 0, "otherwise the reading and the pinyin are joined");
    expect(slang_meta_text(both, NULL, 0u)[0] == '\0', "a missing buffer yields an empty string");
    const slang_entry_t exact = {"PUA", "PUA", "pua", "s", "g。", SLANG_CAT_WORK};
    expect(strcmp(slang_meta_text(&exact, buf, sizeof buf), "pua") == 0, "an exact reading match wins over the case-insensitive one");
    const slang_entry_t whole = {"AB", "读法", "ab", "s", "g。", SLANG_CAT_ABBR};
    expect(strcmp(slang_meta_text(&whole, buf, sizeof buf), "读法") == 0, "a pinyin equal to the title apart from case shows the reading");
    const slang_entry_t part = {"ABC", "读法", "ab", "s", "g。", SLANG_CAT_ABBR};
    expect(strcmp(slang_meta_text(&part, buf, sizeof buf), "读法 · ab") == 0, "a pinyin that is only part of the title is still joined");
    uint16_t reading_alone = 0u;
    for (uint16_t i = 0; i < slang_count(); ++i) {
        const slang_entry_t *entry = slang_at(i);
        const char *meta = slang_meta_text(entry, buf, sizeof buf);
        char want[48];
        if (strcmp(entry->reading, entry->title) == 0) snprintf(want, sizeof want, "%s", entry->pinyin);
        else if (same_ci(entry->pinyin, entry->title)) snprintf(want, sizeof want, "%s", entry->reading);
        else snprintf(want, sizeof want, "%s%s%s", entry->reading, SLANG_T_SEPARATOR, entry->pinyin);
        expect(strcmp(meta, want) == 0, "the meta line follows the three-case rule for every entry");
        if (strcmp(entry->reading, entry->title) != 0 && same_ci(entry->pinyin, entry->title)) ++reading_alone;
    }
    expect(reading_alone == 13u, "the twelve initialisms and emo show the reading alone");
}

int main(void) {
    test_catalog();
    test_field_caps();
    test_categories();
    test_initials_and_search();
    test_short_gloss();
    test_meta_text();
    if (failures) {
        fprintf(stderr, "%d slang tests failed\n", failures);
        return 1;
    }
    puts("Slang host tests: PASS");
    return 0;
}
