#!/usr/bin/env python3
"""Static contracts for the almanac v1.2 phase-1 key-chain recovery wiring.

Pins how main/main.c and main/almanac_app.c route key events through
main/almanac_keys.h, so a refactor cannot silently drop the driver-report
timestamping, weaken the OK guard or the UP/DOWN index guard, drop the
activity bookkeeping, move the long-press poll out of the key task, or lose
the fixed BSP UP/DOWN order.

The poll lives in key_task: the same task feeds the events and polls the
recovery, on its queue timeout (ALMANAC_KEYS_POLL_MS) and only while the
queue is still empty after the LVGL lock is taken - the single-task shape
the C simulator models (see tests/test_almanac_keys.c). A poll in a
different task (e.g. the LVGL tick) could judge a still-held press while
its RELEASE is already dequeued but not yet fed, because the queue gate
cannot see the dequeued event.

Comments are stripped before any body is extracted or searched: a comment
that mentions a pinned token must never satisfy a pin (every body pin
below works on comment-stripped text).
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
    """The recovery judges on driver-report instants: the event's stamp must
    be the one esp_timer_get_time() reading that also consumed the wake
    guard - never a second, later time source (almanac_keys.h, Mechanics)."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = strip_comments(function_body(read("main/main.c"), "on_key"))

    def test_stamp_is_the_single_clock_reading(self) -> None:
        # exactly one esp_timer_get_time() reading per callback: a second
        # reading (now2) would let the stamp drift from the instant that
        # consumed the wake guard
        self.assertEqual(self.body.count("esp_timer_get_time("), 1)

    def test_guard_and_app_call_share_one_variable(self) -> None:
        clock = re.search(r"int64_t (\w+) = esp_timer_get_time\(\)", self.body)
        guard = re.search(
            r"key_guard_consume\(&s_key_guard, event == BSP_BTN_RELEASE, (\w+)\)",
            self.body)
        call = re.search(r"almanac_app_button_event\((\w+), (\w+), (\w+)\)",
                         self.body)
        self.assertIsNotNone(clock, "the stamp must come from esp_timer_get_time()")
        self.assertIsNotNone(guard, "key_guard_consume must take the stamped time")
        self.assertIsNotNone(call, "almanac_app_button_event must take the stamped time")
        self.assertEqual(clock.group(1), guard.group(1),
                         "the wake guard must consume the stamped time")
        self.assertEqual(clock.group(1), call.group(3),
                         "the app must receive the stamped time, not a second reading")

    def test_guard_still_precedes_readiness_check(self) -> None:
        self.assertLess(self.body.index("key_guard_consume("),
                        self.body.index("!s_input_ready"))


class ButtonEventSignatureTest(unittest.TestCase):
    """The stamped driver-report instant travels with the queued event:
    the declaration, the definition and the queue item all carry it."""

    def test_header_declares_when_us(self) -> None:
        self.assertIn(
            "void almanac_app_button_event(int button, int event, int64_t when_us);",
            read("main/almanac_app.h"))

    def test_definition_takes_three_parameters(self) -> None:
        src = strip_comments(read("main/almanac_app.c"))
        match = re.search(r"void almanac_app_button_event\(([^)]*)\)", src)
        self.assertIsNotNone(match, "almanac_app_button_event definition not found")
        params = [p.strip() for p in match.group(1).split(",") if p.strip()]
        self.assertEqual(len(params), 3,
                         "definition must take (button, event, when_us)")

    def test_queue_item_stamps_when_us(self) -> None:
        body = strip_comments(function_body(read("main/almanac_app.c"),
                                            "almanac_app_button_event"))
        self.assertIn(".when_us = when_us", flat(body))

    def test_key_task_forwards_the_queued_stamp(self) -> None:
        # re-reading the clock at handling time would measure the LVGL lock
        # wait instead of the driver-report instant (almanac_keys.h Mechanics)
        body = flat(strip_comments(function_body(read("main/almanac_app.c"),
                                                 "key_task")))
        self.assertIn("handle_key(key.button, key.event, key.when_us);", body)


