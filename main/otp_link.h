#pragma once

#include "otp_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* USB link console line protocol (PURE, host-testable).
 *
 * The device only accepts these lines while the user has opened the 电脑联机
 * page; nothing is accepted on any other screen. Replies never contain
 * secrets - LIST answers with account names only. TIME? answers with the
 * device's current unix seconds (a read; 0 means the clock was never set),
 * then an OK TIME terminator. EXPORT is the deliberate
 * exception: it echoes every account's Base32 secret (one
 * EXPORT otpauth://totp/<name>?secret=<base32>&algorithm=&digits=&period=
 * line each, with the name percent-encoded, then an OK EXPORT <n>
 * terminator) for backup or migration, and only while the link page is
 * physically open - the same gate that guards ADD. Anyone with USB access
 * can already read NVS (otp_store.h).
 *
 * ADD accepts the classic "ADD <name> <base32>" (SHA1/6/30) plus full
 * otpauth://totp/ URIs with algorithm/digits/period parameters; the bare
 * algorithm value "SHA" is accepted as SHA1 (v1.6 host tools wrote it).
 * 200 bytes covers the longest legal line: a 32-byte secret (52 Base32
 * chars) plus every parameter, in both the input and the EXPORT output
 * direction. */

#define OTP_LINK_LINE_MAX 200u

typedef enum {
    OTP_LINK_CMD_NONE = 0,
    OTP_LINK_CMD_ADD,
    OTP_LINK_CMD_TIME,
    OTP_LINK_CMD_TIME_GET,
    OTP_LINK_CMD_DEL,
    OTP_LINK_CMD_LIST,
    OTP_LINK_CMD_EXPORT,
} otp_link_cmd_t;

typedef struct {
    otp_link_cmd_t cmd;
    otp_account_t account;
    uint64_t unix_sec;
} otp_link_msg_t;

/* Parse one line (without the newline). Returns true and fills *msg on
 * success. On failure returns false and points *err at a short static reason
 * suitable for an ERR reply. */
bool otp_link_parse(const char *line, otp_link_msg_t *msg, const char **err);

/* Format one complete EXPORT line for *account (including the trailing
 * newline) into out. The name is percent-encoded: A-Z and 0-9 verbatim,
 * space as %20, any other byte as uppercase %XX. cap must be at least
 * OTP_LINK_LINE_MAX; returns false when the line would not fit or the
 * secret cannot be Base32-encoded. Round-trips through otp_link_parse's
 * otpauth ADD path (single internal spaces survive; consecutive spaces are
 * collapsed by the parser's name cleaning). */
bool otp_link_format_export(const otp_account_t *account, char *out, size_t cap);
