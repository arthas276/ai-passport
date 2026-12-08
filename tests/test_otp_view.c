// Host test for otp_view: list windowing, ring movement, code-font tier fit,
// countdown math, code masking, and the compiled-in layout invariants of the
// v1.7 B+C screen. Pure C - no LVGL/IDF includes; assert style like
// tests/test_otp_store_codec.c. main returns 0 on pass.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "otp_view.h"

#define BULLET "\xE2\x80\xA2" /* U+2022, UTF-8 */

static void test_list_keep(void) {
    /* count <= rows 恒为 0（含 count=0、first 已越位的情形）。 */
    assert(otp_view_list_keep(0u, 0u, 0u, OTP_VIEW_ROWS) == 0u);
    assert(otp_view_list_keep(3u, 1u, 0u, OTP_VIEW_ROWS) == 0u);
    assert(otp_view_list_keep(5u, OTP_VIEW_ROWS, 5u, OTP_VIEW_ROWS) == 0u);
    /* 向下越界：首行跟进（尽量少滚）。 */
    assert(otp_view_list_keep(0u, 10u, 6u, 6u) == 1u);
    assert(otp_view_list_keep(0u, 10u, 9u, 6u) == 4u);
    /* 向上越界：首行回退。 */
    assert(otp_view_list_keep(4u, 10u, 3u, 6u) == 3u);
    assert(otp_view_list_keep(4u, 10u, 0u, 6u) == 0u);
    /* 窗口内不动（含最后一行贴窗口底）。 */
    assert(otp_view_list_keep(2u, 10u, 4u, 6u) == 2u);
    assert(otp_view_list_keep(2u, 10u, 7u, 6u) == 2u);
    /* 环绕：从最后一行回到第 0 行，首行跟回顶部。 */
    assert(otp_view_list_keep(4u, 10u, 0u, 6u) == 0u);
    /* 环绕：从第 0 行跳到最后一行，首行落到最后一页。 */
    assert(otp_view_list_keep(0u, 10u, 9u, 6u) == 4u);
    /* count 缩小后夹紧。 */
    assert(otp_view_list_keep(6u, 8u, 7u, 6u) == 2u);
    assert(otp_view_list_keep(4u, 7u, 6u, 6u) == 1u);
    /* selected 越界不崩溃。 */
    assert(otp_view_list_keep(3u, 7u, 99u, 6u) == 1u);
    assert(otp_view_list_keep(0u, 5u, 99u, 6u) == 0u);
    /* rows = 0 不出事。 */
    assert(otp_view_list_keep(2u, 10u, 3u, 0u) == 0u);
}

static void test_move(void) {
    /* 三个账户下的 +1/-1 环绕。 */
    assert(otp_view_move(0u, 3u, +1) == 1u);
    assert(otp_view_move(1u, 3u, +1) == 2u);
    assert(otp_view_move(2u, 3u, +1) == 0u);
    assert(otp_view_move(0u, 3u, -1) == 2u);
    assert(otp_view_move(1u, 3u, -1) == 0u);
    assert(otp_view_move(2u, 3u, -1) == 1u);
    /* count 为 0 和 1。 */
    assert(otp_view_move(4u, 0u, +1) == 0u);
    assert(otp_view_move(4u, 0u, -1) == 0u);
    assert(otp_view_move(0u, 1u, +1) == 0u);
    assert(otp_view_move(0u, 1u, -1) == 0u);
}

static void test_first_fit(void) {
    const unsigned widths[] = {180u, 150u, 100u}; /* 从大到小 */
    assert(otp_view_first_fit(widths, 3u, 50u) == 2u);   /* 全都放不下 -> 最后一档 */
    assert(otp_view_first_fit(widths, 3u, 200u) == 0u);  /* 第一个就放得下 */
    assert(otp_view_first_fit(widths, 3u, 150u) == 1u);  /* 降到中间档 */
    assert(otp_view_first_fit(widths, 3u, 149u) == 2u);  /* 恰好差一点要再降 */
    const unsigned exact[] = {200u};
    assert(otp_view_first_fit(exact, 1u, 200u) == 0u); /* 恰好等于算放得下 */
    assert(otp_view_first_fit(widths, 0u, 100u) == 0u); /* n = 0 */
}

