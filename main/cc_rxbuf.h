// cc_rxbuf.h - response ring buffer for BLE CONSOLE. PURE C header.
//
// Console bytes in, logical display lines out: \r dropped, ANSI escapes
// stripped (ESC through the next alphabetic), non-printables dropped, and
// everything soft-wrapped at CC_RX_COLS columns so the OUTPUT window's
// scroll arithmetic is exact (13 lines x 16 px in a 208 px area).
#pragma once
#include <stddef.h>
#include <stdint.h>

#define CC_RX_COLS 28u
#define CC_RX_BYTES 4096u
#define CC_RX_LINES_MAX 128u
// How many oldest lines leave at once when the ring is full (memmove cost
// amortized over 16 drops, still trivial at console data rates).
#define CC_RX_DROP 16u

typedef struct {
    char data[CC_RX_BYTES];
    uint16_t len;                         // bytes used in data[]
    uint16_t line_start[CC_RX_LINES_MAX + 1];  // [i] = offset of line i
    uint16_t line_count;                  // closed lines so far
    uint16_t open_col;                    // column of the unfinished line
    uint8_t ansi;                         // escape filter: 0 none / 1 ESC
                                          // seen / 2 CSI introducer seen
} cc_rxbuf_t;

void cc_rx_reset(cc_rxbuf_t *b);
void cc_rx_append(cc_rxbuf_t *b, const uint8_t *bytes, size_t n);
uint16_t cc_rx_lines(const cc_rxbuf_t *b);

// Copy lines [first, first+max) into out as '\n'-joined text (NUL-terminated,
// never more than outsz bytes including the NUL). Returns the number of lines
// actually copied; first is clamped so the last window still shows tail lines.
uint16_t cc_rx_window(const cc_rxbuf_t *b, uint16_t first, uint16_t max,
                      char *out, size_t outsz);
