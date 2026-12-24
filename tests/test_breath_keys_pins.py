#!/usr/bin/env python3
"""Static contracts for the v1.5 key-chain recovery wiring (phase 2).

Pins how main.c and breath_ui.c route key events through breath_keys.h,
so a refactor cannot silently drop the driver-report timestamping, skip
the queued-event gate, or feed OK through the UP/DOWN recovery.

Comments are stripped before any body is extracted or searched: a comment
that mentions a pinned token must never satisfy a pin (same rule as
tests/test_breath_sleep_contract.py).
"""

from pathlib import Path
import re
import sys
import unittest

sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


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


def flat(text: str) -> str:
    """Collapse whitespace so statement-level pins survive line wrapping."""
    return " ".join(text.split())


class OnKeyTimestampTest(unittest.TestCase):
    """The recovery judges on driver-report instants: the event's stamp
    must be the one esp_timer_get_time() reading that also consumed the
    wake guard - never a second, later time source (breath_keys.h 2)."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = strip_comments(function_body(read("main/main.c"), "on_key"))

    def test_when_us_assigned_exactly_once(self) -> None:
        self.assertEqual(self.body.count("when_us"), 1)

    def test_stamp_and_guard_share_one_clock(self) -> None:
        self.assertIn(
            "key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, now)",
            self.body)
        self.assertIn(".when_us = now", self.body)

    def test_stamp_is_the_single_clock_reading(self) -> None:
        # exactly one esp_timer_get_time() reading per callback, and the
        # event is stamped from it: a second reading (now2) would let the
        # stamp drift from the instant that consumed the wake guard
        self.assertEqual(self.body.count("esp_timer_get_time("), 1)
        self.assertIsNotNone(
            re.search(r"\.when_us\s*=\s*now(?![A-Za-z0-9_])", self.body),
            ".when_us must be stamped with the one `now` reading; a "
            "second reading (now2) must fail this pin")

    def test_guard_still_precedes_readiness_check(self) -> None:
        # same pin as tests/test_key_wake_contract.py, kept local so this
        # file alone still catches a routing refactor
        self.assertLess(self.body.index("key_guard_consume("),
                        self.body.index("!s_input_ready"))


class HandleKeySignatureTest(unittest.TestCase):
    def test_header_declares_when_us(self) -> None:
        self.assertIn(
            "void breath_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev, "
            "int64_t when_us);",
            read("main/breath_ui.h"))

    def test_definition_takes_when_us(self) -> None:
        src = strip_comments(read("main/breath_ui.c"))
        self.assertIn(
            "void breath_ui_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev, "
            "int64_t when_us)",
            src)


class InputTaskPollOrderTest(unittest.TestCase):
    """The queued-event gate must be evaluated after the event handling
    and before the poll, and the poll must run under the LVGL lock (the
    sleep check stays after the unlock, pinned in the phase-1 test)."""

    def test_peek_before_poll_before_unlock(self) -> None:
        body = flat(strip_comments(function_body(read("main/main.c"),
                                                 "input_task")))
        peek = body.index(
            "xQueuePeek(s_app_q, &next, 0) == pdTRUE && next.kind == APP_EV_KEY")
        poll = body.index("breath_ui_poll(keys_pending)")
        unlock = body.index("bsp_lvgl_unlock()")
        self.assertLess(peek, poll)
        self.assertLess(poll, unlock)


class InputTaskForwardingTest(unittest.TestCase):
    """The input task forwards the queued event verbatim: handling keeps
    the driver-report stamp, the poll sees the real queue state, and the
    100 ms receive timeout keeps the long-press beat alive."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = flat(strip_comments(function_body(read("main/main.c"),
                                                     "input_task")))

    def test_key_events_forward_the_queued_stamp(self) -> None:
        # re-reading the clock at handling time would measure the LVGL
        # lock wait instead of the driver-report instant (breath_keys.h 2)
        self.assertIn("breath_ui_handle_key(e.btn, e.ev, e.when_us);",
                      self.body)

    def test_poll_sees_the_real_queue_state(self) -> None:
        # a hardcoded false would let long_due judge a still-held press
        # while its RELEASE is already queued - the race the gate exists for
        self.assertIn("breath_ui_poll(keys_pending)", self.body)

    def test_receive_timeout_keeps_the_poll_beat(self) -> None:
        # the 100 ms receive timeout is the poll beat; blocking forever
        # would advance long_due only when some unrelated event arrives
        self.assertIn("xQueueReceive(s_app_q, &e, pdMS_TO_TICKS(100))",
                      self.body)


