// main/pw_link.h - 电脑联机 console line protocol (PURE C, no IDF/LVGL).
// Host-testable: parsing/formatting lives here, transport lives in
// pwcard_app.c (USB-Serial-JTAG) and pw_ble.c (Nordic UART Service).
//
// UTF-8 text lines terminated by '\n'; verbs are case-insensitive; a line is
// at most PW_LINK_LINE_MAX bytes including the terminator (over-long lines
// answer "ERR 行太长" and are discarded to end of line). Replies never contain
// secrets except EXPORT, which is the deliberate backup/migration exception
// and only works while the user keeps the link page physically open - the
// same gate that guards ADD/SET/DEL/SEED.
#pragma once

#include "pw_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One console line including the terminating byte. */
#define PW_LINK_LINE_MAX 96u

typedef enum {
    PW_LINK_CMD_NONE = 0,
    PW_LINK_CMD_LIST,
    PW_LINK_CMD_ADD,
    PW_LINK_CMD_SET,
    PW_LINK_CMD_DEL,
    PW_LINK_CMD_EXPORT,
    PW_LINK_CMD_SEED,
    PW_LINK_CMD_CARD,
} pw_link_cmd_t;

typedef struct {
    pw_link_cmd_t cmd;
    pw_site_t site;               /* ADD/SET: normalized site; DEL: name only */
    uint8_t seed[PW_SEED_BYTES];  /* SEED: verified candidate seed */
} pw_link_msg_t;

/* 组帧累加器:USB 与 BLE 两个传输层共用的纯字节流 -> 行分帧器。CR 与 LF
 * 都结束一行(CRLF 算一个);空行不报告;一条行的内容字节超过
 * PW_LINK_LINE_MAX - 1 时首次报告 TOO_LONG,之后把余下字节丢弃到行尾。 */
typedef struct {
    char buf[PW_LINK_LINE_MAX];   /* READY 时:一条 NUL 结尾的完整行 */
    size_t fill;
    bool discarding;              /* 超长行:丢弃模式直到行尾 */
} pw_line_acc_t;

typedef enum {
    PW_LINE_NONE = 0,             /* 字节已吸收,还没有完整行 */
    PW_LINE_READY,                /* acc->buf 里有一条完整行 */
    PW_LINE_TOO_LONG,             /* 该行首次超长(每次行只报告一次) */
} pw_line_result_t;

void pw_line_reset(pw_line_acc_t *acc);
pw_line_result_t pw_line_feed(pw_line_acc_t *acc, uint8_t ch);

/* Parse one line (without the '\n'). Returns true and fills *msg on success.
 * On failure returns false and points *err at a short static reason suitable
 * for an "ERR <reason>" reply; *err == NULL (and no reply) means "empty line,
 * ignore silently". */
bool pw_link_parse(const char *line, pw_link_msg_t *msg, const char **err);

/* "LIST <序号> <名称> <模式> <行> <列> <长度>\n" for *site; index is 1-based.
 * Rows are 1-8, columns uppercase A-J, mode PW or PIN, length decimal. */
bool pw_link_format_list(const pw_site_t *site, uint32_t index, char *out,
                         size_t cap);

/* "SITE <名称> <模式> <行> <列> <长度>\n" - the per-site EXPORT line. */
bool pw_link_format_site(const pw_site_t *site, char *out, size_t cap);

/* "CARD <行号> <10 个卡字符>\n"; chars10 must hold exactly PW_COLS_N
 * characters from pw_card_build. */
bool pw_link_format_card_row(const char *chars10, uint32_t row_number,
                             char *out, size_t cap);

/* "SEED <32 位小写 hex> <2 位小写 CRC-8 hex>\n" - the same seed/CRC display
 * the seed page shows, formatted for the EXPORT preamble. */
bool pw_link_format_seed(const uint8_t seed[PW_SEED_BYTES], char *out,
                         size_t cap);
