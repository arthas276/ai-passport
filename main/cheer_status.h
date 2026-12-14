// cheer_status.h - status-line text formats (ASCII only). PURE C, so the
// exact strings and their pixel widths stay host-testable.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Which resting line a state renders. CHEER_VIEW_LIVE is the card screen
// (top of history), CHEER_VIEW_BROWSE is history browsing, CHEER_VIEW_FAVS
// is the favorites browser.
typedef enum {
    CHEER_VIEW_LIVE = 0,
    CHEER_VIEW_BROWSE,
    CHEER_VIEW_FAVS,
} cheer_view_t;

// State inputs for cheer_status_render, in this order:
// praise = lifetime count, view = browse position (0 = newest card),
// total = history depth (browse) / favorite count (favs), fav = the
// browsed card is favorited, muted = sound is off.
typedef struct {
    uint32_t praise;
    int view;
    int total;
    bool fav;
    bool muted;
} cheer_status_in_t;

// Write into out (always NUL-terminated, never more than cap bytes).
// Return the number of bytes written, or -1 if the text did not fit.
// The separator is TWO spaces so every line stays ASCII and within the
// status-line pixel budget pinned by the host tests.
int cheer_status_render(char *out, size_t cap, cheer_view_t view,
                        const cheer_status_in_t *in);

// Event flash ("FAV n SAVED!", "<TIER> GLOW!"): the event text only, never
// a mute suffix - flashes overwrite the line for a moment and must stay
// within the pixel budget on their own.
int cheer_status_flash(char *out, size_t cap, const char *event);

// Aux progress line: "PRAISE <n> / <next stage floor>" below the top
// stage, "PRAISE <n> - MAX" at the top stage while n < 10000, then just
// "PRAISE <n>" - a five-digit "- MAX" would run past the aux column's
// 140 px budget next to the lantern.
int cheer_status_progress(char *out, size_t cap, uint32_t praise);
