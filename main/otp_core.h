#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* RFC 6238 TOTP core.
 * The functions only operate on supplied bytes and never read a clock, Flash,
 * keypad, or display. That keeps host tests deterministic on a machine without
 * an ESP32-C3 or a battery-backed RTC. */

#define OTP_SECRET_MIN 10u
#define OTP_SECRET_MAX 32u
#define OTP_NAME_MAX 16u
#define OTP_PERIOD_SEC 30u
#define OTP_DIGITS 6u
#define OTP_CODE_MAX 8u
#define OTP_PERIOD_MIN 30u
#define OTP_PERIOD_MAX 60u

/* Hash algorithms an account can use. The stored value is the enum number;
 * it lives inside the persisted vault blob (otp_store_codec.h), so existing
 * numbers must never change meaning. */
typedef enum {
    OTP_ALG_SHA1 = 0,
    OTP_ALG_SHA256 = 1,
    OTP_ALG_SHA512 = 2,
} otp_alg_t;

typedef struct {
    char name[OTP_NAME_MAX + 1u];
    uint8_t secret[OTP_SECRET_MAX];
    uint8_t secret_len;
    uint8_t digits;
    uint8_t period;
    uint8_t alg; /* otp_alg_t */
} otp_account_t;

typedef enum {
    OTP_OK = 0,
    OTP_ERR_RANGE,
    OTP_ERR_FORMAT,
    OTP_ERR_FULL,
    OTP_ERR_EMPTY,
} otp_status_t;

/* Bare SHA-256 / SHA-512 digests (RFC 6238 needs them; kept pure and
 * dependency-free so host tests compile without ESP-IDF). */
void otp_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
void otp_sha512(const uint8_t *data, size_t len, uint8_t out[64]);

/* "SHA1" / "SHA256" / "SHA512"; "?" for out-of-range values. */
const char *otp_alg_name(otp_alg_t alg);

/* Decode RFC 4648 Base32. Spaces, hyphens, and padding are skipped; lowercase
 * is accepted. The output buffer must hold OTP_SECRET_MAX bytes. */
otp_status_t otp_base32_decode(const char *text, uint8_t *out, size_t out_cap, size_t *out_len);

/* Map bytes back to canonical Base32 for on-device confirmation. */
otp_status_t otp_base32_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap);

/* Copy in to out with one space after every four characters so a long Base32
 * secret stays readable on the narrow screen. Returns the number of bytes
 * written excluding the terminating NUL; output is truncated to cap-1. */
size_t otp_base32_group(const char *in, char *out, size_t cap);

/* Group a numeric code for display: 6 digits "123 456", 7 digits "123 4567",
 * 8 digits "1234 5678". Other lengths are copied unchanged. Returns the
 * number of bytes written excluding the terminating NUL; truncated to cap-1.
 * Every screen that shows a code goes through this so all pages agree. */
size_t otp_code_group(const char *code, char *out, size_t cap);

/* Account-level TOTP: uses the account's own algorithm, digits, and period.
 * Enforces the stored-secret length limits (OTP_SECRET_MIN..MAX). */
otp_status_t otp_totp(const otp_account_t *account, uint64_t now_sec,
                      char code[OTP_CODE_MAX + 1u], unsigned *remaining_sec);

/* Raw TOTP without the account secret-length cap, so RFC 6238 vectors whose
 * keys exceed OTP_SECRET_MAX (the 64-byte SHA-512 key) stay testable. */
otp_status_t otp_totp_raw(otp_alg_t alg, const uint8_t *secret, size_t secret_len,
                          uint64_t now_sec, uint32_t period, unsigned digits,
                          char code[OTP_CODE_MAX + 1u], unsigned *remaining_sec);

/* Constant-time comparison; both strings must hold exactly digits characters.
 * digits bounds follow the account rules (6..8). */
bool otp_code_equal(const char *left, const char *right, unsigned digits);
unsigned otp_period_remaining(uint64_t now_sec, uint32_t period);

/* 用「当前验证码」反推时钟：matched 是命中的 30 秒格点，period 是参照账户周期。
 * 60 秒窗口的起点恒为 60 的倍数，matched 折回窗口起点后加 30 得到真正的窗口
 * 中点（格点落在前半格或后半格都成立）；period 为 30 时返回 matched（与 v1.6
 * 一致），其它 period 按 30 处理。 */
uint64_t otp_clock_from_code(uint64_t matched, uint32_t period);
bool otp_name_valid(const char *name);

/* name and Base32 secret as before; alg/digits/period are validated against
 * the account rules (alg in range, digits 6..8, period 30 or 60) and stored
 * into the account. Out-of-range parameters return OTP_ERR_RANGE. */
otp_status_t otp_account_set(otp_account_t *account, const char *name, const char *base32,
                             otp_alg_t alg, unsigned digits, unsigned period);
void otp_account_clear(otp_account_t *account);
bool otp_account_used(const otp_account_t *account);
