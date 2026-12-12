// tests/test_pw_link.c - host tests for the 电脑联机 line protocol (pure
// parser/formatters in main/pw_link.c). Compiled by tools/validate.sh without
// ESP-IDF/LVGL, in the style of tests/test_pw_core.c. The Chinese reason
// strings are asserted as exact literals so the wire protocol stays pinned
// independently of the STR_ macros used by the firmware.
#include "pw_core.h"
#include "pw_link.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

static const uint8_t DEMO_SEED[16] = {0x50, 0x57, 0x43, 0x41, 0x52, 0x44,
                                      0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0x00};

/* Parse convenience: returns the reason string (or NULL like the API does). */
static const char *parse_err(const char *line, pw_link_msg_t *msg) {
    const char *err = (const char *)(uintptr_t)0x1;  // sentinel: parser must set
    bool ok = pw_link_parse(line, msg, &err);
    expect(!ok, "line should not parse");
    return err;
}

static void test_empty_and_unknown(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    expect(!pw_link_parse("", &msg, &err) && err == NULL,
           "empty line returns false with *err == NULL (ignore silently)");
    err = (const char *)(uintptr_t)0x1;
    expect(!pw_link_parse("   ", &msg, &err) && err == NULL,
           "blank line is treated as empty");
    expect(!pw_link_parse(NULL, &msg, &err) && err == NULL,
           "NULL line is ignored");
    expect(strcmp(parse_err("FOO", &msg), "未知指令") == 0,
           "unknown verb answers 未知指令");
    expect(strcmp(parse_err("LISTX", &msg), "未知指令") == 0,
           "verb prefix is not a verb");
    expect(strcmp(parse_err("TIME?", &msg), "未知指令") == 0,
           "OTP-era verbs are not accepted");
}

static void test_list_export_card(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    expect(pw_link_parse("LIST", &msg, &err) &&
               msg.cmd == PW_LINK_CMD_LIST && err == NULL,
           "LIST parses");
    expect(pw_link_parse("list", &msg, &err) && msg.cmd == PW_LINK_CMD_LIST,
           "verbs are case-insensitive");
    expect(pw_link_parse("LIST   ", &msg, &err) && msg.cmd == PW_LINK_CMD_LIST,
           "trailing blanks are stripped before the verb check");
    expect(strcmp(parse_err("LIST X", &msg), "名称或参数非法") == 0,
           "LIST takes no arguments");
    expect(pw_link_parse("EXPORT", &msg, &err) && msg.cmd == PW_LINK_CMD_EXPORT,
           "EXPORT parses");
    expect(strcmp(parse_err("EXPORT 1", &msg), "名称或参数非法") == 0,
           "EXPORT takes no arguments");
    expect(pw_link_parse("card\r", &msg, &err) && msg.cmd == PW_LINK_CMD_CARD,
           "CARD parses and drops a stray CR");
    expect(strcmp(parse_err("CARD x", &msg), "名称或参数非法") == 0,
           "CARD takes no arguments");
}

