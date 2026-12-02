// cc_rxbuf.c - console response normalizer + line ring. PURE C.
//
// The open (unfinished) line's column and the escape-filter state live in
// the struct so a line split across separate notifications still wraps at
// exactly CC_RX_COLS and an escape sequence is stripped wherever the split
// falls.
#include "cc_rxbuf.h"

static void drop_oldest(cc_rxbuf_t *b) {
    uint16_t drop = b->line_count > CC_RX_DROP ? CC_RX_DROP : b->line_count;
    if (drop == 0) return;
    uint16_t cut = b->line_start[drop];   // start of the first survivor
    uint16_t move = (uint16_t)(b->len - cut);
    for (uint16_t i = 0; i <= move; i++) b->data[i] = b->data[cut + i];
    b->len = move;
    b->line_count = (uint16_t)(b->line_count - drop);
    for (uint16_t i = 0; i <= b->line_count; i++) {
        b->line_start[i] = b->line_start[i + drop] >= cut
                               ? (uint16_t)(b->line_start[i + drop] - cut)
                               : 0;
    }
}

static void close_line(cc_rxbuf_t *b) {
    b->data[b->len] = '\0';
    if (b->line_count >= CC_RX_LINES_MAX) drop_oldest(b);
    if (b->len >= CC_RX_BYTES - 2) drop_oldest(b);   // defensive; lines cap first
    // Convention: line_start[i] = start of line i (line_start[0] == 0 from
    // reset); after the increment, line_start[count] = end of the closed
    // line = start of the open line.
    b->line_count++;
    b->line_start[b->line_count] = b->len;
    b->open_col = 0;
}

void cc_rx_reset(cc_rxbuf_t *b) {
    b->len = 0;
    b->line_count = 0;
    b->open_col = 0;
    b->ansi = 0;
    b->line_start[0] = 0;
    b->data[0] = '\0';
}

void cc_rx_append(cc_rxbuf_t *b, const uint8_t *bytes, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t c = bytes[i];
        if (b->ansi == 1) {
            b->ansi = (c == '[' || c == ']') ? 2 : 0;
            continue;
        }
        if (b->ansi == 2) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) b->ansi = 0;
            continue;
        }
        if (c == 0x1b) {
            b->ansi = 1;
            continue;
        }
        if (c == '\r') continue;
        if (c == '\n') {
            close_line(b);
            continue;
        }
        if (c < 0x20 || c > 0x7e) continue;   // printable 7-bit only
        if (b->open_col >= CC_RX_COLS) close_line(b);
        b->data[b->len] = (char)c;
        b->len++;
        b->open_col++;
    }
}

uint16_t cc_rx_lines(const cc_rxbuf_t *b) {
    // The open (unfinished) tail counts as a line when non-empty: console
    // output usually ends without a trailing newline (the prompt), and
    // window arithmetic must treat it as a real line.
    return (uint16_t)(b->line_count +
                      (b->len > b->line_start[b->line_count] ? 1 : 0));
}

uint16_t cc_rx_window(const cc_rxbuf_t *b, uint16_t first, uint16_t max,
                      char *out, size_t outsz) {
    if (!out || outsz == 0) return 0;
    out[0] = '\0';
    uint16_t total = cc_rx_lines(b);
    if (total == 0 || max == 0) return 0;
    if (first + max > total) {
        first = total > max ? (uint16_t)(total - max) : 0;   // last window
        max = (uint16_t)(total - first);
    }
    size_t used = 0;
    uint16_t copied = 0;
    for (uint16_t i = 0; i < max; i++) {
        uint16_t idx = (uint16_t)(first + i);
        uint16_t s = b->line_start[idx];
        uint16_t e = (idx + 1 <= b->line_count) ? b->line_start[idx + 1]
                                                : b->len;
        for (uint16_t j = s; j < e && used + 2 < outsz; j++) {
            out[used++] = b->data[j];
        }
        if (i + 1 < max && used + 2 < outsz) out[used++] = '\n';
        copied++;
        if (used + 2 >= outsz) break;
    }
    out[used] = '\0';
    return copied;
}
