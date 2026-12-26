// almanac_keys.h - UP/DOWN key-chain recovery for ALMANAC (PURE C, static
// inline, modelled on the tuner's key-chain module so all state lives in the
// caller's struct; no file-level statics, and the `ev` argument is never
// written).
//
// ALMANAC drives its screens with UP/DOWN: they page through the days and
// move the selection. Fast repeated presses must act one by one - each
// press of a quick chain advances the view once - while a single press held
// down still performs no action (there is no hold-to-scroll). OK bypasses
// this module: it has its own CLICK/LONG handling in almanac_app.c.
//
// Why this exists (read from the two driver sources, confirmed on device):
// - components/bsp/src/bsp_button.c decodes three keys off one ADC pin with
//   a key lock: a press is reported 40 ms late (BSP_BTN_CONFIRM_MS) and a
//   release 120 ms late (BSP_BTN_HOLD_MS). The button library adds its own
//   2-tick (10 ms) debounce, so PRESS arrives ~50 ms and RELEASE ~130 ms
//   after the physical edge.
// - espressif/button 4.2.0 (iot_button.c button_handler) reports a lone
//   short press as PRESS -> RELEASE -> CLICK, the CLICK waiting for the
//   repeat window to expire (~185 ms after the reported release), and a lone
//   press held to the long threshold (500 ms) as PRESS -> LONG -> RELEASE.
// - If the next press starts while the library waits for a repeat (within
//   its 180 ms post-release window), the press joins the repeat chain
//   (repeat++). Inside that chain a press yields DOUBLE only when its
//   reported press-to-release time stays under 180 ms - impossible for real
//   presses, because the key lock reports the release ~130 ms after the
//   physical edge. A chain ended by a normal press therefore reports no
//   click at all for any of its presses, and the chain never reports LONG.
//   When a very short second press does end the chain with a DOUBLE, the
//   DOUBLE still belongs to the same presses and must not be counted twice.
// - Physical gaps shorter than the 120 ms lock-hold time never unlock the
//   key: the presses merge into one lock-level press (one PRESS, one
//   RELEASE). The decoder sees exactly one press, so does the truth below.
//
// What this module does: re-derive one action per lock-level press for
// UP/DOWN - short press = one CLICK, hold >= 500 ms = one LONG. The caller
// feeds every driver event and dispatches only what comes back; nothing is
// dispatched twice because the original event is forwarded through `out` as
// well. ALMANAC only steps the view with UP/DOWN, so its UI keeps the
// CLICKs and drops the LONG/DOUBLE/RELEASE outputs; a single press held
// still produces no action, and OK bypasses this module.
//
// Mechanics:
// - feed() judges every interval and gap below on the now_us its caller
//   passes, and that must be the event's driver-report instant (main.c
//   stamps it when the event is enqueued, before the input task can sit
//   waiting for the LVGL lock). Because the timestamps travel with the
//   events, that processing delay cannot distort the reported
//   press-to-release intervals and gaps. almanac_keys_long_due() is
//   different: its now_us is the caller's poll instant.
// - feed(PRESS) opens or extends a press cycle and is NOT dispatched
//   (returns 0): no screen acts on PRESS, so structurally no press can ever
//   trigger an action - only CLICK/DOUBLE/LONG/RELEASE reach the caller's
//   dispatch. A press within ALMANAC_KEYS_GAP_US of a fully replayed
//   release, or within ALMANAC_KEYS_STALE_US of one whose click never came,
//   extends the open cycle; anything else starts a new one.
// - feed(RELEASE) always passes the release through (no ALMANAC screen acts
//   on RELEASE; the caller counts the key activity on the raw event and
//   drops this output - the pass-through keeps the module identical to the
//   tuner's) and keeps the cycle open. When the cycle holds two
//   or more not-yet-delivered presses, it replays what was not delivered
//   yet: if the presses were held past ALMANAC_KEYS_LONG_US - judged on the
//   reported press-to-release interval of the last press (report-time
//   stamps, see above; the same boundary the library uses for a lone
//   press) - the replay ends in one LONG (the type does not have to wait
//   for the poll beat), otherwise in the missing CLICKs. Either way the
//   mute window re-arms from this release: the library may still report a
//   DOUBLE for the same presses (~185 ms after the release), which the mute
//   then drops.
// - feed(CLICK)/feed(DOUBLE) are dropped inside the mute window and
//   otherwise close the cycle and pass through. feed(LONG) closes it.
// - A cycle that reaches ALMANAC_KEYS_MAX_CHAIN presses with every press
//   already delivered rolls over (count = delivered = 1): the next press
//   reads as count 2, so the chain semantics keep covering it.
// - almanac_keys_long_due(), driven by key_task's queue timeout, reports the
//   same CLICKs-plus-one-LONG early, while a multi-press cycle is still
//   held past ALMANAC_KEYS_LONG_US: the repeat chain has no long-press
//   branch, so the library would never report LONG for it. It arms the mute
//   window as well (see the constant's comment). ALMANAC has no
//   hold-to-scroll, so the early notice only makes the recovered steps land
//   sooner; the RELEASE judgement above remains the backstop that does not
//   depend on the poll beat.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "bsp_button.h"

