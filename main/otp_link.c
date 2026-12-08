// otp_link.c - USB link console line protocol parser. PURE C.
// Host-testable: no IDF/LVGL includes. Secrets are decoded and validated via
// otp_core (same rules as on-device key entry, including short Base32 tails).
#include "otp_link.h"

#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>

// TIME bounds: 2020-01-01 .. 2100-01-01. Far wider than the RTC drift the
// store can accumulate, narrow enough to catch garbage input.
#define OTP_LINK_TIME_MIN 1577836800ull
#define OTP_LINK_TIME_MAX 4102444800ull

static void rtrim(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
}

/* 名称字符集与设备按键输入一致（大写字母/数字/空格）：联机通道不得创建
 * 设备上无法再现或删除的名字。 */
static bool link_name_ok(const char *s) {
    size_t n = 0;
    if (!s || !*s) return false;
    /* 上界 OTP_NAME_MAX 防御没有 NUL 终止符的数据:名字超过上限时循环在
     * n == OTP_NAME_MAX 处停下,末尾的长度判断照样返回 false。 */
    for (; n <= OTP_NAME_MAX && s[n] != '\0'; n++) {
        char c = s[n];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) {
            return false;
        }
    }
    return n <= OTP_NAME_MAX;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 百分号解码；非法 % 序列按字面 % 保留（otpauth 生成方总是输出合法序列）。 */
static void pct_decode(const char *in, char *out, size_t cap) {
    size_t w = 0;
    if (!in || !out || cap == 0u) return;
    for (size_t i = 0; in[i] != '\0' && w + 1u < cap; ++i) {
        if (in[i] == '%' && hex_value(in[i + 1u]) >= 0 && hex_value(in[i + 2u]) >= 0) {
            out[w++] = (char)((hex_value(in[i + 1u]) << 4) | hex_value(in[i + 2u]));
            i += 2u;
        } else {
            out[w++] = in[i];
        }
    }
    out[w] = '\0';
}

/* otpauth label 清洗：小写转大写，保留 A-Z 0-9，其余替换空格，合并连续
 * 空格并去首尾。cap 传入 OTP_NAME_MAX+1 即同时完成 16 字符截断；清洗结果
 * 不会以空格结尾（空格只在保留字符之前输出）。 */
static bool clean_label_part(const char *part, char *out, size_t cap) {
    if (!part || !out || cap == 0u) return false;
    size_t w = 0;
    bool pending_space = false;
    /* 输入来自解析后的行(≤OTP_LINK_LINE_MAX 字节),上界只防没有 NUL 终止符
     * 的数据在全是保留字符之外的内容时读越界。 */
    for (size_t i = 0; i < OTP_LINK_LINE_MAX && part[i] != '\0'; ++i) {
        char c = part[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
            pending_space = w > 0u;
            continue;
        }
        if (pending_space) {
            if (w + 1u >= cap) break;
            out[w++] = ' ';
            pending_space = false;
        }
        if (w + 1u >= cap) break;
        out[w++] = c;
    }
    out[w] = '\0';
    /* cap 截断可能正好落在合并空格之后:按要求去掉尾部空格。 */
    while (w > 0u && out[w - 1u] == ' ') out[--w] = '\0';
    return w > 0u;
}

/* 名称取自 label：有冒号先取最后一个冒号之后的部分；结果为空时对冒号之前
 * 的部分再做同样清洗；仍为空拒收。 */
static bool derive_link_name(const char *label, char *out /* OTP_NAME_MAX + 1 */) {
    const char *colon = strrchr(label, ':');
    const char *tail = colon ? colon + 1 : label;
    if (clean_label_part(tail, out, OTP_NAME_MAX + 1u)) return true;
    if (!colon) return false;
    char head[OTP_LINK_LINE_MAX];
    size_t head_len = (size_t)(colon - label);
    if (head_len >= sizeof(head)) head_len = sizeof(head) - 1u;
    memcpy(head, label, head_len);
    head[head_len] = '\0';
    return clean_label_part(head, out, OTP_NAME_MAX + 1u);
}

/* ADD otpauth://totp/<label>?secret=<Base32>[&algorithm=..][&digits=..]
 * [&period=..]；未知参数忽略，algorithm 大小写不敏感，非法取值拒收。 */