static void test_countdown(void) {
    /* 告警段边界:5 秒是边界,6 秒不是;满条时长与 0 都安全。 */
    assert(otp_view_last5(0u) && otp_view_last5(5u));
    assert(!otp_view_last5(6u) && !otp_view_last5(30u) && !otp_view_last5(60u));
    /* 填充宽度(S6):满条、半条、最小宽度、空条、period=0 不除零、越界满条。 */
    assert(otp_view_bar_width(30u, 30u, 184u, 4u) == 184u);
    assert(otp_view_bar_width(60u, 60u, 184u, 4u) == 184u);
    assert(otp_view_bar_width(15u, 30u, 184u, 4u) == 92u);  /* 184*15/30 */
    assert(otp_view_bar_width(1u, 60u, 184u, 4u) == 4u);    /* 夹到最小宽度 */
    assert(otp_view_bar_width(0u, 30u, 184u, 4u) == 0u);    /* 空条 */
    assert(otp_view_bar_width(5u, 0u, 184u, 4u) == 0u);     /* period=0 */
    assert(otp_view_bar_width(35u, 30u, 184u, 4u) == 184u); /* 越界按满条 */
}

/* S5:字号选档用真实步进(LVGL 9.5 lv_font_fmt_txt.c 的 (adv_w+8)>>4,数值
 * 取自 main/otp_font_{48,40,36}.c 的字形表):48px 档数字 29、空格 17;
 * 40px 档 24、14;36px 档 22、13。分组串宽度 = n*数字 + 1*空格,
 * OTP_VIEW_CODE_W = 200。 */
static void test_code_font_tiers(void) {
    static const unsigned DIGIT[3] = {29u, 24u, 22u}; /* 48/40/36px */
    static const unsigned SPACE[3] = {17u, 14u, 13u};
    unsigned widths[3];

    /* 6 位:48px 档 6*29+17=191<=200 放得下,选中 48px 档。 */
    for (unsigned i = 0u; i < 3u; ++i) widths[i] = 6u * DIGIT[i] + SPACE[i];
    assert(widths[0] == 191u && widths[0] <= OTP_VIEW_CODE_W);
    assert(otp_view_first_fit(widths, 3u, OTP_VIEW_CODE_W) == 0u);

    /* 7 位:48px 档 220>200 放不下;40px 档 7*24+14=182<=200,选中 40px 档。 */
    for (unsigned i = 0u; i < 3u; ++i) widths[i] = 7u * DIGIT[i] + SPACE[i];
    assert(widths[0] == 220u && widths[0] > OTP_VIEW_CODE_W);
    assert(widths[1] == 182u && widths[1] <= OTP_VIEW_CODE_W);
    assert(otp_view_first_fit(widths, 3u, OTP_VIEW_CODE_W) == 1u);

    /* 8 位:40px 档 8*24+14=206>200 放不下;36px 档 8*22+13=189<=200,
     * 选中 36px 档。 */
    for (unsigned i = 0u; i < 3u; ++i) widths[i] = 8u * DIGIT[i] + SPACE[i];
    assert(widths[1] == 206u && widths[1] > OTP_VIEW_CODE_W);
    assert(widths[2] == 189u && widths[2] <= OTP_VIEW_CODE_W);
    assert(otp_view_first_fit(widths, 3u, OTP_VIEW_CODE_W) == 2u);
}