#define ALMANAC_KEYS_MAX_CHAIN 6
/* LONG boundary: the library fires LONG at press_report + 500 ms and only
 * while the key still reads pressed, so a lone press whose reported
 * press-to-release interval exceeds 500 ms is a LONG. A press inside a
 * library repeat chain never gets one, which is why almanac_keys_long_due
 * reports it instead - and arms the mute: when the library does not see a
 * chain, its own LONG for the same press arrives close to that notice and
 * must not count twice. Both reported edges are instants of the button
 * library's own 5 ms poll (the press 10 ms after the key lock closes, the
 * release 10 ms after it opens), so the driver's own report skew cancels
 * and the margins only have to cover comparisons the library makes on the
 * same reported gap: GAP's slack covers the library's 180 ms repeat window
 * measured on that gap (60 ms of margin), MUTE's slack covers the late
 * CLICK the library still reports 185 ms after a release report (115 ms of
 * margin) - plus the 5 ms poll grid and callback delay. feed() times
 * events on their report instants (see Mechanics), so the input task's
 * processing delay - plus waits of 100 ms and more for the LVGL lock - no
 * longer takes part in the model at all. */
#define ALMANAC_KEYS_LONG_US   (500 * 1000)
#define ALMANAC_KEYS_MUTE_US   (300 * 1000)
#define ALMANAC_KEYS_GAP_US    (240 * 1000)
#define ALMANAC_KEYS_STALE_US  (400 * 1000)   /* a lone press whose click never came is abandoned */

typedef struct {
    bool open;          /* a press cycle is open */
    int  count;         /* presses seen in the cycle */
    int  delivered;     /* presses whose click was already replayed */
    bool released;
    bool long_done;
    int64_t press_us;
    int64_t release_us;
    int64_t mute_until_us;
} almanac_keys_t;

typedef struct { int n; bsp_btn_ev_t ev[ALMANAC_KEYS_MAX_CHAIN + 1]; } almanac_keys_out_t;

static inline void almanac_keys_reset(almanac_keys_t *k) {
    k->open = false;
    k->count = 0;
    k->delivered = 0;
    k->released = false;
    k->long_done = false;
    k->press_us = 0;
    k->release_us = 0;
    k->mute_until_us = 0;
}

/* Every event flows through feed(): it returns the number of events to
   dispatch, and the caller dispatches only what is in out - the original
   event is never dispatched on its own. */
