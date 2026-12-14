// test_cheer_glow.c - host tests for the CHEER glow tiers.
#include <stdio.h>
#include <string.h>

#include "cheer_cards.h"
#include "cheer_glow.h"

int main(void) {
    // Floors strictly increase; the first sits above the top growth stage.
    for (int i = 1; i < CHEER_GLOW_TIER_COUNT; i++) {
        if (CHEER_GLOW_TIERS[i].floor <= CHEER_GLOW_TIERS[i - 1].floor) {
            return 1;
        }
    }
    if (CHEER_GLOW_TIERS[0].floor <=
        cheer_stage_floor(CHEER_STAGE_COUNT - 1)) {
        return 1;
    }

    // Exhaustive sweep up to a large count: -1 below the first floor, then
    // exactly tier k on [floor_k, floor_{k+1}), final tier uncapped.
    uint32_t big = CHEER_GLOW_TIERS[CHEER_GLOW_TIER_COUNT - 1].floor +
                   100000u;
    int want = -1;
    int next_k = 0;
    for (uint32_t n = 0; n <= big; n++) {
        if (next_k < CHEER_GLOW_TIER_COUNT &&
            n == CHEER_GLOW_TIERS[next_k].floor) {
            want = next_k;
            next_k++;
        }
        if (cheer_glow_tier_of(n) != want) return 1;
    }

    // Names: unique, ASCII, 2..6 characters.
    for (int i = 0; i < CHEER_GLOW_TIER_COUNT; i++) {
        const char *name = CHEER_GLOW_TIERS[i].name;
        size_t len = strlen(name);
        if (len < 2 || len > 6) return 1;
        for (const char *p = name; *p; p++) {
            if ((unsigned char)*p < 32 || (unsigned char)*p > 126) return 1;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(name, CHEER_GLOW_TIERS[j].name) == 0) return 1;
        }
    }

    // Colors pairwise distinct (each tier is readable on the lantern).
    for (int i = 0; i < CHEER_GLOW_TIER_COUNT; i++) {
        for (int j = 0; j < i; j++) {
            if (CHEER_GLOW_TIERS[i].color == CHEER_GLOW_TIERS[j].color) {
                return 1;
            }
        }
    }

    printf("cheer glow: tiers/floors/names/colors ok\n");
    return 0;
}
