// Host test for the BLE CONSOLE command library: table integrity, budgets,
// group tags, macro line access.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cc_cmd.h"

static size_t zlen(const char *s) { return s ? strlen(s) : 0; }

int main(void)
{
    // table integrity: labels/lines present, budgets hold, ASCII only
    assert(CC_CMD_COUNT > 10);
    for (uint8_t i = 0; i < CC_CMD_COUNT; i++) {
        const cc_cmd_t *c = &CC_CMDS[i];
        assert(c->label && c->label[0]);
        assert(zlen(c->label) <= CC_CMD_LABEL_MAX);
        assert(c->grp <= CC_GRP_MAC);
        if (c->macro) {
            assert(c->line == NULL);
            assert(cc_cmd_line_count(i) >= 2);
            for (uint16_t j = 0; j < cc_cmd_line_count(i); j++) {
                const char *ln = cc_cmd_line(i, j);
                assert(ln && ln[0]);
                assert(zlen(ln) <= CC_CMD_LINE_MAX);
            }
            assert(cc_cmd_line(i, 99)[0] == '\0');   // NULL terminator held
        } else {
            assert(c->line);
            assert(zlen(c->line) <= CC_CMD_LINE_MAX);
            assert(cc_cmd_line_count(i) == 1);
            assert(strcmp(cc_cmd_line(i, 0), c->line) == 0);
            assert(cc_cmd_line(i, 1)[0] == '\0');
        }
        for (const char *p = c->label; *p; p++) {
            assert((unsigned char)*p >= 0x20 && (unsigned char)*p <= 0x7e);
        }
    }

    // PROMPT entry is the bare-CR single command
    assert(strcmp(CC_CMDS[0].label, "PROMPT (CR)") == 0);
    assert(CC_CMDS[0].grp == CC_GRP_GEN);
    assert(CC_CMDS[0].line[0] == '\0' && CC_CMDS[0].macro == NULL);

    // groups present: at least one of each
    unsigned seen[4] = { 0 };
    for (uint8_t i = 0; i < CC_CMD_COUNT; i++) seen[CC_CMDS[i].grp]++;
    assert(seen[CC_GRP_GEN] >= 2 && seen[CC_GRP_HW] >= 8);
    assert(seen[CC_GRP_CS] >= 5 && seen[CC_GRP_MAC] >= 2);

    // tags are the 2-3 char row chips
    assert(strcmp(cc_grp_tag(CC_GRP_GEN), "GEN") == 0);
    assert(strcmp(cc_grp_tag(CC_GRP_HW), "HW") == 0);
    assert(strcmp(cc_grp_tag(CC_GRP_CS), "CS") == 0);
    assert(strcmp(cc_grp_tag(CC_GRP_MAC), "MAC") == 0);
    assert(zlen(cc_grp_tag(CC_GRP_MAC)) <= 3);

    // macros start with the pager-off line for their vendor
    for (uint8_t i = 0; i < CC_CMD_COUNT; i++) {
        if (CC_CMDS[i].grp != CC_GRP_MAC) continue;
        const char *first = cc_cmd_line(i, 0);
        if (strcmp(CC_CMDS[i].label, "PATROL HW") == 0) {
            assert(strcmp(first, "screen-length 0 temporary") == 0);
        } else if (strcmp(CC_CMDS[i].label, "PATROL CS") == 0) {
            assert(strcmp(first, "terminal length 0") == 0);
        }
    }

    // bounds: out-of-range index degrades, never reads off the table
    assert(cc_cmd_line_count(200) == 0);
    assert(cc_cmd_line(200, 0)[0] == '\0');

    // NimBLE truncates a PDU beyond the ATT MTU: a line is split, never cut
    assert(cc_cmd_tx_chunk(0) == 20 && cc_cmd_tx_chunk(23) == 20);
    assert(cc_cmd_tx_chunk(24) == 21 && cc_cmd_tx_chunk(256) == 253);
    uint16_t sizes[CC_TX_CHUNKS_MAX];
    assert(cc_cmd_tx_plan(23, 0, sizes, CC_TX_CHUNKS_MAX) == 0);
    assert(cc_cmd_tx_plan(23, 2, sizes, CC_TX_CHUNKS_MAX) == 1 &&
           sizes[0] == 2);
    assert(cc_cmd_tx_plan(23, 20, sizes, CC_TX_CHUNKS_MAX) == 1 &&
           sizes[0] == 20);
    assert(cc_cmd_tx_plan(23, 21, sizes, CC_TX_CHUNKS_MAX) == 2 &&
           sizes[0] == 20 && sizes[1] == 1);
    assert(cc_cmd_tx_plan(23, 28, sizes, CC_TX_CHUNKS_MAX) == 2 &&
           sizes[0] == 20 && sizes[1] == 8);
    assert(cc_cmd_tx_plan(31, 28, sizes, CC_TX_CHUNKS_MAX) == 1 &&
           sizes[0] == 28);
    assert(cc_cmd_tx_plan(256, 34, sizes, CC_TX_CHUNKS_MAX) == 1 &&
           sizes[0] == 34);
    for (uint8_t i = 0; i < CC_CMD_COUNT; i++) {
        for (uint16_t j = 0; j < cc_cmd_line_count(i); j++) {
            uint16_t len = (uint16_t)(zlen(cc_cmd_line(i, j)) + 2);
            uint16_t sent = 0;
            uint8_t n = cc_cmd_tx_plan(23, len, sizes, CC_TX_CHUNKS_MAX);
            assert(n >= 1 && n <= CC_TX_CHUNKS_MAX);
            for (uint8_t k = 0; k < n; k++) {
                assert(sizes[k] >= 1 && sizes[k] <= CC_TX_CHUNK_MIN);
                sent = (uint16_t)(sent + sizes[k]);
            }
            assert(sent == len);
        }
    }

    printf("cc_cmd: table ok (%u entries)\n", CC_CMD_COUNT);
    return 0;
}