static inline int almanac_keys_feed(almanac_keys_t *k, bsp_btn_ev_t ev, int64_t now_us,
                                  almanac_keys_out_t *out) {
    out->n = 0;
    switch (ev) {
    case BSP_BTN_PRESS: {
        // A cycle whose presses were all replayed is abandoned once no press
        // arrived within the library's repeat window; a cycle still waiting
        // for its driver click (delivered < count) gets the longer stale
        // margin. Judged on report time only (GAP/STALE): a continuation
        // press within ALMANAC_KEYS_GAP_US of the last replay stays in the
        // cycle, so its own release replays the missing click and re-arms
        // the mute - the driver's own click for it lands inside that window.
        bool stale = k->open && k->released
            && (now_us - k->release_us >= (k->delivered == k->count
                                           ? ALMANAC_KEYS_GAP_US
                                           : ALMANAC_KEYS_STALE_US));
        if (!k->open || stale) {
            k->open = true;
            k->count = 0;
            k->delivered = 0;
        }
        // Cap rollover: a saturated cycle whose presses are all delivered
        // keeps one delivered placeholder, so the next press brings count to
        // 2 and still reads as a chain press - the release replay and
        // long_due both need count >= 2 to cover it. A cycle with undelivered
        // presses is left alone; they are replayed first.
        if (k->count >= ALMANAC_KEYS_MAX_CHAIN && k->delivered >= k->count) {
            k->count = 1;
            k->delivered = 1;
        }
        if (k->count < ALMANAC_KEYS_MAX_CHAIN) k->count++;
        k->press_us = now_us;
        k->released = false;
        k->long_done = false;
        return 0;
    }
    case BSP_BTN_RELEASE:
        k->released = true;
        k->release_us = now_us;
        // The library swallowed the clicks of this chain (or will report a
        // DOUBLE for it). If the chain's presses were held past the long
        // threshold - judged here on the reported press-to-release interval
        // (now_us and press_us are both driver-report instants), the same
        // boundary the library applies to a lone press - the chain
        // ends in one LONG: replay the still missing CLICKs, then the LONG.
        // Otherwise replay the missing CLICKs. Both re-arm the mute window
        // from this release so a late library report is dropped instead of
        // stepping twice. The cycle stays open - the library may still chain
        // another press after the release.
        if (k->open && k->count >= 2 && !k->long_done && k->count > k->delivered) {
            if (now_us - k->press_us > ALMANAC_KEYS_LONG_US) {
                for (int i = k->delivered; i < k->count - 1; i++) {
                    out->ev[out->n++] = BSP_BTN_CLICK;
                }
                out->ev[out->n++] = BSP_BTN_LONG;
                k->long_done = true;
            } else {
                for (int i = k->delivered; i < k->count; i++) {
                    out->ev[out->n++] = BSP_BTN_CLICK;
                }
            }
            k->delivered = k->count;
            k->mute_until_us = now_us + ALMANAC_KEYS_MUTE_US;
        }
        out->ev[out->n++] = ev;
        return out->n;
    case BSP_BTN_CLICK:
    case BSP_BTN_DOUBLE:
    case BSP_BTN_LONG:
        // A LONG inside the mute window is the duplicate of the chain LONG
        // a replay or long_due just delivered (a fresh library press cannot
        // report LONG this soon), so the mute drops it like any other late
        // library report.
        if (now_us < k->mute_until_us) return 0;
        k->open = false;
        out->ev[out->n++] = ev;
        return out->n;
    default:
        out->ev[out->n++] = ev;
        return out->n;
    }
}

/* Called by key_task once per poll beat (its queue timeout,
   ALMANAC_KEYS_POLL_MS); its now_us is the poll
   instant, unlike feed()'s report-time stamps (see Mechanics). The caller
   skips it while a key event is already queued: that event may be the
   RELEASE ending the press, and it must be fed before the still-held press
   is judged on the poll instant - otherwise a chain press of just under
   500 ms reads as a LONG by up to the release's processing delay. */
static inline int almanac_keys_long_due(almanac_keys_t *k, int64_t now_us, almanac_keys_out_t *out) {
    out->n = 0;
    if (!(k->open && k->count >= 2 && !k->released && !k->long_done
          && now_us - k->press_us >= ALMANAC_KEYS_LONG_US)) {
        return 0;
    }
    k->long_done = true;
    for (int i = k->delivered; i < k->count - 1; i++) {
        out->ev[out->n++] = BSP_BTN_CLICK;
    }
    out->ev[out->n++] = BSP_BTN_LONG;
    k->delivered = k->count;
    /* The LONG notice arms the mute as well: the library's own (late)
     * report for a boundary band press - its LONG at press + 500, its CLICK
     * at release + 185 - lands inside this window and must not add an
     * extra action. The window already outlasts both: it ends 300 ms after
     * this beat, which is at least 500 ms past the press. */
    k->mute_until_us = now_us + ALMANAC_KEYS_MUTE_US;
    return out->n;
}
