// tests/test_almanac_keys.c - host test for the UP/DOWN key-chain recovery
// (main/almanac_keys.h, ported from the tuner/BREATHE v1.5 module; the
// ALMANAC adaptation differs only where noted - the poll beat is the key
// task's 250 ms queue timeout, and the module comments were rewritten).
// The physical button is simulated
// end to end so the recovery module is tested against the real driver
// behaviour, not against an idealised event stream:
//
//   press schedule (5 ms ticks)
//     -> ADC window          (BSP_BTN_MV_TABLE from bsp_pins.h)
//     -> key lock decoder    (transcribed from
//                             components/bsp/src/bsp_button.c:
//                             window_of() lines 54-61, decoder_feed()
//                             lines 67-88)
//     -> button library      (transcribed line by line from
//                             managed_components/espressif__button
//                             /iot_button.c 4.2.0, button_handler()
//                             lines 114-314, with the five callbacks that
//                             bsp_button.c register_callbacks() lines
//                             188-195 installs)
//     -> almanac_keys_feed() / almanac_keys_long_due()  (code under test)
//
// Truth (acceptance rule): one action per lock-level press - what the button
// library would report if that exact press had happened alone. Each recorded
// lock interval is replayed once through the same transcribed state machine
// (a lone press whose reported press-to-release time equals the interval):
// it yields one CLICK, or one LONG when the interval exceeds the 500 ms long
// threshold. Assertions compare the dispatched CLICK/LONG sequence per key
// against that truth and require each lock-level press to pass exactly one
// RELEASE (the recovery passes every event through; ALMANAC dispatches
// only the CLICKs among the outputs). Type flips are tolerated
// only for intervals inside 440-560 ms and only while g_allow_flips is
// set. Under the report-time model with the queued-event gate (below), a
// flip is not expected anywhere in this suite: the only swaps left on a
// device are the +-10 ms boundary band from the 5 ms poll grid quantising
// the report instants (esp_timer callback delay), and long_due is skipped
// while a key event is queued, so that band no longer widens with
// processing delay. The tolerance stays as a guard, and the action count
// must match everywhere.
//
// Simulator idealisations: no event is ever lost between driver and key
// task (unbounded delivery), there is no ADC noise beyond the decoder's own
// glitch counter, and the key task is modelled by two parameters - the
// long_due evaluation beat (g_due_beat_ms: 5 ms in the fixed scenarios; the
// sweeps use 5/64/100/250 ms - 250 ms is ALMANAC's poll beat, the key
// task's queue timeout, 64 ms a cadence kept from the tuner) and a
// per-event processing delay (g_jitter_max_ms, drawn from the same LCG)
// applied before an event is dispatched to almanac_keys_feed. feed() itself
// receives the event's generation time - the driver-report instant, main.c's
// when_us - so in this model the processing delay only affects when an
// action is dispatched (its log time relative to the long_due beats), never
// the timestamps the module sees. One behavioural coupling remains (F1 of
// round3-when-review): like the firmware, long_due is evaluated only while
// no key event is generated-but-unprocessed (g_sim.npend == 0 - key_task
// polls only after its queue wait timed out and the queue is still empty
// once the LVGL lock is held, so nothing is queued or sits
// dequeued-but-unfed between xQueueReceive and handle_key), so the
// delay pattern decides which beat, if any, delivers the early chain LONG -
// but the poll can never preempt a RELEASE: an arrived event is received
// and fed on the next iteration before the next poll can run, and types
// and counts must stay exact at every jitter level. Both parameters follow
// the device in the direction that matters:
// pending events are dispatched strictly in generation order (the device
// queue s_key_queue is FIFO - a delay can only make a later event later,
// never let it overtake an earlier one), and the beat is evaluated on its
// own accumulator, once per beat (~15-16 times per second for the 64 ms
// cadence - `t % 64` on the 5 ms simulation grid would fire only every
// 320 ms, since 64 is not a multiple of the grid).
//
// Build: cc -std=c11 -Wall -Wextra -Werror -Itests/bsp_stubs
//        -Icomponents/bsp/include -Imain tests/test_almanac_keys.c
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp_pins.h"    /* BSP_BTN_COUNT, BSP_BTN_CONFIRM_MS, BSP_BTN_HOLD_MS, BSP_BTN_MV_TABLE */
#include "bsp_button.h"  /* bsp_btn_t / bsp_btn_ev_t */
#include "almanac_keys.h"  /* code under test */

/* ---- driver constants, with provenance ---------------------------------- */

/* CONFIG_BUTTON_PERIOD_TIME_MS / CONFIG_BUTTON_DEBOUNCE_TICKS: Kconfig
 * defaults of espressif__button (5 ms scan, 2 debounce ticks). BSP passes
 * the judge times explicitly via button_config_t (bsp_button.c lines
 * 251-254), values from bsp_pins.h. */
#define TICK_MS       5
#define DEBOUNCE_TICKS 2
#define SHORT_PRESS_MS BSP_BTN_SHORT_PRESS_MS   /* 180 */
#define LONG_PRESS_MS  BSP_BTN_LONG_PRESS_MS    /* 500 */
#define SERIAL_MS      20  /* CONFIG_BUTTON_LONG_PRESS_HOLD_SERIAL_TIME_MS default */
#define TOLERANCE_MS   (TICK_MS * 4)            /* iot_button.c line 100 */
#define SHORT_TICKS (SHORT_PRESS_MS / TICK_MS)   /* 36 */
#define LONG_TICKS  (LONG_PRESS_MS / TICK_MS)    /* 100 */
/* iot_button.h BUTTON_ACTIVE / BUTTON_INACTIVE. */
#define LVL_ACTIVE   1u
#define LVL_INACTIVE 0u
/* Released ladder voltage (bsp_pins.h comment: ~3300 mV). */
#define RELEASED_MV 3300

/* ---- button library events ---------------------------------------------- */

/* button_event_t values that can fire; only the five callbacks registered by
 * bsp_button.c register_callbacks() (lines 188-195) are reported. */
enum {
    LEV_PRESS_DOWN, LEV_PRESS_UP, LEV_PRESS_REPEAT, LEV_PRESS_REPEAT_DONE,
    LEV_SINGLE_CLICK, LEV_DOUBLE_CLICK, LEV_MULTIPLE_CLICK,
    LEV_LONG_PRESS_START, LEV_LONG_PRESS_HOLD, LEV_LONG_PRESS_UP,
    LEV_PRESS_END, LEV_COUNT
};
static const bool cb_registered[LEV_COUNT] = {
    [LEV_PRESS_DOWN]       = true,
    [LEV_PRESS_UP]         = true,
    [LEV_SINGLE_CLICK]     = true,
    [LEV_DOUBLE_CLICK]     = true,
    [LEV_LONG_PRESS_START] = true,
};
static const bsp_btn_ev_t cb_map[LEV_COUNT] = {
    [LEV_PRESS_DOWN]       = BSP_BTN_PRESS,
    [LEV_SINGLE_CLICK]     = BSP_BTN_CLICK,
    [LEV_DOUBLE_CLICK]     = BSP_BTN_DOUBLE,
    [LEV_LONG_PRESS_START] = BSP_BTN_LONG,
    [LEV_PRESS_UP]         = BSP_BTN_RELEASE,
};

/* ---- simulator state ----------------------------------------------------- */

#define MAX_SEGS 32
#define MAX_INTS 64
#define MAX_LOG 512

typedef enum { SRC_DRIVER = 0, SRC_RECOVERY = 1 } src_t;

typedef struct {
    int key, press_ms, release_ms;   /* physical edges, tick-aligned ms */
} seg_t;

typedef struct {
    int key, lock_ms, unlock_ms;     /* decoder lock interval (the truth unit) */
} interval_t;

typedef struct {
    int key;
    bsp_btn_ev_t ev;
    int tick_ms;
    src_t src;
} log_t;

/* One button's slice of button_dev_t (iot_button.c lines 70-85); only the
 * fields the registered callbacks can observe are kept. count[1] (BUTTON_
 * LONG_PRESS_UP) is never used because that event is not registered. */
typedef struct {
    uint32_t ticks;
    uint32_t short_ticks, long_ticks;
    uint32_t long_press_hold_cnt;
    uint8_t repeat;
    uint8_t state;
    uint8_t debounce_cnt;
    uint8_t button_level;
    int count0;                      /* count[0], LONG_PRESS_START cursor */
    int idx;                         /* BSP button index (usr_data) */
} sim_btn_t;

typedef struct {
    seg_t seg[MAX_SEGS];
    int nseg;
    /* bsp_btn_decoder_t (bsp_button.c lines 45-51). */
    struct { int locked, candidate; int64_t since_us; bool pending; } dec;
    interval_t interval[MAX_INTS];
    int nint;
    int open_int;                    /* index of the interval being recorded, -1 */
    sim_btn_t btn[BSP_BTN_COUNT];
    almanac_keys_t keys[2];            /* UP/DOWN recovery state, like the UI */
    log_t log[MAX_LOG];
    int nlog;
    int64_t now_us;
    uint32_t glitches;               /* bsp_button.c s_glitches counterpart */
    /* per-tick callback queue drained after the button pass (t = the tick
     * the library generated the events: the driver-report instant) */
    struct { int key; bsp_btn_ev_t ev; int t; } q[16];
    int nq;
    /* events waiting for the key task (processing-delay jitter): gen_ms
     * is the driver-report instant the module must judge on (main.c's
     * when_us), due_ms is the processing instant - dispatch/log time only. */
    struct pend_ent { int key; bsp_btn_ev_t ev; int gen_ms; int due_ms; } pend[64];
    int npend;
} sim_t;

static sim_t g_sim;

/* Key-task model (see the header comment): the firmware feeds the events
 * and polls the recovery in the same task (key_task) and under the same
 * LVGL lock - the poll runs only on a timed-out wait with an empty queue,
 * so it can never preempt a queued RELEASE. The simulator mirrors that:
 * almanac_keys_long_due is evaluated once per its own beat (accumulator,
 * g_due_evals counts the passes for the beat-schedule test) and only while
 * no key event is generated but not yet processed (g_sim.npend == 0).
 * Every event is dispatched to almanac_keys_feed after a per-event
 * processing delay drawn from the LCG - with the event's generation time
 * as the timestamp the module judges on, like the device passes when_us.
 * Pending events are dispatched FIFO in generation order - the device
 * queue s_key_queue never reorders. g_allow_flips enables the 440-560 ms
 * type tolerance of check_truth (jittered configs only; a backstop - on a
 * device the residual band is the +-10 ms 5 ms-grid quantisation band
 * around 500 ms, and long_due is skipped while an event is queued, so the
 * band no longer widens with processing delay). */
