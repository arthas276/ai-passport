// tests/test_almanac_pick.c — host test: the deterministic day record and the lucky-date search.
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "almanac_pick.h"

static int failures;

#define CHECK(cond, ...) \
    do { \
        if (!(cond)) { \
            ++failures; \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

static bool yi_text_contains_any(const almanac_day_t *day, const char *const *needles, int count) {
    for (int k = 0; k < ALMANAC_PICKS_PER_SIDE; ++k) {
        const char *text = almanac_item_text(ALMANAC_YI, day->yi[k]);
        for (int i = 0; i < count; ++i) {
            if (strstr(text, needles[i]) != NULL) return true;
        }
    }
    return false;
}

static void test_deck_example_day(void) {
    almanac_day_t day;
    almanac_day_compute(almanac_days_from_civil(2026, 11, 23), &day);
    static const char *const yi[] = {"巡机房", "更新拓扑图", "关僵尸工单"};
    static const char *const ji[] = {"动来历不明的机器", "删库，哪个都不行", "按量付费不设告警"};
    for (int k = 0; k < ALMANAC_PICKS_PER_SIDE; ++k) {
        CHECK(strcmp(almanac_item_text(ALMANAC_YI, day.yi[k]), yi[k]) == 0, "宜 %d is \"%s\", the deck says \"%s\"",
              k, almanac_item_text(ALMANAC_YI, day.yi[k]), yi[k]);
        CHECK(strcmp(almanac_item_text(ALMANAC_JI, day.ji[k]), ji[k]) == 0, "忌 %d is \"%s\", the deck says \"%s\"",
              k, almanac_item_text(ALMANAC_JI, day.ji[k]), ji[k]);
    }
    CHECK(strcmp(almanac_zhixing_name(day.zhixing), "满") == 0, "2026-11-23 is a 满日");
    CHECK(strcmp(almanac_chong_object(day.chong), "替罪羊") == 0, "2026-11-23 clashes with 替罪羊");
    CHECK(strcmp(almanac_compass(day.sha), "正东") == 0 && strcmp(almanac_sha_place(day.sha), "东列机柜") == 0,
          "2026-11-23 煞东");
    CHECK(strcmp(almanac_tianshen_name(day.tianshen), "玉堂") == 0 && day.huangdao, "2026-11-23 值神玉堂");
    CHECK(strcmp(almanac_baiji_line(day.baiji[0]), "辛不动线，动线必乱") == 0
              && strcmp(almanac_baiji_line(day.baiji[1]), "丑不割接，接则回退") == 0,
          "2026-11-23 carries the 辛 and 丑 lines");
    CHECK(strcmp(almanac_compass(day.dirs[ALMANAC_DIR_CAI]), "正东") == 0
              && strcmp(almanac_compass(day.dirs[ALMANAC_DIR_XI]), "西南") == 0
              && strcmp(almanac_compass(day.dirs[ALMANAC_DIR_FU]), "西北") == 0
              && strcmp(almanac_compass(day.dirs[ALMANAC_DIR_YANG_GUI]), "东北") == 0,
          "2026-11-23 directions");
}

// The odd half of the rotation gets its own anchor: one day after the example day the deck rule
// lands on the first entry of the server, security and cloud faces (宜) and of the room and network
// faces (忌); the people face (忌) holds one entry fewer, so the same day number turns up its tenth.
// Only the picks are pinned here; 建除, 值神 and the rest are already covered by test_deck_example_day
// and the sweeps.
static void test_deck_odd_day(void) {
    almanac_day_t day;
    almanac_day_compute(almanac_days_from_civil(2026, 11, 24), &day);
    static const char *const yi[] = {"换红灯盘", "备份并验证恢复", "清孤儿镜像"};
    static const char *const ji[] = {"白天动核心", "口头答应不建单", "动精密空调"};
    for (int k = 0; k < ALMANAC_PICKS_PER_SIDE; ++k) {
        CHECK(strcmp(almanac_item_text(ALMANAC_YI, day.yi[k]), yi[k]) == 0,
              "2026-11-24 宜 %d is \"%s\", the deck says \"%s\"", k, almanac_item_text(ALMANAC_YI, day.yi[k]),
              yi[k]);
        CHECK(strcmp(almanac_item_text(ALMANAC_JI, day.ji[k]), ji[k]) == 0,
              "2026-11-24 忌 %d is \"%s\", the deck says \"%s\"", k, almanac_item_text(ALMANAC_JI, day.ji[k]),
              ji[k]);
    }
}

static void test_record_is_deterministic(void) {
    almanac_day_t a;
    almanac_day_t b;
    const int start = almanac_days_from_civil(2026, 11, 23);
    for (int jdn = start; jdn < start + 400; jdn += 7) {
        almanac_day_compute(jdn, &a);
        almanac_day_compute(jdn, &b);
        CHECK(memcmp(&a, &b, sizeof(a)) == 0, "JDN %d computes two different records", jdn);
    }
}

// The face an item id belongs to: the last face whose base is not above the id.
static int face_of(almanac_side_t side, int item) {
    for (int face = ALMANAC_FACE_COUNT - 1; face >= 0; --face) {
        if (item >= almanac_item_base(side, face)) return face;
    }
    return -1; // unreachable for a valid id
}

static void test_every_day_is_well_formed(void) {
    const int start = almanac_days_from_civil(2026, 11, 23);
    int bad_days = 0;
    for (int jdn = start; jdn < start + 731; ++jdn) {
        almanac_day_t day;
        almanac_day_compute(jdn, &day);
        bool ok = face_of(ALMANAC_YI, day.yi[0]) != face_of(ALMANAC_YI, day.yi[1])
                  && face_of(ALMANAC_YI, day.yi[1]) != face_of(ALMANAC_YI, day.yi[2])
                  && face_of(ALMANAC_YI, day.yi[0]) != face_of(ALMANAC_YI, day.yi[2])
                  && face_of(ALMANAC_JI, day.ji[0]) != face_of(ALMANAC_JI, day.ji[1])
                  && face_of(ALMANAC_JI, day.ji[1]) != face_of(ALMANAC_JI, day.ji[2])
                  && face_of(ALMANAC_JI, day.ji[0]) != face_of(ALMANAC_JI, day.ji[2])
                  && day.lucky_gods[0] != day.lucky_gods[1] && day.unlucky_gods[0] != day.unlucky_gods[1];
        for (int k = 0; k < ALMANAC_PICKS_PER_SIDE && ok; ++k) {
            // the k-th pick belongs to the face the deck rule assigns to it
            ok = face_of(ALMANAC_YI, day.yi[k]) == (jdn + 2 * k) % ALMANAC_FACE_COUNT
                 && face_of(ALMANAC_JI, day.ji[k]) == (jdn + 1 + 2 * k) % ALMANAC_FACE_COUNT;
        }
        for (int k = 0; k < ALMANAC_PICKS_PER_SIDE && ok; ++k) {
            ok = !almanac_line_skips_item(day.baiji[0], day.yi[k]) && !almanac_line_skips_item(day.baiji[1], day.yi[k]);
        }
        for (int category = 0; category < ALMANAC_LUCK_CATEGORY_COUNT && ok; ++category) {
            ok = day.luck[category] >= 1 && day.luck[category] <= 5;
        }
        ok = ok && day.protocol >= 0 && day.protocol < ALMANAC_PROTOCOL_COUNT && day.port >= 0
             && day.port < ALMANAC_PORT_COUNT && day.tool >= 0 && day.tool < ALMANAC_TOOL_COUNT && day.color >= 0
             && day.color < ALMANAC_COLOR_COUNT && day.number >= 0 && day.number < ALMANAC_NUMBER_COUNT
             && day.lucky_gods[0] < ALMANAC_LUCKY_GOD_COUNT && day.lucky_gods[1] < ALMANAC_LUCKY_GOD_COUNT
             && day.unlucky_gods[0] < ALMANAC_UNLUCKY_GOD_COUNT && day.unlucky_gods[1] < ALMANAC_UNLUCKY_GOD_COUNT;
        if (!ok) {
            ++bad_days;
            if (bad_days <= 3) printf("  malformed record on JDN %d\n", jdn);
        }
    }
    CHECK(bad_days == 0, "%d malformed day records in 731 days", bad_days);
}

// Words a 彭祖百忌 line must keep off the same card's 宜 list, one list per line (NULL = none).
static const char *const k_stem_words[10][10] = {
    {"上新", "上架", "新机", NULL}, {"升", "回退包", "回滚", NULL}, {NULL}, {"刷", "固件", NULL}, {"搬迁", "搬机", NULL},
    {"扩", NULL}, {"删库", NULL},
    {"理线", "线缆", "水晶头", "跳线", "电源线", "清理闲置链路", "线槽", "配线架", "console", NULL}, {"换址", "改地址", NULL},
    {NULL},
};
static const char *const k_branch_words[12][5] = {
    {"重启", NULL}, {"割接", NULL}, {"巡机房", "巡检", NULL}, {"跳线", "理线", "水晶头", NULL}, {"弱口令", "出厂口令", NULL},
    {"报预算", "复盘", "汇报", "日报", NULL}, {"断电", NULL}, {"过策略", "放通", NULL}, {"答应", NULL}, {"发版", "发包", "回滚", NULL},
    {"看群", "盯群", NULL}, {"补丁", NULL},
};

static int word_count(const char *const *words) {
    int n = 0;
    while (words[n] != NULL) ++n;
    return n;
}

static void test_baiji_keeps_its_action_off_the_card(void) {
    const int start = almanac_days_from_civil(2026, 11, 23);
    int clashes = 0;
    for (int jdn = start; jdn < start + 731; ++jdn) {
        almanac_day_t day;
        almanac_day_compute(jdn, &day);
        const char *const *stem_words = k_stem_words[day.pillars.day_stem];
        const char *const *branch_words = k_branch_words[day.pillars.day_branch];
        const bool stem_clash =
            stem_words[0] != NULL && yi_text_contains_any(&day, stem_words, word_count(stem_words));
        const bool branch_clash =
            branch_words[0] != NULL && yi_text_contains_any(&day, branch_words, word_count(branch_words));
        if (stem_clash || branch_clash) {
            ++clashes;
            if (clashes <= 6) {
                almanac_ymd_t ymd;
                almanac_civil_from_days(jdn, &ymd);
                printf("  %d-%02d-%02d %s%s日: 宜 %s、%s、%s (line \"%s\")\n", ymd.year, ymd.month, ymd.day,
                       almanac_stem(day.pillars.day_stem), almanac_branch(day.pillars.day_branch),
                       almanac_item_text(ALMANAC_YI, day.yi[0]), almanac_item_text(ALMANAC_YI, day.yi[1]),
                       almanac_item_text(ALMANAC_YI, day.yi[2]),
                       almanac_baiji_line(day.baiji[stem_clash ? 0 : 1]));
            }
        }
    }
    CHECK(clashes == 0, "%d days show a 宜 item that the day's 彭祖百忌 forbids", clashes);
}

static void test_no_item_starves(void) {
    const int start = almanac_days_from_civil(2026, 11, 23);
    int yi_counts[ALMANAC_YI_COUNT] = {0};
    int ji_counts[ALMANAC_JI_COUNT] = {0};
    for (int jdn = start; jdn < start + 8 * 365; ++jdn) {
        almanac_day_t day;
        almanac_day_compute(jdn, &day);
        for (int k = 0; k < ALMANAC_PICKS_PER_SIDE; ++k) {
            ++yi_counts[day.yi[k]];
            ++ji_counts[day.ji[k]];
        }
    }
    for (int item = 0; item < ALMANAC_YI_COUNT; ++item) {
        CHECK(yi_counts[item] >= 10, "宜 item %d (%s) appears only %d times in 8 years", item,
              almanac_item_text(ALMANAC_YI, item), yi_counts[item]);
    }
    for (int item = 0; item < ALMANAC_JI_COUNT; ++item) {
        CHECK(ji_counts[item] >= 10, "忌 item %d (%s) appears only %d times in 8 years", item,
              almanac_item_text(ALMANAC_JI, item), ji_counts[item]);
    }
}

// The whole 1.1 exclusion table, pinned: per line (stems 甲..癸 0..9, branches 子..亥 10..21) the
// skipped 宜 items by face and by the deck number inside the face's section - each reference
// carrying the deck text it cites, so renumbering an entry the table points at can no longer pass
// silently: the id the reference now selects must still be the text the deck section holds there.
static void test_line_skips_item_matches_the_deck_table(void) {
    static const struct {
        int line;
        int face;
        int no; // 1-based deck number in the face's section
        const char *text; // the cited entry, verbatim from that deck section
    } skips[] = {
        {1, ALMANAC_FACE_SERVER,  3, "固件先升一台"},
        {1, ALMANAC_FACE_SERVER, 19, "升级前读版本说明"},
        {1, ALMANAC_FACE_SERVER, 21, "给固件留回退包"},
        {1, ALMANAC_FACE_SERVER, 24, "提前备好回滚脚本"},
        {3, ALMANAC_FACE_SERVER,  3, "固件先升一台"},
        {3, ALMANAC_FACE_SERVER, 21, "给固件留回退包"},
        {5, ALMANAC_FACE_CLOUD, 24, "给扩缩容定上限"},
        {7, ALMANAC_FACE_ROOM,  3, "理线"},
        {7, ALMANAC_FACE_ROOM,  4, "给线缆贴标签"},
        {7, ALMANAC_FACE_ROOM, 17, "线缆两端对号"},
        {7, ALMANAC_FACE_ROOM, 24, "量线槽余量"},
        {7, ALMANAC_FACE_SERVER, 16, "整理电源线"},
        {7, ALMANAC_FACE_NETWORK,  1, "测线换水晶头"},
        {7, ALMANAC_FACE_NETWORK,  7, "清理闲置链路"},
        {7, ALMANAC_FACE_NETWORK, 14, "整理跳线"},
        {7, ALMANAC_FACE_NETWORK, 21, "给配线架编号"},
        {7, ALMANAC_FACE_NETWORK, 23, "留一根console线"},
        {10, ALMANAC_FACE_SERVER, 11, "重启前先通知"},
        {10, ALMANAC_FACE_SERVER, 20, "重启前拍照留底"},
        {10, ALMANAC_FACE_PEOPLE,  6, "教同事重启"},
        {12, ALMANAC_FACE_ROOM,  1, "巡机房"},
        {12, ALMANAC_FACE_SERVER, 17, "写巡检记录"},
        {13, ALMANAC_FACE_NETWORK,  1, "测线换水晶头"},
        {13, ALMANAC_FACE_NETWORK, 14, "整理跳线"},
        {13, ALMANAC_FACE_ROOM,  3, "理线"},
        {14, ALMANAC_FACE_SECURITY,  4, "改掉弱口令"},
        {14, ALMANAC_FACE_SECURITY, 17, "改出厂口令"},
        {15, ALMANAC_FACE_PEOPLE, 11, "复盘上周的故障"},
        {15, ALMANAC_FACE_PEOPLE, 12, "提前报预算"},
        {15, ALMANAC_FACE_PEOPLE, 22, "下班前写三行日报"},
        {16, ALMANAC_FACE_ROOM, 20, "试门禁断电释放"},
        {17, ALMANAC_FACE_NETWORK,  5, "先在测试段过策略"},
        {19, ALMANAC_FACE_SERVER, 24, "提前备好回滚脚本"},
        {21, ALMANAC_FACE_SECURITY, 12, "排补丁优先级"},
    };
    static bool expected[ALMANAC_BAIJI_COUNT][ALMANAC_YI_COUNT];
    for (size_t i = 0; i < COUNT_OF(skips); ++i) {
        const int item = almanac_item_base(ALMANAC_YI, skips[i].face) + skips[i].no - 1;
        expected[skips[i].line][item] = true;
        CHECK(strcmp(almanac_item_text(ALMANAC_YI, item), skips[i].text) == 0,
              "1.1 line %d cites deck no %d of face %d as \"%s\", but that id holds \"%s\"", skips[i].line,
              skips[i].no, skips[i].face, skips[i].text, almanac_item_text(ALMANAC_YI, item));
    }
    for (int line = 0; line < ALMANAC_BAIJI_COUNT; ++line) {
        for (int item = 0; item < ALMANAC_YI_COUNT; ++item) {
            CHECK(almanac_line_skips_item(line, item) == expected[line][item],
                  "line %d, 宜 item %d (%s): skip flag is %d, the deck table says %d", line, item,
                  almanac_item_text(ALMANAC_YI, item), almanac_line_skips_item(line, item), expected[line][item]);
        }
    }
}

// The rotation index walks 0..count-1, one step per day the face comes up.
static void test_rotation_index_advances_every_other_day(void) {
    const int start = almanac_days_from_civil(2026, 11, 23);
    for (int count = 1; count <= 64; ++count) {
        int seen[64] = {0};
        for (int jdn = start; jdn < start + 2 * count * 4; ++jdn) {
            const int index = almanac_rotation_index(jdn, count);
            CHECK(index >= 0 && index < count, "rotation_index(%d, %d) = %d, outside 0..%d", jdn, count, index,
                  count - 1);
        }
        // (c) the face comes up every other day, so count its shows: 2 * count * 4 days hold
        // 4 * count of them, exactly 4 shows per rotation index.
        for (int jdn = start; jdn < start + 2 * count * 4; jdn += 2) {
            ++seen[almanac_rotation_index(jdn, count)];
        }
        for (int i = 0; i < count; ++i) {
            CHECK(seen[i] == 4, "rotation index %d of count %d appears %d times in %d days, expected 4", i, count,
                  seen[i], 2 * count * 4);
        }
        for (int jdn = start; jdn < start + 400; jdn += 2) {
            CHECK(almanac_rotation_index(jdn + 2, count) == (almanac_rotation_index(jdn, count) + 1) % count,
                  "rotation index of count %d does not advance by one every other day at JDN %d", count, jdn);
        }
    }
}

// Known points of the in-face rotation, including the negative-JDN floor behaviour that the
// every-other-day scan above (positive days only) cannot see.
static void test_rotation_index_known_points(void) {
    CHECK(almanac_rotation_index(-1, 26) == 25, "rotation_index(-1, 26) = %d, expected 25",
          almanac_rotation_index(-1, 26));
    CHECK(almanac_rotation_index(-3, 26) == 24, "rotation_index(-3, 26) = %d, expected 24",
          almanac_rotation_index(-3, 26));
    const int extreme = almanac_rotation_index(INT_MIN, 26);
    CHECK(extreme >= 0 && extreme < 26, "rotation_index(INT_MIN, 26) = %d, outside 0..25", extreme);
    for (int jdn = -7; jdn <= 7; ++jdn) {
        CHECK(almanac_rotation_index(jdn, 1) == 0, "rotation_index(%d, 1) = %d, expected 0", jdn,
              almanac_rotation_index(jdn, 1));
    }
}

// An independent transcription of the deck's rule (copy-deck section 1): the k-th 宜 from face
// (d + 2k) mod 6 and the k-th 忌 from face (d + 1 + 2k) mod 6, and the in-face rotation ⌊d/2⌋ mod N
// computed right here - not read from almanac_rotation_index(), so a wrong step or a broken
// negative-day floor cannot hide behind the function it is supposed to check. The one piece taken
// from the implementation is almanac_line_skips_item(): the 1.1 table it searches is pinned
// reference by reference, against the deck's own texts, in
// test_line_skips_item_matches_the_deck_table().
static int deck_rule_pick(int jdn, int k, almanac_side_t side, const int lines[2]) {
    const int face = side == ALMANAC_YI ? (jdn + 2 * k) % ALMANAC_FACE_COUNT : (jdn + 1 + 2 * k) % ALMANAC_FACE_COUNT;
    const int base = almanac_item_base(side, face);
    const int count = almanac_item_count(side, face);
    int half = jdn / 2;
    if (jdn < 0 && jdn % 2 != 0) --half; // C division truncates; make it ⌊jdn/2⌋
    int index = half % count;
    if (index < 0) index += count;
    for (int step = 0; step < count; ++step) {
        const int item = base + index;
        const bool skipped =
            side == ALMANAC_YI && (almanac_line_skips_item(lines[0], item) || almanac_line_skips_item(lines[1], item));
        if (!skipped) return item;
        index = (index + 1) % count;
    }
    return base;
}

static void test_picks_follow_the_deck_rule(void) {
    const int start = almanac_days_from_civil(2026, 11, 23);
    for (int jdn = start; jdn < start + 8 * 365; ++jdn) {
        almanac_day_t day;
        almanac_day_compute(jdn, &day);
        for (int k = 0; k < ALMANAC_PICKS_PER_SIDE; ++k) {
            const int rule_yi = deck_rule_pick(jdn, k, ALMANAC_YI, day.baiji);
            const int rule_ji = deck_rule_pick(jdn, k, ALMANAC_JI, day.baiji);
            CHECK(day.yi[k] == rule_yi, "JDN %d 宜 %d is item %d (%s), the deck rule says item %d (%s)", jdn, k,
                  day.yi[k], almanac_item_text(ALMANAC_YI, day.yi[k]), rule_yi, almanac_item_text(ALMANAC_YI, rule_yi));
            CHECK(day.ji[k] == rule_ji, "JDN %d 忌 %d is item %d (%s), the deck rule says item %d (%s)", jdn, k,
                  day.ji[k], almanac_item_text(ALMANAC_JI, day.ji[k]), rule_ji, almanac_item_text(ALMANAC_JI, rule_ji));
        }
    }
}

static void test_hidden_lucky_god_stays_hidden(void) {
    int change_god = -1;
    for (int i = 0; i < ALMANAC_LUCKY_GOD_COUNT; ++i) {
        if (strcmp(almanac_god_lucky(i), "变更一次过") == 0) change_god = i;
    }
    CHECK(change_god >= 0, "变更一次过 is a 吉神");
    if (change_god < 0) return;
    const int start = almanac_days_from_civil(2026, 11, 23);
    int shown = 0;
    for (int jdn = start; jdn < start + 731; ++jdn) {
        almanac_day_t day;
        almanac_day_compute(jdn, &day);
        const bool restricted = day.pillars.day_stem == 1 || day.pillars.day_branch == 1 || day.pillars.day_branch == 9;
        if (restricted && (day.lucky_gods[0] == change_god || day.lucky_gods[1] == change_god)) ++shown;
    }
    CHECK(shown == 0, "变更一次过 is shown on %d 乙, 丑 or 酉 days", shown);
}

// Defensive callers that skip the app-level clamps still get a full record
// for the nearest supported day: one day before the range computes as the
// first supported day, one day after as the last, and so do the extremes.
static void test_day_compute_clamps_to_boundaries(void) {
    almanac_day_t edge;
    almanac_day_t day;
    const int min = almanac_supported_min_day();
    const int max = almanac_supported_max_day();
    almanac_day_compute(min, &edge);
    almanac_day_compute(min - 1, &day);
    CHECK(day.jdn == min && memcmp(&edge, &day, sizeof(edge)) == 0,
          "day_compute(min - 1) matches day_compute(1900-01-31)");
    almanac_day_compute(0, &day);
    CHECK(day.jdn == min && memcmp(&edge, &day, sizeof(edge)) == 0,
          "day_compute(0) matches day_compute(1900-01-31)");
    almanac_day_compute(INT_MIN, &day);
    CHECK(day.jdn == min && memcmp(&edge, &day, sizeof(edge)) == 0,
          "day_compute(INT_MIN) matches day_compute(1900-01-31)");
    almanac_day_compute(max, &edge);
    almanac_day_compute(max + 1, &day);
    CHECK(day.jdn == max && memcmp(&edge, &day, sizeof(edge)) == 0,
          "day_compute(max + 1) matches day_compute(2100-12-31)");
    almanac_day_compute(INT_MAX, &day);
    CHECK(day.jdn == max && memcmp(&edge, &day, sizeof(edge)) == 0,
          "day_compute(INT_MAX) matches day_compute(2100-12-31)");
}

static void test_lucky_dates(void) {
    const int start = almanac_days_from_civil(2026, 11, 23);
    int cutover = -1;
    for (int matter = 0; matter < ALMANAC_MATTER_COUNT; ++matter) {
        if (strcmp(almanac_matter(matter), "割接") == 0) cutover = matter;
    }
    CHECK(cutover >= 0, "割接 is a 择吉日 matter");
    if (cutover < 0) return;

    int days[ALMANAC_LUCKY_DATE_MAX];
    int gods[COUNT_OF(days)];
    const int n = almanac_lucky_dates(start, cutover, days, gods, COUNT_OF(days));
    CHECK(n == 3, "割接 from 2026-11-23 yields %d lucky dates, the deck lists three", n);
    if (n == 3) {
        almanac_ymd_t first;
        almanac_ymd_t second;
        almanac_ymd_t third;
        almanac_civil_from_days(days[0], &first);
        almanac_civil_from_days(days[1], &second);
        almanac_civil_from_days(days[2], &third);
        CHECK(first.month == 11 && first.day == 27 && gods[0] == 6, "first 割接 date is 11-27 破日");
        CHECK(second.month == 11 && second.day == 29 && gods[1] == 8, "second 割接 date is 11-29 成日");
        CHECK(third.month == 12 && third.day == 10 && gods[2] == 6, "third 割接 date is 12-10 破日");
    }

    int empty_windows = 0;
    int wrong_days = 0;
    for (int matter = 0; matter < ALMANAC_MATTER_COUNT; ++matter) {
        uint32_t lucky;
        uint32_t avoid;
        uint32_t skip;
        almanac_matter_rule(matter, &lucky, &avoid, &skip);
        for (int s = start; s < start + 731; ++s) {
            const int found = almanac_lucky_dates(s, matter, days, gods, 1);
            if (found < 1) ++empty_windows;
            for (int i = 0; i < found; ++i) {
                const int day = almanac_day_index(days[i]);
                if (days[i] <= s || days[i] > s + ALMANAC_LUCKY_DATE_SPAN || !((lucky >> gods[i]) & 1u)
                    || ((avoid >> gods[i]) & 1u) || ((skip >> (day % 10)) & 1u)
                    || ((skip >> (10 + day % 12)) & 1u) || gods[i] != almanac_zhixing(days[i])) {
                    ++wrong_days;
                }
            }
        }
    }
    CHECK(empty_windows == 0, "%d start days leave a matter without a lucky date in 30 days", empty_windows);
    CHECK(wrong_days == 0, "%d returned lucky dates break their own rule", wrong_days);

    // The app lets any supported day be "today", so the 30-day window must never come up empty
    // anywhere in the supported range; a zero would leave the result screen with no lines.
    int empty_anywhere = 0;
    for (int s = almanac_supported_min_day(); s <= almanac_supported_max_day(); s += 7) {
        for (int matter = 0; matter < ALMANAC_MATTER_COUNT; ++matter) {
            if (almanac_lucky_dates(s, matter, days, gods, 1) < 1) ++empty_anywhere;
        }
    }
    CHECK(empty_anywhere == 0, "%d start days in 1900-2100 leave a matter without a lucky date",
          empty_anywhere);
}

int main(void) {
    test_deck_example_day();
    test_deck_odd_day();
    test_record_is_deterministic();
    test_every_day_is_well_formed();
    test_baiji_keeps_its_action_off_the_card();
    test_no_item_starves();
    test_line_skips_item_matches_the_deck_table();
    test_rotation_index_advances_every_other_day();
    test_rotation_index_known_points();
    test_picks_follow_the_deck_rule();
    test_hidden_lucky_god_stays_hidden();
    test_day_compute_clamps_to_boundaries();
    test_lucky_dates();
    if (failures == 0) {
        printf("PASS test_almanac_pick\n");
    } else {
        printf("FAIL test_almanac_pick: %d failing checks\n", failures);
    }
    return failures == 0 ? 0 : 1;
}
