#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "slang_core.h"

/* 三键导航的纯逻辑：视图、筛选、光标和当前匹配列表都在这里，
 * slang_app.c 只按它画屏。所有函数都不碰 LVGL，可主机测试。
 *
 * 词条卡：短按 上/下 翻词条，短按 OK 也是下一条；
 *         长按 OK 进首字母页，长按 下 进分类页，长按 上 跳到下一个首字母桶。
 * 选择页：短按 上/下 移动光标，短按 OK 应用筛选并回到词条卡，
 *         长按 OK 回到全部词条。 */

typedef enum {
    SLANG_VIEW_LIST = 0,  /* 词条卡 */
    SLANG_VIEW_LETTER,    /* 首字母选择页 */
    SLANG_VIEW_CATEGORY,  /* 分类选择页 */
} slang_view_t;

typedef enum {
    SLANG_FILTER_NONE = 0,
    SLANG_FILTER_LETTER,
    SLANG_FILTER_CATEGORY,
} slang_filter_t;

typedef struct {
    slang_view_t view;
    slang_filter_t filter;
    uint8_t letter;    /* 字母页光标 / 生效的首字母筛选，'a'..'z' */
    uint8_t cat;       /* 分类页光标 / 生效的分类，slang_cat_t */
    uint16_t selected; /* matches 里的下标 */
    uint16_t match_count;
    uint16_t matches[SLANG_MATCH_MAX];
} slang_nav_t;

/* 选择页上样例词条最多占的码点数（一行 184px 放得下 11 个汉字） */
#define SLANG_SAMPLE_CP 11u

void slang_nav_home(slang_nav_t *nav);
/* 当前词条；没有匹配时为 NULL。 */
const slang_entry_t *slang_nav_entry(const slang_nav_t *nav);

/* 只在词条卡上生效；step 的符号决定方向，到头回绕。 */
void slang_nav_move(slang_nav_t *nav, int8_t step);
/* 只在词条卡上生效；光标落在当前词条的首字母 / 分类上。 */
void slang_nav_open_letters(slang_nav_t *nav);
void slang_nav_open_categories(slang_nav_t *nav);
/* 只在词条卡上生效：按字母顺序跳到下一个有条目的首字母，Z 之后回到第一个，
 * 同时把筛选换成那个首字母。没有可用字母时什么也不做并返回 false。 */
bool slang_nav_jump_letter(slang_nav_t *nav);

/* 只在选择页上生效。confirm 成功后回到词条卡；clear 回到全部词条。
 * 不在对应视图上调用时返回 false 且不改状态。 */
void slang_nav_cursor_move(slang_nav_t *nav, int8_t step);
bool slang_nav_confirm(slang_nav_t *nav);
bool slang_nav_clear(slang_nav_t *nav);

/* 首字母候选：只列有条目的字母，a 到 z。 */
uint8_t slang_nav_letter_slots(void);
char slang_nav_letter_at(uint8_t slot);
uint16_t slang_nav_letter_count(char letter);

/* 把 letter 桶（by_letter 为真）或 cat 分类里最前面的几个词条名用「、」连起来
 * 写进 out，总长不超过 SLANG_SAMPLE_CP 个码点；装不下的词条整条跳过。
 * 返回写出的词条个数，out 始终以 '\0' 结尾。 */
uint8_t slang_nav_samples(char letter, uint8_t cat, bool by_letter, char *out, size_t cap);
