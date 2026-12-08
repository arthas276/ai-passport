// Host test for the vault blob codec: v1 layout recognition and migration to
// v2, v2 encode/decode round-trip, invalid lengths, invalid fields. The v1
// byte layout is assembled by hand at the documented ABI offsets so this test
// doubles as the migration-format witness. Pure C - no IDF/NVS includes.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "otp_store_codec.h"

/* The RFC 6238 SHA-1 secret as raw bytes and canonical Base32. */
static const char B32_20[] = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";
static const uint8_t RAW_20[] = "12345678901234567890";

/* Field offsets inside one v1 account record (see otp_store_codec.h ABI). */
#define V1_OFF_SECRET (OTP_NAME_MAX + 1u)
#define V1_OFF_SECRET_LEN (V1_OFF_SECRET + OTP_SECRET_MAX)
#define V1_OFF_DIGITS (V1_OFF_SECRET_LEN + 1u)
#define V1_OFF_PERIOD (V1_OFF_SECRET_LEN + 2u)

/* Field offsets inside one v2 account record. */
#define V2_OFF_SECRET (OTP_NAME_MAX + 1u)
#define V2_OFF_SECRET_LEN (V2_OFF_SECRET + OTP_SECRET_MAX)
#define V2_OFF_DIGITS (V2_OFF_SECRET_LEN + 1u)
#define V2_OFF_PERIOD (V2_OFF_SECRET_LEN + 2u)
#define V2_OFF_ALG (V2_OFF_SECRET_LEN + 3u)

static void put_account_v1(uint8_t *blob, size_t index, const char *name,
                           const uint8_t *secret, size_t secret_len) {
    uint8_t *rec = blob + OTP_STORE_CODEC_V1_HEADER_SIZE +
                   index * OTP_STORE_CODEC_V1_ACCOUNT_SIZE;
    memset(rec, 0, OTP_STORE_CODEC_V1_ACCOUNT_SIZE);
    memcpy(rec, name, strlen(name));
    memcpy(rec + V1_OFF_SECRET, secret, secret_len);
    rec[V1_OFF_SECRET_LEN] = (uint8_t)secret_len;
    rec[V1_OFF_DIGITS] = 6u;
    rec[V1_OFF_PERIOD] = 30u;
}

/* Build a v1 blob exactly the way the v1.6 firmware wrote it. */
static void build_v1(uint8_t *blob, size_t count) {
    memset(blob, 0, OTP_STORE_CODEC_V1_SIZE);
    uint32_t version = 1u;
    uint64_t last_unix = 1700000000ull;
    memcpy(blob, &version, sizeof(version));
    memcpy(blob + 8u, &last_unix, sizeof(last_unix));
    blob[16u] = 1u; /* clock_ready */
    blob[17u] = (uint8_t)count;
    for (size_t i = 0; i < count; ++i) {
        char name[OTP_NAME_MAX + 1u];
        snprintf(name, sizeof(name), "ACCOUNT%u", (unsigned)i);
        put_account_v1(blob, i, name, RAW_20, sizeof(RAW_20) - 1u);
    }
}

/* 结构体尾部按最大对齐(8,uint64_t last_unix)取整:头 18 字节 + 账户记录,
 * v1: 18+8*52=434 -> 440;v2: 18+32*53=1714 -> 1720。 */
#define ROUND8(x) ((((x) + 7u) / 8u) * 8u)

/* 失败路径的承诺:整个输出结构体逐字节清零(otp_store_codec.h 的约定)。 */
static bool store_is_zeroed(const otp_store_t *store) {
    static const uint8_t zeros[sizeof(otp_store_t)] = {0};
    return memcmp(store, zeros, sizeof(*store)) == 0;
}