static bool parse_otpauth_add(const char *uri, otp_link_msg_t *msg, const char **err) {
    if (strncasecmp(uri, "otpauth://", 10) != 0) {
        *err = "otpauth 行非法";
        return false;
    }
    const char *type = uri + 10;
    const char *slash = strchr(type, '/');
    if (!slash || (size_t)(slash - type) != 4u || strncasecmp(type, "totp", 4u) != 0) {
        *err = "otpauth 非 totp";
        return false;
    }
    const char *query = strchr(slash + 1, '?');
    if (!query) {
        *err = "otpauth 无 secret";
        return false;
    }

    char label[OTP_LINK_LINE_MAX];
    char decoded[OTP_LINK_LINE_MAX];
    size_t label_len = (size_t)(query - (slash + 1));
    if (label_len >= sizeof(label)) label_len = sizeof(label) - 1u;
    memcpy(label, slash + 1, label_len);
    label[label_len] = '\0';
    pct_decode(label, decoded, sizeof(decoded));
    char name[OTP_NAME_MAX + 1u];
    if (!derive_link_name(decoded, name)) {
        *err = "名称不能空";
        return false;
    }

    const char *secret = NULL;
    otp_alg_t alg = OTP_ALG_SHA1;
    unsigned digits = OTP_DIGITS;
    unsigned period = OTP_PERIOD_SEC;
    char *cursor = (char *)query + 1;
    for (;;) {
        char *amp = strchr(cursor, '&');
        cursor[amp ? (size_t)(amp - cursor) : strlen(cursor)] = '\0';
        char *eq = strchr(cursor, '=');
        if (eq) {
            *eq = '\0';
            const char *value = eq + 1;
            if (strcmp(cursor, "secret") == 0) {
                secret = value;
            } else if (strcmp(cursor, "algorithm") == 0) {
                /* 裸 "SHA" 视同 SHA1:v1.6 主机工具导出的行这么写,保持兼容。 */
                if (strcasecmp(value, "sha1") == 0 || strcasecmp(value, "sha") == 0) {
                    alg = OTP_ALG_SHA1;
                } else if (strcasecmp(value, "sha256") == 0) {
                    alg = OTP_ALG_SHA256;
                } else if (strcasecmp(value, "sha512") == 0) {
                    alg = OTP_ALG_SHA512;
                } else {
                    *err = "algorithm 非法";
                    return false;
                }
            } else if (strcmp(cursor, "digits") == 0) {
                if (strcmp(value, "6") == 0) digits = 6u;
                else if (strcmp(value, "7") == 0) digits = 7u;
                else if (strcmp(value, "8") == 0) digits = 8u;
                else {
                    *err = "digits 非法";
                    return false;
                }
            } else if (strcmp(cursor, "period") == 0) {
                if (strcmp(value, "30") == 0) period = 30u;
                else if (strcmp(value, "60") == 0) period = 60u;
                else {
                    *err = "period 非法";
                    return false;
                }
            }
            /* 其余未知参数忽略。 */
        }
        if (!amp) break;
        cursor = amp + 1;
    }
    if (!secret || !*secret) {
        *err = "otpauth 无 secret";
        return false;
    }
    otp_status_t st = otp_account_set(&msg->account, name, secret, alg, digits, period);
    if (st != OTP_OK) {
        *err = st == OTP_ERR_RANGE ? "密钥长度非法" : "名称或密钥非法";
        return false;
    }
    msg->cmd = OTP_LINK_CMD_ADD;
    return true;
}