static int g_due_beat_ms = TICK_MS;
static int g_jitter_max_ms = 0;
static bool g_allow_flips;
static int g_due_evals;
/* Deterministic per-event processing delays for the fixed delayed-PRESS
 * nail: indexed by the event's global generation order (across ticks and
 * keys, tracked by g_gen_count) while the index is below g_delay_n; a
 * negative entry falls back to the LCG draw. Both reset by sim_reset. */
static int g_delay_ms[16];
static int g_delay_n;
static int g_gen_count;

static uint32_t lcg_next(void);
static int lcg_range(int lo, int hi);

static void sim_reset(void) {
    memset(&g_sim, 0, sizeof(g_sim));
    g_delay_n = 0;
    g_gen_count = 0;
    /* bsp_button.c line 51: decoder starts unlocked. */
    g_sim.dec.locked = -1;
    g_sim.dec.candidate = -1;
    g_sim.open_int = -1;
    for (int i = 0; i < BSP_BTN_COUNT; i++) {
        sim_btn_t *b = &g_sim.btn[i];
        /* iot_button_create lines 681-684 with BSP's button_config_t. */
        b->short_ticks = SHORT_TICKS;
        b->long_ticks = LONG_TICKS;
        b->button_level = (uint8_t)LVL_INACTIVE;
        b->idx = i;
    }
    almanac_keys_reset(&g_sim.keys[0]);
    almanac_keys_reset(&g_sim.keys[1]);
}

static void sim_add_seg(int key, int press_ms, int release_ms) {
    assert(g_sim.nseg < MAX_SEGS);
    assert(key >= 0 && key < BSP_BTN_COUNT);
    assert(release_ms > press_ms);
    for (int i = 0; i < g_sim.nseg; i++) {
        /* The ladder reports one key at a time: segments must not overlap. */
        assert(release_ms <= g_sim.seg[i].press_ms ||
               press_ms >= g_sim.seg[i].release_ms);
    }
    g_sim.seg[g_sim.nseg++] = (seg_t){ key, press_ms, release_ms };
}

static void sim_log(sim_t *s, int key, bsp_btn_ev_t ev, int tick_ms, src_t src) {
    assert(s->nlog < MAX_LOG);
    s->log[s->nlog++] = (log_t){ key, ev, tick_ms, src };
}

/* ---- physical layer ------------------------------------------------------ */

/* Midpoint of key k's window (bsp_pins.h BSP_BTN_MV_TABLE): any in-window
 * reading decodes identically, the midpoint just documents the intent. */
static int sim_mv_at(const sim_t *s, int t_ms) {
    static const int mv[BSP_BTN_COUNT][2] = BSP_BTN_MV_TABLE;
    for (int i = 0; i < s->nseg; i++) {
        if (s->seg[i].press_ms <= t_ms && t_ms < s->seg[i].release_ms) {
            int k = s->seg[i].key;
            return (mv[k][0] + mv[k][1]) / 2;
        }
    }
    return RELEASED_MV;
}

/* ---- key lock decoder ----------------------------------------------------
 * Transcribed from components/bsp/src/bsp_button.c. window_of() is lines
 * 54-61, decoder_feed() lines 67-88 (the glitch counter mirrors s_glitches
 * at line 71); only the names are prefixed to avoid clashing with the real
 * driver when both are visible to tooling. */

// Half-open windows prevent two keys from matching a shared boundary.
static int sim_window_of(int mv) {
    static const int btn_mv[BSP_BTN_COUNT][2] = BSP_BTN_MV_TABLE;
    if (mv < 0) return -1;   // read/conversion failure is never a key
    for (int i = 0; i < BSP_BTN_COUNT; ++i) {
        if (mv >= btn_mv[i][0] && mv < btn_mv[i][1]) return i;
    }
    return -1;
}

// Feed one sample's window; returns the decoded key. Pure logic for host tests.
static int sim_decoder_feed(sim_t *s, int window, int64_t now_us) {
    if (window == s->dec.locked) {
        // A different reading that did not last was a contact glitch: absorbed.
        if (s->dec.pending && s->dec.locked >= 0) ++s->glitches;
        s->dec.pending = false;
        s->dec.candidate = -1;
        return s->dec.locked;
    }
    if (!s->dec.pending || window != s->dec.candidate) {
        s->dec.pending = true;
        s->dec.candidate = window;
        s->dec.since_us = now_us;
    }
    const int64_t need_us = (int64_t)(s->dec.locked < 0 ? BSP_BTN_CONFIRM_MS
                                                        : BSP_BTN_HOLD_MS) * 1000;
    if (now_us - s->dec.since_us >= need_us) {
        s->dec.locked = s->dec.candidate;
        s->dec.pending = false;
        s->dec.candidate = -1;
    }
    return s->dec.locked;
}

/* ---- button library state machine ----------------------------------------
 * Transcribed from managed_components/espressif__button/iot_button.c 4.2.0,
 * button_handler() lines 114-314 (states per the enum at lines 48-54).
 * CALL_EVENT_CB (lines 102-107) collapses to one call per event because BSP
 * registers exactly one callback per event. */

static void sim_cb(sim_t *s, int idx, int lib_ev) {
    if (!cb_registered[lib_ev]) return;
    assert(s->nq < 16);
    s->q[s->nq].key = idx;
    s->q[s->nq].ev = cb_map[lib_ev];
    s->nq++;
}

static void sim_button_tick(sim_t *s, sim_btn_t *b, unsigned read_level) {
    /** ticks counter working.. */           /* iot_button.c lines 118-121 */
    if ((b->state) > 0) {
        b->ticks++;
    }

    /**< button debounce handle */            /* iot_button.c lines 123-131 */
    if (read_level != b->button_level) {
        if (++(b->debounce_cnt) >= DEBOUNCE_TICKS) {
            b->button_level = read_level;
            b->debounce_cnt = 0;
        }
    } else {
        b->debounce_cnt = 0;
    }

    /** State machine */                      /* iot_button.c lines 133-314 */
    switch (b->state) {
    case 0:  /* PRESS_DOWN_CHECK */
        if (b->button_level == LVL_ACTIVE) {
            sim_cb(s, b->idx, LEV_PRESS_DOWN);
            b->ticks = 0;
            b->repeat = 1;
            b->state = 1;
        }
        break;

    case 1:  /* PRESS_UP_CHECK */
        if (b->button_level != LVL_ACTIVE) {
            sim_cb(s, b->idx, LEV_PRESS_UP);
            b->ticks = 0;
            b->state = 2;
        } else if (b->ticks >= b->long_ticks) {
            /* lines 155-171: state moves first, then LONG_PRESS_START fires
             * through the count[0] cursor. BSP registered it with
             * event_args == NULL, and iot_button_register_cb lines 401-424
             * then defaults press_time to long_press_ticks * TICKS_INTERVAL,
             * so the `press_time == long_press_ticks * TICKS_INTERVAL`
             * guard holds and |pressed_time - press_time| == 0 <= TOLERANCE
             * at the trigger tick; size == 1 ends the loop after one fire. */
            b->state = 4;
            uint32_t pressed_time = b->ticks * TICK_MS;
            int32_t diff = (int32_t)pressed_time
                           - (int32_t)(b->long_ticks * TICK_MS);
            if (b->count0 == 0 && abs(diff) <= TOLERANCE_MS
                && (uint32_t)LONG_PRESS_MS == b->long_ticks * TICK_MS) {
                sim_cb(s, b->idx, LEV_LONG_PRESS_START);
                b->count0++;   /* count[0] >= size -> do-while breaks */
            }
        }
        break;

    case 2:  /* PRESS_REPEAT_DOWN_CHECK */
        if (b->button_level == LVL_ACTIVE) {
            sim_cb(s, b->idx, LEV_PRESS_DOWN);
            /* lines 178-180: PRESS_REPEAT fires between the two; not
             * registered, so nothing is reported. */
            b->repeat++;
            b->ticks = 0;
            b->state = 3;
        } else if (b->ticks > b->short_ticks) {
            /* lines 184-190: SINGLE for repeat==1, DOUBLE for repeat==2,
             * NOTHING for repeat >= 3 - the swallow this module repairs. */
            if (b->repeat == 1) {
                sim_cb(s, b->idx, LEV_SINGLE_CLICK);
            } else if (b->repeat == 2) {
                sim_cb(s, b->idx, LEV_DOUBLE_CLICK);
            }
            /* lines 192-206: MULTIPLE_CLICK / PRESS_REPEAT_DONE /
             * PRESS_END are not registered; the loop over an unregistered
             * event runs zero times (size == 0). */
            b->repeat = 0;
            b->state = 0;
        }
        break;

    case 3:  /* PRESS_REPEAT_UP_CHECK (lines 210-223: no long-press branch) */
        if (b->button_level != LVL_ACTIVE) {
            sim_cb(s, b->idx, LEV_PRESS_UP);
            if (b->ticks < b->short_ticks) {
                b->ticks = 0;
                b->state = 2;              /* repeat press */
            } else {
                b->state = 0;              /* chain ends, no click reported */
            }
        }
        break;

    case 4:  /* PRESS_LONG_PRESS_UP_CHECK */
        if (b->button_level == LVL_ACTIVE) {
            //continue hold trigger        /* lines 227-232 */
            if (b->ticks >= (b->long_press_hold_cnt + 1) * (SERIAL_MS / TICK_MS)
                            + b->long_ticks) {
                b->long_press_hold_cnt++;   /* LONG_PRESS_HOLD: unregistered */
            }
            /* lines 236-258 would re-fire LONG_PRESS_START by press_time.
             * With one callback registered, count0 == size == 1 after the
             * first report: the shipped code reads cb_info[count[0]] out of
             * bounds at line 238 and then fails the `count[0] < size` check
             * at line 248, so no further callback fires. The guarded form
             * (skip when count0 >= size) is observably identical. */
        } else { //releasd                  /* lines 282-311 */
            /* BUTTON_LONG_PRESS_UP is not registered (lines 287-299 skip);
             * count[0] resets because LONG_PRESS_START is registered. */
            b->count0 = 0;
            sim_cb(s, b->idx, LEV_PRESS_UP);
            b->state = 0;                   //reset
            b->long_press_hold_cnt = 0;
        }
        break;
    }
}

/* ---- event routing (mirrors almanac_app.c) -------------------------------- */

/* gen_ms = the driver-report instant carried by the event (main.c's
 * when_us; the module must judge on it), t_ms = the processing instant -
 * it only decides when the returned actions are logged relative to the
 * long_due beats. */
static void sim_dispatch(sim_t *s, int key, bsp_btn_ev_t ev, int gen_ms,
                         int t_ms) {
    if (key == BSP_BTN_OK) {
        sim_log(s, key, ev, t_ms, SRC_DRIVER);   // OK bypasses the recovery
        return;
    }
    almanac_keys_out_t out;
    int n = almanac_keys_feed(&s->keys[key], ev, (int64_t)gen_ms * 1000, &out);
    for (int i = 0; i < n; i++) {
        /* Everything the module returns is dispatched; the input event is
         * among them (passed through), so tag by value: a returned CLICK
         * while a RELEASE was fed is a replay, and so on. */
        sim_log(s, key, out.ev[i], t_ms, out.ev[i] == ev ? SRC_DRIVER
                                                         : SRC_RECOVERY);
    }
}