static void test_add(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    expect(pw_link_parse("ADD GITHUB PW 1 A 8", &msg, &err),
           "ADD parses");
    expect(msg.cmd == PW_LINK_CMD_ADD, "ADD sets its verb");
    expect(strcmp(msg.site.name, "GITHUB") == 0, "ADD keeps the name");
    expect(msg.site.mode == (uint8_t)PW_MODE_STD, "PW mode is STD");
    expect(msg.site.row == 0u && msg.site.col == 0u && msg.site.len == 8u,
           "ADD row/col/len are 0-based");
    expect(pw_site_valid(&msg.site), "ADD result passes pw_site_valid");

    expect(pw_link_parse("add github pw 1 a 8", &msg, &err) &&
               strcmp(msg.site.name, "GITHUB") == 0,
           "lowercase verbs and names fold to uppercase");
    expect(pw_link_parse("ADD MY SITE PIN 8 J 6", &msg, &err) &&
               strcmp(msg.site.name, "MY SITE") == 0 &&
               msg.site.mode == (uint8_t)PW_MODE_PIN && msg.site.row == 7u &&
               msg.site.col == 9u && msg.site.len == 6u,
           "names may contain spaces; 4th-from-end token is the mode");
    expect(pw_link_parse("ADD  GITHUB  PW 1 A 8", &msg, &err) &&
               strcmp(msg.site.name, "GITHUB") == 0,
           "name region is trimmed on both ends");
    expect(pw_link_parse("ADD AB-CD. E PW 2 C 16", &msg, &err) &&
               strcmp(msg.site.name, "AB-CD. E") == 0 && msg.site.len == 16u,
           "wheel punctuation (- . space) is accepted");

    // 越界按模式区分:PW 4-16,PIN 4-6
    expect(pw_link_parse("ADD A PW 1 A 16", &msg, &err), "PW len 16 is valid");
    expect(strcmp(parse_err("ADD A PW 1 A 17", &msg), "名称或参数非法") == 0,
           "PW len 17 is rejected");
    expect(pw_link_parse("ADD A PIN 1 A 6", &msg, &err), "PIN len 6 is valid");
    expect(strcmp(parse_err("ADD A PIN 1 A 7", &msg), "名称或参数非法") == 0,
           "PIN len 7 is rejected");
    expect(strcmp(parse_err("ADD A PIN 1 A 3", &msg), "名称或参数非法") == 0,
           "len 3 is rejected for both modes");
    expect(strcmp(parse_err("ADD A PW 9 A 8", &msg), "名称或参数非法") == 0,
           "row 9 is rejected");
    expect(strcmp(parse_err("ADD A PW 0 A 8", &msg), "名称或参数非法") == 0,
           "row 0 is rejected");
    expect(strcmp(parse_err("ADD A PW 1 K 8", &msg), "名称或参数非法") == 0,
           "column K is rejected");
    expect(strcmp(parse_err("ADD A PW 1 1 8", &msg), "名称或参数非法") == 0,
           "column must be a letter");
    expect(strcmp(parse_err("ADD A PW 1 A", &msg), "名称或参数非法") == 0,
           "missing length is rejected");
    expect(strcmp(parse_err("ADD A PW 1 A 8 9", &msg), "名称或参数非法") == 0,
           "extra token shifts the mode window and is rejected");
    expect(strcmp(parse_err("ADD", &msg), "名称或参数非法") == 0,
           "ADD without arguments is rejected");

    // 名称:字符集/空/超长
    expect(strcmp(parse_err("ADD GI*HUB PW 1 A 8", &msg), "名称或参数非法") == 0,
           "off-wheel name character is rejected");
    expect(strcmp(parse_err("ADD PW 1 A 8", &msg), "名称或参数非法") == 0,
           "empty name is rejected");
    expect(strcmp(parse_err("ADD   PW 1 A 8", &msg), "名称或参数非法") == 0,
           "blank name is rejected");
    // N14:名称区全为空格(多个空白记号)同样拒收,且报的是参数非法而不是
    // 未知指令(动词已被识别)
    expect(strcmp(parse_err("ADD        PW 1 A 8", &msg),
                  "名称或参数非法") == 0,
           "an all-space name region is rejected");
    expect(strcmp(parse_err("ADD         PIN 1 A 6", &msg),
                  "名称或参数非法") == 0,
           "an all-space name region is rejected for PIN too");
    expect(strcmp(parse_err("ADD NINECHARS PW 1 A 8", &msg),
                  "名称或参数非法") == 0,
           "9-character name is rejected");
    expect(pw_link_parse("ADD EIGHTCHR PW 1 A 8", &msg, &err) &&
               strcmp(msg.site.name, "EIGHTCHR") == 0,
           "8-character name is accepted");
    expect(strcmp(parse_err("ADD GITHUB PW X A 8", &msg),
                  "名称或参数非法") == 0,
           "row must be numeric");
    expect(strcmp(parse_err("ADD GITHUB XX 1 A 8", &msg),
                  "名称或参数非法") == 0,
           "mode must be PW or PIN");
}