static void test_mask_code(void) {
    char out[64];

    /* 6/7/8 位的分组圆点串精确文本。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("123 456", out, sizeof(out)) == 6u * 3u + 1u);
    assert(strcmp(out, BULLET BULLET BULLET " " BULLET BULLET BULLET) == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("123 4567", out, sizeof(out)) == 7u * 3u + 1u);
    assert(strcmp(out, BULLET BULLET BULLET " " BULLET BULLET BULLET BULLET) == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("1234 5678", out, sizeof(out)) == 8u * 3u + 1u);
    assert(strcmp(out, BULLET BULLET BULLET BULLET " " BULLET BULLET BULLET BULLET) == 0);

    /* 非数字原样保留。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("ab-12", out, sizeof(out)) == 2u + 1u + 2u * 3u);
    assert(strcmp(out, "ab-" BULLET BULLET) == 0);

    /* cap 不足：整字形截断 + NUL 结尾。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("123 456", out, 10u) == 9u);
    assert(strcmp(out, BULLET BULLET BULLET) == 0);
    assert(out[9] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("123 456", out, 1u) == 0u);
    assert(out[0] == '\0');
    /* cap 恰好容纳全部输出+1 也行。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_mask_code("123 456", out, 6u * 3u + 1u + 1u) == 6u * 3u + 1u);
    assert(out[6u * 3u + 1u] == '\0');
    /* cap = 0 什么都不写。 */
    assert(otp_view_mask_code("123 456", out, 0u) == 0u);
}

