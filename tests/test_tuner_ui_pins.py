#!/usr/bin/env python3
"""Source contracts for the v1.4 tuner UI work (design 2.6 / section 3).

These pins keep the UI wired to the phase-1 pure modules and pin conditions
and positions, not just symbol presence: matching runs on comment-stripped
source, so a comment can no longer satisfy a pin. Key positions covered:

- long-OK (not click) opens the instrument picker; the picker cancel path
  never writes s_mode while confirm adopts the highlighted row;
- the A4 reference tone sits in the free/voice arm of the UP-long branch;
- the notice hold guard sits before the status switch and the hold expires
  even while paused or frozen; show_notice paints only the status line;
- tuner_ui_poll runs the idle tick between LVGL lock and unlock with the
  sub-ms remainder kept in the anchor; tuner_ui_sleep_due is read-and-clear;
- the three tuner_ui entry points no-op until the UI is initialised;
- any voiced frame is activity (before every early return), keys too;
- UP/DOWN double clicks replay the single click on picker, main and
  settings screens, while OK double stays ignored;
- picker row geometry constants are the ones build_picker_screen applies;
- the UP/DOWN key-chain recovery lives in tuner_keys.h only: the UI wires
  it (per-key state, feed + long_due) and dispatch_key forwards what it
  returns, but never synthesizes a click itself and PRESS never arrives;
- the picker "walk one row" arithmetic lives in picker_step with the four
  call sites (single click, double click, hold start, poll auto-scroll);
- the driver-report instant rides the event: app_event_t.when_us is
  stamped in on_key (enqueue time, esp_timer task) and input_task hands it
  to tuner_ui_handle_key, which feeds it to tuner_keys - the key timing
  never uses the input task's own (lock-delayed) processing instant;
- tuner_ui_poll takes keys_pending from a queue peek in input_task: while
  a key event is already queued (it may be the press-ending RELEASE) the
  long-press recovery is skipped for that beat, and the gate wraps exactly
  the long_due loop - scroll stepping, idle tick and battery refresh run
  unconditionally.

Text pixel budgets reuse the shared advance-width measurer from
tests/test_tuner_text_width.py.
"""

