// cc_cmd.h - built-in ops command library for BLE CONSOLE. PURE C header:
// no IDF/LVGL includes, host-testable.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Display budget (see PRD section 3): a row holds at most 21 chars of
// command text (~158 px at 14 px) plus a 3-char group tag (~34 px).
#define CC_CMD_LABEL_MAX 21u
// Sent lines live inside one 32-byte mbuf payload with the \r\n tail.
#define CC_CMD_LINE_MAX 32u

typedef enum {
    CC_GRP_GEN = 0,   // generic console actions
    CC_GRP_HW,        // Huawei VRP display set
    CC_GRP_CS,        // Cisco IOS show set
    CC_GRP_MAC,       // macros (multi-line patrols)
} cc_grp_t;

typedef struct {
    const char *label;               // row text (single: the command itself)
    uint8_t grp;                     // cc_grp_t
    const char *line;                // single-command payload ("" = bare CR)
    const char *const *macro;        // NULL-terminated line array, or NULL
} cc_cmd_t;

extern const cc_cmd_t CC_CMDS[];
extern const uint8_t CC_CMD_COUNT;

const char *cc_grp_tag(uint8_t grp);

// Lines a command sends: 1 for single commands, macro length otherwise.
uint16_t cc_cmd_line_count(uint8_t idx);

// i-th line to send (bounds-checked; out-of-range returns "").
const char *cc_cmd_line(uint8_t idx, uint16_t i);