static void test_sizes(void) {
    assert(OTP_STORE_MAX == 32u);
    assert(OTP_STORE_CODEC_V1_SIZE ==
           ROUND8(OTP_STORE_CODEC_V1_HEADER_SIZE +
                  OTP_STORE_CODEC_V1_COUNT * OTP_STORE_CODEC_V1_ACCOUNT_SIZE));
    assert(OTP_STORE_CODEC_V1_SIZE == 440u);
    assert(OTP_STORE_CODEC_V2_SIZE ==
           ROUND8(OTP_STORE_CODEC_V2_HEADER_SIZE +
                  OTP_STORE_MAX * OTP_STORE_CODEC_V2_ACCOUNT_SIZE));
    assert(OTP_STORE_CODEC_V2_SIZE == 1720u);
    /* v1 记录内字段偏移与旧固件一致:17 字节名 + 32 字节密钥 + 3 个参数字节。 */
    assert(OTP_STORE_CODEC_V1_ACCOUNT_SIZE == OTP_NAME_MAX + 1u + OTP_SECRET_MAX + 3u);
    assert(OTP_STORE_CODEC_V2_ACCOUNT_SIZE == OTP_NAME_MAX + 1u + OTP_SECRET_MAX + 4u);
}

static void test_v1_migration(void) {
    uint8_t blob[OTP_STORE_CODEC_V1_SIZE];
    build_v1(blob, 3u);

    otp_store_t store;
    memset(&store, 0xAA, sizeof(store));
    assert(otp_store_codec_decode(blob, sizeof(blob), &store));
    /* 迁移后的内存态总是 v2。 */
    assert(store.version == OTP_STORE_VERSION);
    assert(store.count == 3u);
    assert(store.last_unix == 1700000000ull);
    assert(store.clock_ready);
    for (uint8_t i = 0; i < 3u; ++i) {
        const otp_account_t *account = &store.accounts[i];
        char name[OTP_NAME_MAX + 1u];
        snprintf(name, sizeof(name), "ACCOUNT%u", (unsigned)i);
        assert(strcmp(account->name, name) == 0);
        assert(account->secret_len == sizeof(RAW_20) - 1u);
        assert(memcmp(account->secret, RAW_20, sizeof(RAW_20) - 1u) == 0);
        /* 顺序保持:第 i 个槽位仍是第 i 个名字。默认参数 SHA1/6/30。 */
        assert(account->alg == (uint8_t)OTP_ALG_SHA1);
        assert(account->digits == 6u);
        assert(account->period == 30u);
    }
    /* count 之后的槽位保持为空。 */
    assert(!otp_account_used(&store.accounts[3u]));

    /* 迁移前后的出码完全一致:RFC 6238 向量。 */
    char code[OTP_CODE_MAX + 1u];
    assert(otp_totp(&store.accounts[0u], 59ull, code, NULL) == OTP_OK);
    assert(strcmp(code, "287082") == 0);
    assert(otp_totp(&store.accounts[2u], 1111111109ull, code, NULL) == OTP_OK);
    assert(strcmp(code, "081804") == 0);

    /* 空库(0 个账户)同样迁移。 */
    build_v1(blob, 0u);
    assert(otp_store_codec_decode(blob, sizeof(blob), &store));
    assert(store.count == 0u && store.version == OTP_STORE_VERSION);
    assert(store.last_unix == 1700000000ull && store.clock_ready);
}

