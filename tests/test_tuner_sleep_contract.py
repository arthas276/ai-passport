#!/usr/bin/env python3
"""Static contracts for the v1.4 deep-sleep flow wired in main.c.

Matching runs on comment-stripped source and pins conditions and positions,
not just symbol presence: the input loop must poll every wakeup between the
LVGL lock/unlock and after the event dispatch, every terminal failure in
enter_deep_sleep must call esp_restart() inside its own branch, the
handover-race warning must not restart, the refused-sleep branch must return,
the refusal log must be rate-limited, the LVGL lock must be held to the end,
and the audio worker must be stopped before anything touches the codec (on
the device bsp_audio_sleep() deleted the codec device while the worker was
still inside bsp_audio_read(), and it read the freed object).
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def strip_comments(text: str) -> str:
    """Blank out // and /* */ comments, keeping newlines and positions.

    None of the pinned string literals in main.c contain '//' or '/*', so a
    plain lexical pass without string-literal tracking is safe here.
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


def body_of(source: str, name: str) -> str:
    """Comment-stripped, whitespace-collapsed body of a function."""
    return flat(function_body(strip_comments(source), name))


class TunerSleepContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.main = read("main/main.c")
        cls.sleep = body_of(cls.main, "enter_deep_sleep")
        cls.loop = body_of(cls.main, "input_task")

    def test_deep_sleep_steps_follow_the_fixed_order(self) -> None:
        # The v1.4 sequence (v14-design.md 2.5 and 2.14): key check, button
        # handover, GPIO wake source, audio-worker stop, peripheral suspend
        # in shared-I2C-safe order, then LVGL stop and the panel before
        # falling asleep.
        calls = [
            "bsp_button_read_mv()",
            "bsp_button_prepare_deep_sleep(",
            "esp_deep_sleep_enable_gpio_wakeup(",
            "tuner_audio_stop()",
            "bsp_battery_sleep()",
            "bsp_audio_sleep()",
            "bsp_audio_prepare_deep_sleep()",
            "bsp_i2c_prepare_deep_sleep()",
            "bsp_lvgl_lock(1000)",
            "bsp_display_prepare_deep_sleep()",
            "esp_deep_sleep_start()",
        ]
        positions = [self.sleep.index(call) for call in calls]
        self.assertEqual(positions, sorted(positions))

    def test_audio_worker_stops_before_any_peripheral_is_suspended(self) -> None:
        # The worker is the only task that moves audio data. On the device
        # bsp_audio_sleep() deleted the codec device while the worker was
        # still inside bsp_audio_read(); back in esp_codec_dev_read it read
        # the freed object (instruction access fault, a reboot every 10 idle
        # minutes). The stop is terminal on timeout and comes before the
        # battery suspend, so a restart finds every peripheral untouched.
        stop = self.sleep.index("tuner_audio_stop()")
        self.assertLess(
            self.sleep.index("esp_deep_sleep_enable_gpio_wakeup("), stop)
        for call in ("bsp_battery_sleep()", "bsp_audio_sleep()",
                     "bsp_audio_prepare_deep_sleep()",
                     "bsp_i2c_prepare_deep_sleep()"):
            self.assertLess(stop, self.sleep.index(call), call)
        match = re.search(
            r"err = tuner_audio_stop\(\); if \(err != ESP_OK\) \{[^{}]*\}",
            self.sleep)
        self.assertIsNotNone(match, "audio-worker stop failure branch missing")
        self.assertIn("esp_restart();", match.group(0))

    def test_gpio_wakeup_is_armed_low_on_the_button_pin(self) -> None:
        self.assertIn(
            "esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO, "
            "ESP_GPIO_WAKEUP_GPIO_LOW)",
            self.sleep,
        )

    def test_no_timer_wakeup_source(self) -> None:
        # Only the key may wake the device; no timer wakeup may be armed.
        self.assertNotIn("esp_sleep_enable_timer_wakeup",
                         strip_comments(self.main))

    def test_held_key_is_refused_before_the_button_handover(self) -> None:
        # The low-level wake condition would hold at once while a key is
        # down, so the voltage check must gate the (terminal) handover.
        self.assertIn("mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN", self.sleep)
        self.assertLess(
            self.sleep.index("mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN"),
            self.sleep.index("bsp_button_prepare_deep_sleep("),
        )

    def test_refused_sleep_branch_returns(self) -> None:
        # The refusal must branch out before the terminal handover below it.
        refuse = self.sleep.index("mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN")
        handover = self.sleep.index("bsp_button_prepare_deep_sleep(")
        self.assertIn("return;", self.sleep[refuse:handover])

    def test_refusal_log_is_rate_limited(self) -> None:
        # The refused sleep retries every poll (~100 ms), so the warning is
        # held down for 10 s via one esp_timer_get_time() timestamp.
        refuse = self.sleep.index("mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN")
        handover = self.sleep.index("bsp_button_prepare_deep_sleep(")
        branch = self.sleep[refuse:handover]
        self.assertIn("esp_timer_get_time()", branch)
        self.assertIn("10LL * 1000 * 1000", branch)

    def test_every_terminal_failure_restarts(self) -> None:
        # Five failures are terminal and must restart inside their own
        # branch: button handover, wake-source arm (the key is already
        # handed back, so the wake source is the only way out), the
        # audio-worker stop, the LVGL stop, and the esp_deep_sleep_start
        # return path.
        restarts = [m.start() for m in re.finditer(r"esp_restart\(\)",
                                                   self.sleep)]
        self.assertEqual(len(restarts), 5,
                         "enter_deep_sleep must keep exactly five "
                         "esp_restart() call sites")
        handover = self.sleep.index("bsp_button_prepare_deep_sleep(&level)")
        wake = self.sleep.index("esp_deep_sleep_enable_gpio_wakeup(")
        stop = self.sleep.index("tuner_audio_stop()")
        battery = self.sleep.index("bsp_battery_sleep()")
        panel = self.sleep.index("bsp_display_prepare_deep_sleep()")
        lock = self.sleep.index("if (!bsp_lvgl_lock(1000))")
        start = self.sleep.index("esp_deep_sleep_start()")
        self.assertTrue(any(handover < r < wake for r in restarts),
                        "button handover failure must restart")
        self.assertTrue(any(wake < r < stop for r in restarts),
                        "gpio wake arm failure must restart")
        self.assertTrue(any(stop < r < battery for r in restarts),
                        "audio worker stop failure must restart")
        self.assertTrue(any(lock < r < panel for r in restarts),
                        "LVGL stop failure must restart")
        self.assertTrue(any(r > start for r in restarts),
                        "an esp_deep_sleep_start return must restart")

    def test_handover_race_warning_does_not_restart(self) -> None:
        # level != 1 is the short handover race, not a failure: warn and go
        # on sleeping; the device just wakes right back if the key is down.
        match = re.search(r"if \(level != 1\) \{[^{}]*\}", self.sleep)
        self.assertIsNotNone(match, "level != 1 branch missing")
        self.assertNotIn("esp_restart", match.group(0))
        self.assertIn("key held at handover", match.group(0))

    def test_lvgl_lock_precedes_display_handover(self) -> None:
        self.assertLess(
            self.sleep.index("bsp_lvgl_lock(1000)"),
            self.sleep.index("bsp_display_prepare_deep_sleep()"),
        )

    def test_lvgl_lock_is_held_until_the_device_sleeps(self) -> None:
        # The lock taken before the panel is suspended keeps LVGL from
        # drawing to a panel that is being turned off; it is never released
        # on this path (wake-up is a reset).
        self.assertNotIn("bsp_lvgl_unlock", self.sleep)

    def test_input_loop_ticks_at_100_ms(self) -> None:
        self.assertIn("pdMS_TO_TICKS(100)", self.loop)

    def test_input_loop_logs_long_lvgl_waits(self) -> None:
        # The wait for the LVGL lock delays key handling on this task (device
        # round 3 measured 101 ms). The key recovery judges on the
        # driver-report times stamped at enqueue (tuner_keys.h), so the wait
        # no longer distorts key timing, but it still shows how late an
        # action can be: every wait is measured around the lock call and each
        # new maximum of 30 ms or more is logged once.
        self.assertRegex(
            self.loop,
            r"int64_t lock_from = esp_timer_get_time\(\); "
            r"if \(bsp_lvgl_lock\(500\)\) \{ "
            r"log_lvgl_wait\(esp_timer_get_time\(\) - lock_from\);")

    def test_input_loop_polls_every_wakeup_and_sleeps_when_due(self) -> None:
        # Every wakeup (event or timeout) polls under the LVGL lock, and the
        # sleep decision runs afterwards with the lock released.
        lock = self.loop.index("bsp_lvgl_lock(500)")
        poll = self.loop.index("tuner_ui_poll(key_pending)")
        unlock = self.loop.index("bsp_lvgl_unlock()")
        self.assertLess(lock, poll)
        self.assertLess(poll, unlock)
        # The poll sits right after the event-dispatch if-block closes: it
        # must run on every loop iteration, not only when an event arrived,
        # and never outside the LVGL lock. Its keys_pending argument comes
        # from peeking the queue first: a key event already queued was
        # reported before this poll ran, so tuner_ui_poll must skip the
        # long-press recovery for this beat and let that event (possibly the
        # RELEASE ending the press) be fed on the next iteration - judging
        # the press on the poll instant would preempt it and widen the
        # type-swap band by the release's processing delay.
        self.assertIn(
            "} app_event_t next; bool key_pending = "
            "xQueuePeek(s_key_q, &next, 0) == pdTRUE && next.is_key; "
            "tuner_ui_poll(key_pending); bsp_lvgl_unlock();", self.loop)
        self.assertIn(
            "bool key_pending = xQueuePeek(s_key_q, &next, 0) == pdTRUE "
            "&& next.is_key;", self.loop)
        self.assertLess(
            self.loop.index("xQueuePeek(s_key_q, &next, 0)"),
            self.loop.index("tuner_ui_poll(key_pending);"))
        self.assertIn("if (tuner_ui_sleep_due())", self.loop)
        self.assertIn("enter_deep_sleep()", self.loop)
        self.assertLess(unlock, self.loop.index("if (tuner_ui_sleep_due())"))


if __name__ == "__main__":
    unittest.main()