static void test_set_del(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    expect(pw_link_parse("SET GITHUB PIN 3 E 4", &msg, &err) &&
               msg.cmd == PW_LINK_CMD_SET && strcmp(msg.site.name, "GITHUB") == 0 &&
               msg.site.mode == (uint8_t)PW_MODE_PIN && msg.site.row == 2u &&
               msg.site.col == 4u && msg.site.len == 4u,
           "SET parses like ADD");
    expect(strcmp(parse_err("SET", &msg), "名称或参数非法") == 0,
           "SET without arguments is rejected");
    expect(pw_link_parse("DEL MY SITE", &msg, &err) &&
               msg.cmd == PW_LINK_CMD_DEL && strcmp(msg.site.name, "MY SITE") == 0,
           "DEL takes the whole tail as the name");
    expect(pw_link_parse("del github ", &msg, &err) &&
               strcmp(msg.site.name, "GITHUB") == 0,
           "DEL trims trailing blanks");
    expect(strcmp(parse_err("DEL", &msg), "名称或参数非法") == 0,
           "DEL without a name is rejected");
    expect(strcmp(parse_err("DEL GI*HUB", &msg), "名称或参数非法") == 0,
           "DEL validates the name charset");
}

/* A2:解析器入口折叠名称内的连续空格(8 字符上限按折叠后计)。查重与回显
 * 都按折叠后的名称比较:库里已有 A B 时,ADD A  B 解析出相同的 "A B",
 * stage_add_site 的 strcmp 查重因此回「名称重复」;DEL A  B 也能命中。 */
static void test_name_space_fidelity(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    expect(pw_link_parse("ADD A  B PW 1 A 8", &msg, &err) &&
               strcmp(msg.site.name, "A B") == 0,
           "interior double spaces fold to one at the parser entry");
    expect(pw_link_parse("SET   A  B   PW 1 A 8", &msg, &err) &&
               strcmp(msg.site.name, "A B") == 0,
           "name region is trimmed and folded");
    pw_link_msg_t single;
    expect(pw_link_parse("ADD A B PW 2 C 8", &single, &err) &&
               strcmp(single.site.name, "A B") == 0 &&
               strcmp(msg.site.name, single.site.name) == 0,
           "A  B and A B parse to the same name: dedup would answer 名称重复");
    expect(pw_link_parse("DEL A  B", &msg, &err) &&
               strcmp(msg.site.name, "A B") == 0,
           "DEL folds too and hits a stored 'A B' by strcmp");
    expect(pw_link_parse("ADD ABCD  EFG PW 1 A 8", &msg, &err) &&
               strcmp(msg.site.name, "ABCD EFG") == 0,
           "a name folding to exactly 8 chars is accepted");
    expect(strcmp(parse_err("ADD ABCDE  FGH PW 1 A 8", &msg),
                  "名称或参数非法") == 0,
           "a folded name beyond 8 chars is rejected");
    // 既有行为:后四个记号之间多出的空格会挤进记号本体("PW "),解析拒绝
    expect(strcmp(parse_err("ADD A PW  1 A 8", &msg), "名称或参数非法") == 0,
           "extra space inside the fixed tokens is rejected");
}

/* 顺手核对:SEED 的 32 位 hex 大小写都接受(规范化为小写后校验),CRC 两位
 * hex 同样大小写均可。 */