static void sim_run(int tail_ms) {
    int last_release = 0;
    for (int i = 0; i < g_sim.nseg; i++) {
        if (g_sim.seg[i].release_ms > last_release) {
            last_release = g_sim.seg[i].release_ms;
        }
    }
    int total_ms = last_release + tail_ms;
    int next_due = 0;   /* long_due beat schedule (accumulator) */
    /* iot_button_create prepends each button to the list (lines 686-687) and
     * BSP creates 0,1,2 in order, so button_cb (lines 345-350) walks them
     * 2,1,0. The first get_key_level of the cycle refreshes the shared ADC
     * sample and steps the decoder once (bsp_button.c lines 90-116). */
    for (int t = 0; t <= total_ms; t += TICK_MS) {
        g_sim.now_us = (int64_t)t * 1000;
        g_sim.nq = 0;
        bool sampled = false;
        int window = -1;
        for (int bi = BSP_BTN_COUNT - 1; bi >= 0; bi--) {
            if (!sampled) {
                window = sim_window_of(sim_mv_at(&g_sim, t));
                (void)sim_decoder_feed(&g_sim, window, g_sim.now_us);
                sampled = true;
            }
            unsigned level = (g_sim.dec.locked == bi) ? LVL_ACTIVE
                                                      : LVL_INACTIVE;
            sim_button_tick(&g_sim, &g_sim.btn[bi], level);
        }
        /* Record the truth interval whenever the decoder lock moved. */
        if (g_sim.open_int >= 0 && g_sim.dec.locked != g_sim.interval[g_sim.open_int].key) {
            g_sim.interval[g_sim.open_int].unlock_ms = t;
            g_sim.open_int = -1;
        }
        if (g_sim.dec.locked >= 0 && g_sim.open_int < 0) {
            assert(g_sim.nint < MAX_INTS);
            g_sim.interval[g_sim.nint] = (interval_t){ g_sim.dec.locked, t, -1 };
            g_sim.open_int = g_sim.nint;
            g_sim.nint++;
        }
        /* The key-task model: queued key events are dispatched to the
         * module after the per-event processing delay (a fixed-scenario
         * override, indexed by global generation order, wins over the LCG
         * draw), carrying their generation time as the module's timestamp,
         * and the key task evaluates almanac_keys_long_due for both keys
         * once per its beat while no key event is still queued (see the
         * long_due block below). */
        for (int i = 0; i < g_sim.nq; i++) {
            int gi = g_gen_count++;
            int delay = (gi < g_delay_n && g_delay_ms[gi] >= 0)
                        ? g_delay_ms[gi]
                        : g_jitter_max_ms
                          ? 5 * lcg_range(0, g_jitter_max_ms / 5) : 0;
            assert(g_sim.npend < 64);
            g_sim.pend[g_sim.npend++] = (struct pend_ent){
                g_sim.q[i].key, g_sim.q[i].ev, t, t + delay
            };
        }
        /* FIFO dispatch: the device queue delivers events in generation
         * order, so this pass stops at the first event whose processing
         * delay has not elapsed - a later-generated event can never be
         * handled ahead of an earlier one (the reorderable model let a
         * small fresh delay overtake a large stale one, which produced
         * failures the device cannot reproduce). */
        int first_undue = g_sim.npend;
        for (int i = 0; i < g_sim.npend; i++) {
            if (g_sim.pend[i].due_ms > t) {
                first_undue = i;
                break;
            }
        }
        for (int i = 0; i < first_undue; i++) {
            sim_dispatch(&g_sim, g_sim.pend[i].key, g_sim.pend[i].ev,
                         g_sim.pend[i].gen_ms, g_sim.pend[i].due_ms);
        }
        if (first_undue > 0) {
            memmove(&g_sim.pend[0], &g_sim.pend[first_undue],
                    (size_t)(g_sim.npend - first_undue) * sizeof(g_sim.pend[0]));
            g_sim.npend -= first_undue;
        }
        /* The key task evaluates long_due once per its own beat, tracked
         * by an accumulator: the device beat is not a divisor of the 5 ms
         * simulation grid (`t % 64 == 0` here fires only every 320 ms).
         * Like the firmware (key_task polls only when its queue wait timed
         * out with the queue still empty), the evaluation is skipped while
         * a key
         * event is generated but not yet processed: that event may be the
         * RELEASE ending the press, and judging the press on the poll
         * instant would preempt it (the round3-when F1 swap band). */
        if (t >= next_due) {
            next_due += g_due_beat_ms;
            if (g_sim.npend == 0) {
                g_due_evals++;
                for (int k = 0; k < 2; k++) {
                    almanac_keys_out_t out;
                    int n = almanac_keys_long_due(&g_sim.keys[k], g_sim.now_us, &out);
                    for (int j = 0; j < n; j++) {
                        sim_log(&g_sim, k, out.ev[j], t, SRC_RECOVERY);
                    }
                }
            }
        }
    }
    /* Every scenario ends with the key released: no interval stays open. */
    assert(g_sim.open_int < 0);
    for (int i = 0; i < g_sim.nint; i++) {
        assert(g_sim.interval[i].unlock_ms > g_sim.interval[i].lock_ms);
    }
}

/* ---- inspection helpers --------------------------------------------------- */

static const char *ev_name(bsp_btn_ev_t ev) {
    switch (ev) {
    case BSP_BTN_PRESS:   return "PRESS";
    case BSP_BTN_CLICK:   return "CLICK";
    case BSP_BTN_DOUBLE:  return "DOUBLE";
    case BSP_BTN_LONG:    return "LONG";
    case BSP_BTN_RELEASE: return "RELEASE";
    default:              return "?";
    }
}

static int count_ev(int key, bsp_btn_ev_t ev) {
    int n = 0;
    for (int i = 0; i < g_sim.nlog; i++) {
        if (g_sim.log[i].key == key && g_sim.log[i].ev == ev) n++;
    }
    return n;
}

static int count_actions_src(int key, src_t src) {
    int n = 0;
    for (int i = 0; i < g_sim.nlog; i++) {
        if (g_sim.log[i].key != key) continue;
        if ((g_sim.log[i].ev == BSP_BTN_CLICK || g_sim.log[i].ev == BSP_BTN_LONG)
            && g_sim.log[i].src == src) n++;
    }
    return n;
}

/* First logged CLICK/LONG of a key matching ev and src; its log tick (the
 * tick the action was dispatched/logged at - the processing instant), or
 * -1 when the log has no such entry. */
static int first_action_time(int key, bsp_btn_ev_t ev, src_t src) {
    for (int i = 0; i < g_sim.nlog; i++) {
        if (g_sim.log[i].key == key && g_sim.log[i].ev == ev
            && g_sim.log[i].src == src) {
            return g_sim.log[i].tick_ms;
        }
    }
    return -1;
}

/* Processing instant of the n-th (1-based) RELEASE pass-through of a key,
 * or -1 when the log has fewer releases. */
static int nth_release_time(int key, int n) {
    for (int i = 0; i < g_sim.nlog; i++) {
        if (g_sim.log[i].key == key && g_sim.log[i].ev == BSP_BTN_RELEASE
            && --n == 0) {
            return g_sim.log[i].tick_ms;
        }
    }
    return -1;
}

static void print_schedule(const char *name) {
    printf("  schedule [%s]:\n", name);
    for (int i = 0; i < g_sim.nseg; i++) {
        printf("    key %d: press %d ms, release %d ms (held %d ms)\n",
               g_sim.seg[i].key, g_sim.seg[i].press_ms,
               g_sim.seg[i].release_ms,
               g_sim.seg[i].release_ms - g_sim.seg[i].press_ms);
    }
    printf("  truth intervals:");
    for (int i = 0; i < g_sim.nint; i++) {
        printf(" [key %d %d..%d]", g_sim.interval[i].key,
               g_sim.interval[i].lock_ms, g_sim.interval[i].unlock_ms);
    }
    printf("\n  dispatched:");
    for (int i = 0; i < g_sim.nlog; i++) {
        printf(" %s(k%d,%dms,%s)", ev_name(g_sim.log[i].ev), g_sim.log[i].key,
               g_sim.log[i].tick_ms,
               g_sim.log[i].src == SRC_DRIVER ? "drv" : "rec");
    }
    printf("\n");
}

/* Truth for one lock interval: replay it as a lone press through the same
 * transcribed state machine (reported press duration = the interval) and
 * return the single action the library reports for it - CLICK, or LONG when
 * the interval runs past the 500 ms long threshold while still pressed. */
static bsp_btn_ev_t truth_for_duration(int d_ms) {
    sim_t s;
    memset(&s, 0, sizeof(s));
    s.dec.locked = -1;
    s.dec.candidate = -1;
    sim_btn_t *b = &s.btn[0];
    b->short_ticks = SHORT_TICKS;
    b->long_ticks = LONG_TICKS;
    b->idx = 0;
    for (int t = 0; t <= d_ms + 2500; t += TICK_MS) {
        unsigned level = (t < d_ms) ? LVL_ACTIVE : LVL_INACTIVE;
        s.nq = 0;
        sim_button_tick(&s, b, level);
        for (int i = 0; i < s.nq; i++) {
            if (s.q[i].ev == BSP_BTN_CLICK || s.q[i].ev == BSP_BTN_LONG) {
                return s.q[i].ev;
            }
        }
    }
    assert(0 && "truth replay produced no action");
    return BSP_BTN_CLICK;
}

/* Replay the truth for one key and compare it with the dispatched actions:
 * action count strict, one RELEASE per lock interval, types equal except
 * the 440-560 ms band flip allowed while g_allow_flips is set (a backstop:
 * with report-time feeding plus the queued-event gate the observed
 * press-to-release interval equals the library's own and long_due cannot
 * preempt a queued release, so a flip is not expected anywhere). Returns
 * true on match; the counts go through the out pointers for the failure
 * message. Non-fatal helper: check_truth and the report-time scans assert
 * on it. */
