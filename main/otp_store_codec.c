// otp_store_codec.c - pure v1/v2 vault blob codec. PURE C, no IDF/NVS.
// The blob layout mirrors the natural struct layout the firmware has always
// written to NVS, so existing devices migrate by blob length alone.
//
// 编解码按偏移直读直写调用方给出的缓冲区,不实例化任何整库大小的中间对象:
// 下面的结构体类型只作为线上布局的见证(用 _Static_assert 钉住总大小与每个
// 字段偏移),使加载/保存可以安全地跑在 4 KiB 栈的按键/联机任务里。
#include "otp_store_codec.h"

#include <stddef.h>
#include <string.h>

/* Layout witnesses only - never instantiated. */
typedef struct {
    char name[OTP_NAME_MAX + 1u];
    uint8_t secret[OTP_SECRET_MAX];
    uint8_t secret_len;
    uint8_t digits;
    uint8_t period;
} codec_account_v1_t;

typedef struct {
    uint32_t version;
    uint64_t last_unix;
    uint8_t clock_ready;
    uint8_t count;
    codec_account_v1_t accounts[OTP_STORE_CODEC_V1_COUNT];
} codec_blob_v1_t;

typedef struct {
    uint32_t version;
    uint64_t last_unix;
    uint8_t clock_ready;
    uint8_t count;
    otp_account_t accounts[OTP_STORE_MAX];
} codec_blob_v2_t;

/* Pin the on-flash ABI: the size macros in the header must match what the
 * compiler actually lays out, or length-based version detection breaks.
 * Every wire field's offset is pinned too - swapping two adjacent uint8_t
 * fields keeps the struct size unchanged, which a size assert cannot catch. */
_Static_assert(sizeof(codec_account_v1_t) == OTP_STORE_CODEC_V1_ACCOUNT_SIZE,
               "v1 account ABI drift");
_Static_assert(sizeof(codec_blob_v1_t) == OTP_STORE_CODEC_V1_SIZE,
               "v1 blob ABI drift");
_Static_assert(sizeof(otp_account_t) == OTP_STORE_CODEC_V2_ACCOUNT_SIZE,
               "v2 account ABI drift");
_Static_assert(sizeof(codec_blob_v2_t) == OTP_STORE_CODEC_V2_SIZE,
               "v2 blob ABI drift");

/* Shared v1/v2 header: u32 version, u64 last_unix, u8 clock_ready, u8 count. */
_Static_assert(offsetof(codec_blob_v1_t, version) == 0u, "v1 version offset");
_Static_assert(offsetof(codec_blob_v1_t, last_unix) == 8u, "v1 last_unix offset");
_Static_assert(offsetof(codec_blob_v1_t, clock_ready) == 16u, "v1 clock_ready offset");
_Static_assert(offsetof(codec_blob_v1_t, count) == 17u, "v1 count offset");
_Static_assert(offsetof(codec_blob_v1_t, accounts) == OTP_STORE_CODEC_V1_HEADER_SIZE,
               "v1 accounts offset");
_Static_assert(offsetof(codec_blob_v2_t, version) == 0u, "v2 version offset");
_Static_assert(offsetof(codec_blob_v2_t, last_unix) == 8u, "v2 last_unix offset");
_Static_assert(offsetof(codec_blob_v2_t, clock_ready) == 16u, "v2 clock_ready offset");
_Static_assert(offsetof(codec_blob_v2_t, count) == 17u, "v2 count offset");
_Static_assert(offsetof(codec_blob_v2_t, accounts) == OTP_STORE_CODEC_V2_HEADER_SIZE,
               "v2 accounts offset");

/* Per-account record: v1 records and v2 otp_account_t share the first 52
 * bytes; v2 appends one alg byte. */
_Static_assert(offsetof(codec_account_v1_t, name) == 0u, "v1 name offset");
_Static_assert(offsetof(codec_account_v1_t, secret) == OTP_NAME_MAX + 1u,
               "v1 secret offset");
_Static_assert(offsetof(codec_account_v1_t, secret_len) == OTP_NAME_MAX + 1u + OTP_SECRET_MAX,
               "v1 secret_len offset");
_Static_assert(offsetof(codec_account_v1_t, digits) == OTP_NAME_MAX + 2u + OTP_SECRET_MAX,
               "v1 digits offset");
_Static_assert(offsetof(codec_account_v1_t, period) == OTP_NAME_MAX + 3u + OTP_SECRET_MAX,
               "v1 period offset");
_Static_assert(offsetof(otp_account_t, name) == 0u, "v2 name offset");
_Static_assert(offsetof(otp_account_t, secret) == OTP_NAME_MAX + 1u,
               "v2 secret offset");
_Static_assert(offsetof(otp_account_t, secret_len) == OTP_NAME_MAX + 1u + OTP_SECRET_MAX,
               "v2 secret_len offset");
_Static_assert(offsetof(otp_account_t, digits) == OTP_NAME_MAX + 2u + OTP_SECRET_MAX,
               "v2 digits offset");
_Static_assert(offsetof(otp_account_t, period) == OTP_NAME_MAX + 3u + OTP_SECRET_MAX,
               "v2 period offset");
_Static_assert(offsetof(otp_account_t, alg) == OTP_NAME_MAX + 4u + OTP_SECRET_MAX,
               "v2 alg offset");

/* 线上多字节字段一律小端;按字节组装,避免把 blob 拷进栈上的结构体再解析。 */
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t le64(const uint8_t *p) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8u; ++i) value |= (uint64_t)p[i] << (8u * i);
    return value;
}