static void test_seed_hex_case_folding(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    static const uint8_t seed[PW_SEED_BYTES] = {0xab, 0xcd, 0xef, 0x12, 0x34,
                                                0x56, 0x78, 0x9a, 0xbc, 0xde,
                                                0xf0, 0x11, 0x22, 0x33, 0x44,
                                                0x55};
    char lower[2u * PW_SEED_BYTES + 1u];
    char upper[sizeof(lower)];
    char line[PW_LINK_LINE_MAX];
    pw_seed_hex(seed, lower);
    for (uint32_t i = 0u; i < 2u * PW_SEED_BYTES; i++) {
        const char c = lower[i];
        upper[i] = (c >= 'a' && c <= 'f') ? (char)(c - 'a' + 'A') : c;
    }
    upper[2u * PW_SEED_BYTES] = '\0';
    expect(strcmp(upper, lower) != 0, "test seed hex really contains letters");
    snprintf(line, sizeof(line), "SEED %s", upper);
    expect(pw_link_parse(line, &msg, &err) && msg.cmd == PW_LINK_CMD_SEED &&
               memcmp(msg.seed, seed, PW_SEED_BYTES) == 0,
           "all-uppercase seed hex folds to the same bytes");
    snprintf(line, sizeof(line), "SEED %s %02x", upper,
             (unsigned)pw_seed_crc8(seed));
    expect(pw_link_parse(line, &msg, &err) && msg.cmd == PW_LINK_CMD_SEED,
           "uppercase seed hex with CRC parses");
}

static void test_seed(void) {
    pw_link_msg_t msg;
    const char *err = NULL;
    char line[PW_LINK_LINE_MAX];

    expect(pw_link_parse("SEED 50574341524400010000000000000000", &msg, &err),
           "SEED without CRC parses");
    expect(msg.cmd == PW_LINK_CMD_SEED &&
               memcmp(msg.seed, DEMO_SEED, PW_SEED_BYTES) == 0,
           "SEED fills the candidate seed");

    expect(pw_link_parse("SEED 50574341524400010000000000000000 6c", &msg, &err),
           "SEED with lowercase CRC parses");
    expect(pw_link_parse("SEED 50574341524400010000000000000000 6C", &msg, &err),
           "SEED CRC is case-insensitive");

    expect(strcmp(parse_err("SEED 50574341524400010000000000000000 ff", &msg),
                  "种子非法") == 0,
           "wrong CRC is rejected");
    expect(strcmp(parse_err("SEED 5057434152440001000000000000000000", &msg),
                  "种子非法") == 0,
           "33-hex-digit seed is rejected");
    expect(strcmp(parse_err("SEED 5057434152440001000000000000000g", &msg),
                  "种子非法") == 0,
           "non-hex seed character is rejected");
    expect(strcmp(parse_err("SEED 00000000000000000000000000000000", &msg),
                  "种子非法") == 0,
           "all-zero seed is rejected");
    expect(strcmp(parse_err("SEED 00000000000000000000000000000000 00", &msg),
                  "种子非法") == 0,
           "all-zero seed with matching CRC is still rejected");
    expect(strcmp(parse_err("SEED 50574341524400010000000000000000 6c 7", &msg),
                  "种子非法") == 0,
           "third SEED token is rejected");
    expect(strcmp(parse_err("SEED", &msg), "种子非法") == 0,
           "SEED without arguments is rejected");
    expect(pw_link_parse("SEED 50574341524400010000000000000000 ", &msg, &err),
           "trailing blank is transport noise: parses as SEED without CRC");
    expect(strcmp(parse_err("SEED 5057434152440001000000000000000G", &msg),
                  "种子非法") == 0,
           "non-hex seed character is rejected (position 32)");

    // 大写 A-F 的种子 hex 也接受(规范化为小写后再过 pw_seed_from_hex)
    snprintf(line, sizeof(line), "SEED 5057434152440001000000000000000A");
    expect(pw_link_parse(line, &msg, &err),
           "uppercase seed hex A-F is accepted");

    // 格式化 -> 再解析往返
    char out[64];
    expect(pw_link_format_seed(DEMO_SEED, out, sizeof(out)),
           "format_seed succeeds");
    expect(strcmp(out, "SEED 50574341524400010000000000000000 6c\n") == 0,
           "SEED line is lowercase hex + lowercase CRC with newline");
    err = NULL;
    expect(pw_link_parse(out, &msg, &err) && msg.cmd == PW_LINK_CMD_SEED &&
               memcmp(msg.seed, DEMO_SEED, PW_SEED_BYTES) == 0,
           "formatted SEED line round-trips through the parser");
}

