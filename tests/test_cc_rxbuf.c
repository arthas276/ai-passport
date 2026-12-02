// Host test for the BLE CONSOLE response ring: CR/ANSI/non-printable
// filtering, 28-column soft wrap (including lines split across appends),
// window slicing, ring drop.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cc_rxbuf.h"

int main(void)
{
    cc_rxbuf_t b;
    char out[320];

    // plain line + CRLF handling + empty line
    cc_rx_reset(&b);
    cc_rx_append(&b, (const uint8_t *)"hello\r\n", 7);
    cc_rx_append(&b, (const uint8_t *)"\r\n", 2);
    assert(cc_rx_lines(&b) == 2);
    cc_rx_window(&b, 0, 10, out, sizeof(out));
    assert(strcmp(out, "hello\n") == 0);

    // soft wrap at 28 columns, exact
    cc_rx_reset(&b);
    char sixty[61];
    for (int i = 0; i < 60; i++) sixty[i] = (char)('0' + (i % 10));
    sixty[60] = '\0';
    cc_rx_append(&b, (const uint8_t *)sixty, 60);
    assert(cc_rx_lines(&b) == 3);   // 28 + 28 + 4
    cc_rx_window(&b, 0, 1, out, sizeof(out));
    assert(strlen(out) == 28 && strncmp(out, sixty, 28) == 0);
    cc_rx_window(&b, 2, 1, out, sizeof(out));
    assert(strcmp(out, "6789") == 0);

    // wrap across split appends: 20 chars, pause, 20 more -> 28 + open 12
    cc_rx_reset(&b);
    cc_rx_append(&b, (const uint8_t *)sixty, 20);
    assert(cc_rx_lines(&b) == 1);   // the open tail counts as a line
    cc_rx_append(&b, (const uint8_t *)sixty + 20, 20);
    assert(cc_rx_lines(&b) == 2);   // 28 closed + 12 open
    cc_rx_append(&b, (const uint8_t *)"\n", 1);
    assert(cc_rx_lines(&b) == 2);
    cc_rx_window(&b, 0, 1, out, sizeof(out));
    assert(strlen(out) == 28);

    // ANSI escapes stripped, tabs/0x00 dropped
    cc_rx_reset(&b);
    cc_rx_append(&b, (const uint8_t *)"\x1b[31mRED\x1b[0m ok\n", 15);
    cc_rx_window(&b, 0, 1, out, sizeof(out));
    assert(strcmp(out, "RED ok") == 0);
    cc_rx_reset(&b);
    const uint8_t messy[] = { 'a', '\t', 'b', 0x00, 'c', '\n' };
    cc_rx_append(&b, messy, sizeof(messy));
    cc_rx_window(&b, 0, 1, out, sizeof(out));
    assert(strcmp(out, "abc") == 0);

    // Escape state must survive an append boundary: a notification may split
    // an escape sequence anywhere.
    const char *colored = "\x1b[31mRED\x1b[0m ok\n";
    for (size_t cut = 1; cut < strlen(colored); cut++) {
        cc_rx_reset(&b);
        cc_rx_append(&b, (const uint8_t *)colored, cut);
        cc_rx_append(&b, (const uint8_t *)colored + cut,
                     strlen(colored) - cut);
        cc_rx_window(&b, 0, 1, out, sizeof(out));
        if (strcmp(out, "RED ok") != 0) {
            fprintf(stderr, "split at %zu leaked: [%s]\n", cut, out);
        }
        assert(strcmp(out, "RED ok") == 0);
    }

    // window clamping: first past the end shows the tail
    cc_rx_reset(&b);
    for (int i = 0; i < 50; i++) {
        char line[8];
        int n = snprintf(line, sizeof(line), "L%02d\n", i);
        cc_rx_append(&b, (const uint8_t *)line, (size_t)n);
    }
    assert(cc_rx_lines(&b) == 50);
    uint16_t n = cc_rx_window(&b, 999, 10, out, sizeof(out));
    assert(n == 10);
    assert(strncmp(out, "L40", 3) == 0);
    assert(strstr(out, "L49") != NULL);

    // ring drop: flood far past 128 lines, newest survive
    cc_rx_reset(&b);
    for (int i = 0; i < 400; i++) {
        char line[12];
        int k = snprintf(line, sizeof(line), "N%03d\n", i);
        cc_rx_append(&b, (const uint8_t *)line, (size_t)k);
    }
    assert(cc_rx_lines(&b) <= CC_RX_LINES_MAX);
    assert(cc_rx_lines(&b) > CC_RX_LINES_MAX - CC_RX_DROP - 1);
    cc_rx_window(&b, cc_rx_lines(&b) - 1, 1, out, sizeof(out));
    assert(strcmp(out, "N399") == 0);

    // empty buffer window is safe
    cc_rx_reset(&b);
    assert(cc_rx_lines(&b) == 0);
    assert(cc_rx_window(&b, 0, 10, out, sizeof(out)) == 0);
    assert(out[0] == '\0');

    printf("cc_rxbuf: ring ok\n");
    return 0;
}
