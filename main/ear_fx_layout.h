// ear_fx_layout.h - [PURE] deterministic star positions for the HOME free
// zones. No IDF/LVGL includes so host tests compile it directly.
#pragma once
#include <stdint.h>

// Star count budget handed to ear_fx_star_layout (design v2.2 s4).
#define EAR_FX_STARS_MAX 24u

// HOME free zones in screen px, inclusive bounds: a star's whole rectangle
// must fit inside one of them (pet sprites are opaque with the panel color
// baked in, so stars may only sit in empty areas). Frozen by design v2.2 s4;
// tests/test_ear_fx_layout.c re-declares the same values and cross-checks.
typedef struct { uint8_t x0, y0, x1, y1; } ear_fx_zone_t;
#define EAR_FX_ZONE_COUNT 6u
extern const ear_fx_zone_t EAR_FX_ZONES[EAR_FX_ZONE_COUNT];

// Star rectangle: top-left px + edge size. The last zone (y 170..182) only
// admits size == 1.
typedef struct { uint8_t x, y, size; } ear_fx_star_t;

// Copy the frozen star layout into out (capped at max) and return the count:
// 14..24 stars when max >= 14, 0 for a NULL out or max == 0. Deterministic:
// two calls return byte-identical layouts.
uint8_t ear_fx_star_layout(ear_fx_star_t *out, uint8_t max);
