// cheer_status.c - status-line text formats. PURE C (host-testable).
// The separator is TWO spaces and every line stays ASCII; the pixel budget
// (169 px in Montserrat 14, left of the voltage label) is pinned by the
// host tests. Muted replaces the hint tail with the sound state: MUTED
// lines say what re-enables sound, live lines offer the mute gesture
// instead - except on the top stage, where the goal takes the whole line.
#include "cheer_status.h"

#include <stdarg.h>
#include <stdio.h>

#include "cheer_cards.h"
#include "cheer_glow.h"

static int fmt_line(char *out, size_t cap, const char *fmt, ...) {
    if (!out || cap == 0) return -1;
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    if (need < 0) return -1;
    return ((size_t)need >= cap) ? -1 : need;   // truncated: NUL already set
}

int cheer_status_render(char *out, size_t cap, cheer_view_t view,
                        const cheer_status_in_t *in) {
    if (!in) return -1;
    if (view == CHEER_VIEW_LIVE) {
        if (in->muted) {
            return fmt_line(out, cap, "MUTED  UPL SOUND");
        }
        if (in->praise < cheer_stage_floor(CHEER_STAGE_COUNT - 1)) {
            return fmt_line(out, cap, "UP/DN HIST  UPL MUTE");
        }
        int tier = cheer_glow_tier_of(in->praise);
        if (tier < 0) {
            // top stage, below the first glow tier: goal is the first floor
            return fmt_line(out, cap, "MAX %lu/%lu",
                            (unsigned long)in->praise,
                            (unsigned long)CHEER_GLOW_TIERS[0].floor);
        }
        if (tier >= CHEER_GLOW_TIER_COUNT - 1) {
            // final tier: uncapped, no goal and no key hint
            return fmt_line(out, cap, "%s %lu", CHEER_GLOW_TIERS[tier].name,
                            (unsigned long)in->praise);
        }
        return fmt_line(out, cap, "%s %lu/%lu", CHEER_GLOW_TIERS[tier].name,
                        (unsigned long)in->praise,
                        (unsigned long)CHEER_GLOW_TIERS[tier + 1].floor);
    }
    if (view == CHEER_VIEW_BROWSE) {
        return fmt_line(out, cap, "-%d/%d%s%s", in->view, in->total,
                        in->fav ? " FAV" : "",
                        in->muted ? "  MUTED" : "");
    }
    // Favorites browser. An empty list rests on NO FAVS (a resting line,
    // so it keeps the mute suffix; flashes never do).
    if (in->total <= 0) {
        return fmt_line(out, cap, "NO FAVS%s", in->muted ? "  MUTED" : "");
    }
    return fmt_line(out, cap, "F%d/%d%s", in->view + 1, in->total,
                    in->muted ? "  MUTED" : "");
}

int cheer_status_flash(char *out, size_t cap, const char *event) {
    return fmt_line(out, cap, "%s", event);
}

int cheer_status_progress(char *out, size_t cap, uint32_t praise) {
    if (praise < cheer_stage_floor(CHEER_STAGE_COUNT - 1)) {
        return fmt_line(out, cap, "PRAISE %lu / %lu",
                        (unsigned long)praise,
                        (unsigned long)cheer_stage_floor(
                            cheer_stage_of(praise) + 1));
    }
    if (praise < 10000u) {
        return fmt_line(out, cap, "PRAISE %lu - MAX", (unsigned long)praise);
    }
    // five digits + " - MAX" overshoots the aux column: drop the suffix
    return fmt_line(out, cap, "PRAISE %lu", (unsigned long)praise);
}
