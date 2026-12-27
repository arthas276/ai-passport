#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 离线梗条目。数据编译进固件，查找不联网、不写 Flash。
 * gloss 是给 240 宽屏幕准备的一句说明，不是词源论文。 */

#define SLANG_QUERY_MAX 24u
/* 词条卡一次装下的最大条数。词库总条数不得超过它，主机测试断言。 */
#define SLANG_MATCH_MAX 320u

/* 分类。条目表按这个顺序成段，枚举顺序即上屏顺序。
 * SLANG_CAT_CODE 现在叫「AI」，收 AI 时代的词和程序员老梗。 */
typedef enum {
    SLANG_CAT_EMOTION = 0,
    SLANG_CAT_PHRASE,
    SLANG_CAT_PEOPLE,
    SLANG_CAT_WORK,
    SLANG_CAT_CODE,
    SLANG_CAT_LIFE,
    SLANG_CAT_SURF,
    SLANG_CAT_FANDOM,
    SLANG_CAT_SHIP,
    SLANG_CAT_ABBR,
    SLANG_CAT_COUNT
} slang_cat_t;

typedef struct {
    const char *title;    /* 卡上的词条 */
    const char *reading;  /* 读法：缩写的展开或另一种写法；与 title 相同时卡上只显拼音 */
    const char *pinyin;   /* 小写拼音首字母串，供三键检索 */
    const char *short_gloss;
    const char *gloss;
    uint8_t cat;          /* slang_cat_t */
} slang_entry_t;

typedef struct {
    const char *name; /* 上屏：顶栏、分类页大字、词条标签 */
    const char *hint; /* 分类页的一句说明 */
} slang_cat_info_t;

uint16_t slang_count(void);
const slang_entry_t *slang_at(uint16_t index);

/* 空查询和超长查询都不搜。大小写不敏感，匹配标题、读法、首字母或解释。 */
bool slang_query_ok(const char *query);
uint16_t slang_search(const char *query, uint16_t *out, uint16_t cap);

/* letter 取 a-z 或 A-Z。返回按词条原顺序收集的下标。 */
uint16_t slang_by_initial(char letter, uint16_t *out, uint16_t cap);
uint16_t slang_initial_size(char letter);

const slang_cat_info_t *slang_cat_at(uint8_t cat);
const char *slang_cat_name(uint8_t cat);
/* cat 取 slang_cat_t。返回按词条原顺序收集的下标。 */
uint16_t slang_by_cat(uint8_t cat, uint16_t *out, uint16_t cap);
uint16_t slang_cat_size(uint8_t cat);

/* 短评只是把词条或读法重复一遍时，卡上不再显示它。 */
bool slang_short_adds(const slang_entry_t *entry);

/* 词条卡读法行的文案：读法与词相同只显拼音；读法不同而拼音与词相同（不分大小写）的条目
 * 只显读法；其余拼成「读法 · 拼音」。需要拼接时写进 out（至少 48 字节），返回上屏用的串。 */
const char *slang_meta_text(const slang_entry_t *entry, char *out, size_t cap);