static bool truth_matches(int key, int *nt_out, int *ng_out,
                          int *rel_out, int *int_out) {
    bsp_btn_ev_t truth[MAX_INTS];
    int dur[MAX_INTS];
    int nt = 0;
    int intervals = 0;
    for (int i = 0; i < g_sim.nint; i++) {
        if (g_sim.interval[i].key != key) continue;
        dur[nt] = g_sim.interval[i].unlock_ms - g_sim.interval[i].lock_ms;
        truth[nt] = truth_for_duration(dur[nt]);
        nt++;
        intervals++;
    }
    bsp_btn_ev_t got[MAX_INTS];
    int ng = 0;
    int releases = 0;
    for (int i = 0; i < g_sim.nlog; i++) {
        if (g_sim.log[i].key != key) continue;
        if (g_sim.log[i].ev == BSP_BTN_CLICK || g_sim.log[i].ev == BSP_BTN_LONG) {
            assert(ng < MAX_INTS);
            got[ng++] = g_sim.log[i].ev;
        }
        if (g_sim.log[i].ev == BSP_BTN_RELEASE) releases++;
    }
    bool ok = (ng == nt) && (releases == intervals);
    for (int i = 0; ok && i < nt; i++) {
        if (got[i] != truth[i]) {
            ok = g_allow_flips && dur[i] >= 440 && dur[i] <= 560;
        }
    }
    *nt_out = nt;
    *ng_out = ng;
    *rel_out = releases;
    *int_out = intervals;
    return ok;
}

/* Acceptance check for one key: dispatched CLICK/LONG sequence equals the
 * replayed truth (count, type, order), and every lock-level press produced
 * exactly one RELEASE pass-through. Prints the whole schedule on failure. */
static void check_truth(int key, const char *name) {
    int nt, ng, rel, ints;
    if (!truth_matches(key, &nt, &ng, &rel, &ints)) {
        printf("FAIL %s (key %d): truth %d actions, got %d, releases %d/%d\n",
               name, key, nt, ng, rel, ints);
        print_schedule(name);
        assert(0);
    }
}

static void expect_actions(int key, int clicks, int longs, int doubles,
                           const char *name) {
    int c = count_ev(key, BSP_BTN_CLICK);
    int l = count_ev(key, BSP_BTN_LONG);
    int d = count_ev(key, BSP_BTN_DOUBLE);
    if (c != clicks || l != longs || d != doubles) {
        printf("FAIL %s (key %d): expected %d CLICK %d LONG %d DOUBLE, "
               "got %d/%d/%d\n", name, key, clicks, longs, doubles, c, l, d);
        print_schedule(name);
        assert(0);
    }
}

static void expect_no_driver_actions(int key, const char *name) {
    if (count_actions_src(key, SRC_DRIVER) != 0) {
        printf("FAIL %s (key %d): driver reported an action it should have "
               "swallowed\n", name, key);
        print_schedule(name);
        assert(0);
    }
}

/* A direct-feed module check that bypasses the simulator. */
static almanac_keys_t g_k;
static almanac_keys_out_t g_out;
#define FEED(ev, at_us) almanac_keys_feed(&g_k, (ev), (at_us), &g_out)

/* ---- fixed scenarios ------------------------------------------------------ */

static void test_single_short_click(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "single_short_click");
    expect_actions(BSP_BTN_UP, 1, 0, 0, "single_short_click");
    /* The only CLICK comes from the driver (feed passes it through, no
     * replay happened for a lone press). */
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 1);
    assert(count_actions_src(BSP_BTN_UP, SRC_RECOVERY) == 0);
    puts("PASS single_short_click: 1 driver CLICK");
}

static void test_single_long_press_800(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 800);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "single_long_press_800");
    expect_actions(BSP_BTN_UP, 0, 1, 0, "single_long_press_800");
    /* Driver LONG ~500 ms after the reported press (press report at lock+5,
     * LONG at press_report + 500). */
    for (int i = 0; i < g_sim.nlog; i++) {
        if (g_sim.log[i].ev == BSP_BTN_LONG) {
            assert(g_sim.log[i].src == SRC_DRIVER);
            assert(g_sim.log[i].tick_ms == 45 + 500);
        }
    }
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 1);
    puts("PASS single_long_press_800: driver LONG at press+500, RELEASE after");
}

static void test_two_fast_gap150(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 270, 390);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "two_fast_gap150");
    expect_actions(BSP_BTN_UP, 2, 0, 0, "two_fast_gap150");
    expect_no_driver_actions(BSP_BTN_UP, "two_fast_gap150");
    assert(count_actions_src(BSP_BTN_UP, SRC_RECOVERY) == 2);
    puts("PASS two_fast_gap150: 2 replayed CLICKs, driver output empty");
}

static void test_two_gap80_merged(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 200, 320);
    sim_run(1300);
    /* Gap 80 ms < BSP_BTN_HOLD_MS: the lock never releases, one interval. */
    assert(g_sim.nint == 1);
    check_truth(BSP_BTN_UP, "two_gap80_merged");
    expect_actions(BSP_BTN_UP, 1, 0, 0, "two_gap80_merged");
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 1);
    puts("PASS two_gap80_merged: lock merged the presses, exactly 1 CLICK");
}

static void test_two_slow_gap400(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 520, 640);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "two_slow_gap400");
    expect_actions(BSP_BTN_UP, 2, 0, 0, "two_slow_gap400");
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 2);
    assert(count_actions_src(BSP_BTN_UP, SRC_RECOVERY) == 0);
    puts("PASS two_slow_gap400: 2 driver CLICKs, nothing replayed");
}

static void test_click_then_hold_then_tap(void) {
    /* 100 ms press, 150 ms gap, 800 ms hold (long_due synthesises the
     * chain LONG), then within 150 ms of that release one more 100 ms
     * press: judged on report time this is a continuation (the reported
     * gap is well inside the 240 ms GAP), so its own RELEASE replays the
     * one missing CLICK and re-arms the mute - the driver's own CLICK for
     * it lands inside that window and is dropped. */
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 100);
    sim_add_seg(BSP_BTN_UP, 250, 1050);
    sim_add_seg(BSP_BTN_UP, 1200, 1300);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "click_then_hold_then_tap");
    expect_actions(BSP_BTN_UP, 2, 1, 0, "click_then_hold_then_tap");
    /* Exact action order: CLICK (long_due replay for press 1), LONG
     * (long_due), CLICK (press 3, replayed by its own RELEASE as a
     * continuation). No second LONG, no extra CLICK. */
    {
        bsp_btn_ev_t want[3] = { BSP_BTN_CLICK, BSP_BTN_LONG, BSP_BTN_CLICK };
        bsp_btn_ev_t got[3];
        int n = 0;
        for (int i = 0; i < g_sim.nlog && n < 3; i++) {
            if (g_sim.log[i].key == BSP_BTN_UP
                && (g_sim.log[i].ev == BSP_BTN_CLICK
                    || g_sim.log[i].ev == BSP_BTN_LONG)) {
                got[n++] = g_sim.log[i].ev;
            }
        }
        assert(n == 3 && got[0] == want[0] && got[1] == want[1]
               && got[2] == want[2]);
    }
    /* F2 nail (round3-when-review): the chain LONG must be recorded while
     * the key is still held - by the recovery (SRC_RECOVERY; the library
     * never LONGs a chain press) and strictly before the second RELEASE is
     * processed. A LONG stamped at the release's own processing tick means
     * long_due never fired early: either it judged on an event instant
     * instead of the poll instant, or it never fired at all and only the
     * RELEASE replay backstop delivered - both defeat the early notice
     * (ALMANAC only drops the LONG, the assertion pins the module's
     * timing). The 880 ms hold
     * guarantees a long_due beat inside [press+500, release) under every
     * beat schedule here. */
    {
        int long_at = first_action_time(BSP_BTN_UP, BSP_BTN_LONG, SRC_RECOVERY);
        int rel2_at = nth_release_time(BSP_BTN_UP, 2);
        assert(long_at >= 0 && rel2_at >= 0);
        assert(long_at < rel2_at);
    }
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 3);
    puts("PASS click_then_hold_then_tap: 1 replay CLICK + long_due LONG "
         "+ continuation CLICK");
}

static void test_three_fast_gap150(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 270, 390);
    sim_add_seg(BSP_BTN_UP, 540, 660);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "three_fast_gap150");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "three_fast_gap150");
    puts("PASS three_fast_gap150: 3 CLICKs (2 + 1 across the two replays)");
}

static void test_tiny_second_press_50(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 270, 320);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "tiny_second_press_50");
    expect_actions(BSP_BTN_UP, 2, 0, 0, "tiny_second_press_50");
    /* The library does emit a DOUBLE for the 50 ms second press; the mute
     * window from the release replay drops it. */
    expect_no_driver_actions(BSP_BTN_UP, "tiny_second_press_50");
    puts("PASS tiny_second_press_50: 2 CLICKs, driver DOUBLE muted away");
}

static void test_alternate_up_down(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 200);
    sim_add_seg(BSP_BTN_DOWN, 350, 550);
    sim_add_seg(BSP_BTN_UP, 700, 900);
    sim_add_seg(BSP_BTN_DOWN, 1050, 1250);
    sim_add_seg(BSP_BTN_UP, 1400, 1600);
    sim_add_seg(BSP_BTN_DOWN, 1750, 1950);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "alternate_up_down");
    check_truth(BSP_BTN_DOWN, "alternate_up_down");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "alternate_up_down");
    expect_actions(BSP_BTN_DOWN, 3, 0, 0, "alternate_up_down");
    puts("PASS alternate_up_down: 3 CLICKs per key, states independent");
}

static void test_stray_release_key_guard(void) {
    /* Deep-sleep wake: a RELEASE can arrive with no PRESS behind it. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_RELEASE, 0) == 1 && g_out.ev[0] == BSP_BTN_RELEASE);
    assert(FEED(BSP_BTN_RELEASE, 1000) == 1 && g_out.ev[0] == BSP_BTN_RELEASE);
    assert(!g_k.open && g_k.count == 0);
    assert(almanac_keys_long_due(&g_k, 2000, &g_out) == 0);
    /* PRESS then RELEASE (count 1) replays nothing: the driver click covers
     * a lone press. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_RELEASE, 5000) == 1 && g_out.ev[0] == BSP_BTN_RELEASE);
    assert(g_k.open && g_k.count == 1 && g_k.delivered == 0);
    assert(FEED(BSP_BTN_CLICK, 6000) == 1 && g_out.ev[0] == BSP_BTN_CLICK);
    assert(!g_k.open);
    puts("PASS stray_release_key_guard: RELEASE passes, no synthesised action");
}

/* ---- coordinator scenario batch B (values ms) ---------------------------- */

static void test_b_60_150_80(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 290);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "b_60_150_80");
    expect_actions(BSP_BTN_UP, 2, 0, 0, "b_60_150_80");
    expect_no_driver_actions(BSP_BTN_UP, "b_60_150_80");
    puts("PASS b_60_150_80: driver DOUBLE muted, replay supplied 2 CLICKs");
}

static void test_b_60_150_200(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 410);
    sim_run(1300);
    check_truth(BSP_BTN_UP, "b_60_150_200");
    expect_actions(BSP_BTN_UP, 2, 0, 0, "b_60_150_200");
    expect_no_driver_actions(BSP_BTN_UP, "b_60_150_200");
    puts("PASS b_60_150_200: driver reports nothing, replay 2 CLICKs");
}

