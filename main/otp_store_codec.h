#pragma once

#include "otp_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Vault blob codec: encoding, decoding, validation, and the v1 -> v2
 * migration as PURE functions. No ESP-IDF, no NVS, no clock - otp_store.c
 * only does the NVS I/O around these calls, and host tests exercise the
 * migration without a board.
 *
 * The on-flash layout is the natural C struct layout the firmware has always
 * written to NVS (little-endian target); the size macros below pin that ABI
 * and are asserted in otp_store_codec.c. Version 1 predates per-account
 * algorithms: 8 accounts, fixed SHA1/6/30. Version 2 carries alg in every
 * account and holds up to OTP_STORE_MAX accounts. */

#define OTP_STORE_MAX 32u

/* Legacy v1 ABI (never changes; recognized by blob length). */
#define OTP_STORE_CODEC_V1_ACCOUNT_SIZE 52u
#define OTP_STORE_CODEC_V1_HEADER_SIZE 18u
#define OTP_STORE_CODEC_V1_COUNT 8u
#define OTP_STORE_CODEC_V1_SIZE 440u

/* Current v2 ABI. */
#define OTP_STORE_CODEC_V2_ACCOUNT_SIZE 53u
#define OTP_STORE_CODEC_V2_HEADER_SIZE 18u
#define OTP_STORE_CODEC_V2_SIZE 1720u

/* Current store format version; otp_store_t.version is always this after a
 * successful decode (a migrated v1 blob is upgraded in memory and lands as
 * v2 on the next save). */
#define OTP_STORE_VERSION 2u

/* In-memory vault shared by otp_store.c and the codec. */
typedef struct {
    uint32_t version;
    uint64_t last_unix;
    bool clock_ready;
    otp_account_t accounts[OTP_STORE_MAX];
    uint8_t count;
} otp_store_t;

/* Decode a raw NVS blob into *out. The version is recognized by length:
 * exactly the v1 layout migrates every account to SHA1/6/30 (names, secrets,
 * order, count, last_unix and clock_ready preserved), exactly the v2 layout
 * is validated as v2. Any other length or any invalid field returns false
 * with *out zeroed - otp_store.c maps that to its unusable-storage behavior. */
bool otp_store_codec_decode(const void *data, size_t len, otp_store_t *out);

/* Encode *out (always v2) into out. Returns false when the store fails the
 * same validation as decode or cap is too small. *out_len receives the exact
 * blob length (OTP_STORE_CODEC_V2_SIZE). */
bool otp_store_codec_encode(const otp_store_t *store, void *out, size_t cap, size_t *out_len);

/* Validation shared by decode and encode: count within capacity, every
 * account in use with a legal alg, digits, period, secret length, and a
 * NUL-terminated name. */
bool otp_store_codec_valid(const otp_store_t *store);
