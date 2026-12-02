// cc_cmd.c - the frozen inspection command library. PURE C.
//
// Rows show abbreviated-but-idiomatic commands (VRP/IOS accept unique
// prefixes): display text stays inside the 21-char row budget while the
// sent line is identical to what an engineer would type. Macros start
// with the pager-off command so long output never stalls in "--- more ---".
#include "cc_cmd.h"

#include <string.h>

// PATROL HW: pager off, then the Huawei inspection set.
static const char *const MAC_PATROL_HW[] = {
    "screen-length 0 temporary",
    "disp version",
    "disp device",
    "disp environment",
    "disp cpu-usage",
    "disp memory-usage",
    NULL,
};

// PATROL CS: terminal length off, then the Cisco inspection set.
static const char *const MAC_PATROL_CS[] = {
    "terminal length 0",
    "show version",
    "show inventory",
    "show env all",
    "show ip int brief",
    "show cdp ne",
    NULL,
};

const cc_cmd_t CC_CMDS[] = {
    { "PROMPT (CR)", CC_GRP_GEN, "", NULL },
    { "enable",      CC_GRP_GEN, "enable", NULL },
    { "logout",      CC_GRP_GEN, "logout", NULL },
    { "disp version",      CC_GRP_HW, "disp version", NULL },
    { "disp device",       CC_GRP_HW, "disp device", NULL },
    { "disp environment",  CC_GRP_HW, "disp environment", NULL },
    { "disp power",        CC_GRP_HW, "disp power", NULL },
    { "disp fan",          CC_GRP_HW, "disp fan", NULL },
    { "disp cpu-usage",    CC_GRP_HW, "disp cpu-usage", NULL },
    { "disp memory-usage", CC_GRP_HW, "disp memory-usage", NULL },
    { "disp int brief",    CC_GRP_HW, "disp int brief", NULL },
    { "disp ip int brief", CC_GRP_HW, "disp ip int brief", NULL },
    { "disp lldp ne brief", CC_GRP_HW, "disp lldp ne brief", NULL },
    { "disp alarm",        CC_GRP_HW, "disp alarm", NULL },
    { "show version",      CC_GRP_CS, "show version", NULL },
    { "show inventory",    CC_GRP_CS, "show inventory", NULL },
    { "show env all",      CC_GRP_CS, "show env all", NULL },
    { "show int status",   CC_GRP_CS, "show int status", NULL },
    { "show ip int brief", CC_GRP_CS, "show ip int brief", NULL },
    { "show cdp ne",       CC_GRP_CS, "show cdp ne", NULL },
    { "show log",          CC_GRP_CS, "show log", NULL },
    { "PATROL HW", CC_GRP_MAC, NULL, MAC_PATROL_HW },
    { "PATROL CS", CC_GRP_MAC, NULL, MAC_PATROL_CS },
};

const uint8_t CC_CMD_COUNT = (uint8_t)(sizeof(CC_CMDS) / sizeof(CC_CMDS[0]));

const char *cc_grp_tag(uint8_t grp) {
    switch (grp) {
    case CC_GRP_HW:  return "HW";
    case CC_GRP_CS:  return "CS";
    case CC_GRP_MAC: return "MAC";
    default:         return "GEN";
    }
}

uint16_t cc_cmd_line_count(uint8_t idx) {
    if (idx >= CC_CMD_COUNT) return 0;
    if (!CC_CMDS[idx].macro) return 1;
    uint16_t n = 0;
    while (CC_CMDS[idx].macro[n]) n++;
    return n;
}

const char *cc_cmd_line(uint8_t idx, uint16_t i) {
    if (idx >= CC_CMD_COUNT) return "";
    if (!CC_CMDS[idx].macro) return i == 0 ? CC_CMDS[idx].line : "";
    uint16_t n = 0;
    while (CC_CMDS[idx].macro[n]) {
        if (n == i) return CC_CMDS[idx].macro[n];
        n++;
    }
    return "";
}

uint16_t cc_cmd_tx_chunk(uint16_t mtu) {
    return mtu > CC_ATT_MTU_DEFAULT ? (uint16_t)(mtu - 3u)
                                    : CC_TX_CHUNK_MIN;
}

uint8_t cc_cmd_tx_plan(uint16_t mtu, uint16_t len, uint16_t *sizes,
                       uint8_t max) {
    uint16_t chunk = cc_cmd_tx_chunk(mtu);
    uint8_t n = 0;
    while (len > 0 && n < max) {
        sizes[n] = len > chunk ? chunk : len;
        len = (uint16_t)(len - sizes[n]);
        n++;
    }
    return n;
}