static void test_b_three_tiny_60(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 270);
    sim_add_seg(BSP_BTN_UP, 420, 480);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "b_three_tiny_60");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "b_three_tiny_60");
    expect_no_driver_actions(BSP_BTN_UP, "b_three_tiny_60");
    puts("PASS b_three_tiny_60: repeat=3 chain silent, replay 2+1 CLICKs");
}

static void test_b_lone_hold_1000(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 1000);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "b_lone_hold_1000");
    expect_actions(BSP_BTN_UP, 0, 1, 0, "b_lone_hold_1000");
    /* PRESS is not dispatched at all; exactly one LONG and one RELEASE. */
    assert(count_ev(BSP_BTN_UP, BSP_BTN_PRESS) == 0);
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 1);
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 1);
    puts("PASS b_lone_hold_1000: driver LONG + one RELEASE, PRESS not sent");
}

static void test_b_merged_180_80_180(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 180);
    sim_add_seg(BSP_BTN_UP, 260, 440);
    sim_run(1600);
    /* Gap 80 ms: the lock holds through both presses, one 520 ms interval. */
    assert(g_sim.nint == 1);
    assert(g_sim.interval[0].unlock_ms - g_sim.interval[0].lock_ms == 520);
    check_truth(BSP_BTN_UP, "b_merged_180_80_180");
    expect_actions(BSP_BTN_UP, 0, 1, 0, "b_merged_180_80_180");
    puts("PASS b_merged_180_80_180: merged into one 520 ms hold, 1 LONG");
}

static void test_b_merged_80_70_80(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 80);
    sim_add_seg(BSP_BTN_UP, 150, 230);
    sim_run(1600);
    assert(g_sim.nint == 1);
    assert(g_sim.interval[0].unlock_ms - g_sim.interval[0].lock_ms == 310);
    check_truth(BSP_BTN_UP, "b_merged_80_70_80");
    expect_actions(BSP_BTN_UP, 1, 0, 0, "b_merged_80_70_80");
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 1);
    puts("PASS b_merged_80_70_80: merged into one 310 ms hold, 1 CLICK");
}

static void test_b_60_400_200(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 460, 660);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "b_60_400_200");
    expect_actions(BSP_BTN_UP, 2, 0, 0, "b_60_400_200");
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 2);
    assert(count_actions_src(BSP_BTN_UP, SRC_RECOVERY) == 0);
    puts("PASS b_60_400_200: two separate rounds, both driver CLICKs");
}

/* ---- coordinator scenario batch C (revision holes) ------------------------ */

static void test_c_60_150_50_150_60(void) {
    /* repeat=3 chain: the library reports nothing at all, the two replays
     * (2 + 1) recover every press. */
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 260);
    sim_add_seg(BSP_BTN_UP, 410, 470);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "c_60_150_50_150_60");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "c_60_150_50_150_60");
    expect_no_driver_actions(BSP_BTN_UP, "c_60_150_50_150_60");
    puts("PASS c_60_150_50_150_60: 3 CLICKs despite repeat=3 silence");
}

static void test_c_60_150_200_150_200(void) {
    /* Second press ends the chain (library back to idle), so the third
     * press gets a fresh driver CLICK - it must be muted, not double-counted. */
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 410);
    sim_add_seg(BSP_BTN_UP, 560, 760);
    sim_run(1900);
    check_truth(BSP_BTN_UP, "c_60_150_200_150_200");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "c_60_150_200_150_200");
    expect_no_driver_actions(BSP_BTN_UP, "c_60_150_200_150_200");
    puts("PASS c_60_150_200_150_200: fresh driver CLICK muted, replay covers it");
}

static void test_c_boundary_185(void) {
    /* Third press 185 ms after the second release: inside the 240 ms
     * continuation window in reported time (105 ms). */
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 410);
    sim_add_seg(BSP_BTN_UP, 595, 745);
    sim_run(1900);
    check_truth(BSP_BTN_UP, "c_boundary_185");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "c_boundary_185");
    puts("PASS c_boundary_185: 3 CLICKs across the 180-190 ms band");
}

static void test_c_boundary_195(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 410);
    sim_add_seg(BSP_BTN_UP, 605, 755);
    sim_run(1900);
    check_truth(BSP_BTN_UP, "c_boundary_195");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "c_boundary_195");
    /* Either branch (continuation replay, or stale round with the driver
     * click passed through) yields exactly one action for the third press;
     * this schedule still lands inside the continuation window in reported
     * time (650-535 = 115 ms), so the replay supplies it. */
    puts("PASS c_boundary_195: 3 CLICKs, one action for the third press");
}

static void test_c_gap600_fresh_round(void) {
    /* Third press long after the replayed chain: fresh round, its driver
     * CLICK must NOT be swallowed by the previous replay's mute. */
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 410);
    sim_add_seg(BSP_BTN_UP, 1010, 1210);
    sim_run(2100);
    check_truth(BSP_BTN_UP, "c_gap600_fresh_round");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "c_gap600_fresh_round");
    assert(count_actions_src(BSP_BTN_UP, SRC_DRIVER) == 1);
    assert(count_actions_src(BSP_BTN_UP, SRC_RECOVERY) == 2);
    puts("PASS c_gap600_fresh_round: driver CLICK survives the old mute");
}

/* ---- anomaly: the driver never reports the lone press's CLICK ------------- */

static void test_c7_stale_anomaly(void) {
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_RELEASE, 100000) == 1 && g_out.ev[0] == BSP_BTN_RELEASE);
    /* 450 ms later a second press: delivered(0) != count(1), so the 400 ms
     * stale margin applies (450 >= 400): fresh round, not a continuation. */
    assert(FEED(BSP_BTN_PRESS, 550000) == 0);
    assert(g_k.open && g_k.count == 1 && g_k.delivered == 0);
    assert(FEED(BSP_BTN_RELEASE, 650000) == 1 && g_out.ev[0] == BSP_BTN_RELEASE);
    assert(FEED(BSP_BTN_CLICK, 835000) == 1 && g_out.ev[0] == BSP_BTN_CLICK);
    assert(!g_k.open);
    /* Exactly one action for the second press; no replay happened. */
    assert(g_k.delivered == 0);
    puts("PASS c7_stale_anomaly: second press one action, CLICK passed through");
}

/* ---- boundary scenarios (the old KNOWN_LIMIT pair, now ordinary passes) ---
 *
 * The library fires LONG at press_report + 500 ms and only while the key
 * still reads pressed, so a lone press of exactly 500 ms reported hold ends
 * in a CLICK, and any reported hold past 500 ms is a LONG. The recovery
 * judges the same way (RELEASE replay with now - press > 500 ms), so both
 * boundaries agree with the replayed truth - no substitution, no lost
 * action, and no dependence on the poll beat (the RELEASE judgement is the
 * backstop whenever long_due's beat has not fired yet). */

static void test_boundary_500_click(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 420);   /* lock interval exactly 500 ms */
    sim_run(1600);
    assert(g_sim.nint == 1);
    assert(g_sim.interval[0].unlock_ms - g_sim.interval[0].lock_ms == 500);
    /* The library reports CLICK for exactly 500 ms, and so does the
     * recovery (500 ms is not past the threshold). Under report-time
     * feeding the processing jitter cannot move the observed interval, so
     * the type stays exact everywhere; the g_allow_flips count-only
     * fallback below is kept as a backstop for the device-side +-10 ms
     * 5 ms-grid boundary band (long_due is skipped while an event is
     * queued, so the band does not widen with processing delay). */
    check_truth(BSP_BTN_UP, "boundary_500_click");
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 1);
    int clicks = count_ev(BSP_BTN_UP, BSP_BTN_CLICK);
    int longs = count_ev(BSP_BTN_UP, BSP_BTN_LONG);
    if (g_allow_flips) {
        assert(clicks + longs == 1);
    } else {
        assert(clicks == 1 && longs == 0);
    }
    puts("PASS boundary_500_click: library CLICK, recovery CLICK");
}

static void test_chain_held_510_long(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 270, 700); /* chain press held: lock 510 ms */
    sim_run(1900);
    assert(g_sim.nint == 2);
    assert(g_sim.interval[1].unlock_ms - g_sim.interval[1].lock_ms == 510);
    /* Truth [CLICK, LONG]; the RELEASE replay judges 510 ms > 500 ms and
     * delivers [CLICK, LONG] - with the 5 ms beat long_due fires first and
     * with the 64/100 ms beats the RELEASE judgement does. Under
     * report-time feeding the jitter cannot skew the observed interval,
     * so the type stays exact everywhere; the g_allow_flips count-only
     * fallback below is kept as a backstop for the device-side +-10 ms
     * 5 ms-grid boundary band (long_due is skipped while an event is
     * queued, so the band does not widen with processing delay). */
    check_truth(BSP_BTN_UP, "chain_held_510");
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 2);
    {
        int clicks = count_ev(BSP_BTN_UP, BSP_BTN_CLICK);
        int longs = count_ev(BSP_BTN_UP, BSP_BTN_LONG);
        if (g_allow_flips) {
            assert(clicks + longs == 2);
        } else {
            assert(clicks == 1 && longs == 1);
        }
    }
    /* F2 nail (round3-when-review): the chain LONG comes from the recovery
     * (SRC_RECOVERY - the library never LONGs a chain press) and never
     * lags the second RELEASE's processing instant. At the 64/100 ms beats
     * with a small processing delay there is no long_due beat between
     * press+500 ms and the release, so the RELEASE replay delivers the
     * LONG in the same processing tick as the RELEASE itself (the
     * beat-independent backstop): here the pin is "never after". The
     * strict "recorded while still held" pin lives in
     * test_click_then_hold_then_tap, whose 880 ms hold guarantees a
     * long_due beat inside every schedule. */
    {
        int long_at = first_action_time(BSP_BTN_UP, BSP_BTN_LONG, SRC_RECOVERY);
        int rel2_at = nth_release_time(BSP_BTN_UP, 2);
        assert(long_at >= 0 && rel2_at >= 0);
        assert(long_at <= rel2_at);
    }
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 2);
    puts("PASS chain_held_510: chain hold ends in LONG (poll beat "
         "independent)");
}

/* ---- long_due beat schedule (round3-delta-review F1) ---------------------- */

/* The beat is a schedule of its own, not a modulo of the 5 ms grid:
 * `t % 64 == 0` fires only at common multiples of 64 and 5 - every 320 ms -
 * so the "64 ms" config actually exercised the RELEASE backstop and almost
 * never long_due. The accumulator fires 15-16 times per 1000 ms for the
 * 64 ms cadence (and exactly once per tick for 5 ms, once per 100 ms, 4-5
 * times for the 250 ms beat). One 120 ms press keeps the run exactly
 * 1000 ms long. */
