#include "otp_core.h"

#include <string.h>

static inline uint32_t rotl32(uint32_t value, unsigned bits) {
    return (value << bits) | (value >> (32u - bits));
}

static inline uint32_t rotr32(uint32_t value, unsigned bits) {
    return (value >> bits) | (value << (32u - bits));
}

static inline uint64_t rotr64(uint64_t value, unsigned bits) {
    return (value >> bits) | (value << (64u - bits));
}

static void sha1_block(uint32_t state[5], const uint8_t block[64]) {
    uint32_t words[80];
    for (unsigned i = 0; i < 16; ++i) {
        words[i] = ((uint32_t)block[i * 4u] << 24) |
                   ((uint32_t)block[i * 4u + 1u] << 16) |
                   ((uint32_t)block[i * 4u + 2u] << 8) |
                   (uint32_t)block[i * 4u + 3u];
    }
    for (unsigned i = 16; i < 80; ++i) {
        words[i] = rotl32(words[i - 3u] ^ words[i - 8u] ^ words[i - 14u] ^ words[i - 16u], 1u);
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (unsigned i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20u) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        uint32_t temp = rotl32(a, 5u) + f + e + k + words[i];
        e = d;
        d = c;
        c = rotl32(b, 30u);
        b = a;
        a = temp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

static void sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    uint32_t state[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    uint8_t block[64];
    size_t offset = 0;
    while (len - offset >= 64u) {
        sha1_block(state, data + offset);
        offset += 64u;
    }

    size_t tail = len - offset;
    memset(block, 0, sizeof(block));
    memcpy(block, data + offset, tail);
    block[tail] = 0x80u;
    if (tail >= 56u) {
        sha1_block(state, block);
        memset(block, 0, sizeof(block));
    }
    uint64_t bits = (uint64_t)len * 8u;
    for (unsigned i = 0; i < 8; ++i) block[63u - i] = (uint8_t)(bits >> (8u * i));
    sha1_block(state, block);
    for (unsigned i = 0; i < 5; ++i) {
        out[i * 4u] = (uint8_t)(state[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(state[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(state[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)state[i];
    }
}

static void sha256_block(uint32_t state[8], const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u, 0x3956C25Bu, 0x59F111F1u,
        0x923F82A4u, 0xAB1C5ED5u, 0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u,
        0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u, 0xE49B69C1u, 0xEFBE4786u,
        0x0FC19DC6u, 0x240CA1CCu, 0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
        0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u, 0xC6E00BF3u, 0xD5A79147u,
        0x06CA6351u, 0x14292967u, 0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u,
        0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u, 0xA2BFE8A1u, 0xA81A664Bu,
        0xC24B8B70u, 0xC76C51A3u, 0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
        0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u, 0x391C0CB3u, 0x4ED8AA4Au,
        0x5B9CCA4Fu, 0x682E6FF3u, 0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u,
        0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u,
    };
    uint32_t words[64];
    for (unsigned i = 0; i < 16; ++i) {
        words[i] = ((uint32_t)block[i * 4u] << 24) |
                   ((uint32_t)block[i * 4u + 1u] << 16) |
                   ((uint32_t)block[i * 4u + 2u] << 8) |
                   (uint32_t)block[i * 4u + 3u];
    }
    for (unsigned i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(words[i - 15u], 7u) ^ rotr32(words[i - 15u], 18u) ^
                      (words[i - 15u] >> 3u);
        uint32_t s1 = rotr32(words[i - 2u], 17u) ^ rotr32(words[i - 2u], 19u) ^
                      (words[i - 2u] >> 10u);
        words[i] = words[i - 16u] + s0 + words[i - 7u] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + k[i] + words[i];
        uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

static void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t state[8] = {0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
                         0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u};
    uint8_t block[64];
    size_t offset = 0;
    while (len - offset >= 64u) {
        sha256_block(state, data + offset);
        offset += 64u;
    }

    size_t tail = len - offset;
    memset(block, 0, sizeof(block));
    memcpy(block, data + offset, tail);
    block[tail] = 0x80u;
    if (tail >= 56u) {
        sha256_block(state, block);
        memset(block, 0, sizeof(block));
    }
    uint64_t bits = (uint64_t)len * 8u;
    for (unsigned i = 0; i < 8; ++i) block[63u - i] = (uint8_t)(bits >> (8u * i));
    sha256_block(state, block);
    for (unsigned i = 0; i < 8; ++i) {
        out[i * 4u] = (uint8_t)(state[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(state[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(state[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)state[i];
    }
}

static void sha512_block(uint64_t state[8], const uint8_t block[128]) {
    static const uint64_t k[80] = {
        0x428A2F98D728AE22ull, 0x7137449123EF65CDull, 0xB5C0FBCFEC4D3B2Full,
        0xE9B5DBA58189DBBCull, 0x3956C25BF348B538ull, 0x59F111F1B605D019ull,
        0x923F82A4AF194F9Bull, 0xAB1C5ED5DA6D8118ull, 0xD807AA98A3030242ull,
        0x12835B0145706FBEull, 0x243185BE4EE4B28Cull, 0x550C7DC3D5FFB4E2ull,
        0x72BE5D74F27B896Full, 0x80DEB1FE3B1696B1ull, 0x9BDC06A725C71235ull,
        0xC19BF174CF692694ull, 0xE49B69C19EF14AD2ull, 0xEFBE4786384F25E3ull,
        0x0FC19DC68B8CD5B5ull, 0x240CA1CC77AC9C65ull, 0x2DE92C6F592B0275ull,
        0x4A7484AA6EA6E483ull, 0x5CB0A9DCBD41FBD4ull, 0x76F988DA831153B5ull,
        0x983E5152EE66DFABull, 0xA831C66D2DB43210ull, 0xB00327C898FB213Full,
        0xBF597FC7BEEF0EE4ull, 0xC6E00BF33DA88FC2ull, 0xD5A79147930AA725ull,
        0x06CA6351E003826Full, 0x142929670A0E6E70ull, 0x27B70A8546D22FFCull,
        0x2E1B21385C26C926ull, 0x4D2C6DFC5AC42AEDull, 0x53380D139D95B3DFull,
        0x650A73548BAF63DEull, 0x766A0ABB3C77B2A8ull, 0x81C2C92E47EDAEE6ull,
        0x92722C851482353Bull, 0xA2BFE8A14CF10364ull, 0xA81A664BBC423001ull,
        0xC24B8B70D0F89791ull, 0xC76C51A30654BE30ull, 0xD192E819D6EF5218ull,
        0xD69906245565A910ull, 0xF40E35855771202Aull, 0x106AA07032BBD1B8ull,
        0x19A4C116B8D2D0C8ull, 0x1E376C085141AB53ull, 0x2748774CDF8EEB99ull,
        0x34B0BCB5E19B48A8ull, 0x391C0CB3C5C95A63ull, 0x4ED8AA4AE3418ACBull,
        0x5B9CCA4F7763E373ull, 0x682E6FF3D6B2B8A3ull, 0x748F82EE5DEFB2FCull,
        0x78A5636F43172F60ull, 0x84C87814A1F0AB72ull, 0x8CC702081A6439ECull,
        0x90BEFFFA23631E28ull, 0xA4506CEBDE82BDE9ull, 0xBEF9A3F7B2C67915ull,
        0xC67178F2E372532Bull, 0xCA273ECEEA26619Cull, 0xD186B8C721C0C207ull,
        0xEADA7DD6CDE0EB1Eull, 0xF57D4F7FEE6ED178ull, 0x06F067AA72176FBAull,
        0x0A637DC5A2C898A6ull, 0x113F9804BEF90DAEull, 0x1B710B35131C471Bull,
        0x28DB77F523047D84ull, 0x32CAAB7B40C72493ull, 0x3C9EBE0A15C9BEBCull,
        0x431D67C49C100D4Cull, 0x4CC5D4BECB3E42B6ull, 0x597F299CFC657E2Aull,
        0x5FCB6FAB3AD6FAECull, 0x6C44198C4A475817ull,
    };
    uint64_t words[80];
    for (unsigned i = 0; i < 16; ++i) {
        words[i] = ((uint64_t)block[i * 8u] << 56) |
                   ((uint64_t)block[i * 8u + 1u] << 48) |
                   ((uint64_t)block[i * 8u + 2u] << 40) |
                   ((uint64_t)block[i * 8u + 3u] << 32) |
                   ((uint64_t)block[i * 8u + 4u] << 24) |
                   ((uint64_t)block[i * 8u + 5u] << 16) |
                   ((uint64_t)block[i * 8u + 6u] << 8) |
                   (uint64_t)block[i * 8u + 7u];
    }
    for (unsigned i = 16; i < 80; ++i) {
        uint64_t s0 = rotr64(words[i - 15u], 1u) ^ rotr64(words[i - 15u], 8u) ^
                      (words[i - 15u] >> 7u);
        uint64_t s1 = rotr64(words[i - 2u], 19u) ^ rotr64(words[i - 2u], 61u) ^
                      (words[i - 2u] >> 6u);
        words[i] = words[i - 16u] + s0 + words[i - 7u] + s1;
    }

    uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint64_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0; i < 80; ++i) {
        uint64_t s1 = rotr64(e, 14u) ^ rotr64(e, 18u) ^ rotr64(e, 41u);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + s1 + ch + k[i] + words[i];
        uint64_t s0 = rotr64(a, 28u) ^ rotr64(a, 34u) ^ rotr64(a, 39u);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

static void sha512(const uint8_t *data, size_t len, uint8_t out[64]) {
    uint64_t state[8] = {0x6A09E667F3BCC908ull, 0xBB67AE8584CAA73Bull,
                         0x3C6EF372FE94F82Bull, 0xA54FF53A5F1D36F1ull,
                         0x510E527FADE682D1ull, 0x9B05688C2B3E6C1Full,
                         0x1F83D9ABFB41BD6Bull, 0x5BE0CD19137E2179ull};
    uint8_t block[128];
    size_t offset = 0;
    while (len - offset >= 128u) {
        sha512_block(state, data + offset);
        offset += 128u;
    }

    size_t tail = len - offset;
    memset(block, 0, sizeof(block));
    memcpy(block, data + offset, tail);
    block[tail] = 0x80u;
    if (tail >= 112u) {
        sha512_block(state, block);
        memset(block, 0, sizeof(block));
    }
    uint64_t bits = (uint64_t)len * 8u;
    for (unsigned i = 0; i < 8; ++i) block[127u - i] = (uint8_t)(bits >> (8u * i));
    sha512_block(state, block);
    for (unsigned i = 0; i < 8; ++i) {
        out[i * 8u] = (uint8_t)(state[i] >> 56);
        out[i * 8u + 1u] = (uint8_t)(state[i] >> 48);
        out[i * 8u + 2u] = (uint8_t)(state[i] >> 40);
        out[i * 8u + 3u] = (uint8_t)(state[i] >> 32);
        out[i * 8u + 4u] = (uint8_t)(state[i] >> 24);
        out[i * 8u + 5u] = (uint8_t)(state[i] >> 16);
        out[i * 8u + 6u] = (uint8_t)(state[i] >> 8);
        out[i * 8u + 7u] = (uint8_t)state[i];
    }
}

void otp_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    if (data && out) sha256(data, len, out);
}

void otp_sha512(const uint8_t *data, size_t len, uint8_t out[64]) {
    if (data && out) sha512(data, len, out);
}

const char *otp_alg_name(otp_alg_t alg) {
    switch (alg) {
    case OTP_ALG_SHA1: return "SHA1";
    case OTP_ALG_SHA256: return "SHA256";
    case OTP_ALG_SHA512: return "SHA512";
    default: return "?";
    }
}

static bool alg_valid(unsigned alg) {
    return alg <= (unsigned)OTP_ALG_SHA512;
}

static size_t alg_mac_len(otp_alg_t alg) {
    return alg == OTP_ALG_SHA1 ? 20u : alg == OTP_ALG_SHA256 ? 32u : 64u;
}

static size_t alg_block_len(otp_alg_t alg) {
    return alg == OTP_ALG_SHA512 ? 128u : 64u;
}

/* HMAC for any supported hash, but ONLY for the fixed 8-byte TOTP counter
 * message: inner/outer are sized exactly for block + 8 bytes, so any longer
 * message would overflow them. Keep message_length hard-wired to 8 (the
 * signature takes the counter by array type); do not generalize without
 * resizing those buffers. Key length is arbitrary - keys longer than the
 * block size are hashed down first (RFC 2104 / RFC 4231 test case 6). */
static void hmac_sha(otp_alg_t alg, const uint8_t *key, size_t key_len,
                     const uint8_t message[8], uint8_t *out) {
    size_t block_len = alg_block_len(alg);
    size_t mac_len = alg_mac_len(alg);
    uint8_t normalized[128];
    memset(normalized, 0, sizeof(normalized));
    if (key_len > block_len) {
        if (alg == OTP_ALG_SHA256) sha256(key, key_len, normalized);
        else if (alg == OTP_ALG_SHA512) sha512(key, key_len, normalized);
        else sha1(key, key_len, normalized);
    } else {
        memcpy(normalized, key, key_len);
    }

    uint8_t inner[128 + 8];
    uint8_t outer[128 + 64];
    for (size_t i = 0; i < block_len; ++i) {
        inner[i] = (uint8_t)(normalized[i] ^ 0x36u);
        outer[i] = (uint8_t)(normalized[i] ^ 0x5Cu);
    }
    memcpy(inner + block_len, message, 8u);
    if (alg == OTP_ALG_SHA256) sha256(inner, block_len + 8u, outer + block_len);
    else if (alg == OTP_ALG_SHA512) sha512(inner, block_len + 8u, outer + block_len);
    else sha1(inner, block_len + 8u, outer + block_len);
    if (alg == OTP_ALG_SHA256) sha256(outer, block_len + mac_len, out);
    else if (alg == OTP_ALG_SHA512) sha512(outer, block_len + mac_len, out);
    else sha1(outer, block_len + mac_len, out);
    memset(normalized, 0, sizeof(normalized));
    memset(inner, 0, sizeof(inner));
    memset(outer, 0, sizeof(outer));
}

static int base32_value(char ch) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= '2' && ch <= '7') return ch - '2' + 26;
    return -1;
}

otp_status_t otp_base32_decode(const char *text, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!text || !out || !out_len) return OTP_ERR_RANGE;
    uint64_t buffer = 0;
    unsigned bits = 0;
    size_t written = 0;
    for (const char *cursor = text; *cursor; ++cursor) {
        if (*cursor == ' ' || *cursor == '-' || *cursor == '=') continue;
        int value = base32_value(*cursor);
        if (value < 0) return OTP_ERR_FORMAT;
        buffer = (buffer << 5) | (uint64_t)value;
        bits += 5u;
        if (bits >= 8u) {
            bits -= 8u;
            if (written >= out_cap) return OTP_ERR_RANGE;
            out[written++] = (uint8_t)(buffer >> bits);
            buffer &= (bits == 0u) ? 0u : ((1ull << bits) - 1ull);
        }
    }
    /* 标准 Base32 尾组(2/4/5/7 个字符)余 0-4 位,低位丢弃;
     * 余 ≥5 位即非法尾组(1/3/6 个字符)。 */
    if (bits >= 5u) return OTP_ERR_FORMAT;
    if (written < OTP_SECRET_MIN || written > OTP_SECRET_MAX) return OTP_ERR_RANGE;
    *out_len = written;
    return OTP_OK;
}

otp_status_t otp_base32_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    if (!in || !out || in_len < OTP_SECRET_MIN || in_len > OTP_SECRET_MAX) return OTP_ERR_RANGE;
    size_t need = (in_len * 8u + 4u) / 5u + 1u;
    if (out_cap < need) return OTP_ERR_RANGE;
    uint64_t buffer = 0;
    unsigned bits = 0;
    size_t written = 0;
    for (size_t i = 0; i < in_len; ++i) {
        buffer = (buffer << 8) | in[i];
        bits += 8u;
        while (bits >= 5u) {
            bits -= 5u;
            out[written++] = alphabet[(buffer >> bits) & 31u];
        }
    }
    if (bits) out[written++] = alphabet[(buffer << (5u - bits)) & 31u];
    out[written] = '\0';
    return OTP_OK;
}

unsigned otp_period_remaining(uint64_t now_sec, uint32_t period) {
    if (period == 0u) return 0u;
    unsigned used = (unsigned)(now_sec % period);
    return used == 0u ? period : period - used;
}

uint64_t otp_clock_from_code(uint64_t matched, uint32_t period) {
    /* 60 秒验证码窗口的起点在 Unix 时间里总是 60 的倍数,所以
     * matched - (matched % 60) 恒等于真实窗口起点 W,再加 30 就是真正的窗口
     * 中点——无论命中的格点落在窗口的前半格还是后半格都成立(不能用
     * % 30 的版本,它在后半格会算到下一个窗口起点)。period 为 30 时返回
     * matched(与 v1.6 一致),其它 period(含 0、90 等异常值)按 30 处理。 */
    if (period != OTP_PERIOD_MAX) return matched;
    return matched - (matched % OTP_PERIOD_MAX) + OTP_PERIOD_MAX / 2u;
}

bool otp_name_valid(const char *name) {
    if (!name || !name[0]) return false;
    size_t len = 0;
    bool visible = false;
    for (const unsigned char *cursor = (const unsigned char *)name; *cursor; ++cursor) {
        if (++len > OTP_NAME_MAX || *cursor < 0x20u || *cursor == 0x7Fu) return false;
        /* 界面用 > 结束输入，账号名本身不允许保留这个控制符。 */
        if (*cursor == '>') return false;
        if (*cursor > 0x20u) visible = true;
    }
    return visible;
}

otp_status_t otp_totp_raw(otp_alg_t alg, const uint8_t *secret, size_t secret_len,
                          uint64_t now_sec, uint32_t period, unsigned digits,
                          char code[OTP_CODE_MAX + 1u], unsigned *remaining_sec) {
    if (!secret || !code || secret_len == 0u) return OTP_ERR_RANGE;
    if (!alg_valid((unsigned)alg) || period == 0u || period > 300u ||
        digits < OTP_DIGITS || digits > OTP_CODE_MAX) {
        return OTP_ERR_RANGE;
    }

    uint64_t counter = now_sec / period;
    uint8_t message[8];
    for (unsigned i = 0; i < 8; ++i) message[7u - i] = (uint8_t)(counter >> (8u * i));

    uint8_t mac[64];
    hmac_sha(alg, secret, secret_len, message, mac);
    size_t mac_len = alg_mac_len(alg);
    unsigned offset = mac[mac_len - 1u] & 0x0Fu;
    /* 动态截断:最高位清零后拼 4 字节。10^8 以内取模,32 位无符号不会溢出。 */
    uint32_t binary = ((uint32_t)(mac[offset] & 0x7Fu) << 24) |
                      ((uint32_t)mac[offset + 1u] << 16) |
                      ((uint32_t)mac[offset + 2u] << 8) |
                      (uint32_t)mac[offset + 3u];
    uint32_t mod = 1u;
    for (unsigned i = 0; i < digits; ++i) mod *= 10u;
    binary %= mod;
    for (unsigned i = digits; i > 0u; --i) {
        code[i - 1u] = (char)('0' + (binary % 10u));
        binary /= 10u;
    }
    code[digits] = '\0';
    if (remaining_sec) *remaining_sec = otp_period_remaining(now_sec, period);
    memset(mac, 0, sizeof(mac));
    return OTP_OK;
}

otp_status_t otp_totp(const otp_account_t *account, uint64_t now_sec,
                      char code[OTP_CODE_MAX + 1u], unsigned *remaining_sec) {
    if (!account) return OTP_ERR_RANGE;
    if (account->secret_len < OTP_SECRET_MIN || account->secret_len > OTP_SECRET_MAX) {
        return OTP_ERR_RANGE;
    }
    /* 账户周期只允许 30/60(raw 面向 RFC 向量放宽);被改坏的账户不出码。 */
    if (account->period != OTP_PERIOD_MIN && account->period != OTP_PERIOD_MAX) {
        return OTP_ERR_RANGE;
    }
    return otp_totp_raw((otp_alg_t)account->alg, account->secret, account->secret_len,
                        now_sec, account->period, account->digits, code, remaining_sec);
}

bool otp_code_equal(const char *left, const char *right, unsigned digits) {
    if (!left || !right || digits < OTP_DIGITS || digits > OTP_CODE_MAX) return false;
    unsigned diff = 0;
    for (unsigned i = 0; i < digits; ++i) diff |= (unsigned char)(left[i] ^ right[i]);
    return diff == 0u && left[digits] == '\0' && right[digits] == '\0';
}

size_t otp_code_group(const char *code, char *out, size_t cap) {
    if (!code || !out || cap == 0u) return 0u;
    size_t len = strlen(code);
    /* 6/7 位在第三位后分组,8 位在第四位后分组;其余长度原样拷贝。 */
    size_t split = (len == OTP_CODE_MAX) ? 4u : 3u;
    size_t written = 0u;
    for (size_t i = 0u; code[i] != '\0'; ++i) {
        if (written + 1u >= cap) break;
        if (i == split && len > split) {
            out[written++] = ' ';
            if (written + 1u >= cap) break;
        }
        out[written++] = code[i];
    }
    out[written] = '\0';
    return written;
}

size_t otp_base32_group(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0u) return 0u;
    size_t written = 0u;
    size_t since_space = 0u;
    for (size_t i = 0u; in[i] != '\0'; ++i) {
        if (written + 1u >= cap) break;
        if (since_space == 4u) {
            out[written++] = ' ';
            since_space = 0u;
            if (written + 1u >= cap) break;
        }
        out[written++] = in[i];
        since_space++;
    }
    out[written] = '\0';
    return written;
}

otp_status_t otp_account_set(otp_account_t *account, const char *name, const char *base32,
                             otp_alg_t alg, unsigned digits, unsigned period) {
    if (!account || !otp_name_valid(name)) return OTP_ERR_FORMAT;
    if (!alg_valid((unsigned)alg) || digits < OTP_DIGITS || digits > OTP_CODE_MAX ||
        (period != OTP_PERIOD_MIN && period != OTP_PERIOD_MAX)) {
        return OTP_ERR_RANGE;
    }
    otp_account_t next;
    memset(&next, 0, sizeof(next));
    strncpy(next.name, name, OTP_NAME_MAX);
    size_t secret_len = 0;
    otp_status_t status = otp_base32_decode(base32, next.secret, sizeof(next.secret), &secret_len);
    if (status != OTP_OK) return status;
    next.secret_len = (uint8_t)secret_len;
    next.digits = (uint8_t)digits;
    next.period = (uint8_t)period;
    next.alg = (uint8_t)alg;
    *account = next;
    return OTP_OK;
}

void otp_account_clear(otp_account_t *account) {
    if (account) memset(account, 0, sizeof(*account));
}

bool otp_account_used(const otp_account_t *account) {
    return account && account->secret_len >= OTP_SECRET_MIN && account->name[0] != '\0';
}