static void test_head_ellipsis(void) {
    char out[32];

    /* 空串与 NULL。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis(NULL, OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');

    /* 短于上限与恰好等于上限：原样拷贝。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("GITHUB", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 6u);
    assert(strcmp(out, "GITHUB") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEFGHIJK", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 11u);
    assert(strcmp(out, "ABCDEFGHIJK") == 0);

    /* 超过上限：保留前 8 字符再拼 "..."（含 16 字符长名与全最宽 W）。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEFGHIJKL", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 11u);
    assert(strcmp(out, "ABCDEFGH...") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 11u);
    assert(strcmp(out, "LONGNAME...") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("WWWWWWWWWWWWWWWW", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 11u);
    assert(strcmp(out, "WWWWWWWW...") == 0);

    /* cap == 0 不写 out，out == NULL / cap == 0 && out == NULL 安全返回 0。 */
    memset(out, 0x5A, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 0u) == 0u);
    assert((unsigned char)out[0] == 0x5Au);
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, NULL, sizeof(out)) == 0u);
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, NULL, 0u) == 0u);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis(NULL, OTP_VIEW_LINK_NAME_CHARS, out, 1u) == 0u);
    assert(out[0] == '\0');
    assert((unsigned char)out[1] == 0xAAu);

    /* 极小 cap（1..5）及恰好贴合 cap == limit + 1（len > max_chars 分支），全验越界哨兵。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 1u) == 0u);
    assert(out[0] == '\0');
    assert((unsigned char)out[1] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 2u) == 1u);
    assert(strcmp(out, ".") == 0);
    assert((unsigned char)out[2] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 3u) == 2u);
    assert(strcmp(out, "..") == 0);
    assert((unsigned char)out[3] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 4u) == 3u);
    assert(strcmp(out, "...") == 0);
    assert((unsigned char)out[4] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 5u) == 4u);
    assert(strcmp(out, "L...") == 0);
    assert((unsigned char)out[5] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, 12u) == 11u);
    assert(strcmp(out, "LONGNAME...") == 0);
    assert((unsigned char)out[12] == 0xAAu);

    /* len <= max_chars 但 cap - 1 < len：按头段截断并带 "..."（与 tail_window 对称）。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 1u) == 0u);
    assert(out[0] == '\0');
    assert((unsigned char)out[1] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 2u) == 1u);
    assert(strcmp(out, ".") == 0);
    assert((unsigned char)out[2] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 3u) == 2u);
    assert(strcmp(out, "..") == 0);
    assert((unsigned char)out[3] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 4u) == 3u);
    assert(strcmp(out, "...") == 0);
    assert((unsigned char)out[4] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 5u) == 4u);
    assert(strcmp(out, "A...") == 0);
    assert((unsigned char)out[5] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 6u) == 5u);
    assert(strcmp(out, "AB...") == 0);
    assert((unsigned char)out[6] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCDEF", OTP_VIEW_LINK_NAME_CHARS, out, 7u) == 6u);
    assert(strcmp(out, "ABCDEF") == 0);
    assert((unsigned char)out[7] == 0xAAu);

    /* 极小 max_chars（0..3）。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCD", 0u, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("", 0u, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCD", 1u, out, sizeof(out)) == 1u);
    assert(strcmp(out, ".") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("A", 1u, out, sizeof(out)) == 1u);
    assert(strcmp(out, "A") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCD", 2u, out, sizeof(out)) == 2u);
    assert(strcmp(out, "..") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("AB", 2u, out, sizeof(out)) == 2u);
    assert(strcmp(out, "AB") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABCD", 3u, out, sizeof(out)) == 3u);
    assert(strcmp(out, "...") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_head_ellipsis("ABC", 3u, out, sizeof(out)) == 3u);
    assert(strcmp(out, "ABC") == 0);
}

static void test_tail_window(void) {
    char out[64];
    /* 52 字符 Base32 按 4 字符分组后的完整串（13 组 + 12 空格 = 64 字节）。 */
    static const char SECRET52[] =
        "AAAA BBBB CCCC DDDD EEEE FFFF GGGG HHHH IIII JJJJ KKKK LLLL MMMM";

    /* 空串与 NULL。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("", OTP_VIEW_SECRET_WIN_CHARS, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(NULL, OTP_VIEW_SECRET_WIN_CHARS, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');

    /* 短于上限与恰好等于上限（22 字节 = L=18 分组串）：原样拷贝。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("JBSW Y3DP", OTP_VIEW_SECRET_WIN_CHARS, out, sizeof(out)) == 9u);
    assert(strcmp(out, "JBSW Y3DP") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("AAAA BBBB CCCC DDDD EE", OTP_VIEW_SECRET_WIN_CHARS, out, 23u) == 22u);
    assert(strcmp(out, "AAAA BBBB CCCC DDDD EE") == 0);
    assert((unsigned char)out[23] == 0xAAu);

    /* 超过上限：52 字符 Base32 分组串、23 字节（L=19）刚超 1 字节、24 字节（L=20）、长名/全 W。 */
    memset(out, 0xAA, sizeof(out));
    assert(strlen(SECRET52) == 64u);
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, sizeof(out)) == 22u);
    assert(strcmp(out, "...JJJJ KKKK LLLL MMMM") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("AAAA BBBB CCCC DDDD EEE", OTP_VIEW_SECRET_WIN_CHARS, out, sizeof(out)) == 22u);
    assert(strcmp(out, "... BBBB CCCC DDDD EEE") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("AAAA BBBB CCCC DDDD EEEE", OTP_VIEW_SECRET_WIN_CHARS, out, sizeof(out)) == 22u);
    assert(strcmp(out, "...BBBB CCCC DDDD EEEE") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("LONGNAME12345678", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 11u);
    assert(strcmp(out, "...12345678") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("WWWWWWWWWWWWWWWW", OTP_VIEW_LINK_NAME_CHARS, out, sizeof(out)) == 11u);
    assert(strcmp(out, "...WWWWWWWW") == 0);

    /* cap == 0 不写 out，out == NULL / cap == 0 && out == NULL 安全返回 0。 */
    memset(out, 0x5A, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 0u) == 0u);
    assert((unsigned char)out[0] == 0x5Au);
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, NULL, sizeof(out)) == 0u);
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, NULL, 0u) == 0u);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(NULL, OTP_VIEW_SECRET_WIN_CHARS, out, 1u) == 0u);
    assert(out[0] == '\0');
    assert((unsigned char)out[1] == 0xAAu);

    /* 极小 cap（1..5）及恰好贴合 cap == limit + 1，全验越界哨兵。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 1u) == 0u);
    assert(out[0] == '\0');
    assert((unsigned char)out[1] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 2u) == 1u);
    assert(strcmp(out, ".") == 0);
    assert((unsigned char)out[2] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 3u) == 2u);
    assert(strcmp(out, "..") == 0);
    assert((unsigned char)out[3] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 4u) == 3u);
    assert(strcmp(out, "...") == 0);
    assert((unsigned char)out[4] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 5u) == 4u);
    assert(strcmp(out, "...M") == 0);
    assert((unsigned char)out[5] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window(SECRET52, OTP_VIEW_SECRET_WIN_CHARS, out, 23u) == 22u);
    assert(strcmp(out, "...JJJJ KKKK LLLL MMMM") == 0);
    assert((unsigned char)out[23] == 0xAAu);

    /* len <= max_chars 但 cap - 1 < len：按尾段窗口截断并带 "..."。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("12345678", OTP_VIEW_SECRET_WIN_CHARS, out, 6u) == 5u);
    assert(strcmp(out, "...78") == 0);
    assert((unsigned char)out[6] == 0xAAu);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("12345678", OTP_VIEW_SECRET_WIN_CHARS, out, 3u) == 2u);
    assert(strcmp(out, "..") == 0);
    assert((unsigned char)out[3] == 0xAAu);

    /* 极小 max_chars（0..3）。 */
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("ABCD", 0u, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("", 0u, out, sizeof(out)) == 0u);
    assert(out[0] == '\0');
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("ABCD", 1u, out, sizeof(out)) == 1u);
    assert(strcmp(out, ".") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("A", 1u, out, sizeof(out)) == 1u);
    assert(strcmp(out, "A") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("ABCD", 2u, out, sizeof(out)) == 2u);
    assert(strcmp(out, "..") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("AB", 2u, out, sizeof(out)) == 2u);
    assert(strcmp(out, "AB") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("ABCD", 3u, out, sizeof(out)) == 3u);
    assert(strcmp(out, "...") == 0);
    memset(out, 0xAA, sizeof(out));
    assert(otp_view_tail_window("ABC", 3u, out, sizeof(out)) == 3u);
    assert(strcmp(out, "ABC") == 0);
}