static void test_long_line(void) {
    pw_link_msg_t msg;
    char line[128];
    memset(line, 'A', sizeof(line));
    line[sizeof(line) - 1u] = '\0';
    expect(strcmp(parse_err(line, &msg), "行太长") == 0,
           "over-long line answers 行太长");
    // 96 字节含结束符:95 个内容字节是上限,不得报行太长
    memset(line, 'A', 95u);
    line[95u] = '\0';
    expect(strlen(line) == 95u,
           "95 content bytes fit the 96-byte line budget");
    const char *err = NULL;
    (void)pw_link_parse(line, &msg, &err);
    expect(strcmp(err, "行太长") != 0,
           "a 95-byte content line is not rejected as too long");
}

static void test_formats(void) {
    pw_site_t site;
    memset(&site, 0, sizeof(site));
    snprintf(site.name, sizeof(site.name), "GITHUB");
    site.row = 0u;
    site.col = 0u;
    site.len = 8u;
    site.mode = (uint8_t)PW_MODE_STD;

    char out[PW_LINK_LINE_MAX];
    expect(pw_link_format_list(&site, 3u, out, sizeof(out)) &&
               strcmp(out, "LIST 3 GITHUB PW 1 A 8\n") == 0,
           "LIST line: 1-based index, uppercase column, newline");
    expect(pw_link_format_site(&site, out, sizeof(out)) &&
               strcmp(out, "SITE GITHUB PW 1 A 8\n") == 0,
           "SITE line matches the EXPORT body shape");

    site.mode = (uint8_t)PW_MODE_PIN;
    site.row = 7u;
    site.col = 9u;
    site.len = 6u;
    expect(pw_link_format_list(&site, 1u, out, sizeof(out)) &&
               strcmp(out, "LIST 1 GITHUB PIN 8 J 6\n") == 0,
           "PIN sites render as PIN with 1-8 rows and A-J columns");

    // 解析 -> 格式化 -> 再解析(把格式化出的参数回填成 ADD 行)
    pw_link_msg_t msg;
    const char *err = NULL;
    expect(pw_link_parse("ADD MY SITE PW 2 C 12", &msg, &err),
           "site with spaces parses");
    expect(pw_link_format_list(&msg.site, 2u, out, sizeof(out)) &&
               strcmp(out, "LIST 2 MY SITE PW 2 C 12\n") == 0,
           "spaced name round-trips through format_list verbatim");
    char add_line[PW_LINK_LINE_MAX];
    snprintf(add_line, sizeof(add_line), "ADD %.90s", out + 7u);  // strip "LIST 2 "
    pw_link_msg_t re;
    expect(pw_link_parse(add_line, &re, &err) &&
               strcmp(re.site.name, msg.site.name) == 0 &&
               re.site.mode == msg.site.mode && re.site.row == msg.site.row &&
               re.site.col == msg.site.col && re.site.len == msg.site.len,
           "format -> reparse yields the identical site");

    // cap 太小要失败,不能截断输出
    char tiny[8];
    expect(!pw_link_format_list(&site, 1u, tiny, sizeof(tiny)),
           "format_list refuses a too-small buffer");
    expect(!pw_link_format_site(NULL, out, sizeof(out)),
           "format_site rejects NULL site");
    expect(!pw_link_format_card_row("SHORT", 1u, out, sizeof(out)),
           "format_card_row requires exactly 10 characters");
    expect(!pw_link_format_seed(NULL, out, sizeof(out)),
           "format_seed rejects NULL seed");
}

static void test_card_rows(void) {
    char card[PW_ROWS_N][PW_COLS_N + 1u];
    pw_card_build(DEMO_SEED, card);
    char out[PW_LINK_LINE_MAX];
    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        expect(pw_link_format_card_row(card[r], r + 1u, out, sizeof(out)),
               "card row formats");
        char want[PW_COLS_N + 16u];
        snprintf(want, sizeof(want), "CARD %u %s\n", (unsigned)(r + 1u),
                 card[r]);
        expect(strcmp(out, want) == 0,
               "CARD line is the pw_card_build row verbatim");
    }
}

