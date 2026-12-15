// ear_fx_layout.c - [PURE] frozen star table for the HOME sky. Generated once
// with a seeded LCG + rejection sampling (20 stars, 4 of size 3, centers at
// least 12 px apart, every star inside a design v2.2 s4 free zone) and frozen:
// layout is identical across calls and builds.
#include "ear_fx_layout.h"

const ear_fx_zone_t EAR_FX_ZONES[EAR_FX_ZONE_COUNT] = {
    {  4,   6,  48,  32},   // top-left corner (title starts near x 58)
    {  8,  60,  88, 118},   // left of the pet sprite
    {152,  60, 232, 118},   // right of the pet sprite
    {  6, 128,  24, 166},   // left of the progress bar
    {216, 128, 234, 166},   // right of the progress bar
    {  8, 170, 232, 182},   // XP line / mode card gap: 1 px stars only
};

static const ear_fx_star_t STAR_TABLE[] = {
    { 19,  20, 1}, { 46,  19, 2}, { 10,   8, 3},          // corner
    { 55,  96, 3}, { 37, 103, 1}, { 82, 105, 2},
    { 16,  86, 1}, { 60, 113, 2},                         // pet left
    {157,  78, 1}, {182,  63, 2}, {225,  97, 1},
    {178,  90, 3}, {206, 103, 2},                         // pet right
    { 20, 129, 1}, { 14, 163, 2},                         // bar left
    {220, 154, 3}, {216, 133, 1},                         // bar right
    { 66, 175, 1}, {120, 181, 1}, {171, 174, 1},          // band (1 px only)
};

uint8_t ear_fx_star_layout(ear_fx_star_t *out, uint8_t max)
{
    if (!out || max == 0) return 0;
    uint8_t n = (uint8_t)(sizeof(STAR_TABLE) / sizeof(STAR_TABLE[0]));
    if (n > max) n = max;
    for (uint8_t i = 0; i < n; i++) out[i] = STAR_TABLE[i];
    return n;
}
