// Host test for the USB link console parser: ADD (classic + otpauth),
// TIME/DEL/LIST syntax, validation reuse (names, Base32 incl. short tails),
// bounds, rejects. Pure C - no IDF includes.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "otp_link.h"

static void ok_add(const char *line, const char *name, size_t secret_len) {
    otp_link_msg_t m;
    const char *err = NULL;
    assert(otp_link_parse(line, &m, &err));
    assert(m.cmd == OTP_LINK_CMD_ADD);
    assert(strcmp(m.account.name, name) == 0);
    assert(m.account.secret_len == secret_len);
    /* 旧格式 ADD 固定默认参数：SHA1、6 位、30 秒（与设备按键录入一致）。 */
    assert(m.account.alg == (uint8_t)OTP_ALG_SHA1);
    assert(m.account.digits == 6u);
    assert(m.account.period == 30u);
}

/* otpauth ADD: check derived name plus algorithm/digits/period. */
static void ok_otpauth(const char *line, const char *name, size_t secret_len,
                       otp_alg_t alg, unsigned digits, unsigned period) {
    otp_link_msg_t m;
    const char *err = NULL;
    assert(otp_link_parse(line, &m, &err));
    assert(m.cmd == OTP_LINK_CMD_ADD);
    assert(strcmp(m.account.name, name) == 0);
    assert(m.account.secret_len == secret_len);
    assert(m.account.alg == (uint8_t)alg);
    assert(m.account.digits == digits);
    assert(m.account.period == period);
}

static void reject(const char *line) {
    otp_link_msg_t m;
    const char *err = NULL;
    assert(!otp_link_parse(line, &m, &err));
    assert(err && *err);
}

