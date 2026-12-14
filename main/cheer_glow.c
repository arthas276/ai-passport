// cheer_glow.c - glow tiers beyond the top growth stage. PURE C.
// The first floor sits above the top growth stage (320); the last tier is
// the long-term goal and stays uncapped. Floors do not coincide with growth
// stage thresholds, so a stage-up and a glow-up never fire on the same draw.
#include "cheer_glow.h"

const cheer_glow_tier_t CHEER_GLOW_TIERS[CHEER_GLOW_TIER_COUNT] = {
    { 480, "MOON", 0xDCE8F5 },
    { 640, "SAKURA", 0xF6B8CC },
    { 800, "LAKE", 0x8FD3E8 },
    { 1000, "STAR", 0xB9A8F2 },
    { 1250, "DAWN", 0xF9A0A0 },
    { 1600, "COMET", 0x9FD8FF },
    { 2000, "AURORA", 0x8FF0C4 },   // final tier
};

int cheer_glow_tier_of(uint32_t count) {
    int tier = -1;
    for (int i = 0; i < CHEER_GLOW_TIER_COUNT; i++) {
        if (count < CHEER_GLOW_TIERS[i].floor) break;
        tier = i;
    }
    return tier;
}