class FeedRoutingTest(unittest.TestCase):
    """UP/DOWN events go through the recovery behind the OK guard and the
    index guard, exactly once, after the activity bookkeeping; OK is guarded
    out of it."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.src = strip_comments(read("main/almanac_app.c"))
        cls.body = function_body(cls.src, "handle_key")
        cls.flat_body = flat(cls.body)

    def test_feed_is_wired_exactly_once(self) -> None:
        # one feed site (UP/DOWN only): OK never reaches the recovery
        self.assertEqual(self.src.count("almanac_keys_feed("), 1)

    def test_opening_block_is_pinned(self) -> None:
        # every event - including PRESS and RELEASE - counts as activity,
        # clears a pending sleep and wakes the backlight before any routing:
        # dropping one of the three lines would stop dimming/deep sleep
        self.assertIn(
            "almanac_power_activity(&s_power); s_sleep_requested = false; "
            "bsp_display_backlight(ALMANAC_BACKLIGHT_ACTIVE); "
            "if (btn != BSP_BTN_OK) {",
            self.flat_body)

    def test_index_guard_sits_between_the_ok_guard_and_the_feed(self) -> None:
        # the driver only reports the three keys; this defensive guard must
        # sit inside the non-OK branch, before s_keys[] is indexed
        self.assertIn("if (btn < BSP_BTN_UP || btn > BSP_BTN_DOWN) return;",
                      self.flat_body)
        ok_guard = self.flat_body.index("if (btn != BSP_BTN_OK) {")
        index_guard = self.flat_body.index("if (btn < BSP_BTN_UP || btn > BSP_BTN_DOWN) return;")
        feed = self.flat_body.index("almanac_keys_feed(&s_keys[btn]")
        self.assertLess(ok_guard, index_guard)
        self.assertLess(index_guard, feed)

    def test_feed_is_the_renaming_free_call(self) -> None:
        self.assertIn("almanac_keys_feed(&s_keys[btn], event, when_us, &out)",
                      self.flat_body)


class DispatchLoopTest(unittest.TestCase):
    """The recovery's outputs are dispatched only through the pinned loop:
    of everything feed() returns, only a CLICK steps the view."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = flat(strip_comments(function_body(read("main/almanac_app.c"),
                                                     "handle_key")))

    def test_dispatch_loop_is_pinned_end_to_end(self) -> None:
        self.assertIn(
            "int n = almanac_keys_feed(&s_keys[btn], event, when_us, &out); "
            "for (int i = 0; i < n; i++) { if (out.ev[i] == BSP_BTN_CLICK) "
            "step_key(btn); } return; }",
            self.body)

    def test_handle_key_reads_no_clock(self) -> None:
        # feed() must receive the queued driver-report stamp; re-reading the
        # clock here would measure the LVGL lock wait, not the report instant
        self.assertEqual(self.body.count("esp_timer_get_time("), 0)


class StepKeyDeltaTest(unittest.TestCase):
    def test_delta_is_pinned_exactly_once(self) -> None:
        src = strip_comments(read("main/almanac_app.c"))
        statement = "const int delta = up ? -1 : 1;"
        self.assertEqual(src.count(statement), 1)
        body = flat(function_body(src, "step_key"))
        self.assertIn(statement, body)
        self.assertLess(body.index(statement), body.index("switch (s_app.screen)"))