class PollGateTest(unittest.TestCase):
    def test_poll_skips_the_beat_while_a_key_event_is_queued(self) -> None:
        # first statement: the queued event may be the RELEASE ending the
        # press; judging the still-held press on the poll instant would
        # preempt it (breath_keys.h long_due gating)
        body = strip_comments(function_body(read("main/breath_ui.c"),
                                            "breath_ui_poll"))
        self.assertTrue(body.lstrip().startswith("if (keys_pending) return;"),
                        "breath_ui_poll must start with the keys_pending gate")


class PollWiringTest(unittest.TestCase):
    """Statement-level wiring of the long-press recovery beat: wake and the
    session gate live inside the per-button due branch, and only recovered
    CLICKs step the screen."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = flat(function_body(strip_comments(read("main/breath_ui.c")),
                                      "breath_ui_poll"))

    def test_long_due_dispatch_is_pinned_end_to_end(self) -> None:
        # keeps the wake and the session gate inside the n > 0 branch and
        # the CLICK filter on the recovered outputs: an unconditional wake,
        # a dropped session gate or CLICK filter, or a deleted wake all
        # break this string
        self.assertIn(
            "int n = breath_keys_long_due(&s_keys[i], esp_timer_get_time(), "
            "&out); if (n > 0) { wake(); if (s_scr_id != SCR_SESSION) { "
            "for (int j = 0; j < n; j++) { if (out.ev[j] == BSP_BTN_CLICK) { "
            "handle_click((bsp_btn_t)i); } } } }",
            self.body)

    def test_wake_and_dispatch_stay_single_site(self) -> None:
        # no unconditional wake outside the due branch, no extra dispatch
        # beyond the one filtered CLICK dispatch
        self.assertEqual(self.body.count("wake();"), 1)
        self.assertEqual(self.body.count("handle_click("), 1)


class UpDownRoutingTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.ui = strip_comments(read("main/breath_ui.c"))
        cls.body = function_body(cls.ui, "breath_ui_handle_key")

    def test_up_down_events_go_through_the_recovery(self) -> None:
        self.assertIn("breath_keys_feed(&s_keys[btn]", self.body)

    def test_ok_is_guarded_out_of_the_recovery(self) -> None:
        guard = self.body.index("btn != BSP_BTN_OK")
        feed = self.body.index("breath_keys_feed(&s_keys[btn]")
        self.assertLess(guard, feed)

    def test_recovery_is_wired_exactly_once(self) -> None:
        # one feed site (UP/DOWN only): OK never reaches the recovery
        self.assertEqual(self.ui.count("breath_keys_feed("), 1)


class HandlerWiringTest(unittest.TestCase):
    """Statement-level wiring of breath_ui_handle_key: wake first, the
    session screen stays outside the recovery, the recovery's outputs are
    filtered to CLICK, and OK keeps its v1.4 CLICK-only path."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = function_body(strip_comments(read("main/breath_ui.c")),
                                 "breath_ui_handle_key")
        cls.flat_body = flat(cls.body)

    def test_wake_is_the_first_statement(self) -> None:
        # wake must also cover session keys and the OK long-press stop:
        # key activity is counted before any early return
        self.assertTrue(self.body.lstrip().startswith("wake();"),
                        "breath_ui_handle_key must start with wake();")

    def test_session_gate_precedes_the_recovery(self) -> None:
        # in a session nothing is fed: the session handling (with the OK
        # long-press stop) must sit before breath_keys_feed, not after it
        feed = self.body.index("breath_keys_feed(")
        self.assertLess(self.body.index("s_scr_id == SCR_SESSION"), feed)
        self.assertLess(self.body.index("breath_audio_session_stop();"), feed)

    def test_session_block_returns_before_the_recovery(self) -> None:
        # the session early-return must be unconditional: a dropped return
        # would let session UP/DOWN events fall through into the recovery
        # feed, breaking the session screen's key silence (v1.4 behavior)
        self.assertIn("breath_audio_session_stop(); } return; }",
                      self.flat_body)

    def test_feed_captures_n_and_uses_the_report_stamp(self) -> None:
        # n must catch the recovery's output count, and when_us must be the
        # stamped driver-report instant - a handling-time
        # esp_timer_get_time() would skew the key timing by the lock wait
        self.assertIn(
            "int n = breath_keys_feed(&s_keys[btn], ev, when_us, &out);",
            self.flat_body)

    def test_only_recovered_clicks_are_dispatched(self) -> None:
        # the original event is among the outputs, never dispatched in
        # addition, and of the outputs only CLICK moves the selection
        self.assertIn(
            "for (int i = 0; i < n; i++) { if (out.ev[i] == BSP_BTN_CLICK) "
            "handle_click(btn); } return;",
            self.flat_body)

    def test_handle_click_is_wired_exactly_twice(self) -> None:
        # one dispatch inside the UP/DOWN recovery loop, one for OK: no
        # unfiltered dispatch may bypass the recovery's output filter
        self.assertEqual(self.flat_body.count("handle_click("), 2)

    def test_ok_path_keeps_click_only_gate_last(self) -> None:
        # v1.4: on OK anything but CLICK returns; the gate must stay the
        # final statement so no code path is appended past it
        self.assertTrue(
            self.flat_body.endswith(
                "if (ev != BSP_BTN_CLICK) return; handle_click(btn);"),
            "OK must end with the CLICK-only gate and its dispatch")


