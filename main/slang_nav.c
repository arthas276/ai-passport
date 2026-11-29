#include "slang_nav.h"

#include <string.h>

/* 有条目的首字母，a 到 z 升序写进 out（至少 27 字节），返回个数。 */
static uint8_t present_letters(char out[27]) {
    bool seen[26] = {false};
    for (uint16_t i = 0; i < slang_count(); ++i) {
        const char first = slang_at(i)->pinyin[0];
        if (first >= 'a' && first <= 'z') seen[first - 'a'] = true;
    }
    uint8_t n = 0u;
    for (uint8_t i = 0u; i < 26u; ++i) {
        if (seen[i]) out[n++] = (char)('a' + i);
    }
    out[n] = '\0';
    return n;
}

static void load_all(slang_nav_t *nav) {
    nav->filter = SLANG_FILTER_NONE;
    nav->match_count = slang_count();
    for (uint16_t i = 0; i < nav->match_count; ++i) nav->matches[i] = i;
    nav->selected = 0u;
}

void slang_nav_home(slang_nav_t *nav) {
    nav->view = SLANG_VIEW_LIST;
    nav->letter = 'a';
    nav->cat = 0u;
    load_all(nav);
}

const slang_entry_t *slang_nav_entry(const slang_nav_t *nav) {
    if (!nav || !nav->match_count || nav->selected >= nav->match_count) return NULL;
    return slang_at(nav->matches[nav->selected]);
}

void slang_nav_move(slang_nav_t *nav, int8_t step) {
    if (!nav || nav->view != SLANG_VIEW_LIST || !nav->match_count) return;
    const int32_t next = (int32_t)nav->selected + (step < 0 ? -1 : 1) + (int32_t)nav->match_count;
    nav->selected = (uint16_t)(next % nav->match_count);
}

void slang_nav_open_letters(slang_nav_t *nav) {
    const slang_entry_t *entry = slang_nav_entry(nav);
    if (!nav || nav->view != SLANG_VIEW_LIST || !entry) return;
    nav->letter = (uint8_t)entry->pinyin[0];
    nav->view = SLANG_VIEW_LETTER;
}

void slang_nav_open_categories(slang_nav_t *nav) {
    const slang_entry_t *entry = slang_nav_entry(nav);
    if (!nav || nav->view != SLANG_VIEW_LIST || !entry) return;
    nav->cat = entry->cat;
    nav->view = SLANG_VIEW_CATEGORY;
}

static uint8_t slot_of(const char letters[27], uint8_t n, char letter) {
    for (uint8_t i = 0u; i < n; ++i) {
        if (letters[i] == letter) return i;
    }
    return 0u;
}

bool slang_nav_jump_letter(slang_nav_t *nav) {
    char letters[27];
    if (!nav || nav->view != SLANG_VIEW_LIST || !nav->match_count) return false;
    const uint8_t n = present_letters(letters);
    if (!n) return false;
    const char current = slang_at(nav->matches[nav->selected])->pinyin[0];
    const char next = letters[(slot_of(letters, n, current) + 1u) % n];
    const uint16_t found = slang_by_initial(next, nav->matches, SLANG_MATCH_MAX);
    if (!found) return false;
    nav->match_count = found;
    nav->filter = SLANG_FILTER_LETTER;
    nav->letter = (uint8_t)next;
    nav->selected = 0u;
    return true;
}

void slang_nav_cursor_move(slang_nav_t *nav, int8_t step) {
    if (!nav) return;
    if (nav->view == SLANG_VIEW_LETTER) {
        char letters[27];
        const uint8_t n = present_letters(letters);
        if (!n) return;
        const uint8_t at = slot_of(letters, n, (char)nav->letter);
        nav->letter = (uint8_t)letters[(at + (step < 0 ? n - 1u : 1u)) % n];
    } else if (nav->view == SLANG_VIEW_CATEGORY) {
        nav->cat = (uint8_t)((nav->cat + (step < 0 ? SLANG_CAT_COUNT - 1u : 1u)) % SLANG_CAT_COUNT);
    }
}

bool slang_nav_confirm(slang_nav_t *nav) {
    if (!nav || nav->view == SLANG_VIEW_LIST) return false;
    uint16_t found = 0u;
    if (nav->view == SLANG_VIEW_LETTER) {
        found = slang_by_initial((char)nav->letter, nav->matches, SLANG_MATCH_MAX);
        if (!found) return false;
        nav->filter = SLANG_FILTER_LETTER;
    } else {
        found = slang_by_cat(nav->cat, nav->matches, SLANG_MATCH_MAX);
        if (!found) return false;
        nav->filter = SLANG_FILTER_CATEGORY;
    }
    nav->match_count = found;
    nav->selected = 0u;
    nav->view = SLANG_VIEW_LIST;
    return true;
}

bool slang_nav_clear(slang_nav_t *nav) {
    if (!nav || nav->view == SLANG_VIEW_LIST) return false;
    load_all(nav);
    nav->view = SLANG_VIEW_LIST;
    return true;
}

uint8_t slang_nav_letter_slots(void) {
    char letters[27];
    return present_letters(letters);
}

char slang_nav_letter_at(uint8_t slot) {
    char letters[27];
    const uint8_t n = present_letters(letters);
    return slot < n ? letters[slot] : '\0';
}

uint16_t slang_nav_letter_count(char letter) {
    return slang_initial_size(letter);
}

static uint16_t code_points(const char *text) {
    uint16_t n = 0u;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if ((*p & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

uint8_t slang_nav_samples(char letter, uint8_t cat, bool by_letter, char *out, size_t cap) {
    if (!out || cap < 1u) return 0u;
    out[0] = '\0';
    uint16_t head[4];
    const uint16_t n = by_letter ? slang_by_initial(letter, head, 4u) : slang_by_cat(cat, head, 4u);
    uint16_t used = 0u;
    uint8_t written = 0u;
    size_t len = 0u;
    for (uint16_t i = 0; i < n; ++i) {
        const char *title = slang_at(head[i])->title;
        const uint16_t need = (uint16_t)(code_points(title) + (written ? 1u : 0u));
        const size_t title_len = strlen(title);
        const size_t grow = title_len + (written ? 3u : 0u);
        if (used + need > SLANG_SAMPLE_CP || len + grow + 1u > cap) continue;
        if (written) {
            memcpy(out + len, "、", 3u);
            len += 3u;
        }
        memcpy(out + len, title, title_len);
        len += title_len;
        used = (uint16_t)(used + need);
        ++written;
    }
    out[len] = '\0';
    return written;
}
