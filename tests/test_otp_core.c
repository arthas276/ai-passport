#include "otp_core.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

static void test_rfc_vectors(void) {
    const uint8_t secret[] = "12345678901234567890";
    const struct { uint64_t now; const char *code; } vectors[] = {
        {59ull, "287082"},
        {1111111109ull, "081804"},
        {1111111111ull, "050471"},
        {1234567890ull, "005924"},
        {2000000000ull, "279037"},
        {20000000000ull, "353130"},
    };
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        char code[OTP_CODE_MAX + 1u];
        unsigned remain = 0;
        expect(otp_totp_raw(OTP_ALG_SHA1, secret, sizeof(secret) - 1u, vectors[i].now, 30u,
                            6u, code, &remain) == OTP_OK,
               "RFC vector status");
        expect(strcmp(code, vectors[i].code) == 0, vectors[i].code);
        expect(remain == 30u - (unsigned)(vectors[i].now % 30u), "remaining seconds");
    }
}

/* RFC 6238 附录 B 的 SHA-256(32 字节密钥)与 SHA-512(64 字节密钥)完整向量。
 * SHA-512 密钥超过账户上限(OTP_SECRET_MAX),只能从不做账户长度校验的
 * otp_totp_raw 进入——这正是 raw 与账户级函数分离的原因。 */
static void test_rfc_vectors_sha256_sha512(void) {
    const uint8_t key32[] = "12345678901234567890123456789012";
    const uint8_t key64[] = "1234567890123456789012345678901234567890123456789012345678901234";
    const struct {
        uint64_t now;
        const char *sha256_6; const char *sha256_8;
        const char *sha512_6; const char *sha512_8;
    } vectors[] = {
        {59ull,          "119246", "46119246", "693936", "90693936"},
        {1111111109ull,  "084774", "68084774", "091201", "25091201"},
        {1111111111ull,  "062674", "67062674", "943326", "99943326"},
        {1234567890ull,  "819424", "91819424", "441116", "93441116"},
        {2000000000ull,  "698825", "90698825", "618901", "38618901"},
        {20000000000ull, "737706", "77737706", "863826", "47863826"},
    };
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        char code[OTP_CODE_MAX + 1u];
        expect(otp_totp_raw(OTP_ALG_SHA256, key32, sizeof(key32) - 1u, vectors[i].now, 30u,
                            6u, code, NULL) == OTP_OK && strcmp(code, vectors[i].sha256_6) == 0,
               "RFC SHA-256 6-digit");
        expect(otp_totp_raw(OTP_ALG_SHA256, key32, sizeof(key32) - 1u, vectors[i].now, 30u,
                            8u, code, NULL) == OTP_OK && strcmp(code, vectors[i].sha256_8) == 0,
               "RFC SHA-256 8-digit");
        expect(otp_totp_raw(OTP_ALG_SHA512, key64, sizeof(key64) - 1u, vectors[i].now, 30u,
                            6u, code, NULL) == OTP_OK && strcmp(code, vectors[i].sha512_6) == 0,
               "RFC SHA-512 6-digit");
        expect(otp_totp_raw(OTP_ALG_SHA512, key64, sizeof(key64) - 1u, vectors[i].now, 30u,
                            8u, code, NULL) == OTP_OK && strcmp(code, vectors[i].sha512_8) == 0,
               "RFC SHA-512 8-digit");
    }
}

/* SHA-256 / SHA-512 摘要已知答案(NIST 示例 + 长度边界)。 */
static void expect_digest(const char *label, const uint8_t *out, size_t out_len,
                          const char *hex) {
    char got[129];
    for (size_t i = 0; i < out_len; ++i) {
        snprintf(got + i * 2u, 3u, "%02x", out[i]);
    }
    got[out_len * 2u] = '\0';
    expect(strcmp(got, hex) == 0, label);
}