/* otp_font_20 实测字形步进（像素）：W=18, '.'=7, ' '=7。 */
static unsigned font20_adv(char ch) {
    if (ch == 'W') return 18u;
    if (ch == '.' || ch == ' ') return 7u;
    assert(0 && "unexpected glyph in wrap test");
    return 0u;
}

/* 按词折行行数模型（对齐 LVGL LV_LABEL_LONG_WRAP：空格分词、折行吞掉空格；
 * 单词本身超宽时按字形切分）。 */
static unsigned wrap_lines_20(const char *text, unsigned max_w) {
    if (!text || text[0] == '\0') return 0u;
    unsigned lines = 1u;
    unsigned line_w = 0u;
    const char *p = text;

    while (*p != '\0') {
        if (*p == ' ') {
            unsigned sp_w = 0u;
            const char *q = p;
            while (*q == ' ') sp_w += font20_adv(*q++);
            if (*q == '\0') break;
            unsigned word_w = 0u;
            const char *r = q;
            while (*r != '\0' && *r != ' ') word_w += font20_adv(*r++);
            if (line_w > 0u && line_w + sp_w + word_w <= max_w) {
                line_w += sp_w + word_w;
                p = r;
            } else {
                if (line_w > 0u) {
                    lines++;
                    line_w = 0u;
                }
                p = q;
            }
            continue;
        }
        unsigned word_w = 0u;
        const char *r = p;
        while (*r != '\0' && *r != ' ') word_w += font20_adv(*r++);
        if (line_w == 0u && word_w <= max_w) {
            line_w = word_w;
            p = r;
        } else if (line_w > 0u && line_w + word_w <= max_w) {
            line_w += word_w;
            p = r;
        } else if (line_w > 0u) {
            lines++;
            line_w = 0u;
        } else {
            while (p < r) {
                unsigned cw = font20_adv(*p);
                if (line_w > 0u && line_w + cw > max_w) {
                    lines++;
                    line_w = 0u;
                }
                line_w += cw;
                p++;
            }
        }
    }
    return lines;
}