static void put_le32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4u; ++i) p[i] = (uint8_t)(value >> (8u * i));
}

static void put_le64(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8u; ++i) p[i] = (uint8_t)(value >> (8u * i));
}

static bool account_name_ok(const otp_account_t *account) {
    return memchr(account->name, '\0', OTP_NAME_MAX + 1u) != NULL;
}

/* Rules an account must satisfy in the persisted vault (both versions). */
static bool account_sane(const otp_account_t *account) {
    if (!otp_account_used(account)) return false;
    if (!account_name_ok(account)) return false;
    if (account->secret_len < OTP_SECRET_MIN || account->secret_len > OTP_SECRET_MAX) return false;
    return true;
}

static bool v2_account_sane(const otp_account_t *account) {
    if (!account_sane(account)) return false;
    if (account->alg > (uint8_t)OTP_ALG_SHA512) return false;
    if (account->digits < OTP_DIGITS || account->digits > OTP_CODE_MAX) return false;
    if (account->period != OTP_PERIOD_MIN && account->period != OTP_PERIOD_MAX) return false;
    return true;
}

bool otp_store_codec_valid(const otp_store_t *store) {
    if (!store || store->count > OTP_STORE_MAX) return false;
    for (uint8_t i = 0; i < store->count; ++i) {
        if (!v2_account_sane(&store->accounts[i])) return false;
    }
    return true;
}

/* v1 carried no algorithm: every account was SHA1 with 6 digits over 30 s. */
static bool decode_v1(const uint8_t *blob, otp_store_t *out) {
    if (le32(blob + offsetof(codec_blob_v1_t, version)) != 1u ||
        blob[offsetof(codec_blob_v1_t, count)] > OTP_STORE_CODEC_V1_COUNT) {
        return false;
    }
    const uint8_t *records = blob + offsetof(codec_blob_v1_t, accounts);
    for (uint8_t i = 0; i < blob[offsetof(codec_blob_v1_t, count)]; ++i) {
        const uint8_t *rec = records + (size_t)i * OTP_STORE_CODEC_V1_ACCOUNT_SIZE;
        otp_account_t *account = &out->accounts[i];
        memset(account, 0, sizeof(*account));
        memcpy(account->name, rec + offsetof(codec_account_v1_t, name), OTP_NAME_MAX + 1u);
        memcpy(account->secret, rec + offsetof(codec_account_v1_t, secret), OTP_SECRET_MAX);
        account->secret_len = rec[offsetof(codec_account_v1_t, secret_len)];
        account->digits = rec[offsetof(codec_account_v1_t, digits)];
        account->period = rec[offsetof(codec_account_v1_t, period)];
        account->alg = (uint8_t)OTP_ALG_SHA1;
        /* v1 只可能是 SHA1/6/30：字段不合旧约定即不是合法 v1 数据。 */
        if (!account_sane(account) || account->digits != OTP_DIGITS ||
            account->period != OTP_PERIOD_SEC) {
            memset(out, 0, sizeof(*out));
            return false;
        }
    }
    out->version = OTP_STORE_VERSION;
    out->last_unix = le64(blob + offsetof(codec_blob_v1_t, last_unix));
    out->clock_ready = blob[offsetof(codec_blob_v1_t, clock_ready)] != 0;
    out->count = blob[offsetof(codec_blob_v1_t, count)];
    return true;
}

static bool decode_v2(const uint8_t *blob, otp_store_t *out) {
    out->version = le32(blob + offsetof(codec_blob_v2_t, version));
    out->last_unix = le64(blob + offsetof(codec_blob_v2_t, last_unix));
    out->clock_ready = blob[offsetof(codec_blob_v2_t, clock_ready)] != 0;
    out->count = blob[offsetof(codec_blob_v2_t, count)];
    /* otp_account_t 的线上布局已由上面的 offsetof 断言钉死,整块平移即可。 */
    memcpy(out->accounts, blob + offsetof(codec_blob_v2_t, accounts),
           OTP_STORE_MAX * sizeof(out->accounts[0]));
    if (!otp_store_codec_valid(out) || out->version != OTP_STORE_VERSION) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    return true;
}

bool otp_store_codec_decode(const void *data, size_t len, otp_store_t *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!data || !out) return false;
    if (len == OTP_STORE_CODEC_V1_SIZE) return decode_v1(data, out);
    if (len == OTP_STORE_CODEC_V2_SIZE) return decode_v2(data, out);
    return false;
}

bool otp_store_codec_encode(const otp_store_t *store, void *out, size_t cap, size_t *out_len) {
    if (!store || !out || !out_len) return false;
    if (cap < OTP_STORE_CODEC_V2_SIZE || !otp_store_codec_valid(store)) return false;
    uint8_t *blob = out;
    memset(blob, 0, OTP_STORE_CODEC_V2_SIZE);
    put_le32(blob + offsetof(codec_blob_v2_t, version), OTP_STORE_VERSION);
    put_le64(blob + offsetof(codec_blob_v2_t, last_unix), store->last_unix);
    blob[offsetof(codec_blob_v2_t, clock_ready)] = store->clock_ready ? 1u : 0u;
    blob[offsetof(codec_blob_v2_t, count)] = store->count;
    memcpy(blob + offsetof(codec_blob_v2_t, accounts), store->accounts,
           OTP_STORE_MAX * sizeof(store->accounts[0]));
    *out_len = OTP_STORE_CODEC_V2_SIZE;
    return true;
}