static void test_digest_kat(void) {
    const char *abc = "abc";
    const char *m56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    const char *m112 =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    static char a119[119], a128[128], million[1000000];
    memset(a119, 'a', sizeof(a119));
    memset(a128, 'a', sizeof(a128));
    memset(million, 'a', sizeof(million));

    uint8_t d32[32];
    otp_sha256((const uint8_t *)"", 0u, d32);
    expect_digest("sha256 empty", d32, 32u,
                  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    otp_sha256((const uint8_t *)abc, 3u, d32);
    expect_digest("sha256 abc", d32, 32u,
                  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    otp_sha256((const uint8_t *)m56, 56u, d32);
    expect_digest("sha256 56", d32, 32u,
                  "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    otp_sha256((const uint8_t *)m112, 112u, d32);
    expect_digest("sha256 112", d32, 32u,
                  "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    otp_sha256((const uint8_t *)a119, 119u, d32);
    expect_digest("sha256 119", d32, 32u,
                  "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb");
    otp_sha256((const uint8_t *)a128, 128u, d32);
    expect_digest("sha256 128", d32, 32u,
                  "6836cf13bac400e9105071cd6af47084dfacad4e5e302c94bfed24e013afb73e");
    otp_sha256((const uint8_t *)million, sizeof(million), d32);
    expect_digest("sha256 million-a", d32, 32u,
                  "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    uint8_t d64[64];
    otp_sha512((const uint8_t *)"", 0u, d64);
    expect_digest("sha512 empty", d64, 64u,
                  "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
                  "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e");
    otp_sha512((const uint8_t *)abc, 3u, d64);
    expect_digest("sha512 abc", d64, 64u,
                  "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                  "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    otp_sha512((const uint8_t *)m56, 56u, d64);
    expect_digest("sha512 56", d64, 64u,
                  "204a8fc6dda82f0a0ced7beb8e08a41657c16ef468b228a8279be331a703c3359"
                  "6fd15c13b1b07f9aa1d3bea57789ca031ad85c7a71dd70354ec631238ca3445");
    otp_sha512((const uint8_t *)m112, 112u, d64);
    expect_digest("sha512 112", d64, 64u,
                  "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
                  "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909");
    otp_sha512((const uint8_t *)a119, 119u, d64);
    expect_digest("sha512 119", d64, 64u,
                  "130396a75cb483f2eee8c56d8a668bb3d2641f5243212c0bee2bd33da096ad9e"
                  "b8179fe18f9eaacf76e09fae9de4c3f14ba13341e345be05bf76c182cc3468cb");
    otp_sha512((const uint8_t *)a128, 128u, d64);
    expect_digest("sha512 128", d64, 64u,
                  "b73d1929aa615934e61a871596b3f3b33359f42b8175602e89f7e06e5f658a24"
                  "3667807ed300314b95cacdd579f3e33abdfbe351909519a846d465c59582f321");
    otp_sha512((const uint8_t *)million, sizeof(million), d64);
    expect_digest("sha512 million-a", d64, 64u,
                  "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
                  "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b");

    expect(strcmp(otp_alg_name(OTP_ALG_SHA1), "SHA1") == 0, "alg name SHA1");
    expect(strcmp(otp_alg_name(OTP_ALG_SHA256), "SHA256") == 0, "alg name SHA256");
    expect(strcmp(otp_alg_name(OTP_ALG_SHA512), "SHA512") == 0, "alg name SHA512");
}

static void test_base32_and_account(void) {
    uint8_t decoded[32];
    size_t len = 0;
    expect(otp_base32_decode("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", decoded, sizeof(decoded), &len) == OTP_OK, "base32");
    expect(len == 20u && memcmp(decoded, "12345678901234567890", 20) == 0, "decoded ASCII");

    char encoded[40];
    expect(otp_base32_encode(decoded, len, encoded, sizeof(encoded)) == OTP_OK, "encode");
    expect(strcmp(encoded, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ") == 0, "canonical base32");

    otp_account_t account;
    expect(otp_account_set(&account, "mail", "gezd-gnbv gy3t qojq gezd gnbv gy3t qojq",
                           OTP_ALG_SHA1, 6u, 30u) == OTP_OK, "setup");
    char code[OTP_CODE_MAX + 1u];
    expect(otp_totp(&account, 1111111111ull, code, NULL) == OTP_OK, "account code");
    expect(strcmp(code, "050471") == 0, "official code from decoded secret");
    expect(otp_code_equal(code, "050471", 6u), "constant-time equality");
    expect(!otp_code_equal(code, "050472", 6u), "reject mismatch");
    /* 前缀相同但更长的串不算相等;位数越界一律为假。 */
    expect(!otp_code_equal("050471", "0504712", 6u), "longer right rejected");
    expect(!otp_code_equal("0504712", "050471", 6u), "longer left rejected");
    expect(!otp_code_equal("123456", "123456", 5u), "digits below range rejected");
    expect(!otp_code_equal("12345678", "12345678", 9u), "digits above range rejected");
    expect(!otp_code_equal(NULL, "050471", 6u), "NULL left rejected");
    expect(!otp_code_equal("050471", NULL, 6u), "NULL right rejected");
    expect(otp_account_set(&account, "", encoded, OTP_ALG_SHA1, 6u, 30u) == OTP_ERR_FORMAT, "empty name");
    expect(otp_account_set(&account, "mail", "GEZDGNBVGY3TQOJ1", OTP_ALG_SHA1, 6u, 30u) == OTP_ERR_FORMAT, "bad alphabet");
    expect(otp_base32_decode("IFBEGRCF", decoded, sizeof(decoded), &len) == OTP_ERR_RANGE, "too short");
    expect(!otp_name_valid("MAIL>"), "terminator stays out of the name");
    expect(!otp_name_valid("NAME THAT IS TOO LONG"), "name length limit");
    expect(otp_name_valid("MAIL 1"), "spaces and digits remain valid");

    /* 非整 5 字节的标准密钥长度(16/32 字节,otpauth:// 常见)必须可解码。 */
    expect(otp_base32_decode("GEZDGNBVGY3TQOJQGEZDGNBVGY", decoded, sizeof(decoded), &len) == OTP_OK, "base32 16-byte unpadded");
    expect(len == 16u && memcmp(decoded, "1234567890123456", 16) == 0, "16-byte decode");
    expect(otp_base32_decode("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA", decoded, sizeof(decoded), &len) == OTP_OK, "base32 32-byte unpadded");
    expect(len == 32u && memcmp(decoded, "12345678901234567890123456789012", 32) == 0, "32-byte decode");
    expect(otp_base32_decode("GEZDGNBVAAA", decoded, sizeof(decoded), &len) == OTP_ERR_FORMAT, "1-char tail rejected");
    expect(otp_base32_decode("GEZDGNBVAAA", decoded, sizeof(decoded), &len) == OTP_ERR_FORMAT, "3-char tail rejected");
    expect(otp_base32_decode("GEZDGNBVAAAAAA", decoded, sizeof(decoded), &len) == OTP_ERR_FORMAT, "6-char tail rejected");
}

/* 参数范围:算法、位数(6..8)、周期(30/60)。 */
static void test_account_parameter_ranges(void) {
    otp_account_t account;
    expect(otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA256, 7u, 60u) == OTP_OK,
           "sha256/7/60 accepted");
    expect(account.alg == OTP_ALG_SHA256 && account.digits == 7u && account.period == 60u,
           "parameters stored");
    expect(otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", (otp_alg_t)7u, 6u, 30u) == OTP_ERR_RANGE,
           "unknown alg rejected");
    expect(otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1, 5u, 30u) == OTP_ERR_RANGE,
           "digits 5 rejected");
    expect(otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1, 9u, 30u) == OTP_ERR_RANGE,
           "digits 9 rejected");
    expect(otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1, 6u, 45u) == OTP_ERR_RANGE,
           "period 45 rejected");
    expect(otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1, 6u, 20u) == OTP_ERR_RANGE,
           "period 20 rejected");

    /* 账户级 otp_totp 防御越界参数(字段被直接改坏的账户不出码)。 */
    otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQ", OTP_ALG_SHA1, 8u, 30u);
    char code[OTP_CODE_MAX + 1u];
    expect(otp_totp(&account, 59ull, code, NULL) == OTP_OK, "8-digit account code");
    expect(account.digits == 8u && account.period == 30u, "8-digit account kept");
    account.digits = 9u;
    expect(otp_totp(&account, 59ull, code, NULL) == OTP_ERR_RANGE, "bogus digits rejected");
    account.digits = 8u;
    account.period = 255u;
    expect(otp_totp(&account, 59ull, code, NULL) == OTP_ERR_RANGE, "bogus period rejected");
    account.period = 30u;
    account.secret_len = 40u;
    expect(otp_totp(&account, 59ull, code, NULL) == OTP_ERR_RANGE, "oversized secret rejected");
}

/* 7 位、8 位与 60 秒周期。 */
static void test_extended_digits_period(void) {
    const uint8_t secret[] = "12345678901234567890";
    const struct { uint64_t now; const char *code; } d7[] = {
        {59ull, "4287082"},
        {1111111109ull, "7081804"},
        {1234567890ull, "9005924"},
        {20000000000ull, "5353130"},
    };
    char code[OTP_CODE_MAX + 1u];
    for (size_t i = 0; i < sizeof(d7) / sizeof(d7[0]); ++i) {
        expect(otp_totp_raw(OTP_ALG_SHA1, secret, sizeof(secret) - 1u, d7[i].now, 30u,
                            7u, code, NULL) == OTP_OK && strcmp(code, d7[i].code) == 0,
               "7-digit truncation");
    }
    const struct { uint64_t now; const char *code; } d8[] = {
        {59ull, "94287082"},
        {1111111109ull, "07081804"},
        {1234567890ull, "89005924"},
        {20000000000ull, "65353130"},
    };
    for (size_t i = 0; i < sizeof(d8) / sizeof(d8[0]); ++i) {
        expect(otp_totp_raw(OTP_ALG_SHA1, secret, sizeof(secret) - 1u, d8[i].now, 30u,
                            8u, code, NULL) == OTP_OK && strcmp(code, d8[i].code) == 0,
               "8-digit truncation");
    }
    const struct { uint64_t now; const char *code; } p60[] = {
        {59ull, "755224"},
        {1111111109ull, "360094"},
        {1234567890ull, "713351"},
    };
    for (size_t i = 0; i < sizeof(p60) / sizeof(p60[0]); ++i) {
        unsigned remain = 0;
        expect(otp_totp_raw(OTP_ALG_SHA1, secret, sizeof(secret) - 1u, p60[i].now, 60u,
                            6u, code, &remain) == OTP_OK && strcmp(code, p60[i].code) == 0,
               "60-second period");
        expect(remain == 60u - (unsigned)(p60[i].now % 60u), "60-second remaining");
    }
    expect(otp_totp_raw(OTP_ALG_SHA1, secret, sizeof(secret) - 1u, 59ull, 30u, 5u, code, NULL) == OTP_ERR_RANGE,
           "raw digits 5 rejected");
    expect(otp_totp_raw(OTP_ALG_SHA1, secret, sizeof(secret) - 1u, 59ull, 30u, 9u, code, NULL) == OTP_ERR_RANGE,
           "raw digits 9 rejected");
}

/* 默认参数账户(SHA1/6/30)出码与改动前完全一致。 */
static void test_default_account_regression(void) {
    const struct { uint64_t now; const char *code; } vectors[] = {
        {59ull, "287082"},
        {1111111109ull, "081804"},
        {1234567890ull, "005924"},
        {20000000000ull, "353130"},
    };
    otp_account_t account;
    otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ",
                    OTP_ALG_SHA1, 6u, 30u);
    expect(account.alg == OTP_ALG_SHA1 && account.digits == 6u && account.period == 30u,
           "defaults recorded");
    char code[OTP_CODE_MAX + 1u];
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        expect(otp_totp(&account, vectors[i].now, code, NULL) == OTP_OK &&
               strcmp(code, vectors[i].code) == 0, "default account regression");
    }
    /* 32 字节密钥的 SHA-256 账户出码等于 RFC 6238 已知答案(1111111109s)。 */
    otp_account_set(&account, "MAIL", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA",
                    OTP_ALG_SHA256, 6u, 30u);
    char account_code[OTP_CODE_MAX + 1u];
    expect(otp_totp(&account, 1111111109ull, account_code, NULL) == OTP_OK &&
           strcmp(account_code, "084774") == 0, "account sha256 matches RFC value");
}

/* 验证码分组显示:6 位 123 456,7 位 123 4567,8 位 1234 5678。 */
static void test_code_group(void) {
    char out[32];
    expect(otp_code_group("123456", out, sizeof(out)) == 7u && strcmp(out, "123 456") == 0,
           "6-digit grouping");
    expect(otp_code_group("1234567", out, sizeof(out)) == 8u && strcmp(out, "123 4567") == 0,
           "7-digit grouping");
    expect(otp_code_group("12345678", out, sizeof(out)) == 9u && strcmp(out, "1234 5678") == 0,
           "8-digit grouping");
    char tiny[6];
    expect(otp_code_group("12345678", tiny, sizeof(tiny)) == 5u && strcmp(tiny, "1234 ") == 0,
           "truncation respects capacity");
    expect(otp_code_group("12", out, sizeof(out)) == 2u && strcmp(out, "12") == 0,
           "short passthrough");
    expect(otp_code_group("", out, sizeof(out)) == 0u && out[0] == '\0', "empty input");
}

/* 密钥长于分组长度的 HMAC 路径:RFC 4231 测试用例 6 的 131 字节 0xAA 密钥
 * (SHA-256 分组 64、SHA-512 分组 128,都必须先对密钥做散列再异或)。已知答案
 * 经独立实现预先算出:RFC 4231 TC6 的 HMAC-SHA-256/SHA-512 摘要经 TOTP 动态
 * 截断(counter=1,即 unix 时间 59、周期 30,取 6 位)。 */
static void test_hmac_long_key(void) {
    uint8_t key131[131];
    memset(key131, 0xAA, sizeof(key131));
    char code[OTP_CODE_MAX + 1u];
    expect(otp_totp_raw(OTP_ALG_SHA256, key131, sizeof(key131), 59ull, 30u, 6u,
                        code, NULL) == OTP_OK,
           "RFC 4231 TC6 key sha256 status");
    expect(strcmp(code, "738337") == 0, "RFC 4231 TC6 key sha256 code");
    expect(otp_totp_raw(OTP_ALG_SHA512, key131, sizeof(key131), 59ull, 30u, 6u,
                        code, NULL) == OTP_OK,
           "RFC 4231 TC6 key sha512 status");
    expect(strcmp(code, "076744") == 0, "RFC 4231 TC6 key sha512 code");
}

static void test_period_math(void) {
    expect(otp_period_remaining(30ull, 30u) == 30u, "boundary remaining");
}

/* 校时反推:命中 30 秒格点后按参照账户周期折回真实验证码窗口的中点。
 * 30 秒窗口本身就是 30 秒格点的一格,返回 matched 即窗口内第一个格点
 * (与 v1.6 一致);60 秒窗口的起点恒为 60 的倍数,折回起点后 +30 是真正的
 * 窗口中点,命中的格点落在前半格或后半格都成立;0、90 等异常周期按 30
 * 处理。 */
static void test_clock_from_code(void) {
    expect(otp_clock_from_code(1111111109ull, 30u) == 1111111109ull,
           "30s period keeps matched (v1.6: first grid of the window)");
    expect(otp_clock_from_code(1111111109ull, 60u) == 1111111110ull,
           "60s period folds back to the true window midpoint");
    expect(otp_clock_from_code(1111111080ull, 60u) == 1111111110ull,
           "60s period, grid candidate on the window start W");
    expect(otp_clock_from_code(1111111139ull, 60u) == 1111111110ull,
           "60s period, grid candidate W+59 folds to W+30");
    expect(otp_clock_from_code(1111111109ull, 0u) == 1111111109ull, "period 0 treated as 30");
    expect(otp_clock_from_code(1111111109ull, 90u) == 1111111109ull, "period 90 treated as 30");
    expect(otp_clock_from_code(0ull, 60u) == 30ull, "60s period at epoch");
    expect(otp_clock_from_code(0ull, 30u) == 0ull, "30s period at epoch");
}

/* 直接性质:任意 matched,60 秒的返回值都落在「窗口起点+30」的 60 秒格点上,
 * 且与 matched 的距离不足一个窗口(折回不跳窗)。 */
static void test_clock_from_code_property(void) {
    for (uint64_t m = 0u; m < 5000u; ++m) {
        uint64_t r = otp_clock_from_code(m, 60u);
        expect((r - 30u) % 60u == 0u, "60s result sits on the window-midpoint lattice");
        expect(r >= m ? r - m < 60u : m - r < 60u, "60s result within one window of matched");
    }
    /* 命中的格点落在 60 秒窗口的后半格(W+30+d,1<=d<30):结果仍是 W+30,
     * 不能折到下一个窗口起点(%30 的版本在这里会算到 W+60)。 */
    const uint64_t w = 3000000000ull; /* 60 的倍数 */
    for (uint64_t d = 1u; d < 30u; ++d) {
        expect(otp_clock_from_code(w + 30u + d, 60u) == w + 30u,
               "second-half grid candidate still returns W+30");
    }
}

/* 端到端:60 秒账户 + 固定密钥,对窗口内每一秒 T 生成验证码,再模拟
 * finish_clock 的搜索顺序(升序、步长 30;格点对齐与多种相位偏移各一遍)
 * 找到 matched,经 otp_clock_from_code 反推,与真实时间的差不得超过 30 秒。 */
static void test_clock_from_code_end_to_end(void) {
    otp_account_t account;
    expect(otp_account_set(&account, "SIXTY", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ",
                           OTP_ALG_SHA1, 6u, 60u) == OTP_OK, "60s account setup");
    const uint64_t w = 1111111080ull; /* 真实验证码窗口起点(60 的倍数) */
    static const unsigned phases[] = {0u, 5u, 17u, 29u}; /* 搜索格点的相位偏移 */
    for (size_t p = 0u; p < sizeof(phases) / sizeof(phases[0]); ++p) {
        uint64_t from = w - 600u + phases[p]; /* 带相位的全量搜索起点 */
        for (uint64_t t = w; t < w + 60u; ++t) {
            char pending[OTP_CODE_MAX + 1u];
            expect(otp_totp(&account, t, pending, NULL) == OTP_OK, "60s code at T");
            uint64_t matched = 0u;
            bool found = false;
            for (uint64_t cand = from; cand <= w + 120u; cand += 30u) {
                char code[OTP_CODE_MAX + 1u];
                if (otp_totp(&account, cand, code, NULL) == OTP_OK &&
                    otp_code_equal(code, pending, account.digits)) {
                    matched = cand;
                    found = true;
                    break;
                }
            }
            expect(found, "ascending 30s-step search finds a candidate");
            uint64_t derived = otp_clock_from_code(matched, account.period);
            uint64_t diff = derived > t ? derived - t : t - derived;
            expect(diff <= 30u, "60s recalibrated clock within 30s of true time");
        }
    }

    /* 30 秒账户:同一搜索顺序下反推值必须等于窗口内第一个格点(命中值本身,
     * v1.6 行为不变)。 */
    expect(otp_account_set(&account, "THIRTY", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ",
                           OTP_ALG_SHA1, 6u, 30u) == OTP_OK, "30s account setup");
    for (uint64_t t = w; t < w + 60u; ++t) {
        char pending[OTP_CODE_MAX + 1u];
        expect(otp_totp(&account, t, pending, NULL) == OTP_OK, "30s code at T");
        uint64_t matched = 0u;
        bool found = false;
        for (uint64_t cand = t - 300u; cand <= t + 300u; cand += 30u) {
            char code[OTP_CODE_MAX + 1u];
            if (otp_totp(&account, cand, code, NULL) == OTP_OK &&
                otp_code_equal(code, pending, account.digits)) {
                matched = cand;
                found = true;
                break;
            }
        }
        expect(found, "30s grid search finds a candidate");
        expect(otp_clock_from_code(matched, account.period) == matched,
               "30s period keeps the first grid of the window (v1.6)");
    }
}

static void test_base32_group(void) {
    char out[80];
    expect(otp_base32_group("GEZDGNBVGY3TQOJQ", out, sizeof(out)) == 19u, "group length");
    expect(strcmp(out, "GEZD GNBV GY3T QOJQ") == 0, "group spacing");
    expect(otp_base32_group("ABC", out, sizeof(out)) == 3u && strcmp(out, "ABC") == 0,
           "short secret needs no space");
    expect(otp_base32_group("ABCDE", out, sizeof(out)) == 6u && strcmp(out, "ABCD E") == 0,
           "tail group shorter than four");
    char tiny[3];
    expect(otp_base32_group("GEZDGNBV", tiny, sizeof(tiny)) == 2u && strcmp(tiny, "GE") == 0,
           "truncation respects capacity");
    expect(otp_base32_group("", out, sizeof(out)) == 0u && out[0] == '\0', "empty input");
}

int main(void) {
    test_rfc_vectors();
    test_rfc_vectors_sha256_sha512();
    test_digest_kat();
    test_base32_and_account();
    test_account_parameter_ranges();
    test_extended_digits_period();
    test_default_account_regression();
    test_code_group();
    test_base32_group();
    test_hmac_long_key();
    test_period_math();
    test_clock_from_code();
    test_clock_from_code_property();
    test_clock_from_code_end_to_end();
    if (failures) {
        fprintf(stderr, "%d OTP tests failed\n", failures);
        return 1;
    }
    puts("OTP host tests: PASS");
    return 0;
}