class StepKeyCallCountTest(unittest.TestCase):
    """step_key must be called exactly where actions are derived: once per
    recovered CLICK in the dispatch loop and once per key in keys_poll."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.src = strip_comments(read("main/almanac_app.c"))

    def test_step_key_sites_match_dispatch_plus_poll(self) -> None:
        definition = self.src.count("static void step_key(")
        dispatch = self.src.count("step_key(btn);")
        poll = self.src.count("step_key(BSP_BTN_UP);") + self.src.count("step_key(BSP_BTN_DOWN);")
        total_calls = self.src.count("step_key(") - definition
        self.assertEqual(definition, 1, "step_key must be defined once")
        self.assertEqual(dispatch, 1, "the dispatch loop must hold one step_key call")
        self.assertEqual(poll, 2, "keys_poll must step both keys")
        self.assertEqual(total_calls, dispatch + poll)

    def test_poll_dispatches_only_clicks(self) -> None:
        # judge-both-then-dispatch, verbatim: both keys are judged on the
        # same poll instant first, and only then does the render-bearing
        # dispatch run (a step_key() call must not shift the second beat)
        body = flat(strip_comments(function_body(self.src, "keys_poll")))
        self.assertEqual(body, "almanac_keys_out_t out_up; almanac_keys_out_t "
            "out_down; const int n_up = almanac_keys_long_due(&s_keys[BSP_BTN_UP], "
            "esp_timer_get_time(), &out_up); const int n_down = "
            "almanac_keys_long_due(&s_keys[BSP_BTN_DOWN], esp_timer_get_time(), "
            "&out_down); for (int i = 0; i < n_up; i++) { if (out_up.ev[i] == "
            "BSP_BTN_CLICK) step_key(BSP_BTN_UP); } for (int i = 0; i < n_down; "
            "i++) { if (out_down.ev[i] == BSP_BTN_CLICK) step_key(BSP_BTN_DOWN); }")


class KeyTaskPollTest(unittest.TestCase):
    """The long-press recovery beat belongs to key_task: the receive waits
    ALMANAC_KEYS_POLL_MS; on timeout the lock is taken first and the poll
    only runs when the queue is still empty after that, so an event that
    arrived during the lock wait is received and fed on the next iteration
    (its RELEASE may end the press) instead of being skipped by the poll.
    A poll outside this task could judge a still-held press while its
    RELEASE is already dequeued but not yet fed."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.src = strip_comments(read("main/almanac_app.c"))
        cls.body = flat(function_body(cls.src, "key_task"))

    def test_receive_beat_is_pinned(self) -> None:
        # the 250 ms timeout is the poll beat; blocking forever would judge
        # a held chain press only when some unrelated event arrives
        self.assertIn(
            "xQueueReceive(s_key_queue, &key, pdMS_TO_TICKS(ALMANAC_KEYS_POLL_MS)) == pdTRUE",
            self.body)

    def test_timeout_takes_the_lock_then_polls_only_an_empty_queue(self) -> None:
        lock = "if (!bsp_lvgl_lock(300)) continue;"
        poll = "if (uxQueueMessagesWaiting(s_key_queue) == 0) keys_poll();"
        self.assertIn(lock, self.body)
        self.assertIn(poll, self.body)
        receive = self.body.index("xQueueReceive(s_key_queue, &key")
        self.assertLess(receive, self.body.index(lock))
        self.assertLess(self.body.index(lock), self.body.index(poll))

    def test_key_task_body_is_pinned_verbatim(self) -> None:
        # every ordering rule in this class is subsumed by this exact body:
        # any edit to the receive/lock/gate/poll/unlock sequence has to
        # touch this pin (and justify itself) rather than slip through a
        # weaker check
        self.assertEqual(self.body, (
            "(void)arg; almanac_key_t key; for (;;) { const bool have_key = "
            "xQueueReceive(s_key_queue, &key, pdMS_TO_TICKS(ALMANAC_KEYS_POLL_MS)) "
            "== pdTRUE; if (have_key) { if (!bsp_lvgl_lock(300)) { ESP_LOGW(TAG, "
            "\"lvgl lock timeout, key dropped b=%d e=%d\", key.button, key.event); "
            "continue; } handle_key(key.button, key.event, key.when_us); "
            "bsp_lvgl_unlock(); continue; } if (!bsp_lvgl_lock(300)) continue; "
            "if (uxQueueMessagesWaiting(s_key_queue) == 0) keys_poll(); "
            "bsp_lvgl_unlock(); }"))

    def test_poll_beat_define_is_pinned(self) -> None:
        # the beat's value lives outside key_task (the body only sees the
        # macro name): a slower beat would judge held chain presses late
        self.assertEqual(strip_comments(read("main/almanac_app.c")).count(
            "#define ALMANAC_KEYS_POLL_MS 250u"), 1)

    def test_poll_is_called_once_from_key_task(self) -> None:
        self.assertEqual(self.src.count("keys_poll();"), 1)
        self.assertIn("keys_poll();", self.body)

    def test_tick_has_no_poll(self) -> None:
        # the LVGL tick cannot see a dequeued-but-unfed event: moving the
        # poll there reintroduces the dropped-step race this shape fixes
        body = flat(strip_comments(function_body(self.src, "tick")))
        self.assertNotIn("keys_poll(", body)

    def test_poll_judges_each_key_exactly_once(self) -> None:
        body = strip_comments(function_body(self.src, "keys_poll"))
        self.assertEqual(body.count("almanac_keys_long_due("), 2)
        self.assertEqual(body.count("esp_timer_get_time("), 2)


class OkPathTest(unittest.TestCase):
    """OK keeps its direct CLICK/LONG path: each helper is called exactly
    once, in this order, behind the recovery block - never inside its
    dispatch loop."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.src = strip_comments(read("main/almanac_app.c"))
        cls.body = flat(function_body(cls.src, "handle_key"))

    def test_ok_helpers_are_called_exactly_once_each(self) -> None:
        self.assertEqual(self.src.count("static void ok_click(void)"), 1)
        self.assertEqual(self.src.count("static void ok_long(void)"), 1)
        self.assertEqual(self.src.count("ok_click();"), 1)
        self.assertEqual(self.src.count("ok_long();"), 1)

    def test_ok_tail_is_pinned_in_order(self) -> None:
        self.assertIn(
            "if (event == BSP_BTN_CLICK) ok_click(); "
            "if (event == BSP_BTN_LONG) ok_long();",
            self.body)

    def test_ok_calls_sit_outside_the_dispatch_loop(self) -> None:
        loop_end = self.body.index("step_key(btn); } return; }")
        self.assertLess(loop_end, self.body.index("ok_click();"))
        self.assertLess(loop_end, self.body.index("ok_long();"))


class StaticAssertTest(unittest.TestCase):
    def test_bsp_order_assert_stays(self) -> None:
        # handle_key and keys_poll dispatch into s_keys[2]: the fixed BSP
        # UP/DOWN order is load-bearing, so the _Static_assert must stay -
        # without it a bsp_button.h reorder would compile fine
        self.assertIn(
            "_Static_assert(BSP_BTN_UP == 0 && BSP_BTN_DOWN == 1",
            strip_comments(read("main/almanac_app.c")))


if __name__ == "__main__":
    unittest.main()