class ClickDispatchTest(unittest.TestCase):
    """A click that switches screens must leave its case at once: every
    enter_* helper goes through screen_create(), which deletes the current
    screen, so all widget pointers of the old screen dangle once it returns
    and no refresh of that screen may follow."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = flat(strip_comments(function_body(read("main/breath_ui.c"),
                                                     "handle_click")))

    @staticmethod
    def leaves_case(body: str, site_end: int) -> bool:
        """From just after the switch to the break that leaves the case the
        taken path may only close blocks. An `else` behind a closing brace
        was not taken, so its whole branch is skipped."""
        i = site_end
        while True:
            i += len(body[i:]) - len(body[i:].lstrip())
            if body.startswith("break;", i):
                return True
            if not body.startswith("}", i):
                return False
            i += 1
            while True:
                i += len(body[i:]) - len(body[i:].lstrip())
                match = re.match(r"else\b", body[i:])
                if not match:
                    break
                i += match.end()
                i += len(body[i:]) - len(body[i:].lstrip())
                match = re.match(r"if\s*\(", body[i:])   # else if (...): its condition
                if match:
                    i += match.end()
                    depth = 1
                    while depth:
                        depth += {"(": 1, ")": -1}.get(body[i], 0)
                        i += 1
                i += len(body[i:]) - len(body[i:].lstrip())
                if body.startswith("{", i):          # its block or statement
                    depth = 1
                    i += 1
                    while depth:
                        depth += {"{": 1, "}": -1}.get(body[i], 0)
                        i += 1
                else:                                # ...or its statement
                    i = body.index(";", i) + 1

    @classmethod
    def loop_encloses(cls, site_start: int) -> bool:
        """True when a for/while/do/switch block is open at the site: its
        break would leave that construct, not the case."""
        stack = []
        label = max(m.start() for m in re.finditer(r"case\s+SCR\w+\s*:",
                                                   cls.body[:site_start]))
        for i, ch in enumerate(cls.body[label:site_start], label):
            if ch == "{":
                head = re.split(r"[{}]", cls.body[:i])[-1]
                stack.append(re.search(r"\b(?:for|while|switch)\s*\(|\bdo\b",
                                       head) is not None)
            elif ch == "}":
                if stack:
                    stack.pop()
        return any(stack)

    def test_every_screen_switch_ends_the_case(self) -> None:
        # v1.3 and v1.4 (and v1.5 until its first device round) fell through
        # after enter_volume() into refresh_settings() - a use-after-free
        # that rebooted the device on entering the volume screen (seen
        # 2026-12-24). From the switch to the break that leaves the case,
        # the taken path may only close blocks, and no loop or switch may
        # enclose the call (its break would not leave the case).
        sites = list(re.finditer(r"enter_\w+\(\s*\);", self.body))
        self.assertGreaterEqual(len(sites), 9)
        for site in sites:
            self.assertTrue(
                self.leaves_case(self.body, site.end()),
                f"{site.group(0)} must be followed by nothing but closing "
                "braces up to the break that leaves the case")
            self.assertFalse(
                self.loop_encloses(site.start()),
                f"{site.group(0)} must not sit inside a loop or switch: its "
                "break would not leave the case")

    def test_settings_changes_are_saved_before_leaving(self) -> None:
        # every write to s_save sits in the branch that reaches its NVS
        # save before the screen owning the edit is left
        self.assertIn(
            "if (s_set_sel == 0) { s_save.dur_min = dur_next(s_save.dur_min); } "
            "else if (s_set_sel == 1) { "
            "s_save.glow = (uint8_t)((s_save.glow + 1u) % GLOW_LEVELS); } "
            "else if (s_set_sel == 2) { enter_volume(); break; } "
            "else if (s_set_sel == 3) { enter_edit(); break; } "
            "else { enter_stats(); break; } "
            "breath_store_save(&s_save); refresh_settings(); } break;", self.body)
        self.assertIn(
            "s_save.c_in = s_edit[0]; s_save.c_hold = s_edit[1]; "
            "s_save.c_out = s_edit[2]; s_save.c_hold2 = s_edit[3]; "
            "breath_store_save(&s_save); apply_custom(); enter_settings(); "
            "} } break;", self.body)
        self.assertIn("s_save.vol = s_vol; breath_audio_set_volume(s_vol); "
                      "breath_store_save(&s_save); enter_settings(); } break;",
                      self.body)


class ScreenSwitchElsewhereTest(unittest.TestCase):
    """The other two places that switch screens: the long-press branch and
    the enter_* helpers themselves."""

    def test_long_ok_returns_right_after_the_switch(self) -> None:
        # no case to leave here: every enter_*() is the last statement of
        # its arm and the block returns at once
        body = flat(strip_comments(function_body(read("main/breath_ui.c"),
                                                 "breath_ui_handle_key")))
        self.assertIn(
            "if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) { "
            "if (s_scr_id == SCR_VOLUME) enter_settings(); "
            "else if (s_scr_id == SCR_SETTINGS) enter_home(); "
            "else if (s_scr_id == SCR_EDIT) enter_settings(); "
            "else if (s_scr_id == SCR_STATS) enter_settings(); return; }",
            body)

    def test_session_widgets_are_updated_on_ticks_only(self) -> None:
        # update_session() writes the session screen's widgets: it belongs
        # to the TICK branch (the session screen is current) and nowhere
        # else in the audio handler - not after enter_summary()
        body = flat(strip_comments(function_body(read("main/breath_ui.c"),
                                                 "breath_ui_handle_audio")))
        self.assertEqual(body.count("update_session("), 1)
        self.assertIn("if (ev->kind == BREATH_AUDIO_EV_TICK) { "
                      "update_session(&ev->st); return; }", body)

    def test_enter_functions_refresh_only_their_own_screen(self) -> None:
        # an enter_X() ending in refresh_Y() of another screen - the
        # copy-paste kind of typo - would touch deleted widgets on entry
        ui = strip_comments(read("main/breath_ui.c"))
        for name in ("home", "settings", "edit", "volume", "session", "summary",
                     "stats"):
            body = function_body(ui, f"enter_{name}")
            for called in re.findall(r"refresh_(?!battery\b)(\w+)\(", body):
                self.assertEqual(called, name,
                                 f"enter_{name}() calls refresh_{called}()")


class WidgetOwnershipTest(unittest.TestCase):
    """Every screen's widget pointers belong to the functions that build and
    refresh that screen alone: enter_* deletes the previous screen, so one
    of its pointers read anywhere else is a use-after-free."""

    OWNERS = {
        "HOME": ({"s_cards", "s_subs", "s_stats"}, {"enter_home", "refresh_home"}),
        "SETTINGS": ({"s_set_cards", "s_set_subs", "s_set_pill"},
                     {"enter_settings", "refresh_settings"}),
        "EDIT": ({"s_edit_cards", "s_edit_subs", "s_edit_pill"},
                 {"enter_edit", "refresh_edit"}),
        "VOLUME": ({"s_vol_val", "s_vol_ind", "s_vol_pill"},
                   {"enter_volume", "refresh_volume"}),
        "SUMMARY": ({"s_sum_pill"}, {"enter_summary"}),
        "STATS": ({"s_stats_last", "s_stats_pill"}, {"enter_stats"}),
        "SESSION": ({"s_phase", "s_orb", "s_ring", "s_count", "s_cyc", "s_clock"},
                    {"enter_session", "update_session"}),
    }
    DEFINITION = re.compile(r"^(?:static\s+)?[\w \*]+\b(\w+)\s*\([^;]*?\)\s*\{", re.M)

    def test_widget_pointers_are_touched_only_by_their_own_screen(self) -> None:
        ui = strip_comments(read("main/breath_ui.c"))
        functions = {match.group(1): function_body(ui, match.group(1))
                     for match in self.DEFINITION.finditer(ui)}
        mapped = {pointer for pointers, _ in self.OWNERS.values()
                  for pointer in pointers}
        used = set()
        for screen, (pointers, owners) in self.OWNERS.items():
            for pointer in pointers:
                users = {name for name, body in functions.items()
                         if re.search(rf"\b{pointer}\b", body)}
                if users:
                    used.add(pointer)
                self.assertLessEqual(
                    users, owners,
                    f"{pointer} ({screen}) is used outside {sorted(owners)}: "
                    f"{sorted(users - owners)}")
        # a pointer that is declared but missing from the map, or mapped but
        # no longer used, would hollow the map out
        declared = set()
        for line in ui.splitlines():
            if line.startswith("static lv_obj_t "):
                declared |= set(re.findall(r"\*\s*(s_\w+)", line))
        self.assertEqual(declared - {"s_scr", "s_batt"}, mapped,
                         "a widget pointer was added or renamed: update OWNERS")
        self.assertEqual(used, mapped, "mapped pointers no longer used")


class StaticAssertTest(unittest.TestCase):
    def test_bsp_order_assert_stays(self) -> None:
        # breath_ui_poll dispatches with (bsp_btn_t)i into s_keys[2]: the
        # fixed BSP UP/DOWN order is load-bearing, so the _Static_assert
        # must stay - without it a bsp_button.h reorder would compile fine
        self.assertIn(
            "_Static_assert(BSP_BTN_UP == 0 && BSP_BTN_DOWN == 1",
            strip_comments(read("main/breath_ui.c")))


if __name__ == "__main__":
    unittest.main()
