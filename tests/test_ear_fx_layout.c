// Host test for the HOME star layout (design v2.2 s4): pins the zone table,
// determinism, star count, center spacing, sizes and the narrow-band rule.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "ear_fx_layout.h"

_Static_assert(EAR_FX_STARS_MAX == 24, "design v2.2 s4: star budget");
_Static_assert(EAR_FX_ZONE_COUNT == 6, "design v2.2 s4: six free zones");

// Zone bounds re-declared independently from the design table (max_size is
// the largest star edge the zone admits). The module's table must match.
typedef struct { uint8_t x0, y0, x1, y1, max_size; } fx_zone_ref_t;
static const fx_zone_ref_t REF_ZONES[] = {
    {  4,   6,  48,  32, 3},   // top-left corner
    {  8,  60,  88, 118, 3},   // pet left
    {152,  60, 232, 118, 3},   // pet right
    {  6, 128,  24, 166, 3},   // progress bar left
    {216, 128, 234, 166, 3},   // progress bar right
    {  8, 170, 232, 182, 1},   // XP line / mode card gap: 1 px stars only
};
#define REF_ZONE_N (sizeof(REF_ZONES) / sizeof(REF_ZONES[0]))

// Star centers are compared in exact integer math: twice-center = 2*coord +
// size, and "centers >= 12 px apart" <=> squared twice-center dist >= (24)^2.
static uint32_t star_c2x(const ear_fx_star_t *s) { return 2u * s->x + s->size; }
static uint32_t star_c2y(const ear_fx_star_t *s) { return 2u * s->y + s->size; }

static int fits_zone(const ear_fx_star_t *s, const fx_zone_ref_t *z)
{
    return z->x0 <= s->x && s->x + s->size - 1 <= z->x1
        && z->y0 <= s->y && s->y + s->size - 1 <= z->y1;
}

int main(void)
{
    // Zone table equals the independently declared design values.
    assert(EAR_FX_ZONE_COUNT == REF_ZONE_N);
    for (unsigned i = 0; i < REF_ZONE_N; i++) {
        assert(EAR_FX_ZONES[i].x0 == REF_ZONES[i].x0);
        assert(EAR_FX_ZONES[i].y0 == REF_ZONES[i].y0);
        assert(EAR_FX_ZONES[i].x1 == REF_ZONES[i].x1);
        assert(EAR_FX_ZONES[i].y1 == REF_ZONES[i].y1);
    }

    // Count: 14..24 stars, capped by the budget.
    ear_fx_star_t a[EAR_FX_STARS_MAX], b[EAR_FX_STARS_MAX];
    uint8_t n = ear_fx_star_layout(a, EAR_FX_STARS_MAX);
    assert(n >= 14 && n <= 24);

    // Determinism: a second call returns byte-identical stars.
    assert(ear_fx_star_layout(b, EAR_FX_STARS_MAX) == n);
    assert(memcmp(a, b, n * sizeof(a[0])) == 0);

    // Degenerate requests: no buffer or no capacity -> 0 stars, no write.
    assert(ear_fx_star_layout(NULL, EAR_FX_STARS_MAX) == 0);
    assert(ear_fx_star_layout(a, 0) == 0);

    // Capped request: returns max and the prefix of the full layout.
    ear_fx_star_t c[EAR_FX_STARS_MAX];
    assert(ear_fx_star_layout(c, 5) == 5);
    assert(memcmp(c, a, 5 * sizeof(a[0])) == 0);
    assert(ear_fx_star_layout(c, 1) == 1);
    assert(c[0].x == a[0].x && c[0].y == a[0].y && c[0].size == a[0].size);

    // Per star: sane size, fully inside one free zone, band admits 1 px only.
    unsigned size3 = 0;
    for (uint8_t i = 0; i < n; i++) {
        assert(a[i].size >= 1 && a[i].size <= 3);
        if (a[i].size == 3) size3++;
        int zone = -1;
        for (unsigned z = 0; z < REF_ZONE_N; z++) {
            if (fits_zone(&a[i], &REF_ZONES[z])) { zone = (int)z; break; }
        }
        assert(zone >= 0);
        assert(a[i].size <= REF_ZONES[zone].max_size);
    }
    assert(size3 <= 6);

    // Pairwise center spacing: >= 12 px across the whole sky (all zones).
    for (uint8_t i = 0; i < n; i++) {
        for (uint8_t j = (uint8_t)(i + 1); j < n; j++) {
            uint32_t dx = star_c2x(&a[i]) - star_c2x(&a[j]);
            uint32_t dy = star_c2y(&a[i]) - star_c2y(&a[j]);
            assert(dx * dx + dy * dy >= 24u * 24u);
        }
    }

    printf("ear fx layout: %u stars, %u of size 3 ok\n",
           (unsigned)n, (unsigned)size3);
    return 0;
}