static void test_v2_roundtrip(void) {
    otp_store_t store;
    memset(&store, 0, sizeof(store));
    store.version = OTP_STORE_VERSION;
    store.last_unix = 1700000001ull;
    store.clock_ready = true;
    store.count = 3u;
    /* 三种算法与参数组合都走一遍。 */
    assert(otp_account_set(&store.accounts[0u], "SHA1ACC", B32_20,
                           OTP_ALG_SHA1, 6u, 30u) == OTP_OK);
    assert(otp_account_set(&store.accounts[1u], "SHA256 7", B32_20,
                           OTP_ALG_SHA256, 7u, 60u) == OTP_OK);
    assert(otp_account_set(&store.accounts[2u], "SHA512-8", B32_20,
                           OTP_ALG_SHA512, 8u, 30u) == OTP_OK);

    uint8_t blob[OTP_STORE_CODEC_V2_SIZE];
    size_t blob_len = 0u;
    assert(otp_store_codec_encode(&store, blob, sizeof(blob), &blob_len));
    assert(blob_len == OTP_STORE_CODEC_V2_SIZE);

    otp_store_t back;
    assert(otp_store_codec_decode(blob, blob_len, &back));
    assert(back.version == OTP_STORE_VERSION);
    assert(back.last_unix == store.last_unix);
    assert(back.clock_ready == store.clock_ready);
    assert(back.count == store.count);
    for (uint8_t i = 0; i < store.count; ++i) {
        assert(memcmp(&back.accounts[i], &store.accounts[i], sizeof(otp_account_t)) == 0);
    }
    /* 编码携带未使用槽位(全零),解码后同样为空。 */
    assert(!otp_account_used(&back.accounts[3u]));

    /* 容量不够时拒编。 */
    assert(!otp_store_codec_encode(&store, blob, OTP_STORE_CODEC_V2_SIZE - 1u, &blob_len));
    /* 内存态非法时拒编:脏数据不落盘。 */
    otp_store_t broken = store;
    broken.accounts[1u].digits = 9u;
    assert(!otp_store_codec_encode(&broken, blob, sizeof(blob), &blob_len));
    broken = store;
    broken.count = OTP_STORE_MAX + 1u;
    assert(!otp_store_codec_encode(&broken, blob, sizeof(blob), &blob_len));

    /* 解码再编码幂等:blob 完全一致。 */
    uint8_t again[OTP_STORE_CODEC_V2_SIZE];
    size_t again_len = 0u;
    assert(otp_store_codec_encode(&back, again, sizeof(again), &again_len));
    assert(again_len == blob_len);
    assert(memcmp(again, blob, blob_len) == 0);

    /* 往返后的出码保持。 */
    char code[OTP_CODE_MAX + 1u];
    assert(otp_totp(&back.accounts[0u], 59ull, code, NULL) == OTP_OK);
    assert(strcmp(code, "287082") == 0);
}

static void test_invalid_lengths(void) {
    uint8_t blob[OTP_STORE_CODEC_V2_SIZE];
    otp_store_t store;

    memset(blob, 0, sizeof(blob));
    assert(!otp_store_codec_decode(blob, 0u, &store));
    assert(!otp_store_codec_decode(blob, 1u, &store));
    assert(!otp_store_codec_decode(blob, 100u, &store));
    assert(!otp_store_codec_decode(blob, OTP_STORE_CODEC_V1_SIZE - 1u, &store));
    assert(!otp_store_codec_decode(blob, OTP_STORE_CODEC_V1_SIZE + 1u, &store));
    assert(!otp_store_codec_decode(blob, OTP_STORE_CODEC_V2_SIZE - 1u, &store));
    assert(!otp_store_codec_decode(blob, OTP_STORE_CODEC_V2_SIZE + 1u, &store));
    assert(!otp_store_codec_decode(NULL, OTP_STORE_CODEC_V1_SIZE, &store));
    /* 拒收后目标保持清零,调用方可以直接当空库使用。 */
    assert(store.count == 0u && store.version == 0u);
}