static void test_due_beat_schedule(void) {
    static const struct { int beat, want_lo, want_hi; } beats[] = {
        { 5,   201, 201 },
        { 64,   15,  16 },
        { 100,  11,  11 },
        { 250,   5,   5 },
    };
    g_jitter_max_ms = 0;
    g_allow_flips = false;
    for (size_t i = 0; i < sizeof(beats) / sizeof(beats[0]); i++) {
        sim_reset();
        sim_add_seg(BSP_BTN_UP, 0, 120);
        g_due_beat_ms = beats[i].beat;
        g_due_evals = 0;
        sim_run(880);                       /* total run 120 + 880 = 1000 ms */
        char name[64];
        snprintf(name, sizeof(name), "due_beat_schedule %d ms", beats[i].beat);
        int evals = g_due_evals;
        check_truth(BSP_BTN_UP, name);
        if (evals < beats[i].want_lo || evals > beats[i].want_hi) {
            printf("FAIL %s: long_due evaluated %d times in 1000 ms "
                   "(expected %d-%d)\n", name, evals,
                   beats[i].want_lo, beats[i].want_hi);
            assert(0);
        }
    }
    puts("PASS due_beat_schedule: long_due evaluated 201/16/11/5 times per "
         "1000 ms (5/64/100/250 ms beat; 64 within the 15-16 device budget, "
         "250 the almanac poll beat)");
    g_due_beat_ms = TICK_MS;
}

/* ---- edge-of-margin gestures (round3-delta-review Q1-a / Q1-b) ------------ */

/* Forward band: three ~60 ms presses, gaps 150/230 ms. The library chains
 * all three (reported gaps 70/150 ms <= its 185 ms window) and reports
 * nothing; the recovery must replay one CLICK per press. Under the old
 * handling-time model the third press turned into a lost action when the
 * module saw a processed gap >= GAP (240 ms) while the library chained it
 * - a PRESS/RELEASE delay difference >= 55 ms (GAP 240 - 185), the former
 * KNOWN_LIMIT class. Fed the report times, the module judges the same
 * reported gaps the library chained on, so this stays exact at every
 * processing-delay cap (asserted in the report-time scan below). */
static void test_forward_band(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 60);
    sim_add_seg(BSP_BTN_UP, 210, 270);
    sim_add_seg(BSP_BTN_UP, 500, 600);
    sim_run(1600);
    check_truth(BSP_BTN_UP, "forward_band");
    expect_actions(BSP_BTN_UP, 3, 0, 0, "forward_band");
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 3);
    puts("PASS forward_band: chained in the library, 3 replayed CLICKs");
}

/* Tight retap after a chain LONG: 100 ms press, chain press held 505 ms
 * (lock interval 585 ms -> truth LONG), then 125 ms after that press's
 * physical release one 45 ms press (70 ms reported gap: the library is
 * back to idle and reports its own CLICK). Judged on report time the
 * retap is a continuation (reported gap < GAP 240): its RELEASE replays
 * the one missing CLICK and re-arms the mute from that reported release,
 * so the driver's own CLICK (+185 ms after it) is dropped - under the old
 * handling-time model it could escape once the delay difference reached
 * 115 ms, which the report-time model makes unreachable. 0 failures is
 * the point here. */
static void test_chain_long_tight_retap(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 100);
    sim_add_seg(BSP_BTN_UP, 250, 755);
    sim_add_seg(BSP_BTN_UP, 880, 925);
    sim_run(1900);
    check_truth(BSP_BTN_UP, "chain_long_tight_retap");
    expect_actions(BSP_BTN_UP, 2, 1, 0, "chain_long_tight_retap");
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 3);
    puts("PASS chain_long_tight_retap: retap is a continuation, "
         "[CLICK LONG CLICK]");
}

/* The type-swap nail (one action per press, types exact): a chain press
 * held past the long threshold (lock interval 505 ms, seg [270,695)) whose
 * PRESS is processed 100 ms late while its RELEASE is not delayed. Judged
 * on processing time the observed press-to-release interval would collapse
 * to ~405 ms and the release replay would substitute CLICK for LONG (the
 * failure class measured at >= 85 ms of delay difference under the old
 * handling-time model); judged on the driver report times (when_us) the
 * interval stays past 500 ms and the chain must end in one LONG. */
static void test_chain_held_505_delayed_press(void) {
    sim_reset();
    sim_add_seg(BSP_BTN_UP, 0, 120);
    sim_add_seg(BSP_BTN_UP, 270, 695);
    /* Generation order on UP: PRESS(1), RELEASE(1), PRESS(2), RELEASE(2) -
     * delay only the chain press's PRESS by 100 ms. */
    g_delay_ms[0] = 0;
    g_delay_ms[1] = 0;
    g_delay_ms[2] = 100;
    g_delay_ms[3] = 0;
    g_delay_n = 4;
    sim_run(1900);
    g_delay_n = 0;
    check_truth(BSP_BTN_UP, "chain_held_505_delayed_press");
    expect_actions(BSP_BTN_UP, 1, 1, 0, "chain_held_505_delayed_press");
    /* The nail itself: the action types must be exactly [CLICK, LONG] - a
     * CLICK where the LONG belongs is the processing-time substitution. */
    {
        bsp_btn_ev_t got[2];
        int n = 0;
        for (int i = 0; i < g_sim.nlog && n < 2; i++) {
            if (g_sim.log[i].key == BSP_BTN_UP
                && (g_sim.log[i].ev == BSP_BTN_CLICK
                    || g_sim.log[i].ev == BSP_BTN_LONG)) {
                got[n++] = g_sim.log[i].ev;
            }
        }
        assert(n == 2 && got[0] == BSP_BTN_CLICK && got[1] == BSP_BTN_LONG);
    }
    /* F2 nail (round3-when-review): same as chain_held_510 - the LONG is
     * the recovery's (SRC_RECOVERY) and never lags the second RELEASE's
     * processing instant ("never after": at the 64/100 ms beats the
     * RELEASE replay delivers it in the same processing tick as the
     * RELEASE; the strict "while held" pin lives in
     * test_click_then_hold_then_tap). */
    {
        int long_at = first_action_time(BSP_BTN_UP, BSP_BTN_LONG, SRC_RECOVERY);
        int rel2_at = nth_release_time(BSP_BTN_UP, 2);
        assert(long_at >= 0 && rel2_at >= 0);
        assert(long_at <= rel2_at);
    }
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 2);
    puts("PASS chain_held_505_delayed_press: PRESS handled 100 ms late, "
         "RELEASE on time - type stays LONG");
}

/* F1 fixed scenario (round3-when-review): a chain press whose reported
 * lock interval D sits just under the 500 ms boundary, with its RELEASE
 * held back by a long processing delay. Judged on the poll instant,
 * long_due would preempt the queued RELEASE and substitute a LONG for the
 * CLICK across the whole band [500 - delay, 500]; with the queued-event
 * gate the RELEASE is fed first and its own replay delivers the CLICKs.
 * Every (D, delay, beat) combination must end with exactly one action per
 * press and the truth type (the truth replay already yields CLICK for
 * D <= 500), with two RELEASE pass-throughs. */
static void test_chain_release_delay_band(void) {
    static const int durs[] = { 450, 495, 500 };
    static const int delays[] = { 60, 100, 200 };
    static const int beats[] = { 5, 64, 100, 250 };
    const int save_beat = g_due_beat_ms;
    const int save_jitter = g_jitter_max_ms;
    const bool save_flips = g_allow_flips;
    g_jitter_max_ms = 0;
    g_allow_flips = false;
    for (size_t b = 0; b < sizeof(beats) / sizeof(beats[0]); b++) {
        for (size_t di = 0; di < sizeof(delays) / sizeof(delays[0]); di++) {
            for (size_t k = 0; k < sizeof(durs) / sizeof(durs[0]); k++) {
                sim_reset();
                sim_add_seg(BSP_BTN_UP, 0, 120);
                /* Physical hold D - 80 ms: the key lock reports the press
                 * 40 ms and the release 120 ms after the physical edge,
                 * so the reported (lock) interval is exactly D. */
                sim_add_seg(BSP_BTN_UP, 270, 270 + durs[k] - 80);
                /* Generation order on UP: PRESS(1), RELEASE(1), PRESS(2),
                 * RELEASE(2) - delay only the chain press's RELEASE. */
                g_delay_ms[0] = 0;
                g_delay_ms[1] = 0;
                g_delay_ms[2] = 0;
                g_delay_ms[3] = delays[di];
                g_delay_n = 4;
                g_due_beat_ms = beats[b];
                sim_run(1900);
                g_delay_n = 0;
                char name[80];
                snprintf(name, sizeof(name),
                         "chain_release_delay_band D=%d delay=%d beat=%d",
                         durs[k], delays[di], beats[b]);
                check_truth(BSP_BTN_UP, name);
                expect_actions(BSP_BTN_UP, 2, 0, 0, name);
                assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == 2);
            }
        }
    }
    g_due_beat_ms = save_beat;
    g_jitter_max_ms = save_jitter;
    g_allow_flips = save_flips;
    puts("PASS chain_release_delay_band: D 450/495/500 x RELEASE delay "
         "60/100/200 x beat 5/64/100/250 - one CLICK per press everywhere "
         "(the queued RELEASE is fed before the poll judges the press)");
}

/* ---- very fast repeated presses: every press keeps its action ------------- */

static void test_many_fast_presses(int presses) {
    char name[32];
    snprintf(name, sizeof(name), "%d_fast_presses", presses);
    sim_reset();
    int t = 0;
    for (int i = 0; i < presses; i++) {
        sim_add_seg(BSP_BTN_UP, t, t + 120);
        t += 270;                       /* 150 ms gap, 120 ms hold */
    }
    sim_run(1600);
    check_truth(BSP_BTN_UP, name);
    expect_actions(BSP_BTN_UP, presses, 0, 0, name);
    /* Past the cap the cycle rolls over (one delivered placeholder), so the
     * releases keep replaying one CLICK per new press - no action is lost. */
    assert(count_ev(BSP_BTN_UP, BSP_BTN_RELEASE) == presses);
    printf("PASS %s: %d CLICKs for %d presses (cap rollover keeps the "
           "chain alive)\n", name, presses, presses);
}

static void test_eight_fast_presses(void) { test_many_fast_presses(8); }
static void test_nine_fast_presses(void) { test_many_fast_presses(9); }
static void test_ten_fast_presses(void) { test_many_fast_presses(10); }

/* ---- random timing -------------------------------------------------------- */

static uint32_t g_lcg;
static uint32_t lcg_next(void) {
    g_lcg = g_lcg * 1664525u + 1013904223u;
    return g_lcg;
}
static int lcg_range(int lo, int hi) {
    return lo + (int)(lcg_next() % (uint32_t)(hi - lo + 1));
}