static size_t group_w_base32(unsigned count, char *out, size_t cap) {
    size_t used = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        if (i > 0u && (i % 4u) == 0u) {
            assert(used + 1u < cap);
            out[used++] = ' ';
        }
        assert(used + 1u < cap);
        out[used++] = 'W';
    }
    out[used] = '\0';
    return used;
}

static void test_wrap_bounds(void) {
    char grouped[80];
    char win[32];

    /* 回归基线：L=19 全 W 若不截断（23 字节）在 208px 下会折成 3 行。 */
    assert(group_w_base32(19u, grouped, sizeof(grouped)) == 23u);
    assert(wrap_lines_20(grouped, OTP_VIEW_BODY_W) == 3u);

    /* L = 1..52 全 W Base32 分组经 tail_window(OTP_VIEW_SECRET_WIN_CHARS) 后恒 <= 2 行。 */
    for (unsigned len = 1u; len <= 52u; ++len) {
        size_t g_len = group_w_base32(len, grouped, sizeof(grouped));
        size_t w_len = otp_view_tail_window(grouped, OTP_VIEW_SECRET_WIN_CHARS, win, sizeof(win));
        assert(w_len <= OTP_VIEW_SECRET_WIN_CHARS);
        if (len <= 18u) {
            assert(w_len == g_len && strcmp(win, grouped) == 0);
        } else {
            assert(w_len == OTP_VIEW_SECRET_WIN_CHARS);
            assert(strncmp(win, "...", 3u) == 0);
        }
        unsigned lines = wrap_lines_20(win, OTP_VIEW_BODY_W);
        assert(lines >= 1u && lines <= 2u);
        assert(lines * OTP_VIEW_TEXT20_LINE_H <= (unsigned)(OTP_VIEW_DETAIL_Y - OTP_VIEW_BODY_Y));
    }

    /* 11..16 个最宽字形 W 经 head_ellipsis(OTP_VIEW_LINK_NAME_CHARS) 后恒为 1 行。 */
    for (unsigned len = 11u; len <= 16u; ++len) {
        char name[24];
        memset(name, 'W', len);
        name[len] = '\0';
        size_t out_len = otp_view_head_ellipsis(name, OTP_VIEW_LINK_NAME_CHARS, win, sizeof(win));
        assert(out_len == OTP_VIEW_LINK_NAME_CHARS);
        assert(wrap_lines_20(win, OTP_VIEW_BODY_W) == 1u);
    }
}