bool otp_link_parse(const char *line, otp_link_msg_t *msg, const char **err) {
    *err = "未知指令";
    if (!line) return false;
    memset(msg, 0, sizeof(*msg));

    char buf[OTP_LINK_LINE_MAX];
    size_t len = strlen(line);
    if (len == 0 || len >= sizeof(buf)) {
        *err = len ? "行太长" : "空行";
        return false;
    }
    memcpy(buf, line, len + 1);
    while (len && (buf[len - 1] == '\r' || buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
        buf[--len] = '\0';
    }

    char *rest = NULL;
    char *sp = strchr(buf, ' ');
    if (sp) {
        *sp = '\0';
        rest = sp + 1;
    }

    if (strcasecmp(buf, "ADD") == 0) {
        if (!rest || !*rest) {
            *err = "用法 ADD 名称 密钥";
            return false;
        }
        // otpauth:// URI form carries algorithm/digits/period in the query.
        if (strncasecmp(rest, "otpauth://", 10) == 0) {
            return parse_otpauth_add(rest, msg, err);
        }
        // The name may contain spaces; the secret is the last blank-separated
        // token (Base32 never contains spaces).
        char *sec = strrchr(rest, ' ');
        if (!sec) {
            *err = "用法 ADD 名称 密钥";
            return false;
        }
        *sec++ = '\0';
        rtrim(rest);
        if (!*rest) {
            *err = "名称不能空";
            return false;
        }
        if (!link_name_ok(rest)) {
            *err = "名称仅限大写字母数字空格";
            return false;
        }
        otp_status_t st = otp_account_set(&msg->account, rest, sec,
                                          OTP_ALG_SHA1, OTP_DIGITS, OTP_PERIOD_SEC);
        if (st != OTP_OK) {
            *err = st == OTP_ERR_RANGE ? "密钥长度非法"
                 : st == OTP_ERR_FULL ? "参数超限" : "名称或密钥非法";
            return false;
        }
        msg->cmd = OTP_LINK_CMD_ADD;
        return true;
    }
    if (strcasecmp(buf, "TIME") == 0) {
        if (!rest || !*rest) {
            *err = "用法 TIME unix秒";
            return false;
        }
        char *end = NULL;
        unsigned long long v = strtoull(rest, &end, 10);
        if (!end || *end != '\0' || v < OTP_LINK_TIME_MIN || v > OTP_LINK_TIME_MAX) {
            *err = "时间超出范围";
            return false;
        }
        msg->cmd = OTP_LINK_CMD_TIME;
        msg->unix_sec = (uint64_t)v;
        return true;
    }
    if (strcasecmp(buf, "TIME?") == 0) {
        if (rest && *rest) {
            *err = "TIME? 不带参数";
            return false;
        }
        msg->cmd = OTP_LINK_CMD_TIME_GET;
        return true;
    }
    if (strcasecmp(buf, "DEL") == 0) {
        if (!rest || !*rest) {
            *err = "用法 DEL 名称";
            return false;
        }
        rtrim(rest);
        if (!link_name_ok(rest)) {
            *err = "名称仅限大写字母数字空格";
            return false;
        }
        msg->cmd = OTP_LINK_CMD_DEL;
        strncpy(msg->account.name, rest, OTP_NAME_MAX);
        msg->account.name[OTP_NAME_MAX] = '\0';
        return true;
    }
    if (strcasecmp(buf, "LIST") == 0) {
        if (rest && *rest) {
            *err = "LIST 不带参数";
            return false;
        }
        msg->cmd = OTP_LINK_CMD_LIST;
        return true;
    }
    if (strcasecmp(buf, "EXPORT") == 0) {
        if (rest && *rest) {
            *err = "EXPORT 不带参数";
            return false;
        }
        msg->cmd = OTP_LINK_CMD_EXPORT;
        return true;
    }
    return false;
}

/* EXPORT 行拼装:名称做百分号编码(A-Z 0-9 原样,空格写 %20,其余字节写
 * 大写 %XX——设备端解析器的 pct_decode 能解回),密钥用规范 Base32,行尾带
 * 换行。输出与 ADD 的 otpauth 输入格式对齐;cap 至少要 OTP_LINK_LINE_MAX,
 * 放不下整行返回 false。纯函数,方便主机测试做格式化/解析回环。 */
bool otp_link_format_export(const otp_account_t *account, char *out, size_t cap) {
    if (!account || !out || cap < OTP_LINK_LINE_MAX) return false;

    char name[OTP_NAME_MAX * 3u + 1u]; /* 每字节最多展开成 3 字节 */
    size_t w = 0;
    /* 上界 OTP_NAME_MAX:即使数据没有 NUL 终止符,展开结果也恰好装满 name。 */
    for (size_t i = 0; i < OTP_NAME_MAX && account->name[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)account->name[i];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            name[w++] = (char)c;
        } else if (c == ' ') {
            name[w++] = '%';
            name[w++] = '2';
            name[w++] = '0';
        } else {
            static const char HEX[] = "0123456789ABCDEF";
            name[w++] = '%';
            name[w++] = HEX[c >> 4u];
            name[w++] = HEX[c & 0xFu];
        }
    }
    name[w] = '\0';

    char b32[OTP_SECRET_MAX * 8u / 5u + 2u]; /* 32 字节 -> 52 字符 + NUL,留余量 */
    if (otp_base32_encode(account->secret, account->secret_len, b32, sizeof(b32)) != OTP_OK) {
        return false;
    }

    int n = snprintf(out, cap,
                     "EXPORT otpauth://totp/%s?secret=%s&algorithm=%s&digits=%u&period=%u\n",
                     name, b32, otp_alg_name((otp_alg_t)account->alg),
                     (unsigned)account->digits, (unsigned)account->period);
    return n > 0 && (size_t)n < cap;
}