static void run_random_groups(int groups, int beat_ms, int jitter_ms,
                              uint32_t seed) {
    g_lcg = seed;
    g_due_beat_ms = beat_ms;
    g_jitter_max_ms = jitter_ms;
    g_allow_flips = jitter_ms > 0;
    int passed = 0;
    for (int g = 0; g < groups; g++) {
        int nu = lcg_range(1, 5);
        int nd = lcg_range(1, 5);
        char order[10];
        int n = 0;
        for (int i = 0; i < nu; i++) order[n++] = (char)BSP_BTN_UP;
        for (int i = 0; i < nd; i++) order[n++] = (char)BSP_BTN_DOWN;
        for (int i = n - 1; i > 0; i--) {           /* Fisher-Yates, LCG */
            int j = lcg_range(0, i);
            char tmp = order[i]; order[i] = order[j]; order[j] = tmp;
        }
        sim_reset();
        int t = 0;
        for (int i = 0; i < n; i++) {
            int gap = 5 * lcg_range(0, 140);        /* 0..700 ms */
            int dur = 5 * lcg_range(6, 180);        /* 30..900 ms */
            sim_add_seg(order[i], t + gap, t + gap + dur);
            t += gap + dur;
        }
        sim_run(1300);
        char name[80];
        snprintf(name, sizeof(name), "random seed %lu beat %d jitter %d "
                 "group %d", (unsigned long)seed, beat_ms, jitter_ms, g);
        /* check_truth prints the whole schedule and aborts on any mismatch. */
        check_truth(BSP_BTN_UP, name);
        check_truth(BSP_BTN_DOWN, name);
        passed++;
    }
    printf("PASS random timing: %d/%d groups, seed %lu (long_due beat %d ms, "
           "processing jitter %d ms) (UP+DOWN, 1-5 presses each, 30-900 ms "
           "holds, 0-700 ms gaps)\n", passed, groups, (unsigned long)seed,
           beat_ms, jitter_ms);
}

/* ---- former KNOWN_LIMIT families: asserted at zero ------------------------
 *
 * These two gesture families were the known processing-delay limits of the
 * old model, which fed almanac_keys_feed the handling instant. Recorded
 * rates there (2000 groups per cap, beat 64 ms): forward band 7/47/86
 * groups lost an action at 70/100/120 ms (the library chains the presses,
 * reported gap <= 185 ms, while the module saw a processed gap >= GAP
 * (240 ms) and started a fresh round whose release replayed nothing);
 * tight retap after a chain LONG 0/14/39 degraded (the chain press's
 * observed press-to-release interval flipped below 500 ms and the replay
 * type substituted CLICK for LONG, and past 115 ms of difference the
 * retap's own driver CLICK landed exactly on the re-armed mute boundary).
 *
 * With the module fed the driver report times (main.c's when_us, stamped
 * when the event is enqueued) the handling delay cannot move any interval
 * or gap the module judges, so both classes must be exactly 0 at every
 * delay cap: the scans below assert it. The 200 ms cap stays record-only
 * for observability far beyond the asserted envelope. */

static int scan_family(int family, int jitter_ms, int beat_ms,
                       uint32_t seed, int groups) {
    g_lcg = seed;
    g_due_beat_ms = beat_ms;
    g_jitter_max_ms = jitter_ms;
    g_allow_flips = true;
    int failed = 0;
    for (int g = 0; g < groups; g++) {
        sim_reset();
        if (family == 0) {
            /* forward band: three short presses, 200-270 ms gaps -
             * reported gaps 120-190 ms straddle the library's 185 ms
             * chain window and the module's 240 ms processed GAP. */
            int t = 0;
            for (int i = 0; i < 3; i++) {
                int dur = 5 * lcg_range(8, 16);      /* 40..80 ms hold */
                sim_add_seg(BSP_BTN_UP, t, t + dur);
                t += dur + 5 * lcg_range(40, 54);    /* 200..270 ms gap */
            }
        } else {
            /* click - chain press held 505 ms - retap 80-140 ms after the
             * release, held 40-60 ms (the tight-retap family of Q1-b). */
            int hold1 = 5 * lcg_range(12, 24);       /* 60..120 ms */
            int p2 = hold1 + 150;
            int p2e = p2 + 505;
            int p3 = p2e + 5 * lcg_range(16, 28);    /* 80..140 ms later */
            sim_add_seg(BSP_BTN_UP, 0, hold1);
            sim_add_seg(BSP_BTN_UP, p2, p2e);
            sim_add_seg(BSP_BTN_UP, p3, p3 + 5 * lcg_range(8, 12));
        }
        sim_run(1900);
        int nt, ng, rel, ints;
        if (!truth_matches(BSP_BTN_UP, &nt, &ng, &rel, &ints)) failed++;
    }
    return failed;
}

/* ---- module-direct semantics (revised model) ------------------------------ */