int main(void)
{
    otp_link_msg_t m;
    const char *err = NULL;

    // ADD: canonical 16-char secret decodes to 10 bytes (RFC 6238 vector key).
    ok_add("ADD SITE GEZDGNBVGY3TQOJQ", "SITE", 10);
    // Names may contain spaces; the secret is the last token.
    ok_add("ADD MY SITE GEZDGNBVGY3TQOJQ", "MY SITE", 10);
    // Lowercase secret text is accepted by the shared decoder; the NAME
    // charset stays device-identical (uppercase/digits/spaces only).
    ok_add("ADD X gezdgnbvgy3tqojq====", "X", 10);
    // Short Base32 tails (total length mod 8 = 2/4/5/7) still decode:
    // 16-char base (10 bytes) plus 2/4/5/7 tail chars.
    ok_add("ADD T2 JBSWY3DPEHPK3PXPO2", "T2", 11);
    ok_add("ADD T4 JBSWY3DPEHPK3PXPO44Q", "T4", 12);
    ok_add("ADD T5 JBSWY3DPEHPK3PXPO44Q2", "T5", 13);
    ok_add("ADD T7 JBSWY3DPEHPK3PXPO44Q2E2", "T7", 14);
    // CRLF and trailing blanks are trimmed.
    ok_add("ADD SITE GEZDGNBVGY3TQOJQ  \r", "SITE", 10);
    // Case-insensitive command word.
    ok_add("add SITE GEZDGNBVGY3TQOJQ", "SITE", 10);

    // Secret too short / non-Base32 character / bad name characters.
    reject("ADD S JBSW");                                    // < 10 bytes
    reject("ADD S GEZDGNBVGY3TQOJ1");                        // '1' invalid
    reject("ADD bad!name GEZDGNBVGY3TQOJQ");
    reject("ADD onlyname GEZDGNBVGY3TQOJQ");                 // lowercase
    reject("ADD ONLYNAME");                                  // no secret

    // otpauth: defaults are SHA1 / 6 digits / 30 seconds.
    ok_otpauth("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);
    // Explicit parameters, mixed-case algorithm value.
    ok_otpauth("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&algorithm=Sha256&digits=7&period=60",
               "MAIL", 10, OTP_ALG_SHA256, 7, 60);
    ok_otpauth("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&algorithm=sha512&digits=8",
               "MAIL", 10, OTP_ALG_SHA512, 8, 30);
    ok_otpauth("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&period=60",
               "MAIL", 10, OTP_ALG_SHA1, 6, 60);
    // Unknown parameters are ignored; issuer prefix: part after the last
    // colon wins.
    ok_otpauth("ADD otpauth://totp/FoloToy:MAIL?issuer=FoloToy&secret=GEZDGNBVGY3TQOJQ&image=FoloToy/MAIL&lock=false",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);
    // Case-insensitive scheme/type.
    ok_otpauth("ADD OTPAUTH://TOTP/MAIL?secret=GEZDGNBVGY3TQOJQ",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);
    // Percent-decoded label: %20 becomes a space between kept characters.
    ok_otpauth("ADD otpauth://totp/My%20Site%202?secret=GEZDGNBVGY3TQOJQ",
               "MY SITE 2", 10, OTP_ALG_SHA1, 6, 30);
    // Name cleaning: punctuation becomes spaces, collapsed and trimmed.
    ok_otpauth("ADD otpauth://totp/mail-user_1?secret=GEZDGNBVGY3TQOJQ",
               "MAIL USER 1", 10, OTP_ALG_SHA1, 6, 30);
    // Empty tail after the colon falls back to the part before it.
    ok_otpauth("ADD otpauth://totp/MAIL:?secret=GEZDGNBVGY3TQOJQ",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);
    // Longer than 16 characters: truncated to the first 16 kept characters.
    ok_otpauth("ADD otpauth://totp/AVeryLongNameForTruncation?secret=GEZDGNBVGY3TQOJQ",
               "AVERYLONGNAMEFOR", 10, OTP_ALG_SHA1, 6, 30);
    // Truncation cuts before a collapsed space, never after one, and a cut
    // right at the 16-character boundary drops any pending trailing space.
    ok_otpauth("ADD otpauth://totp/ABCDEFGHIJKLM NOP?secret=GEZDGNBVGY3TQOJQ",
               "ABCDEFGHIJKLM NO", 10, OTP_ALG_SHA1, 6, 30);
    ok_otpauth("ADD otpauth://totp/ABCDEFGHIJKLMNO P?secret=GEZDGNBVGY3TQOJQ",
               "ABCDEFGHIJKLMNO", 10, OTP_ALG_SHA1, 6, 30);
    // A line longer than the old 96-byte limit but within 200 parses fine
    // (32-byte secret = 52 Base32 chars plus every parameter).
    ok_otpauth("ADD otpauth://totp/Truncated%20Site?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA&algorithm=SHA256&digits=8&period=60",
               "TRUNCATED SITE", 32, OTP_ALG_SHA256, 8, 60);

    // Bare algorithm value "SHA" (v1.6 host tools wrote it) stays SHA1.
    ok_otpauth("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&algorithm=SHA",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);
    ok_otpauth("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&algorithm=sha",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);

    // Two colons in the label: the part after the LAST colon wins.
    ok_otpauth("ADD otpauth://totp/Issuer1:Issuer2:MAIL?secret=GEZDGNBVGY3TQOJQ",
               "MAIL", 10, OTP_ALG_SHA1, 6, 30);

    // otpauth rejects: hotp, bad parameter values, missing secret, empty name.
    reject("ADD otpauth://hotp/MAIL?secret=GEZDGNBVGY3TQOJQ&counter=1");
    reject("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&algorithm=SHA3");
    reject("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&algorithm=");
    reject("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&digits=9");
    reject("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&digits=6.5");
    reject("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJQ&period=45");
    reject("ADD otpauth://totp/MAIL?period=60");               // no secret
    reject("ADD otpauth://totp/MAIL?secret=GEZDGNBVGY3TQOJ1"); // not Base32
    reject("ADD otpauth://totp/MAIL");                         // no query
    reject("ADD otpauth://totp/: ?secret=GEZDGNBVGY3TQOJQ");   // empty name
    reject("ADD otpauth://totp/%20%20?secret=GEZDGNBVGY3TQOJQ");
    reject("ADD otpauth://TOTP/MAIL?secret=JBSW");             // short secret

    // TIME: in-range accepted; garbage and out-of-range rejected.
    assert(otp_link_parse("TIME 1760000000", &m, &err));
    assert(m.cmd == OTP_LINK_CMD_TIME && m.unix_sec == 1760000000ull);
    assert(otp_link_parse("time 1760000000\r", &m, &err));
    reject("TIME 1234567890");                                 // < 2020
    reject("TIME 99999999999");                                // > 2100
    reject("TIME now");
    reject("TIME");

    // TIME?: no-argument readback accepted; any argument rejected.
    assert(otp_link_parse("TIME?", &m, &err));
    assert(m.cmd == OTP_LINK_CMD_TIME_GET);
    assert(otp_link_parse("time?\r", &m, &err));
    reject("TIME? 123");

    // DEL: valid name carried; invalid name or missing name rejected.
    assert(otp_link_parse("DEL MY SITE", &m, &err));
    assert(m.cmd == OTP_LINK_CMD_DEL && strcmp(m.account.name, "MY SITE") == 0);
    reject("DEL");
    reject("DEL bad!name");

    // LIST: bare only.
    assert(otp_link_parse("LIST", &m, &err) && m.cmd == OTP_LINK_CMD_LIST);
    assert(otp_link_parse("list\r", &m, &err));
    reject("LIST EXTRA");

    // EXPORT: bare only, mirrors LIST (secrets echo as otpauth lines + OK n).
    assert(otp_link_parse("EXPORT", &m, &err) && m.cmd == OTP_LINK_CMD_EXPORT);
    assert(otp_link_parse("export\r", &m, &err));
    reject("EXPORT ALL");

    // Unknown commands / empty / oversized lines.
    reject("HELLO");
    reject("");
    assert(!otp_link_parse(NULL, &m, &err));
    char big[OTP_LINK_LINE_MAX + 8];
    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    reject(big);

    // A line longer than the old 96-byte limit but within 200 parses fine.
    char long_line[OTP_LINK_LINE_MAX];
    int n = snprintf(long_line, sizeof(long_line),
                     "ADD otpauth://totp/%s?secret=%s",
                     "PADPADPADPADPADPADPADPADPADPADPADPADPAD",
                     "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA");
    assert(n > 96 && n < (int)OTP_LINK_LINE_MAX);
    ok_otpauth(long_line, "PADPADPADPADPADP", 32, OTP_ALG_SHA1, 6, 30);

    // Line-length boundary: exactly 199 bytes parses, exactly 200 is rejected
    // (OTP_LINK_LINE_MAX = 200 includes the terminator, so len >= 200 fails).
    {
        const char *head = "ADD otpauth://totp/";
        const char *tail = "?secret=GEZDGNBVGY3TQOJQ";
        size_t tail_len = strlen(tail);
        char edge[300];
        memset(edge, 'A', sizeof(edge));
        memcpy(edge, head, strlen(head));
        memcpy(edge + 199 - tail_len, tail, tail_len + 1u); /* total length 199 */
        ok_otpauth(edge, "AAAAAAAAAAAAAAAA", 10, OTP_ALG_SHA1, 6, 30);
        memcpy(edge + 200 - tail_len, tail, tail_len + 1u); /* total length 200 */
        reject(edge);
    }

    // EXPORT line formatting: round-trip through the parser's otpauth ADD
    // path (strip the "EXPORT " prefix, prepend "ADD "). Covers names with
    // spaces, all three algorithms, all three digit counts, both periods.
    {
        static const struct {
            const char *name;
            const char *b32;
            otp_alg_t alg;
            unsigned digits;
            unsigned period;
        } cases[] = {
            {"ALPHA 1",        "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1,   6, 30},
            {"BETA SITE 22",   "GEZDGNBVGY3TQOJQGEZDGNBVGY", OTP_ALG_SHA256, 7, 60},
            {"GAMMA SITE 333", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA",
                               OTP_ALG_SHA512, 8, 30},
            {"DELTA 4444",     "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1,   6, 60},
            {"ECHO SITE 55",   "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA256, 8, 30},
            {"FOXTROT 66666",  "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA512, 7, 60},
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            otp_account_t account;
            memset(&account, 0, sizeof(account));
            assert(otp_account_set(&account, cases[i].name, cases[i].b32,
                                   cases[i].alg, cases[i].digits,
                                   cases[i].period) == OTP_OK);
            char line[OTP_LINK_LINE_MAX];
            assert(otp_link_format_export(&account, line, sizeof(line)));
            assert(strncmp(line, "EXPORT ", 7) == 0);
            /* 设备侧链路(link_task)在解析前剥掉行尾换行,回环同样处理。 */
            size_t line_len = strlen(line);
            assert(line_len > 0u && line[line_len - 1u] == '\n');
            line[line_len - 1u] = '\0';
            char replay[OTP_LINK_LINE_MAX];
            int rn = snprintf(replay, sizeof(replay), "ADD %s", line + 7);
            assert(rn > 0 && rn < (int)sizeof(replay));
            otp_link_msg_t m;
            const char *err = NULL;
            assert(otp_link_parse(replay, &m, &err));
            assert(m.cmd == OTP_LINK_CMD_ADD);
            assert(strcmp(m.account.name, account.name) == 0);
            assert(m.account.secret_len == account.secret_len);
            assert(memcmp(m.account.secret, account.secret, account.secret_len) == 0);
            assert(m.account.alg == account.alg);
            assert(m.account.digits == account.digits);
            assert(m.account.period == account.period);
        }
        // Spaces in the name are written as %20 on the wire.
        otp_account_t sp;
        memset(&sp, 0, sizeof(sp));
        assert(otp_account_set(&sp, "MY SITE", "GEZDGNBVGY3TQOJQ",
                               OTP_ALG_SHA1, 6u, 30u) == OTP_OK);
        char line[OTP_LINK_LINE_MAX];
        assert(otp_link_format_export(&sp, line, sizeof(line)));
        assert(strcmp(line,
                      "EXPORT otpauth://totp/MY%20SITE?secret=GEZDGNBVGY3TQOJQ"
                      "&algorithm=SHA1&digits=6&period=30\n") == 0);
        // Too-small output buffer is refused, not truncated.
        char small[8];
        assert(!otp_link_format_export(&sp, small, sizeof(small)));
        assert(!otp_link_format_export(NULL, line, sizeof(line)));
        assert(!otp_link_format_export(&sp, NULL, sizeof(line)));
        assert(!otp_link_format_export(&sp, line, OTP_LINK_LINE_MAX - 1u));
    }

    puts("otp_link: ADD/TIME/DEL/LIST/EXPORT parser PASS");
    return 0;
}