/* v2 字段级校验:逐项破坏一个字段,必须整体拒收。 */
static void test_invalid_v2_fields(void) {
    otp_store_t store;
    memset(&store, 0, sizeof(store));
    store.version = OTP_STORE_VERSION;
    store.clock_ready = true;
    store.count = 2u;
    assert(otp_account_set(&store.accounts[0u], "FIRST", B32_20,
                           OTP_ALG_SHA1, 6u, 30u) == OTP_OK);
    assert(otp_account_set(&store.accounts[1u], "SECOND", B32_20,
                           OTP_ALG_SHA512, 8u, 60u) == OTP_OK);

    uint8_t blob[OTP_STORE_CODEC_V2_SIZE];
    size_t blob_len = 0u;
    assert(otp_store_codec_encode(&store, blob, sizeof(blob), &blob_len));

    /* 第一个账户记录的起点(v2 头部之后)。 */
    const size_t rec0 = OTP_STORE_CODEC_V2_HEADER_SIZE;

    const struct {
        size_t offset;
        uint8_t value;
    } pokes[] = {
        {0u, 3u},          /* version = 3 */
        {17u, 33u},        /* count 超容量 */
        {rec0 + V2_OFF_ALG, 3u},
        {rec0 + V2_OFF_DIGITS, 5u},
        {rec0 + V2_OFF_DIGITS, 9u},
        {rec0 + V2_OFF_PERIOD, 45u},
        {rec0 + V2_OFF_SECRET_LEN, 9u},
        {rec0 + V2_OFF_SECRET_LEN, 40u},
    };
    for (size_t i = 0; i < sizeof(pokes) / sizeof(pokes[0]); ++i) {
        uint8_t bad[OTP_STORE_CODEC_V2_SIZE];
        memcpy(bad, blob, sizeof(bad));
        bad[pokes[i].offset] = pokes[i].value;
        assert(!otp_store_codec_decode(bad, sizeof(bad), &store));
    }

    /* 名称没有 NUL 终结(17 字节全非零)。 */
    uint8_t bad[OTP_STORE_CODEC_V2_SIZE];
    memcpy(bad, blob, sizeof(bad));
    memset(bad + rec0, 'A', OTP_NAME_MAX + 1u);
    assert(!otp_store_codec_decode(bad, sizeof(bad), &store));

    /* count 内指向空槽(未使用账户)必须拒收:把 count 提到 3。 */
    memcpy(bad, blob, sizeof(bad));
    bad[17u] = 3u;
    assert(!otp_store_codec_decode(bad, sizeof(bad), &store));

    /* v1 长度的脏数据同样拒收。 */
    uint8_t v1bad[OTP_STORE_CODEC_V1_SIZE];
    memset(v1bad, 0, sizeof(v1bad));
    assert(!otp_store_codec_decode(v1bad, sizeof(v1bad), &store));
    build_v1(v1bad, 1u);
    v1bad[0u] = 2u; /* version = 2 配 v1 长度 */
    assert(!otp_store_codec_decode(v1bad, sizeof(v1bad), &store));

    /* v1 但 digits=8:不符合旧约定,拒收而不是静默迁移。 */
    build_v1(v1bad, 1u);
    v1bad[OTP_STORE_CODEC_V1_HEADER_SIZE + V1_OFF_DIGITS] = 8u;
    assert(!otp_store_codec_decode(v1bad, sizeof(v1bad), &store));

    /* count 内账户 secret_len=0(otp_account_used 为假)拒收。 */
    memcpy(bad, blob, sizeof(bad));
    bad[rec0 + V2_OFF_SECRET_LEN] = 0u;
    assert(!otp_store_codec_decode(bad, sizeof(bad), &store));

    /* 在用账户的名称为空(17 字节全零):otp_account_used 为假,拒收。 */
    memcpy(bad, blob, sizeof(bad));
    memset(bad + rec0, 0, OTP_NAME_MAX + 1u);
    assert(!otp_store_codec_decode(bad, sizeof(bad), &store));

    /* 失败路径把整个输出清零:入参预填 0xAA 也能被洗成全零。 */
    memset(&store, 0xAA, sizeof(store));
    assert(!otp_store_codec_decode(bad, sizeof(bad), &store));
    assert(store_is_zeroed(&store));
}

/* v1 字段级校验:非法 secret_len、名称没有 NUL、count 超 v1 容量都拒收。 */
static void test_invalid_v1_fields(void) {
    uint8_t blob[OTP_STORE_CODEC_V1_SIZE];
    otp_store_t store;

    build_v1(blob, 1u);
    blob[OTP_STORE_CODEC_V1_HEADER_SIZE + V1_OFF_SECRET_LEN] = 9u; /* < OTP_SECRET_MIN */
    memset(&store, 0xAA, sizeof(store));
    assert(!otp_store_codec_decode(blob, sizeof(blob), &store));
    assert(store_is_zeroed(&store));

    build_v1(blob, 1u);
    blob[OTP_STORE_CODEC_V1_HEADER_SIZE + V1_OFF_SECRET_LEN] = 40u; /* > OTP_SECRET_MAX */
    memset(&store, 0xAA, sizeof(store));
    assert(!otp_store_codec_decode(blob, sizeof(blob), &store));
    assert(store_is_zeroed(&store));

    /* 名称 17 字节全非零:没有 NUL 终结。 */
    build_v1(blob, 1u);
    memset(blob + OTP_STORE_CODEC_V1_HEADER_SIZE, 'A', OTP_NAME_MAX + 1u);
    memset(&store, 0xAA, sizeof(store));
    assert(!otp_store_codec_decode(blob, sizeof(blob), &store));
    assert(store_is_zeroed(&store));

    /* count = 9 超过 v1 容量(8)。 */
    build_v1(blob, 8u);
    blob[17u] = 9u;
    memset(&store, 0xAA, sizeof(store));
    assert(!otp_store_codec_decode(blob, sizeof(blob), &store));
    assert(store_is_zeroed(&store));
}