static void test_layout(void) {
    /* 6 行底块全部落在卡片内（x、y 两个方向）。 */
    assert(OTP_VIEW_ROW_X >= OTP_VIEW_CARD_X);
    assert(OTP_VIEW_ROW_X + OTP_VIEW_ROW_W <= OTP_VIEW_CARD_X + OTP_VIEW_CARD_W);
    for (unsigned i = 0u; i < OTP_VIEW_ROWS; ++i) {
        unsigned y = OTP_VIEW_ROW_Y0 + i * OTP_VIEW_ROW_STEP;
        assert(y >= OTP_VIEW_CARD_Y);
        assert(y + OTP_VIEW_ROW_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);
    }
    /* 行内文字贴在底块里。 */
    assert(OTP_VIEW_ROW_TEXT_X >= OTP_VIEW_ROW_X);
    assert(OTP_VIEW_ROW_TEXT_X + OTP_VIEW_ROW_TEXT_W <= OTP_VIEW_ROW_X + OTP_VIEW_ROW_W);
    assert(OTP_VIEW_ROW_TEXT_DY + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_ROW_H);
    assert(OTP_VIEW_ROW_TEXT_DY * 2 + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_ROW_H);

    /* 底栏两行落在屏幕内（y+21 <= 320），且两行互不重叠。 */
    assert(OTP_VIEW_HINT1_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_SCREEN_H);
    assert(OTP_VIEW_HINT2_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_SCREEN_H);
    assert(OTP_VIEW_HINT1_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_HINT2_Y);

    /* 倒计时条、名称、剩余、下一码、参数标签都落在卡片内。 */
    assert(OTP_VIEW_NAME_Y >= OTP_VIEW_CARD_Y);
    assert(OTP_VIEW_NAME_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);
    assert(OTP_VIEW_TRACK_Y >= OTP_VIEW_CARD_Y);
    assert(OTP_VIEW_TRACK_Y + OTP_VIEW_TRACK_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);
    assert(OTP_VIEW_REMAIN_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);
    assert(OTP_VIEW_NEXT_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);
    assert(OTP_VIEW_PARAM_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);

    /* 码表页各元素的纵向区间互不重叠。 */
    assert(OTP_VIEW_NAME_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CODE_Y_TOP);
    assert(OTP_VIEW_CODE_Y_TOP + OTP_VIEW_CODE_SLOT_H <= OTP_VIEW_TRACK_Y);
    assert(OTP_VIEW_TRACK_Y + OTP_VIEW_TRACK_H <= OTP_VIEW_REMAIN_Y);
    assert(OTP_VIEW_REMAIN_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_NEXT_Y);
    assert(OTP_VIEW_NEXT_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_PARAM_Y);

    /* 通用页正文/说明在卡片内;正文按两行(2*21=42px)算,不压到说明行(S4)。 */
    assert(OTP_VIEW_BODY_Y >= OTP_VIEW_CARD_Y);
    assert(OTP_VIEW_BODY_Y + 2 * OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_DETAIL_Y);
    assert(OTP_VIEW_DETAIL_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);

    /* S4:顶栏左右两个标签不重叠且都不出屏。 */
    assert(OTP_VIEW_TOP_LEFT_X + OTP_VIEW_TOP_LEFT_W <= OTP_VIEW_TOP_RIGHT_X);
    assert(OTP_VIEW_TOP_RIGHT_X + OTP_VIEW_TOP_RIGHT_W <= OTP_VIEW_SCREEN_W);

    /* S4:倒计时轨道与大号码文字区横向、纵向都不出卡片。 */
    assert(OTP_VIEW_CODE_X >= OTP_VIEW_CARD_X);
    assert(OTP_VIEW_CODE_X + OTP_VIEW_CODE_W <= OTP_VIEW_CARD_X + OTP_VIEW_CARD_W);
    assert(OTP_VIEW_CODE_Y_TOP >= OTP_VIEW_CARD_Y);
    assert(OTP_VIEW_CODE_Y_TOP + OTP_VIEW_CODE_SLOT_H <= OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H);
    assert(OTP_VIEW_TRACK_X >= OTP_VIEW_CARD_X);
    assert(OTP_VIEW_TRACK_X + OTP_VIEW_TRACK_W <= OTP_VIEW_CARD_X + OTP_VIEW_CARD_W);

    /* 卡片自身落在屏幕里。 */
    assert(OTP_VIEW_CARD_X + OTP_VIEW_CARD_W <= OTP_VIEW_SCREEN_W);
    assert(OTP_VIEW_CARD_Y + OTP_VIEW_CARD_H <= OTP_VIEW_SCREEN_H);
    /* 顶栏不压卡片。 */
    assert(OTP_VIEW_TOP_Y + OTP_VIEW_TEXT20_LINE_H <= OTP_VIEW_CARD_Y);
}

int main(void) {
    test_list_keep();
    test_move();
    test_first_fit();
    test_countdown();
    test_code_font_tiers();
    test_mask_code();
    test_head_ellipsis();
    test_tail_window();
    test_wrap_bounds();
    test_layout();
    puts("otp_view: list/move/fit/countdown/tiers/mask/head/tail/wrap/layout PASS");
    return 0;
}
