#include "slang_nav.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

/* 字母顺序里 letter 之后第一个有条目的首字母，z 之后回到 a。 */
static char next_present(char letter) {
    for (int step = 1; step <= 26; ++step) {
        const char candidate = (char)('a' + ((letter - 'a' + step) % 26));
        if (slang_initial_size(candidate) > 0u) return candidate;
    }
    return letter;
}

static uint16_t first_index_with_initial(char letter) {
    for (uint16_t i = 0; i < slang_count(); ++i) {
        if (slang_at(i)->pinyin[0] == letter) return i;
    }
    return slang_count();
}

static uint16_t first_index_with_cat(uint8_t cat) {
    for (uint16_t i = 0; i < slang_count(); ++i) {
        if (slang_at(i)->cat == cat) return i;
    }
    return slang_count();
}

static uint16_t code_points(const char *text) {
    uint16_t n = 0u;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if ((*p & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

static void test_home_and_move(void) {
    slang_nav_t nav;
    slang_nav_home(&nav);
    expect(nav.view == SLANG_VIEW_LIST && nav.filter == SLANG_FILTER_NONE, "home is the list without a filter");
    expect(nav.match_count == slang_count() && nav.selected == 0u, "home lists the whole catalog from the top");
    expect(slang_nav_entry(&nav) == slang_at(0), "home shows the first entry");
    expect(!slang_nav_confirm(&nav) && !slang_nav_clear(&nav), "confirm and clear do nothing on the list");
    expect(nav.view == SLANG_VIEW_LIST && nav.match_count == slang_count(), "list state survives no-op calls");

    slang_nav_move(&nav, 1);
    expect(nav.selected == 1u && slang_nav_entry(&nav) == slang_at(1), "move forward");
    slang_nav_move(&nav, -1);
    slang_nav_move(&nav, -1);
    expect(nav.selected == slang_count() - 1u, "moving back from the first entry wraps to the last");
    slang_nav_move(&nav, 1);
    expect(nav.selected == 0u, "moving on from the last entry wraps to the first");
    expect(slang_nav_entry(NULL) == NULL, "NULL navigation is safe");
}

static void test_letter_page(void) {
    char buf[128];
    slang_nav_t nav;
    slang_nav_home(&nav);

    uint16_t present = 0u;
    char previous = 0;
    for (char c = 'a'; c <= 'z'; ++c) {
        if (slang_initial_size(c) == 0u) continue;
        ++present;
        if (previous) expect(slang_nav_letter_at((uint8_t)(present - 2u)) == previous, "letter slots ascend");
        previous = c;
        expect(slang_nav_letter_count(c) == slang_initial_size(c), "letter count equals the bucket size");
    }
    expect(present > 1u && present == slang_nav_letter_slots(), "letter slots count only initials that have entries");
    expect(slang_nav_letter_at((uint8_t)present) == '\0', "a slot past the end is empty");

    slang_nav_move(&nav, 1);
    const char initial = slang_nav_entry(&nav)->pinyin[0];
    slang_nav_open_letters(&nav);
    expect(nav.view == SLANG_VIEW_LETTER && (char)nav.letter == initial, "the letter page opens on the current initial");
    expect(!slang_nav_jump_letter(&nav) && nav.view == SLANG_VIEW_LETTER, "jumping is a list-only gesture");
    slang_nav_move(&nav, 1);
    expect(nav.selected == 1u, "list movement is ignored on the letter page");
    slang_nav_cursor_move(&nav, 1);
    expect((char)nav.letter == next_present(initial), "the cursor moves to the next initial that has entries");
    slang_nav_cursor_move(&nav, -1);
    expect((char)nav.letter == initial, "the cursor moves back");
    slang_nav_cursor_move(&nav, -1);
    expect((char)nav.letter != initial, "the cursor moves back off the initial");
    expect(slang_nav_letter_count((char)nav.letter) > 0u, "the cursor never lands on an empty initial");

    nav.letter = (uint8_t)slang_nav_letter_at((uint8_t)(present - 1u));
    slang_nav_cursor_move(&nav, 1);
    expect((char)nav.letter == slang_nav_letter_at(0), "the cursor wraps from the last initial to the first");

    nav.letter = (uint8_t)initial;
    expect(slang_nav_confirm(&nav), "confirm accepts the highlighted initial");
    expect(nav.view == SLANG_VIEW_LIST && nav.filter == SLANG_FILTER_LETTER && nav.selected == 0u, "confirm filters the list and returns to it");
    expect(nav.match_count == slang_initial_size(initial), "the filtered count equals the bucket size");
    for (uint16_t i = 0; i < nav.match_count; ++i) {
        expect(slang_at(nav.matches[i])->pinyin[0] == initial, "every match starts with the chosen initial");
    }
    expect(nav.matches[0] == first_index_with_initial(initial), "matches keep catalog order");
    expect(!slang_nav_clear(&nav), "clear is a picker-only gesture");
    slang_nav_open_letters(&nav);
    expect(slang_nav_clear(&nav) && nav.view == SLANG_VIEW_LIST && nav.filter == SLANG_FILTER_NONE &&
           nav.match_count == slang_count(), "clear returns to the whole catalog");
    expect(!slang_nav_clear(&nav), "clear does nothing once back on the list");

    for (char c = 'a'; c <= 'z'; ++c) {
        if (slang_initial_size(c) == 0u) {
            expect(slang_nav_samples(c, 0u, true, buf, sizeof buf) == 0u && buf[0] == '\0', "an empty initial yields no samples");
            continue;
        }
        const uint8_t written = slang_nav_samples(c, 0u, true, buf, sizeof buf);
        expect(written >= 1u && code_points(buf) <= SLANG_SAMPLE_CP, "letter samples fit one line");
        expect(strncmp(buf, slang_at(first_index_with_initial(c))->title, strlen(slang_at(first_index_with_initial(c))->title)) == 0,
               "the first sample is the first entry of the bucket");
        if (written >= 2u) expect(strstr(buf, "、") != NULL, "multiple samples are joined with a separator");
    }
}

static void test_category_page(void) {
    char buf[128];
    slang_nav_t nav;
    slang_nav_home(&nav);
    slang_nav_move(&nav, 3);
    const uint8_t cat = slang_nav_entry(&nav)->cat;
    slang_nav_open_categories(&nav);
    expect(nav.view == SLANG_VIEW_CATEGORY && nav.cat == cat, "the category page opens on the current entry's category");
    expect(!slang_nav_jump_letter(&nav) && nav.view == SLANG_VIEW_CATEGORY, "jumping is not a category-page gesture");

    nav.cat = SLANG_CAT_COUNT - 1u;
    slang_nav_cursor_move(&nav, 1);
    expect(nav.cat == 0u, "the category cursor wraps after the last category");
    slang_nav_cursor_move(&nav, -1);
    expect(nav.cat == SLANG_CAT_COUNT - 1u, "the category cursor wraps before the first category");

    nav.cat = cat;
    expect(slang_nav_confirm(&nav), "confirm accepts the highlighted category");
    expect(nav.view == SLANG_VIEW_LIST && nav.filter == SLANG_FILTER_CATEGORY && nav.selected == 0u, "confirm filters by category");
    expect(nav.match_count == slang_cat_size(cat) && nav.match_count > 0u, "the filtered count equals the category size");
    for (uint16_t i = 0; i < nav.match_count; ++i) {
        expect(slang_at(nav.matches[i])->cat == cat, "every match belongs to the chosen category");
    }
    expect(nav.matches[0] == first_index_with_cat(cat), "matches keep catalog order");
    slang_nav_open_letters(&nav);
    expect((char)nav.letter == slang_nav_entry(&nav)->pinyin[0], "the letter page still opens from a filtered list");

    for (uint8_t c = 0u; c < SLANG_CAT_COUNT; ++c) {
        const uint8_t written = slang_nav_samples(0, c, false, buf, sizeof buf);
        expect(written >= 1u && code_points(buf) <= SLANG_SAMPLE_CP, "category samples fit one line");
        expect(strncmp(buf, slang_at(first_index_with_cat(c))->title, strlen(slang_at(first_index_with_cat(c))->title)) == 0,
               "the first sample is the first entry of the category");
    }
    expect(slang_nav_samples(0, SLANG_CAT_COUNT, false, buf, sizeof buf) == 0u && buf[0] == '\0', "an unknown category yields no samples");
    expect(slang_nav_samples('a', 0, true, buf, 1u) == 0u && buf[0] == '\0', "a one-byte buffer yields no samples");
}

static void test_jump_letter(void) {
    slang_nav_t nav;
    const uint8_t slots = slang_nav_letter_slots();
    for (uint16_t start = 0; start < slang_count(); ++start) {
        slang_nav_home(&nav);
        nav.selected = start;
        const char from = slang_nav_entry(&nav)->pinyin[0];
        const char want = next_present(from);
        expect(slang_nav_jump_letter(&nav), "jumping from any entry succeeds");
        expect(nav.view == SLANG_VIEW_LIST && nav.filter == SLANG_FILTER_LETTER && (char)nav.letter == want &&
               nav.selected == 0u, "jumping moves to the next initial bucket");
        expect(nav.match_count == slang_initial_size(want) && nav.matches[0] == first_index_with_initial(want), "the new list is that bucket in catalog order");
    }

    /* 从任意起点连续跳，恰好经过所有有条目的字母后回到起点 */
    slang_nav_home(&nav);
    const char origin = slang_nav_entry(&nav)->pinyin[0];
    uint16_t hops = 0u;
    do {
        expect(slang_nav_jump_letter(&nav), "every hop succeeds");
        ++hops;
    } while (hops <= slots && (char)nav.letter != origin);
    expect(hops == slots, "jumping cycles through every initial exactly once");
}

static void test_jump_leaves_category_scope(void) {
    slang_nav_t nav;
    slang_nav_home(&nav);
    slang_nav_open_categories(&nav);
    slang_nav_cursor_move(&nav, 1);
    expect(slang_nav_confirm(&nav) && nav.filter == SLANG_FILTER_CATEGORY, "start inside one category");
    expect(slang_nav_jump_letter(&nav) && nav.filter == SLANG_FILTER_LETTER, "jumping switches the scope to a letter bucket");
    slang_nav_open_categories(&nav);
    expect(slang_nav_clear(&nav) && nav.filter == SLANG_FILTER_NONE, "clear drops the letter scope");
}

int main(void) {
    test_home_and_move();
    test_letter_page();
    test_category_page();
    test_jump_letter();
    test_jump_leaves_category_scope();
    if (failures) {
        fprintf(stderr, "%d slang navigation tests failed\n", failures);
        return 1;
    }
    puts("Slang navigation tests: PASS");
    return 0;
}