/* 8 个账户的 v1 库迁移后新增第 9 个(带新参数),编码回 v2 再读回。 */
static void test_v1_migration_ninth(void) {
    uint8_t blob[OTP_STORE_CODEC_V1_SIZE];
    build_v1(blob, OTP_STORE_CODEC_V1_COUNT);
    otp_store_t store;
    assert(otp_store_codec_decode(blob, sizeof(blob), &store));
    assert(store.count == OTP_STORE_CODEC_V1_COUNT);

    otp_account_t ninth;
    assert(otp_account_set(&ninth, "NINTH", B32_20,
                           OTP_ALG_SHA256, 7u, 60u) == OTP_OK);
    /* 主机测试没有 NVS,直接按 otp_store_add 的落点手工追加。 */
    store.accounts[store.count++] = ninth;

    uint8_t out[OTP_STORE_CODEC_V2_SIZE];
    size_t out_len = 0u;
    assert(otp_store_codec_encode(&store, out, sizeof(out), &out_len));
    assert(out_len == OTP_STORE_CODEC_V2_SIZE);

    otp_store_t back;
    assert(otp_store_codec_decode(out, out_len, &back));
    assert(back.count == 9u);
    /* 前 8 个保持 v1 迁移结果:SHA1/6/30、原名称与密钥。 */
    for (uint8_t i = 0; i < 8u; ++i) {
        char name[OTP_NAME_MAX + 1u];
        snprintf(name, sizeof(name), "ACCOUNT%u", (unsigned)i);
        assert(strcmp(back.accounts[i].name, name) == 0);
        assert(back.accounts[i].alg == (uint8_t)OTP_ALG_SHA1);
        assert(back.accounts[i].digits == 6u && back.accounts[i].period == 30u);
        assert(back.accounts[i].secret_len == sizeof(RAW_20) - 1u);
        assert(memcmp(back.accounts[i].secret, RAW_20, sizeof(RAW_20) - 1u) == 0);
    }
    /* 第 9 个带着新参数完整落盘。 */
    assert(strcmp(back.accounts[8u].name, "NINTH") == 0);
    assert(back.accounts[8u].alg == (uint8_t)OTP_ALG_SHA256);
    assert(back.accounts[8u].digits == 7u && back.accounts[8u].period == 60u);
    char code[OTP_CODE_MAX + 1u];
    assert(otp_totp(&back.accounts[8u], 59ull, code, NULL) == OTP_OK);
    assert(strcmp(code, "4875740") == 0); /* SHA-256/7位/60秒,t=59(counter=0) */
}

static void test_capacity_boundary(void) {
    /* count = OTP_STORE_MAX 合法,count+1 拒收。 */
    otp_store_t store;
    memset(&store, 0, sizeof(store));
    store.version = OTP_STORE_VERSION;
    store.count = OTP_STORE_MAX;
    for (uint8_t i = 0; i < OTP_STORE_MAX; ++i) {
        char name[OTP_NAME_MAX + 1u];
        snprintf(name, sizeof(name), "ACC%02u", (unsigned)i);
        assert(otp_account_set(&store.accounts[i], name, "GEZDGNBVGY3TQOJQ",
                               OTP_ALG_SHA1, 6u, 30u) == OTP_OK);
    }
    uint8_t blob[OTP_STORE_CODEC_V2_SIZE];
    size_t blob_len = 0u;
    assert(otp_store_codec_encode(&store, blob, sizeof(blob), &blob_len));
    otp_store_t back;
    assert(otp_store_codec_decode(blob, blob_len, &back));
    assert(back.count == OTP_STORE_MAX);
    assert(strcmp(back.accounts[OTP_STORE_MAX - 1u].name, "ACC31") == 0);

    back.count = OTP_STORE_MAX + 1u;
    assert(!otp_store_codec_valid(&back));
}

int main(void) {
    test_sizes();
    test_v1_migration();
    test_v2_roundtrip();
    test_invalid_lengths();
    test_invalid_v2_fields();
    test_invalid_v1_fields();
    test_v1_migration_ninth();
    test_capacity_boundary();
    puts("otp_store_codec: v1 migration / v2 round-trip PASS");
    return 0;
}
