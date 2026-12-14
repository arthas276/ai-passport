// cheer_montserrat14_width.h - frozen Montserrat 14 advance widths, shared
// by the CHEER pixel-budget host tests. ADV_W is frozen from
// managed_components/lvgl__lvgl/src/font/lv_font_montserrat_14.c
// (adv_w in 1/16 px; glyph 1..95 = ASCII 32..126).
#pragma once

#include <assert.h>

static const unsigned ADV_W[95] = {
    60, 60, 88, 157, 139, 189, 154, 47, 75, 76, 90, 130,
    51, 86, 51, 79, 149, 83, 129, 128, 150, 129, 138, 134,
    144, 138, 51, 51, 130, 130, 130, 128, 232, 164, 170, 162,
    185, 150, 142, 173, 182, 69, 115, 161, 133, 214, 182, 188,
    162, 188, 163, 139, 131, 177, 159, 252, 151, 145, 147, 75,
    79, 75, 131, 112, 134, 134, 153, 128, 153, 137, 79, 155,
    153, 62, 64, 138, 62, 237, 153, 142, 153, 153, 92, 112,
    93, 152, 125, 201, 124, 125, 117, 79, 67, 79, 130,
};

static inline int width_q16(const char *s) {
    int q = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        assert(*p >= 32 && *p <= 126);
        q += ADV_W[*p - 32];
    }
    return q;
}