/* A1/B11:组帧累加器。两个传输层共用,这里钉住分帧语义。 */
static void feed_bytes(pw_line_acc_t *acc, const char *s, size_t n,
                       unsigned *ready, unsigned *too_long) {
    for (size_t i = 0; i < n; i++) {
        pw_line_result_t r = pw_line_feed(acc, (uint8_t)s[i]);
        if (r == PW_LINE_READY) {
            if (ready) (*ready)++;
        } else if (r == PW_LINE_TOO_LONG) {
            if (too_long) (*too_long)++;
        } else {
            expect(r == PW_LINE_NONE, "feed only returns the three states");
        }
    }
}

static void feed_cstr(pw_line_acc_t *acc, const char *s, unsigned *ready,
                      unsigned *too_long) {
    feed_bytes(acc, s, strlen(s), ready, too_long);
}

static void test_line_acc_basic(void) {
    pw_line_acc_t acc;
    pw_line_reset(&acc);
    expect(acc.fill == 0u && !acc.discarding, "reset starts empty");
    expect(pw_line_feed(NULL, 'x') == PW_LINE_NONE,
           "NULL accumulator is absorbed safely");

    // 分多次喂入拼行;NUL 是普通内容字节,不提前截断
    unsigned ready = 0u;
    expect(pw_line_feed(&acc, (uint8_t)'L') == PW_LINE_NONE, "byte 1 absorbed");
    feed_cstr(&acc, "IST", &ready, NULL);
    expect(ready == 0u, "no line before the terminator");
    expect(pw_line_feed(&acc, (uint8_t)'\n') == PW_LINE_READY,
           "LF completes the line");
    expect(strcmp(acc.buf, "LIST") == 0, "completed line is NUL-terminated");

    // CRLF 算一个行尾
    pw_line_reset(&acc);
    ready = 0u;
    feed_cstr(&acc, "CARD\r\n", &ready, NULL);
    expect(ready == 1u && strcmp(acc.buf, "CARD") == 0,
           "CRLF terminates exactly one line");

    // 单独 CR 也是行尾
    pw_line_reset(&acc);
    ready = 0u;
    feed_cstr(&acc, "LIST\r", &ready, NULL);
    expect(ready == 1u && strcmp(acc.buf, "LIST") == 0, "lone CR ends a line");

    // 空行不报告
    pw_line_reset(&acc);
    ready = 0u;
    feed_cstr(&acc, "\n\r\n", &ready, NULL);
    expect(ready == 0u, "empty lines are not reported");

    // 中间夹 NUL 字节
    pw_line_reset(&acc);
    ready = 0u;
    feed_cstr(&acc, "A", &ready, NULL);
    expect(pw_line_feed(&acc, 0u) == PW_LINE_NONE, "NUL inside a line absorbed");
    feed_cstr(&acc, "B\n", &ready, NULL);
    expect(ready == 1u && memcmp(acc.buf, "A\0B", 4u) == 0,
           "NUL is kept as content, the line ends at the terminator");
}

