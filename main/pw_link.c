// main/pw_link.c - 电脑联机 line protocol parser and formatters. PURE C.
// Host-testable: no IDF/LVGL includes. Names are normalized and validated
// through the same rules as on-device typing (PW_NAME_CHARSET, PW_NAME_MAX),
// so the link channel can never create a site the device cannot reproduce.
// Error reason strings come from the generated pwcard_strings.h so the
// protocol text and the glyph audit stay single-sourced.
#include "pw_link.h"
#include "pwcard_strings.h"

#include <stdio.h>
#include <string.h>

static char ascii_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/* Verb comparison: ASCII-only case folding. */
static bool ci_equal(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (ascii_upper(*a) != ascii_upper(*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void pw_line_reset(pw_line_acc_t *acc) {
    if (!acc) return;
    acc->fill = 0u;
    acc->discarding = false;
}

pw_line_result_t pw_line_feed(pw_line_acc_t *acc, uint8_t ch) {
    if (!acc) return PW_LINE_NONE;
    if (ch == '\r' || ch == '\n') {  // CR/LF 都结束一行(CRLF 算一个)
        const bool discard = acc->discarding;
        acc->discarding = false;
        if (discard || acc->fill == 0u) {
            acc->fill = 0u;  // 超长行不交付 / 空行不报告
            return PW_LINE_NONE;
        }
        acc->buf[acc->fill] = '\0';
        acc->fill = 0u;
        return PW_LINE_READY;
    }
    if (acc->discarding) return PW_LINE_NONE;  // 超长行余下字节继续丢弃
    if (acc->fill + 1u >= PW_LINK_LINE_MAX) {
        acc->discarding = true;  // 首次超长:只报一次,丢到行尾
        return PW_LINE_TOO_LONG;
    }
    acc->buf[acc->fill++] = (char)ch;
    return PW_LINE_NONE;
}

/* 名称规范化:trim 首尾空格、内部连续空格折叠为一个,ASCII 小写转大写,只
 * 接受 PW_NAME_CHARSET(A-Z 0-9 - . 空格);结果为空或折叠后超过 PW_NAME_MAX
 * 字符拒收。折叠后查重/回显都按同一形状,ADD A  B 因此拦得住库里已有的
 * A B。 */
static bool normalize_name(const char *in, size_t n, char *out,
                           const char **err) {
    *err = STR_ERR_SITE_INVALID;
    size_t begin = 0u;
    size_t end = n;
    while (begin < end && in[begin] == ' ') begin++;
    while (end > begin && in[end - 1u] == ' ') end--;
    size_t w = 0u;
    bool pending_space = false;
    for (size_t i = begin; i < end; i++) {
        char c = ascii_upper(in[i]);
        if (!strchr(PW_NAME_CHARSET, c)) return false;
        if (c == ' ') {
            pending_space = true;
            continue;
        }
        if (pending_space) {
            if (w >= PW_NAME_MAX) return false;
            out[w++] = ' ';
            pending_space = false;
        }
        if (w >= PW_NAME_MAX) return false;  // 上界防御无 NUL 数据
        out[w++] = c;
    }
    out[w] = '\0';
    return w > 0u;
}

/* 规范十进制:纯数字、最多 2 位(行 1-8、长度 4-16 都装得下)。 */
static bool parse_uint(const char *s, size_t n, uint32_t *out) {
    if (n == 0u || n > 2u) return false;
    uint32_t v = 0u;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return true;
}

static bool parse_col(const char *s, size_t n, uint8_t *out) {
    if (n != 1u) return false;
    char c = ascii_upper(s[0]);
    if (c < 'A' || c > 'J') return false;
    *out = (uint8_t)(c - 'A');
    return true;
}

static bool parse_mode(const char *s, size_t n, uint8_t *out) {
    if (n == 2u && ascii_upper(s[0]) == 'P' && ascii_upper(s[1]) == 'W') {
        *out = (uint8_t)PW_MODE_STD;
        return true;
    }
    if (n == 3u && ascii_upper(s[0]) == 'P' && ascii_upper(s[1]) == 'I' &&
        ascii_upper(s[2]) == 'N') {
        *out = (uint8_t)PW_MODE_PIN;
        return true;
    }
    return false;
}

/* ADD/SET 参数表:<名称> <模式> <行> <列> <长度>。名称可含空格:「模式」
 * 记号是从行尾往前数第 4 个空格分隔记号,名称 = 动词之后到该记号之前的
 * 文本(trim 后)。 */
static bool parse_site_tail(char *rest, pw_link_msg_t *msg, const char **err) {
    size_t len = strlen(rest);
    size_t pos[4];  // 后 4 个记号的起始下标:pos[0]=长度 [1]=列 [2]=行 [3]=模式
    size_t i = len;
    for (int k = 0; k < 4; ++k) {  // 从行尾往前数:k=0 最先扫到「长度」
        while (i > 0u && rest[i - 1u] == ' ') --i;
        if (i == 0u) {  // 参数不足 4 个
            *err = STR_ERR_SITE_INVALID;
            return false;
        }
        while (i > 0u && rest[i - 1u] != ' ') --i;
        pos[k] = i;
    }
    /* 记号是极大非空格段:每个记号前一个字符必为空格,就地断开。 */
    for (int k = 0; k < 4; ++k) {
        if (pos[k] > 0u) rest[pos[k] - 1u] = '\0';
    }

    const char *mode_tok = rest + pos[3];
    const char *row_tok = rest + pos[2];
    const char *col_tok = rest + pos[1];
    const char *len_tok = rest + pos[0];

    uint8_t mode = 0u;
    uint32_t row = 0u;
    uint8_t col = 0u;
    uint32_t pw_len = 0u;
    if (!parse_mode(mode_tok, strlen(mode_tok), &mode) ||
        !parse_uint(row_tok, strlen(row_tok), &row) ||
        !parse_col(col_tok, strlen(col_tok), &col) ||
        !parse_uint(len_tok, strlen(len_tok), &pw_len)) {
        *err = STR_ERR_SITE_INVALID;
        return false;
    }
    /* 名称区 = [0, pos[3]):pos[3]==0 表示名称为空。 */
    size_t name_len = pos[3] > 0u ? pos[3] - 1u : 0u;
    if (!normalize_name(rest, name_len, msg->site.name, err)) return false;
    if (row < 1u || row > PW_ROWS_N) {
        *err = STR_ERR_SITE_INVALID;
        return false;
    }
    uint32_t lo = mode == (uint8_t)PW_MODE_PIN ? PW_PIN_LEN_MIN : PW_LEN_MIN;
    uint32_t hi = mode == (uint8_t)PW_MODE_PIN ? PW_PIN_LEN_MAX : PW_LEN_MAX;
    if (pw_len < lo || pw_len > hi) {
        *err = STR_ERR_SITE_INVALID;
        return false;
    }
    msg->site.row = (uint8_t)(row - 1u);
    msg->site.col = col;
    msg->site.len = (uint8_t)pw_len;
    msg->site.mode = mode;
    /* 解析结果必须再过 pw_site_valid(与设备录入同一道闸)。 */
    if (!pw_site_valid(&msg->site)) {
        *err = STR_ERR_SITE_INVALID;
        return false;
    }
    return true;
}

/* SEED <32 位 hex> [<2 位 CRC hex>];hex 非法、CRC 与计算值不符(大小写均
 * 接受)、全零种子,均视为种子非法。 */
static bool parse_seed(char *rest, pw_link_msg_t *msg, const char **err) {
    *err = STR_ERR_SEED_INVALID;
    size_t n = strlen(rest);
    size_t hex_end = n;
    for (size_t i = 0; i < n; i++) {
        if (rest[i] == ' ') {
            hex_end = i;
            break;
        }
    }
    if (hex_end != 2u * PW_SEED_BYTES) return false;

    /* EXPORT 回显小写 hex;主机手抄大写 A-F 也接受。 */
    char hex[2u * PW_SEED_BYTES + 1u];
    for (size_t i = 0; i < hex_end; i++) hex[i] = ascii_lower(rest[i]);
    hex[hex_end] = '\0';
    if (!pw_seed_from_hex(hex, msg->seed)) return false;

    bool all_zero = true;
    for (uint32_t i = 0; i < PW_SEED_BYTES; i++) {
        if (msg->seed[i] != 0u) all_zero = false;
    }
    if (all_zero) return false;

    if (rest[hex_end] != '\0') {  // 可选 CRC:2 位 hex,大小写均可
        const char *crc = rest + hex_end + 1u;
        if (*crc == '\0' || strchr(crc, ' ') != NULL) return false;
        if (strlen(crc) != 2u) return false;
        int hi = hex_value(crc[0]);
        int lo = hex_value(crc[1]);
        if (hi < 0 || lo < 0) return false;
        if ((uint8_t)((hi << 4) | lo) != pw_seed_crc8(msg->seed)) return false;
    }
    msg->cmd = PW_LINK_CMD_SEED;
    return true;
}

bool pw_link_parse(const char *line, pw_link_msg_t *msg, const char **err) {
    *err = NULL;
    if (!line || !msg) return false;
    memset(msg, 0, sizeof(*msg));

    size_t len = strlen(line);
    if (len == 0u) return false;  // 空行:忽略不回(*err 保持 NULL)
    if (len >= PW_LINK_LINE_MAX) {
        *err = STR_ERR_LINE_LONG;
        return false;
    }
    char buf[PW_LINK_LINE_MAX];
    memcpy(buf, line, len + 1u);
    /* 传输层已滤行结束符;这里防御尾部 \r/\n/空白(含格式化行带 \n 的直接
     * 回环;尾部空白行同样视为空行)。 */
    while (len > 0u && (buf[len - 1u] == '\r' || buf[len - 1u] == '\n' ||
                        buf[len - 1u] == ' ' || buf[len - 1u] == '\t')) {
        buf[--len] = '\0';
    }
    if (len == 0u) return false;

    char *rest = NULL;
    char *sp = strchr(buf, ' ');
    if (sp) {
        *sp = '\0';
        rest = sp + 1;
    }

    if (ci_equal(buf, "LIST")) {
        if (rest && *rest) {
            *err = STR_ERR_SITE_INVALID;
            return false;
        }
        msg->cmd = PW_LINK_CMD_LIST;
        return true;
    }
    if (ci_equal(buf, "ADD") || ci_equal(buf, "SET")) {
        if (!rest || !*rest) {
            *err = STR_ERR_SITE_INVALID;
            return false;
        }
        if (!parse_site_tail(rest, msg, err)) return false;
        msg->cmd = ci_equal(buf, "ADD") ? PW_LINK_CMD_ADD : PW_LINK_CMD_SET;
        return true;
    }
    if (ci_equal(buf, "DEL")) {
        if (!rest || !*rest) {
            *err = STR_ERR_SITE_INVALID;
            return false;
        }
        /* DEL 的名称 = 动词之后的全部文本(trim)。 */
        if (!normalize_name(rest, strlen(rest), msg->site.name, err)) {
            return false;
        }
        msg->cmd = PW_LINK_CMD_DEL;
        return true;
    }
    if (ci_equal(buf, "EXPORT")) {
        if (rest && *rest) {
            *err = STR_ERR_SITE_INVALID;
            return false;
        }
        msg->cmd = PW_LINK_CMD_EXPORT;
        return true;
    }
    if (ci_equal(buf, "SEED")) {
        if (!rest || !*rest) {
            *err = STR_ERR_SEED_INVALID;
            return false;
        }
        return parse_seed(rest, msg, err);
    }
    if (ci_equal(buf, "CARD")) {
        if (rest && *rest) {
            *err = STR_ERR_SITE_INVALID;
            return false;
        }
        msg->cmd = PW_LINK_CMD_CARD;
        return true;
    }
    *err = STR_ERR_UNKNOWN;
    return false;
}

static const char *mode_name(uint8_t mode) {
    return mode == (uint8_t)PW_MODE_PIN ? "PIN" : "PW";
}

bool pw_link_format_list(const pw_site_t *site, uint32_t index, char *out,
                         size_t cap) {
    if (!site || !out) return false;
    int n = snprintf(out, cap, "LIST %u %s %s %u %c %u\n", (unsigned)index,
                     site->name, mode_name(site->mode),
                     (unsigned)(site->row + 1u), (char)('A' + site->col),
                     (unsigned)site->len);
    return n > 0 && (size_t)n < cap;
}

bool pw_link_format_site(const pw_site_t *site, char *out, size_t cap) {
    if (!site || !out) return false;
    int n = snprintf(out, cap, "SITE %s %s %u %c %u\n", site->name,
                     mode_name(site->mode), (unsigned)(site->row + 1u),
                     (char)('A' + site->col), (unsigned)site->len);
    return n > 0 && (size_t)n < cap;
}

bool pw_link_format_card_row(const char *chars10, uint32_t row_number,
                             char *out, size_t cap) {
    if (!chars10 || !out || strlen(chars10) != PW_COLS_N) return false;
    int n = snprintf(out, cap, "CARD %u %s\n", (unsigned)row_number, chars10);
    return n > 0 && (size_t)n < cap;
}

bool pw_link_format_seed(const uint8_t seed[PW_SEED_BYTES], char *out,
                         size_t cap) {
    if (!seed || !out) return false;
    char hex[2u * PW_SEED_BYTES + 1u];
    pw_seed_hex(seed, hex);
    int n = snprintf(out, cap, "SEED %s %02x\n", hex,
                     (unsigned)pw_seed_crc8(seed));
    return n > 0 && (size_t)n < cap;
}