static void test_module_direct(void) {
    almanac_keys_reset(&g_k);

    /* PRESS is never dispatched. */
    assert(FEED(BSP_BTN_PRESS, 0) == 0);

    /* A lone press: RELEASE passes, cycle stays open, no mute armed. */
    assert(FEED(BSP_BTN_RELEASE, 1000000) == 1 && g_out.ev[0] == BSP_BTN_RELEASE);
    assert(g_k.open && g_k.count == 1 && g_k.delivered == 0);
    assert(g_k.mute_until_us == 0);
    assert(FEED(BSP_BTN_CLICK, 1000001) == 1 && g_out.ev[0] == BSP_BTN_CLICK);
    assert(!g_k.open);

    /* Two-press chain, second press held only 150 ms: the RELEASE replay
     * delivers 2 CLICKs, arms the mute and keeps the cycle open; CLICK and
     * DOUBLE inside the window are dropped; at mute_until exactly, reports
     * pass again. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(g_k.count == 2 && g_k.delivered == 0);
    assert(FEED(BSP_BTN_RELEASE, 1150000) == 3);
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_CLICK
           && g_out.ev[2] == BSP_BTN_RELEASE);
    assert(g_k.open && g_k.delivered == 2 && g_k.released && !g_k.long_done);
    assert(g_k.mute_until_us == 1450000);
    assert(FEED(BSP_BTN_CLICK, 1449999) == 0);
    assert(FEED(BSP_BTN_DOUBLE, 1449999) == 0);
    assert(FEED(BSP_BTN_CLICK, 1450000) == 1 && g_out.ev[0] == BSP_BTN_CLICK);
    assert(!g_k.open);

    /* Same chain, second press held 1 s: the RELEASE replay ends in the
     * chain LONG (click for press 1) and arms the mute. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 2000000) == 3);
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_LONG
           && g_out.ev[2] == BSP_BTN_RELEASE);
    assert(g_k.open && g_k.delivered == 2 && g_k.released && g_k.long_done);
    assert(g_k.mute_until_us == 2300000);

    /* The mute re-arms from every replaying release: a continuation press
     * inside the 240 ms gap extends the cycle, and its release replays only
     * the not-yet-delivered presses - held 550 ms, so as the chain LONG. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1150000) == 3);
    assert(FEED(BSP_BTN_PRESS, 1300000) == 0);       /* 150 ms < 240: same cycle */
    assert(g_k.count == 3 && g_k.delivered == 2);
    assert(FEED(BSP_BTN_RELEASE, 1850000) == 2);     /* chain LONG + RELEASE */
    assert(g_out.ev[0] == BSP_BTN_LONG && g_out.ev[1] == BSP_BTN_RELEASE);
    assert(g_k.delivered == 3 && g_k.long_done);
    assert(g_k.mute_until_us == 2150000);            /* re-armed from 1850 ms */

    /* Stale rules: after a full replay the gap margin is 240 ms; after a
     * lone release whose click never came it is 400 ms. A cycle that
     * already delivered its chain LONG follows the same processed-time
     * margins - no special case. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1150000) == 3);     /* 150 ms press 2: no LONG */
    assert(!g_k.long_done);
    assert(FEED(BSP_BTN_PRESS, 1335000) == 0);       /* 185 ms < 240: continuation */
    assert(g_k.count == 3);
    assert(FEED(BSP_BTN_PRESS, 1389999) == 0);       /* 239.999 ms: still continuation */
    assert(g_k.count == 4);
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1150000) == 3);
    assert(FEED(BSP_BTN_PRESS, 1390000) == 0);       /* 240 ms: fresh round */
    assert(g_k.count == 1 && g_k.delivered == 0);
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1000000) == 1);
    assert(FEED(BSP_BTN_PRESS, 1349999) == 0);       /* 350 ms < 400: same cycle */
    assert(g_k.count == 2);
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1000000) == 1);
    assert(FEED(BSP_BTN_PRESS, 1400000) == 0);       /* 400 ms: abandoned */
    assert(g_k.count == 1);

    /* After a chain LONG, a next shot within the 240 ms gap is a
     * continuation, not a fresh round: its RELEASE replays the one missing
     * CLICK and re-arms the mute from that release, so the driver's own
     * CLICK for the continuation press (its release report + 185 ms) lands
     * inside the window and is dropped. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 2000000) == 3);     /* press 2 held 1 s: chain LONG */
    assert(g_k.long_done);
    assert(FEED(BSP_BTN_PRESS, 2100000) == 0);       /* 100 ms < 240: continuation */
    assert(g_k.count == 3 && g_k.delivered == 2 && !g_k.long_done);
    assert(FEED(BSP_BTN_RELEASE, 2250000) == 2);     /* 1 replay CLICK + RELEASE */
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_RELEASE);
    assert(g_k.delivered == 3);
    assert(g_k.mute_until_us == 2550000);            /* re-armed from 2250 ms */
    assert(FEED(BSP_BTN_CLICK, 2340000) == 0);       /* driver's own CLICK: muted */

    /* RELEASE-time long judgement: the observed press-to-release interval
     * decides the replay type. Exactly 500 ms is a CLICK (the library's own
     * boundary - it checks the release before the long threshold), one
     * microsecond more is a LONG. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1500000) == 3);     /* 500 ms: CLICKs */
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_CLICK
           && g_out.ev[2] == BSP_BTN_RELEASE);
    assert(!g_k.long_done);
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1500001) == 3);     /* 500 ms + 1 us: LONG */
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_LONG
           && g_out.ev[2] == BSP_BTN_RELEASE);
    assert(g_k.long_done);

    /* A driver LONG inside the mute window is the duplicate of the chain
     * LONG the replay just delivered: dropped, cycle untouched. Outside the
     * window a LONG closes the cycle and passes through. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 2000000) == 3);
    assert(FEED(BSP_BTN_LONG, 2050000) == 0);        /* duplicate chain LONG */
    assert(g_k.open);
    assert(FEED(BSP_BTN_LONG, 2300000) == 1 && g_out.ev[0] == BSP_BTN_LONG);
    assert(!g_k.open);

    /* Cap: the seventh and further presses of one open cycle keep count at
     * ALMANAC_KEYS_MAX_CHAIN, so any output stays within MAX_CHAIN + 1. The
     * presses here are held 1 s, so the replay ends in the chain LONG. */
    almanac_keys_reset(&g_k);
    for (int i = 0; i < 8; i++) assert(FEED(BSP_BTN_PRESS, i * 1000000) == 0);
    assert(g_k.count == ALMANAC_KEYS_MAX_CHAIN);
    assert(FEED(BSP_BTN_RELEASE, 9000000) == ALMANAC_KEYS_MAX_CHAIN + 1);
    assert(g_out.n == ALMANAC_KEYS_MAX_CHAIN + 1);
    for (int i = 0; i < ALMANAC_KEYS_MAX_CHAIN - 1; i++) {
        assert(g_out.ev[i] == BSP_BTN_CLICK);
    }
    assert(g_out.ev[ALMANAC_KEYS_MAX_CHAIN - 1] == BSP_BTN_LONG);
    assert(g_out.ev[ALMANAC_KEYS_MAX_CHAIN] == BSP_BTN_RELEASE);

    /* long_due: threshold, gating, delivered bookkeeping, cap. */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(almanac_keys_long_due(&g_k, 600000, &g_out) == 0);      /* count < 2 */
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(almanac_keys_long_due(&g_k, 1499999, &g_out) == 0);     /* too early */
    assert(almanac_keys_long_due(&g_k, 1500000, &g_out) == 2);
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_LONG);
    assert(g_k.long_done && g_k.delivered == 2);
    assert(g_k.mute_until_us == 1800000);   /* a: the long_due LONG arms the mute */
    assert(FEED(BSP_BTN_RELEASE, 2000000) == 1);                 /* no re-replay */
    assert(g_out.ev[0] == BSP_BTN_RELEASE);
    assert(g_k.mute_until_us == 1800000);   /* no mute refresh from the release */

    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1500000) == 3);
    assert(almanac_keys_long_due(&g_k, 2000000, &g_out) == 0);     /* released */

    almanac_keys_reset(&g_k);
    for (int i = 0; i < 8; i++) assert(FEED(BSP_BTN_PRESS, i * 1000000) == 0);
    assert(almanac_keys_long_due(&g_k, 7500000, &g_out) == ALMANAC_KEYS_MAX_CHAIN);
    assert(g_out.n == ALMANAC_KEYS_MAX_CHAIN);                     /* 5 CLICK + LONG */
    for (int i = 0; i < ALMANAC_KEYS_MAX_CHAIN - 1; i++) {
        assert(g_out.ev[i] == BSP_BTN_CLICK);
    }
    assert(g_out.ev[ALMANAC_KEYS_MAX_CHAIN - 1] == BSP_BTN_LONG);
    assert(g_k.delivered == g_k.count);

    /* Cap rollover: once the saturated cycle is fully delivered, the next
     * press restarts the count at one delivered placeholder, so count
     * reaches 2 again and the chain semantics keep covering the presses
     * after the cap (release replay and long_due both need count >= 2). */
    almanac_keys_reset(&g_k);
    assert(FEED(BSP_BTN_PRESS, 0) == 0);
    assert(FEED(BSP_BTN_PRESS, 1000000) == 0);
    assert(FEED(BSP_BTN_RELEASE, 1100000) == 3);     /* 100 ms press 2: 2 CLICKs + RELEASE */
    assert(g_k.delivered == 2);
    for (int i = 3; i <= 6; i++) {                   /* presses 3..6: 1 replayed CLICK each */
        assert(FEED(BSP_BTN_PRESS, 1000000 + i * 100000) == 0);
        assert(FEED(BSP_BTN_RELEASE, 1100000 + i * 100000) == 2);
    }
    assert(g_k.count == ALMANAC_KEYS_MAX_CHAIN
           && g_k.delivered == ALMANAC_KEYS_MAX_CHAIN);
    assert(FEED(BSP_BTN_PRESS, 1000000 + 7 * 100000) == 0);   /* press 7: rollover */
    assert(g_k.count == 2 && g_k.delivered == 1);
    assert(FEED(BSP_BTN_RELEASE, 1100000 + 7 * 100000) == 2);
    assert(g_out.ev[0] == BSP_BTN_CLICK && g_out.ev[1] == BSP_BTN_RELEASE);
    assert(g_k.delivered == 2);

    puts("PASS module_direct: PRESS silent, mute re-arm, stale margins, cap "
         "rollover, long_due");
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);   /* keep failure dumps visible on abort */
    test_module_direct();
    test_stray_release_key_guard();
    test_due_beat_schedule();
    test_single_short_click();
    test_single_long_press_800();
    test_two_fast_gap150();
    test_two_gap80_merged();
    test_two_slow_gap400();
    test_click_then_hold_then_tap();
    test_three_fast_gap150();
    test_tiny_second_press_50();
    test_alternate_up_down();
    test_b_60_150_80();
    test_b_60_150_200();
    test_b_three_tiny_60();
    test_b_lone_hold_1000();
    test_b_merged_180_80_180();
    test_b_merged_80_70_80();
    test_b_60_400_200();
    test_c_60_150_50_150_60();
    test_c_60_150_200_150_200();
    test_c_boundary_185();
    test_c_boundary_195();
    test_c_gap600_fresh_round();
    test_c7_stale_anomaly();
    test_boundary_500_click();
    test_chain_held_510_long();
    test_eight_fast_presses();
    test_nine_fast_presses();
    test_ten_fast_presses();
    /* The recovery must not depend on how often the key task evaluates
     * long_due: rerun the beat-sensitive scenarios (both edge-of-margin
     * gestures and the delayed-PRESS nail included) under the device-like
     * beats with 0-60 and 0-120 ms processing jitter. The module sees the
     * driver report times, so the jitter only shifts when actions are
     * dispatched relative to the beats - types and counts must stay exact
     * (the RELEASE-time long judgement is the beat-independent backstop). */
    static const struct { int beat, jitter; const char *name; } cfgs[] = {
        { 5,   0,   "5 ms beat, no jitter" },
        { 5,   60,  "5 ms beat, 0-60 ms jitter" },
        { 5,   120, "5 ms beat, 0-120 ms jitter" },
        { 64,  0,   "64 ms beat, no jitter" },
        { 64,  60,  "64 ms beat, 0-60 ms jitter" },
        { 64,  120, "64 ms beat, 0-120 ms jitter" },
        { 100, 0,   "100 ms beat, no jitter" },
        { 100, 60,  "100 ms beat, 0-60 ms jitter" },
        { 100, 120, "100 ms beat, 0-120 ms jitter" },
        { 250, 0,   "250 ms beat, no jitter" },
        { 250, 60,  "250 ms beat, 0-60 ms jitter" },
        { 250, 120, "250 ms beat, 0-120 ms jitter" },
    };
    for (size_t c = 0; c < sizeof(cfgs) / sizeof(cfgs[0]); c++) {
        printf("-- %s --\n", cfgs[c].name);
        g_due_beat_ms = cfgs[c].beat;
        g_jitter_max_ms = cfgs[c].jitter;
        g_allow_flips = cfgs[c].jitter > 0;
        test_forward_band();
        test_chain_long_tight_retap();
        test_chain_held_505_delayed_press();
        test_click_then_hold_then_tap();
        test_chain_held_510_long();
        test_eight_fast_presses();
        test_nine_fast_presses();
        test_ten_fast_presses();
        test_boundary_500_click();
    }
    test_chain_release_delay_band();
    g_due_beat_ms = TICK_MS;
    g_jitter_max_ms = 0;
    g_allow_flips = false;
    /* Random timing: three seeds per config, all asserted (the FIFO
     * dispatch and the accumulated beat must hold for every seed; a
     * single-seed run once hid a reorderable-queue model behind a lucky
     * draw). The jitter-120 tier was added with the queued-event gate
     * (round3-when-review F1): pre-fix the long_due swap band widened with
     * the processing delay past the 440-560 ms tolerance exactly here, so
     * this tier must hold everywhere now. */
    static const uint32_t seeds[] = { 20261221u, 424242u, 20261222u };
    for (size_t s = 0; s < sizeof(seeds) / sizeof(seeds[0]); s++) {
        run_random_groups(4000, 5, 0, seeds[s]);
        run_random_groups(4000, 64, 60, seeds[s]);
        run_random_groups(4000, 100, 60, seeds[s]);
        run_random_groups(4000, 250, 60, seeds[s]);
        run_random_groups(4000, 5, 120, seeds[s]);
        run_random_groups(4000, 64, 120, seeds[s]);
        run_random_groups(4000, 100, 120, seeds[s]);
        run_random_groups(4000, 250, 120, seeds[s]);
    }
    /* The two former processing-delay failure families, asserted at zero
     * under the report-time model (see the scan comment above). A non-zero
     * count is a real regression: do not loosen thresholds around it -
     * record the failing schedule and take it to review instead. */
    static const uint32_t scan_seeds[] = {
        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u,
    };
    static const int caps[] = { 70, 100, 120 };
    for (size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ci++) {
        int f0 = 0, f1 = 0;
        const int per_seed = 200;
        for (size_t s = 0; s < sizeof(scan_seeds) / sizeof(scan_seeds[0]); s++) {
            f0 += scan_family(0, caps[ci], 64, scan_seeds[s], per_seed);
            f1 += scan_family(1, caps[ci], 64, scan_seeds[s], per_seed);
        }
        if (f0 != 0 || f1 != 0) {
            printf("FAIL report-time scan, beat 64 ms, delay cap %d ms: "
                   "forward-band %d, tight-retap %d degraded (must be 0/0; "
                   "feed() sees the driver report times, so the handling "
                   "delay cannot reach the module)\n",
                   caps[ci], f0, f1);
            assert(0);
        }
        printf("PASS report-time scan, beat 64 ms, delay cap %d ms: "
               "forward-band 0 and tight-retap 0 failures in %d groups "
               "(the old handling-time model measured 7/47/86 and 0/14/39 "
               "per 2000 here)\n",
               caps[ci],
               (int)(sizeof(scan_seeds) / sizeof(scan_seeds[0])) * per_seed);
    }
    {
        /* Record-only observability at a cap far beyond the asserted
         * envelope; under the report-time model this is expected 0/0 too. */
        int f0 = 0, f1 = 0;
        const int per_seed = 200;
        for (size_t s = 0; s < sizeof(scan_seeds) / sizeof(scan_seeds[0]); s++) {
            f0 += scan_family(0, 200, 64, scan_seeds[s], per_seed);
            f1 += scan_family(1, 200, 64, scan_seeds[s], per_seed);
        }
        printf("RECORD report-time scan, beat 64 ms, delay cap 200 ms: "
               "forward-band %d, tight-retap %d (informational; expected "
               "0/0 - the module judges report times only)\n", f0, f1);
    }
    g_due_beat_ms = TICK_MS;
    g_jitter_max_ms = 0;
    g_allow_flips = false;
    puts("PASS test_almanac_keys");
    return 0;
}