static void test_line_acc_too_long(void) {
    static char big[256];
    pw_line_acc_t acc;

    // 95 个内容字节:上限内,正常交付
    pw_line_reset(&acc);
    memset(big, 'A', 95u);
    unsigned ready = 0u;
    unsigned too_long = 0u;
    feed_bytes(&acc, big, 95u, &ready, &too_long);
    feed_cstr(&acc, "\n", &ready, &too_long);
    expect(ready == 1u && too_long == 0u && strlen(acc.buf) == 95u,
           "95 content bytes still deliver one line");

    // 96/97/200 字节:各只报一次 TOO_LONG,行不交付
    static const size_t lens[3] = {96u, 97u, 200u};
    for (unsigned k = 0u; k < 3u; k++) {
        pw_line_reset(&acc);
        ready = 0u;
        too_long = 0u;
        memset(big, 'A', lens[k]);
        feed_bytes(&acc, big, lens[k], &ready, &too_long);
        expect(too_long == 1u, "an over-long line reports TOO_LONG once");
        feed_cstr(&acc, "\n", &ready, &too_long);
        expect(ready == 0u, "the over-long line itself is never delivered");
        expect(acc.fill == 0u && !acc.discarding,
               "after the over-long line the accumulator is clean again");
    }

    // 尾部是合法指令的超长行:超长部分丢弃,该指令不得产出
    pw_line_reset(&acc);
    ready = 0u;
    too_long = 0u;
    memset(big, 'A', 96u);
    feed_bytes(&acc, big, 96u, &ready, &too_long);
    feed_cstr(&acc, "DEL X\n", &ready, &too_long);
    expect(too_long == 1u && ready == 0u,
           "trailing 'DEL X' of an over-long line is discarded with it");
    expect(strcmp(acc.buf, "DEL X") != 0,
           "the accumulator never holds the discarded tail");
    // 下一行恢复正常
    feed_cstr(&acc, "DEL X\n", &ready, &too_long);
    expect(ready == 1u && strcmp(acc.buf, "DEL X") == 0,
           "the next real line still delivers");

    // N14:95 字节行后接 CRLF 也只交付一行(CR 与 LF 算一个行尾)
    pw_line_reset(&acc);
    ready = 0u;
    too_long = 0u;
    memset(big, 'A', 95u);
    feed_bytes(&acc, big, 95u, &ready, &too_long);
    feed_cstr(&acc, "\r\n", &ready, &too_long);
    expect(ready == 1u && too_long == 0u && strlen(acc.buf) == 95u,
           "a 95-byte line terminated by CRLF delivers exactly one line");

    // N14:连续两条超长行各报告一次 TOO_LONG,两条都不交付
    pw_line_reset(&acc);
    ready = 0u;
    too_long = 0u;
    memset(big, 'A', 96u);
    feed_bytes(&acc, big, 96u, &ready, &too_long);
    feed_cstr(&acc, "\n", &ready, &too_long);
    feed_bytes(&acc, big, 96u, &ready, &too_long);
    feed_cstr(&acc, "\n", &ready, &too_long);
    expect(too_long == 2u,
           "each of two consecutive over-long lines reports TOO_LONG once");
    expect(ready == 0u,
           "neither consecutive over-long line is delivered");
    expect(acc.fill == 0u && !acc.discarding,
           "the accumulator is clean after two over-long lines");

    // N14:以 CR 结尾的超长行同样只报一次,CR 后累加器清空
    pw_line_reset(&acc);
    ready = 0u;
    too_long = 0u;
    feed_bytes(&acc, big, 96u, &ready, &too_long);
    feed_cstr(&acc, "\r", &ready, &too_long);
    expect(too_long == 1u && ready == 0u,
           "a CR-terminated over-long line reports TOO_LONG once");
    expect(acc.fill == 0u && !acc.discarding,
           "the accumulator is clean after the CR-terminated over-long line");
    // CR 之后紧跟的合法行正常交付
    feed_cstr(&acc, "CARD\r", &ready, &too_long);
    expect(ready == 1u && strcmp(acc.buf, "CARD") == 0,
           "a real line after the CR-terminated over-long line delivers");
}

int main(void) {
    test_empty_and_unknown();
    test_list_export_card();
    test_add();
    test_set_del();
    test_name_space_fidelity();
    test_seed();
    test_seed_hex_case_folding();
    test_long_line();
    test_line_acc_basic();
    test_line_acc_too_long();
    test_formats();
    test_card_rows();
    if (failures == 0) {
        printf("test_pw_link: all pass\n");
        return 0;
    }
    printf("test_pw_link: %d failure(s)\n", failures);
    return 1;
}
