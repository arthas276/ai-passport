// cheer_glow.h - glow tiers: the long-term chase after MAX GLOW. PURE C.
#pragma once

#include <stdint.h>

// v1.4: after the top growth stage (320) praise keeps collecting into named
// glow tiers - the lantern light and halo take the tier color, and the
// status line shows the tier name. Tier floors start above 320 and the
// final tier is uncapped.
#define CHEER_GLOW_TIER_COUNT 7

typedef struct {
    uint32_t floor;      // lifetime praise count that enters the tier
    const char *name;    // ASCII, shown on the status line
    uint32_t color;      // lantern light + halo while in this tier
} cheer_glow_tier_t;

extern const cheer_glow_tier_t CHEER_GLOW_TIERS[CHEER_GLOW_TIER_COUNT];

// -1 below the first floor, else 0..CHEER_GLOW_TIER_COUNT-1
int cheer_glow_tier_of(uint32_t count);