from pathlib import Path
import re
import sys
import unittest

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")
    sys.stderr.reconfigure(encoding="utf-8", errors="backslashreplace")

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_tuner_text_width import width_px  # advance-width measurer (shared)

ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def strip_comments(text: str) -> str:
    """Blank out // and /* */ comments, keeping newlines and positions.

    None of the pinned string literals in tuner_ui.c contain '//' or '/*',
    so a plain lexical pass without string-literal tracking is safe here.
    """

    def blanks(match: "re.Match[str]") -> str:
        return re.sub(r"[^\n]", " ", match.group(0))

    return re.sub(r"/\*.*?\*/|//[^\n]*", blanks, text, flags=re.S)


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{re.escape(name)}\s*\([^;]*?\)\s*\{{", source)
    if not match:
        raise AssertionError(f"function not found: {name}")
    start = match.end() - 1
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start + 1:index]
    raise AssertionError(f"function is unterminated: {name}")


def flat(block: str) -> str:
    """Collapse whitespace so call shapes survive reformatting."""
    return " ".join(block.split())


def strings_h() -> dict[str, str]:
    text = read("main/tuner_strings.h")
    out = dict(re.findall(r'^#define (STR_\w+) "(.*)"$', text, re.M))
    if not out:
        raise AssertionError("tuner_strings.h: no STR_* literals found")
    return out


class TunerUiPinsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.ui = strip_comments(read("main/tuner_ui.c"))
        cls.header = read("main/tuner_ui.h")
        cls.app = strip_comments(read("main/main.c"))

    def body(self, name: str) -> str:
        """Comment-stripped, whitespace-collapsed body of a UI function."""
        return flat(function_body(self.ui, name))

    # ---- instrument picker (design 2.6 / C) --------------------------------
    def test_ok_long_opens_the_picker_screen(self) -> None:
        # The gate moved from tuner_ui_handle_key into dispatch_key with the
        # key-chain recovery; it must still sit before the (single) picker
        # call so a plain click cannot open the picker.
        body = self.body("dispatch_key")
        gate = body.index("ev == BSP_BTN_LONG && btn == BSP_BTN_OK")
        calls = [m.start() for m in re.finditer(r"enter_picker\(\)", body)]
        self.assertEqual(len(calls), 1, "enter_picker() must be called once")
        self.assertLess(gate, calls[0])
        enter = self.body("enter_picker")
        self.assertIn("build_picker_screen()", enter)
        self.assertIn("lv_screen_load(s_pick_scr)", enter)

    def test_ok_long_no_longer_cycles_the_mode(self) -> None:
        self.assertNotIn("tuner_mode_next", self.ui)

    def test_picker_confirm_resets_state_and_saves_the_mode(self) -> None:
        body = self.body("confirm_picker")
        self.assertIn("tuner_logic_reset(&s_logic)", body)
        self.assertIn("tuner_strings_reset(&s_logic.strings)", body)
        self.assertIn("tuner_range_reset(&s_logic.range)", body)
        self.assertIn("tuner_store_save_mode((uint8_t)s_mode)", body)
        # The notice belongs to the failure branch only, never to success.
        failed = body.index("if (err != ESP_OK)")
        notice = body.index("show_notice(STR_SAVE_FAILED)")
        self.assertLess(failed, notice)
        self.assertIn("lv_screen_load(s_scr)", body)

    def test_picker_row_geometry_matches_the_design(self) -> None:
        self.assertRegex(self.ui, r"#define PICK_ROW_X 16\b")
        self.assertRegex(self.ui, r"#define PICK_ROW_W 208\b")
        self.assertRegex(self.ui, r"#define PICK_ROW_H 24\b")
        self.assertRegex(self.ui, r"#define PICK_ROW_Y0 40\b")

    def test_picker_geometry_constants_are_actually_used(self) -> None:
        # The 24 px rows starting at y=40 must come from the constants, not
        # from re-typed literals.
        body = self.body("build_picker_screen")
        for name in ("PICK_ROW_X", "PICK_ROW_W", "PICK_ROW_H", "PICK_ROW_Y0"):
            self.assertIn(name, body)

    def test_picker_up_down_move_the_selection(self) -> None:
        # The wrap-around walk lives in picker_step; UP passes -1 (up) and
        # DOWN passes +1 (down), single click steps once.
        step = self.body("picker_step")
        self.assertIn(
            "s_pick_row = (s_pick_row + TUNER_MODE_COUNT + dir) % TUNER_MODE_COUNT;",
            step)
        body = self.body("handle_picker_key")
        self.assertIn("while (steps--) picker_step(-1);", body)
        self.assertIn("while (steps--) picker_step(1);", body)
        self.assertIn("refresh_picker_ui();", body)

    def test_picker_ok_long_cancels_without_touching_the_mode(self) -> None:
        body = self.body("handle_picker_key")
        gate = body.index("ev == BSP_BTN_LONG && btn == BSP_BTN_OK")
        back = body.index("lv_screen_load(s_scr)", gate)
        ret = body.index("return;", gate)
        self.assertLess(back, ret)
        # Cancel goes back with the mode untouched: s_mode is never written
        # here (confirm_picker owns that write), and the cancel branch does
        # not confirm either.
        self.assertNotIn("s_mode", body)
        branch = re.search(
            r"if \(ev == BSP_BTN_LONG && btn == BSP_BTN_OK\) \{[^{}]*\}", body)
        self.assertIsNotNone(branch, "picker OK-long cancel branch missing")
        self.assertNotIn("confirm_picker", branch.group(0))

    def test_picker_confirm_adopts_the_highlighted_row(self) -> None:
        confirm_body = self.body("confirm_picker")
        self.assertIn("s_mode = (tuner_mode_t)s_pick_row;", confirm_body)
        # confirm_picker() is reached through the click gate in the handler.
        body = self.body("handle_picker_key")
        gate = body.index(
            "if (ev != BSP_BTN_CLICK && !(updown && ev == BSP_BTN_DOUBLE)) return;")
        self.assertLess(gate, body.index("confirm_picker()"))

    # ---- double clicks (single click semantics replayed) -------------------
    def test_up_down_double_clicks_replay_the_single_click(self) -> None:
        # Three screens step on UP/DOWN; a DOUBLE event must replay the same
        # step twice (the BSP reports one DOUBLE for the whole gesture), and
        # the shared gate must let DOUBLE through for UP/DOWN only. The main
        # screen's dispatch moved into dispatch_key with the key-chain
        # recovery, so it is pinned there now.
        for name in ("handle_picker_key", "handle_settings_key",
                     "dispatch_key"):
            body = self.body(name)
            self.assertIn("ev == BSP_BTN_DOUBLE", body, name)
            self.assertRegex(body, r"BSP_BTN_DOUBLE\) \? 2 : 1")
            self.assertIn("!(updown && ev == BSP_BTN_DOUBLE)", body, name)

    def test_ok_double_click_is_not_a_double_confirm(self) -> None:
        # OK keeps click-only semantics: picker OK double must not confirm
        # twice and main OK double must not toggle the freeze twice.
        pick = self.body("handle_picker_key")
        self.assertLess(
            pick.index("!(updown && ev == BSP_BTN_DOUBLE)"),
            pick.index("confirm_picker()"))
        main = self.body("dispatch_key")
        self.assertLess(
            main.index("!(updown && ev == BSP_BTN_DOUBLE)"),
            main.index("s_logic.frozen = !s_logic.frozen"))

    # ---- reference tone (design 2.6 / D) -----------------------------------
    def test_free_mode_up_long_plays_a4_midi_69(self) -> None:
        self.assertRegex(self.ui, r"#define REF_A4_MIDI 69\b")
        body = self.body("dispatch_key")
        up_long = body.index("ev == BSP_BTN_LONG && btn == BSP_BTN_UP")
        rest = body[up_long:]
        # Instruments get the target string; the A4 tone sits in the else
        # (free/voice) arm of the same branch.
        string_arm = rest.index("if (tuner_mode_string_count(s_mode) > 0) {")
        instr = rest.index("tuner_mode_string_midi(s_mode,")
        else_arm = rest.index("} else {")
        a4 = rest.index("tuner_audio_tone(REF_A4_MIDI, 1200)")
        self.assertLess(string_arm, instr)
        self.assertLess(instr, else_arm)
        self.assertLess(else_arm, a4)

    # ---- hint rows (design 2.6) ---------------------------------------------
    def test_hint_pages_cover_both_mode_families(self) -> None:
        body = self.body("hint_page_text")
        # Word-match with the trailing semicolon: STR_HINT_REF must not be
        # satisfied by STR_HINT_REF_FREE. Instrument modes advertise REF
        # (before the free arm in the body), free modes advertise REF_FREE.
        gate = body.index("tuner_mode_string_count(s_mode) > 0")
        ref = body.index("return STR_HINT_REF;")
        ref_free = body.index("return STR_HINT_REF_FREE;")
        self.assertLess(gate, ref)
        self.assertLess(ref, ref_free)
        self.assertIn("STR_HINT_BASIC", body)
        self.assertIn("STR_HINT_SET", body)

    # ---- notice (design 2.6 / F) --------------------------------------------
    def test_notice_hold_is_2_5_s(self) -> None:
        self.assertRegex(self.ui, r"#define NOTICE_HOLD_US 2500000LL\b")
        body = self.body("show_notice")
        self.assertIn("NOTICE_HOLD_US", body)

    def test_show_notice_paints_only_the_status_line(self) -> None:
        # set_status also tints the big note readout; the notice must not.
        body = self.body("show_notice")
        self.assertIn("s_status", body)
        self.assertIn("C_BAD", body)
        self.assertNotIn("s_note", body)
        self.assertNotIn("set_status", body)

    def test_notice_guard_sits_before_the_status_switch(self) -> None:
        body = self.body("tuner_ui_handle_audio")
        self.assertLess(
            body.index("now < s_notice_until"),
            body.index("switch (out.state)"))

    def test_notice_expires_before_the_paused_and_frozen_returns(self) -> None:
        # The hold must expire even while another screen is up or the
        # readout is frozen, so the status judgement is not delayed by
        # another full hold after resume.
        body = self.body("tuner_ui_handle_audio")
        expiry = body.index("s_notice_until = 0")
        self.assertLess(expiry, body.index("s_on_settings || s_on_picker"))
        self.assertLess(expiry, body.index("s_logic.frozen"))
        self.assertLess(expiry, body.index("now < s_notice_until"))

    def test_settings_save_failure_also_shows_the_notice(self) -> None:
        body = self.body("exit_settings_save")
        self.assertIn("show_notice(STR_SAVE_FAILED)", body)

    def test_leaving_picker_or_settings_drops_stale_lock(self) -> None:
        # Audio frames are discarded while another screen is up, so both
        # leave paths must drop the stale lock count / EMA seed via
        # tuner_logic_break; confirm adopts the mode with a full reset
        # instead and must not break on top of it.
        cancel = self.body("handle_picker_key")
        branch = re.search(
            r"if \(ev == BSP_BTN_LONG && btn == BSP_BTN_OK\) \{[^{}]*\}",
            cancel)
        self.assertIsNotNone(branch, "picker OK-long cancel branch missing")
        self.assertIn("tuner_logic_break(&s_logic)", branch.group(0))
        self.assertIn("tuner_logic_break(&s_logic)",
                      self.body("exit_settings_save"))
        confirm = self.body("confirm_picker")
        self.assertIn("tuner_logic_reset(&s_logic)", confirm)
        self.assertNotIn("tuner_logic_break", confirm)

    # ---- dot row centring (device finding M) --------------------------------
    def test_dot_row_is_screen_centred(self) -> None:
        # The dots hang on the screen, not on the track: their centre is
        # TRACK_X + TRACK_W / 2 (= 120), not the track-local CENTER_X (=100).
        self.assertRegex(self.ui, r"#define DOTS_CX \(TRACK_X \+ TRACK_W / 2\)")
        dots = self.body("refresh_dots")
        self.assertIn("DOTS_CX", dots)
        self.assertNotIn("CENTER_X - (n * 8", dots)
        self.assertIn("lv_obj_set_pos(s_dots[i], DOTS_CX - 4, 196);",
                      self.body("tuner_ui_init"))

    def test_dot_row_edges_are_symmetric(self) -> None:
        # Recompute the centring arithmetic from the source constants for the
        # 4/5/6-string modes: left edge + right edge must equal twice the
        # dots centre (the screen width), i.e. the row is symmetric.
        # Mutations this catches: dropping the "/ 2", an off-by-one in the
        # pitch term or the dot width.
        track_x = int(re.search(r"#define TRACK_X (\d+)", self.ui).group(1))
        track_w = int(re.search(r"#define TRACK_W (\d+)", self.ui).group(1))
        pitch = int(re.search(r"\bint pitch = (\d+);", self.ui).group(1))
        dot_w = int(re.search(r"lv_obj_set_size\(s_dots\[i\], (\d+),",
                              self.ui).group(1))
        formula = re.search(
            r"int x0 = DOTS_CX - \(n \* (\d+) \+ \(n - 1\) \* "
            r"\(pitch - (\d+)\)\) / 2;", self.ui)
        self.assertIsNotNone(formula, "dot row x0 formula changed")
        base, shrink = int(formula.group(1)), int(formula.group(2))
        dots_cx = track_x + track_w // 2
        for n in (4, 5, 6):
            x0 = dots_cx - (n * base + (n - 1) * (pitch - shrink)) // 2
            right = x0 + (n - 1) * pitch + dot_w
            self.assertEqual(x0 + right, 2 * dots_cx, f"n={n}")
        self.assertEqual(2 * dots_cx, 240)   # the screen width

    # ---- shared-driver contract: the UI never synthesizes clicks -------------
    def test_key_recovery_lives_in_tuner_keys_only(self) -> None:
        # Renamed from test_release_never_synthesises_a_click (same reason,
        # updated structure). The driver swallows fast UP/DOWN press chains
        # (the library's repeat chain reports no click and no long), so
        # recovery cannot be done inline in the UI: it lives in the pure
        # tuner_keys.h module (host-tested by tests/test_tuner_keys.c against
        # a full driver simulation). This file only wires it - per-key state,
        # feed on every UP/DOWN event, long_due from the poll - and
        # dispatch_key forwards driver events and whatever the module hands
        # back. Nothing here synthesizes a click: no ev assignment, no
        # unhandled-key fallback, and BSP_BTN_RELEASE still appears exactly
        # once (stopping the picker auto-scroll). PRESS is dropped by the
        # module, so it structurally never triggers an action.
        self.assertIn('#include "tuner_keys.h"', self.ui)
        self.assertIn("static tuner_keys_t s_keys[2];", self.ui)
        self.assertIn(
            "_Static_assert(BSP_BTN_UP == 0 && BSP_BTN_DOWN == 1", self.ui)
        self.assertNotIn("s_key_unhandled", self.ui)
        for name in ("tuner_ui_handle_key", "handle_picker_key",
                     "handle_settings_key", "dispatch_key"):
            body = self.body(name)
            self.assertIsNone(re.search(r"\bev\s*=[^=]", body),
                              f"{name} must not reassign ev")
        self.assertEqual(self.ui.count("BSP_BTN_RELEASE"), 1)
        self.assertIn(
            "if (s_pick_scroll && ev == BSP_BTN_RELEASE "
            "&& btn == s_pick_scroll_btn) { s_pick_scroll = false; return; }",
            self.body("handle_picker_key"))
        # tuner_ui_handle_key shape: activity note, OK straight to
        # dispatch_key, UP/DOWN through tuner_keys_feed (with the event's
        # driver-report instant, not a clock read of its own) and a for
        # loop over the returned events (no direct screen-handler calls
        # here any more).
        handle = self.body("tuner_ui_handle_key")
        self.assertTrue(handle.startswith("note_activity();"))
        ok_direct = handle.index(
            "if (btn == BSP_BTN_OK) { dispatch_key(btn, ev); return; }")
        feed = handle.index("tuner_keys_feed(&s_keys[btn], ev, when_us, &out)")
        loop = handle.index(
            "for (int i = 0; i < n; i++) dispatch_key(btn, out.ev[i]);")
        self.assertLess(ok_direct, feed)
        self.assertLess(feed, loop)
        # when_us is the driver-report instant stamped at enqueue (main.c's
        # on_key), not the instant of this call: the wait for the LVGL lock
        # can reach 100 ms and must not take part in the key timing. The
        # signature and the absence of a clock read in this body pin the
        # report-time wiring.
        self.assertRegex(
            self.header,
            r"\bvoid tuner_ui_handle_key\(bsp_btn_t btn, bsp_btn_ev_t ev, "
            r"int64_t when_us\);")
        self.assertNotIn("esp_timer_get_time()", handle)
        self.assertNotIn("handle_settings_key(", handle)
        self.assertNotIn("handle_picker_key(", handle)
        # tuner_ui_poll recovers long presses for both keys, dispatching
        # each returned event before the picker scroll block (the recovered
        # actions belong to earlier presses), and holding a key counts as
        # activity in both branches that dispatch on the poll's behalf.
        poll = self.body("tuner_ui_poll")
        self.assertIn("for (int i = 0; i < 2; i++) {", poll)
        due = poll.index("tuner_keys_long_due(&s_keys[i], now, &out)")
        self.assertIn("dispatch_key((bsp_btn_t)i, out.ev[j])", poll)
        scroll = poll.index("now - s_pick_scroll_us >= PICK_SCROLL_INTERVAL_US")
        self.assertLess(due, scroll)
        self.assertEqual(poll.count("note_activity()"), 2)
        # tuner_ui_init resets both recovery states.
        init = self.body("tuner_ui_init")
        self.assertEqual(init.count("tuner_keys_reset(&s_keys[0])"), 1)
        self.assertEqual(init.count("tuner_keys_reset(&s_keys[1])"), 1)

    # ---- main.c wiring: the report instant rides the event -----------------
    def test_main_c_stamps_the_report_time_at_enqueue(self) -> None:
        # The input task can wait up to 500 ms for the LVGL lock before it
        # dispatches (round 3 measured 101 ms), so the key timing instant
        # must be captured where the driver reports - on_key, on the
        # esp_timer task - and travel on the event. Pins (substring pins on
        # comment-stripped source, each mutation-checked): app_event_t
        # carries int64_t when_us; on_key takes one now from
        # esp_timer_get_time() at the top, consumes the wake guard with it
        # and stamps .when_us = now; input_task passes e.when_us through to
        # tuner_ui_handle_key. Audio events leave when_us 0.
        self.assertIn("int64_t when_us;", self.app)
        on_key = flat(function_body(self.app, "on_key"))
        stamp = on_key.index("const int64_t now = esp_timer_get_time();")
        guard = on_key.index(
            "key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, now)")
        self.assertLess(stamp, guard)   # taken once at the top, then reused
        self.assertIn(".when_us = now", on_key)
        loop = flat(function_body(self.app, "input_task"))
        self.assertIn("tuner_ui_handle_key(e.btn, e.ev, e.when_us);", loop)
        # input_task passes when_us through untouched: exactly one occurrence
        # in the loop body. Re-stamping it at handling time (e.when_us =
        # esp_timer_get_time() before the call - the regression this file
        # guards against, round3-when-review F3) makes it two.
        self.assertEqual(loop.count("when_us"), 1)
        # The audio bridge wraps worker events without a timestamp.
        bridge = flat(function_body(self.app, "audio_bridge_task"))
        self.assertNotIn("when_us", bridge)

    # ---- the poll's keys_pending (round3-when-review F1/F3) -----------------
    def test_poll_takes_keys_pending_from_a_queue_peek(self) -> None:
        # A key event already queued was reported before the poll ran (the
        # queue is FIFO), so input_task peeks the queue and hands the answer
        # to tuner_ui_poll: while it waits, the long-press recovery must be
        # skipped for that beat - a queued RELEASE may be the one ending the
        # press, and judging the press on the poll instant would preempt it
        # and turn a chain press of just under 500 ms into a LONG by up to
        # the release's processing delay (the LVGL lock wait).
        self.assertRegex(self.header,
                         r"\bvoid tuner_ui_poll\(bool keys_pending\);")
        loop = flat(function_body(self.app, "input_task"))
        self.assertIn("app_event_t next;", loop)
        peek = loop.index(
            "bool key_pending = xQueuePeek(s_key_q, &next, 0) == pdTRUE "
            "&& next.is_key;")
        poll = loop.index("tuner_ui_poll(key_pending);")
        self.assertLess(peek, poll)
        # The gate must wrap exactly the long-press recovery: it opens
        # before the per-key for loop (index order) and closes before the
        # picker scroll if, so scroll stepping, idle timing and battery
        # refresh run on every beat regardless.
        body = self.body("tuner_ui_poll")
        gate = body.index("if (!keys_pending)")
        recovery = body.index("for (int i = 0; i < 2; i++) {")
        due = body.index("tuner_keys_long_due(&s_keys[i], now, &out)")
        scroll = body.index("now - s_pick_scroll_us >= PICK_SCROLL_INTERVAL_US")
        self.assertLess(gate, recovery)
        self.assertLess(recovery, due)
        self.assertLess(due, scroll)
        self.assertIn(
            "} } } if (s_on_picker && s_pick_scroll "
            "&& now - s_pick_scroll_us >= PICK_SCROLL_INTERVAL_US)",
            body)

    def test_dispatch_wiring_is_exactly_one_to_one(self) -> None:
        # Review D6 survivors. Each driver/recovered event is dispatched
        # exactly once: OK takes the direct call, UP/DOWN events come back
        # from tuner_keys_feed - one duplicated dispatch_key call would step
        # a passed-through click twice.
        handle = self.body("tuner_ui_handle_key")
        self.assertEqual(handle.count("dispatch_key("), 2)
        # poll: the long_due branch only acts when the module returned
        # something. An unconditional note_activity() there would keep the
        # room from ever dimming while a chain is held, and dispatching an
        # empty list must stay impossible.
        poll = self.body("tuner_ui_poll")
        self.assertIn(
            "if (n > 0) { note_activity(); "
            "for (int j = 0; j < n; j++) dispatch_key((bsp_btn_t)i, out.ev[j]); }",
            poll)
        # dispatch_key routes every screen, settings first and each branch
        # with its return: losing the return would fall through into the
        # picker/main branches on settings screens.
        dispatch = self.body("dispatch_key")
        self.assertIn(
            "if (s_on_settings) { handle_settings_key(btn, ev); return; }",
            dispatch)
        self.assertIn(
            "if (s_on_picker) { handle_picker_key(btn, ev); return; }",
            dispatch)
        self.assertLess(dispatch.index("if (s_on_settings)"),
                        dispatch.index("if (s_on_picker)"))
        self.assertLess(dispatch.index("if (s_on_picker)"),
                        dispatch.index("ev == BSP_BTN_LONG && btn == BSP_BTN_OK"))
        # settings rows move by exactly two steps on a double click (the
        # long-press variant must stay a single step, never doubled).
        settings = self.body("handle_settings_key")
        self.assertEqual(settings.count("(ev == BSP_BTN_DOUBLE) ? 2 : 1"), 2)
        self.assertNotIn("|| long_updown", settings)

    def test_press_never_reaches_the_ui(self) -> None:
        # tuner_keys_feed swallows PRESS (returns 0, no dispatch) so no
        # press can ever trigger an action. Mutation check: adding a PRESS
        # branch to any handler, or forwarding PRESS from dispatch, fails.
        self.assertNotIn("BSP_BTN_PRESS", self.ui)

    # ---- picker hold-to-scroll (device finding N2) ---------------------------
    def test_picker_hold_starts_and_release_stops_auto_scroll(self) -> None:
        body = self.body("handle_picker_key")
        # Releasing the scrolling key stops the repeat before anything else.
        self.assertIn(
            "if (s_pick_scroll && ev == BSP_BTN_RELEASE "
            "&& btn == s_pick_scroll_btn) { s_pick_scroll = false; return; }",
            body)
        # Holding UP/DOWN long steps one row (picker_step) and starts the
        # auto-scroll.
        self.assertIn(
            "if (ev == BSP_BTN_LONG "
            "&& (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN)) {", body)
        self.assertIn("picker_step(btn == BSP_BTN_UP ? -1 : 1);", body)
        self.assertIn("s_pick_scroll = true;", body)
        self.assertIn("s_pick_scroll_btn = btn;", body)
        self.assertIn("s_pick_scroll_us = esp_timer_get_time();", body)
        self.assertLess(body.index("picker_step("),
                        body.index("s_pick_scroll = true;"))
        # Leaving the picker stops the repeat: confirm and cancel both clear.
        self.assertIn("s_pick_scroll = false;", self.body("confirm_picker"))
        cancel_branch = re.search(
            r"if \(ev == BSP_BTN_LONG && btn == BSP_BTN_OK\) \{[^{}]*\}", body)
        self.assertIsNotNone(cancel_branch, "picker cancel branch missing")
        self.assertIn("s_pick_scroll = false;", cancel_branch.group(0))

    def test_poll_drives_the_picker_auto_scroll(self) -> None:
        # The repeat is driven by tuner_ui_poll on every input-task loop
        # iteration - no esp_timer (also covered by the no-timer pin). The
        # guard carries the on-screen invariant in place: scrolling only
        # while the picker screen is up.
        poll = self.body("tuner_ui_poll")
        self.assertIn(
            "if (s_on_picker && s_pick_scroll "
            "&& now - s_pick_scroll_us >= PICK_SCROLL_INTERVAL_US) {", poll)
        self.assertIn("s_pick_scroll_us = now;", poll)
        self.assertIn("picker_step(s_pick_scroll_btn == BSP_BTN_UP ? -1 : 1);",
                      poll)
        self.assertIn("refresh_picker_ui();", poll)
        self.assertIn("note_activity();", poll)
        self.assertIn("s_pick_scroll_btn == BSP_BTN_UP", poll)
        self.assertRegex(self.ui,
                         r"#define PICK_SCROLL_INTERVAL_US \(150 \* 1000\)")

    # ---- picker_step call sites (review: one walk-one-row helper) ------------
    def test_picker_step_sites_and_directions(self) -> None:
        # The four walk-one-row sites share picker_step (dir = +1 down /
        # -1 up, wrapping). Mutations this catches: re-inlining the row
        # arithmetic, swapping a direction ternary, dropping a call site, or
        # moving the hold branch behind the single-click gate (a LONG press
        # would fall through to the click paths).
        step = self.body("picker_step")
        self.assertIn(
            "s_pick_row = (s_pick_row + TUNER_MODE_COUNT + dir) % TUNER_MODE_COUNT;",
            step)
        pick = self.body("handle_picker_key")
        self.assertGreaterEqual(pick.count("picker_step("), 2)
        self.assertIn("picker_step(btn == BSP_BTN_UP ? -1 : 1);", pick)
        self.assertIn("while (steps--) picker_step(-1);", pick)
        self.assertIn("while (steps--) picker_step(1);", pick)
        hold = pick.index(
            "if (ev == BSP_BTN_LONG "
            "&& (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN)) {")
        gate = pick.index("if (ev != BSP_BTN_CLICK")
        self.assertLess(hold, gate)
        poll = self.body("tuner_ui_poll")
        self.assertEqual(poll.count("picker_step("), 1)
        self.assertIn("picker_step(s_pick_scroll_btn == BSP_BTN_UP ? -1 : 1);",
                      poll)

    # ---- settings long press (review N3) -------------------------------------
    def test_settings_long_up_down_is_one_click_without_scroll(self) -> None:
        # Three rows need no auto-scroll: a UP/DOWN long press takes the
        # single-click path via long_updown (LONG is not DOUBLE, so steps
        # stay 1), and the OK-long save branch comes first and returns.
        body = self.body("handle_settings_key")
        ok_long = re.search(
            r"if \(ev == BSP_BTN_LONG && btn == BSP_BTN_OK\) \{ "
            r"exit_settings_save\(\); return; \}", body)
        self.assertIsNotNone(ok_long, "settings OK-long save branch missing")
        long_updown = body.index("bool long_updown = (ev == BSP_BTN_LONG && updown);")
        self.assertLess(ok_long.start(), long_updown)
        self.assertIn(
            "if (ev != BSP_BTN_CLICK && !(updown && ev == BSP_BTN_DOUBLE) "
            "&& !long_updown) return;", body)
        # No auto-scroll state on the settings screen.
        self.assertNotIn("s_pick_scroll", body)

    # ---- idle policy + battery (design 2.5 / 2.6 / E, G) --------------------
    def test_audio_activity_only_on_voiced_frames(self) -> None:
        body = self.body("tuner_ui_handle_audio")
        # Exactly one call site, voiced pitch frames only (statement or
        # brace form), placed after the ready guard but before every early
        # return: any voiced frame is activity, on every screen, frozen too.
        self.assertEqual(body.count("note_activity"), 1)
        match = (re.search(
            r"if \(ev->kind == TUNER_EV_PITCH && ev->hz > 0\.0f\) "
            r"note_activity\(\);", body)
            or re.search(
                r"if \(ev->kind == TUNER_EV_PITCH && ev->hz > 0\.0f\) "
                r"\{ note_activity\(\); \}", body))
        self.assertIsNotNone(match,
                             "voiced frames must drive note_activity()")
        activity = match.start()
        self.assertLess(body.index("s_scr == NULL"), activity)
        self.assertLess(activity, body.index("s_on_settings || s_on_picker"))
        self.assertLess(activity, body.index("s_logic.frozen"))

    def test_keys_count_as_activity(self) -> None:
        body = self.body("tuner_ui_handle_key")
        self.assertTrue(body.startswith("note_activity();"))

    def test_dim_and_wake_backlights_are_wired(self) -> None:
        poll = self.body("tuner_ui_poll")
        self.assertIn("TUNER_IDLE_DIM", poll)
        self.assertIn("bsp_display_backlight(30)", poll)
        activity = self.body("note_activity")
        self.assertIn("bsp_display_backlight(100)", activity)

    def test_battery_refresh_cadence_is_60_s(self) -> None:
        self.assertRegex(self.ui, r"#define TUNER_BATT_REFRESH_MS 60000u\b")

    def test_battery_refresh_call_sites(self) -> None:
        for name in ("tuner_ui_init", "note_activity", "tuner_ui_poll"):
            self.assertIn("refresh_battery()", self.body(name))

    def test_no_esp_timer_idle_anymore(self) -> None:
        self.assertNotIn("idle_timer_cb", self.ui)
        self.assertNotIn("esp_timer_create", self.ui)

    def test_poll_and_sleep_due_are_declared_in_the_header(self) -> None:
        self.assertIn("#include <stdbool.h>", self.header)
        self.assertRegex(self.header, r"\bvoid tuner_ui_poll\(bool keys_pending\);")
        self.assertRegex(self.header, r"\bbool tuner_ui_sleep_due\(void\);")

    def test_poll_feeds_the_idle_tick_and_keeps_the_sub_ms_remainder(self) -> None:
        poll = self.body("tuner_ui_poll")
        self.assertIn("tuner_idle_tick(&s_idle", poll)
        self.assertIn("TUNER_IDLE_DIM", poll)
        # The anchor consumes whole milliseconds only, so the long-run
        # cadence does not drift slow by the truncation of every poll.
        self.assertRegex(poll, r"s_poll_us \+= \(int64_t\)ms \* 1000;")

    def test_sleep_due_is_saved_cleared_then_returned(self) -> None:
        # Read-and-clear in that order; never a constant return value.
        body = self.body("tuner_ui_sleep_due")
        self.assertRegex(
            body,
            r"bool due = s_idle\.sleep_due; s_idle\.sleep_due = false; "
            r"return due;")

    # ---- UI readiness guards -------------------------------------------------
    def test_entry_points_guard_on_the_uninitialised_ui(self) -> None:
        # tuner_audio_init runs (and can fail) before tuner_ui_init, so the
        # poll/audio/sleep entry points must no-op until the UI is up.
        self.assertTrue(
            self.body("tuner_ui_poll").startswith("if (s_scr == NULL) return;"))
        audio = self.body("tuner_ui_handle_audio")
        self.assertTrue(audio.startswith(
            "const tuner_event_t *ev = event; if (s_scr == NULL) return;"))
        self.assertTrue(
            self.body("tuner_ui_sleep_due").startswith(
                "if (s_scr == NULL) return false;"))

    # ---- logic integration (design 2.6 / H) ---------------------------------
    def test_handle_audio_draws_logic_output_not_inline_judgement(self) -> None:
        body = self.body("tuner_ui_handle_audio")
        self.assertIn("tuner_logic_frame(", body)
        for symbol in ("lock_cnt", "lock_armed", "cents_ema"):
            self.assertNotIn(symbol, body)
        self.assertIn("if (out.chime) tuner_audio_cue();", body)
        self.assertIn("if (out.strings_changed) refresh_mode_ui();", body)

    def test_status_colors_follow_the_lock_state(self) -> None:
        body = self.body("tuner_ui_handle_audio")
        self.assertIn("set_status(STR_STATUS_LOW, C_BAD)", body)
        self.assertIn("set_status(STR_STATUS_HIGH, C_BAD)", body)
        self.assertIn("set_status(STR_STATUS_INTUNE, C_OK)", body)
        self.assertIn("set_status(STR_STATUS_ALLDONE, C_OK)", body)

    def test_free_modes_transpose_the_shown_note(self) -> None:
        body = self.body("tuner_ui_handle_audio")
        shown = body.index("int16_t shown = out.note;")
        free_arm = body.index("tuner_mode_string_count(s_mode) == 0")
        transpose = body.index("tuner_transpose_midi(out.note, s_tp)")
        self.assertLess(shown, free_arm)
        self.assertLess(free_arm, transpose)

    # ---- text pixel budgets (design 2.7) ------------------------------------
    def test_text_pixel_budgets(self) -> None:
        strings = strings_h()
        for name, text in strings.items():
            if name.startswith("STR_MODE_"):
                self.assertLessEqual(width_px(text), 80.0, name)
            if name.startswith("STR_HINT_"):
                self.assertLessEqual(width_px(text), 228.0, name)
        for name in ("STR_PICK_FOOT", "STR_SET_FOOT"):
            self.assertLessEqual(width_px(strings[name]), 228.0, name)


if __name__ == "__main__":
    unittest.main()
