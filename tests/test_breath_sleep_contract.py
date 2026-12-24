#!/usr/bin/env python3
"""Static contracts for the v1.5 deep-sleep entry wiring (phase 1).

Pins the fixed step order inside enter_deep_sleep(), the input-task sleep
check, the audio worker's session-active flag, and the breath_ui idle /
summary backlight rules, so a refactor cannot silently reorder the
deep-sleep sequence or revive the old dimming variables.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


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


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


class DeepSleepOrderTest(unittest.TestCase):
    """The deep-sleep sequence is order-critical (tuner: panics if the codec
    goes down while audio data is still in flight); pin every step."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.body = strip_comments(function_body(read("main/main.c"),
                                                "enter_deep_sleep"))

    STEPS = [
        "bsp_button_read_mv(",
        "breath_audio_session_active(",
        "esp_timer_stop(",
        "bsp_button_prepare_deep_sleep(",
        "esp_deep_sleep_enable_gpio_wakeup(",
        "bsp_battery_sleep()",
        "bsp_audio_sleep()",
        "bsp_audio_prepare_deep_sleep()",
        "bsp_i2c_prepare_deep_sleep()",
        "bsp_lvgl_lock(",
        "bsp_display_prepare_deep_sleep()",
        "esp_deep_sleep_start(",
    ]

    def test_steps_appear_once_in_order(self) -> None:
        last = -1
        for step in self.STEPS:
            count = self.body.count(step)
            self.assertEqual(count, 1, f"{step} appears {count} times")
            index = self.body.index(step)
            self.assertGreater(index, last, f"{step} is out of order")
            last = index

    def test_wakeup_arms_low_level_gpio(self) -> None:
        self.assertIn("1ULL << BSP_BTN_GPIO", self.body)
        self.assertIn("ESP_GPIO_WAKEUP_GPIO_LOW", self.body)

    def test_terminal_paths_restart(self) -> None:
        # handover failure, wakeup arm failure, LVGL lock timeout,
        # esp_deep_sleep_start returning
        self.assertGreaterEqual(self.body.count("esp_restart()"), 4)

    def test_refuses_while_key_held(self) -> None:
        # the voltage check guards the wake condition, same as the tuner
        self.assertLess(self.body.index("BSP_BTN_MV_RELEASED_MIN"),
                        self.body.index("bsp_button_prepare_deep_sleep("))


class InputTaskSleepCheckTest(unittest.TestCase):
    def test_sleep_due_checked_after_unlock(self) -> None:
        # the check must run with the LVGL lock released; enter_deep_sleep
        # takes the lock again itself before turning the panel off
        body = function_body(read("main/main.c"), "input_task")
        self.assertIn("breath_ui_sleep_due()", body)
        self.assertLess(body.index("bsp_lvgl_unlock()"),
                        body.index("breath_ui_sleep_due()"))


class AudioSessionActiveTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = read("main/breath_audio.c")
        cls.body = strip_comments(function_body(cls.source, "run_session"))

    def test_first_statement_sets_active(self) -> None:
        # sleep refusal reads this flag; it must be set before anything
        # in the session can block or write audio
        self.assertTrue(self.body.lstrip().startswith("s_active = true;"),
                        "run_session must set s_active as its first statement")

    def test_every_done_path_clears_active(self) -> None:
        # two EV_DONE posts: the set_format failure return and the normal
        # end; each must be followed immediately by s_active = false
        posts = self.body.count("post_event(BREATH_AUDIO_EV_DONE")
        self.assertEqual(posts, 2)
        cleared = re.findall(
            r"post_event\(BREATH_AUDIO_EV_DONE[^;]*;\s*s_active = false;",
            self.body)
        self.assertEqual(len(cleared), posts)

    def test_header_declares_session_active(self) -> None:
        self.assertIn("bool breath_audio_session_active(void);",
                      read("main/breath_audio.h"))


class BreathUiRulesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        # Comments are dropped first: a comment that mentions a function by
        # name would otherwise let function_body() start at the comment.
        cls.ui = strip_comments(read("main/breath_ui.c"))

    def test_enter_summary_does_not_own_the_backlight(self) -> None:
        # the caller sets it per glow setting after enter_summary returns
        body = function_body(self.ui, "enter_summary")
        self.assertNotIn("bsp_display_backlight(", strip_comments(body))

    def test_done_sets_glow_backlight_after_summary(self) -> None:
        body = function_body(self.ui, "breath_ui_handle_audio")
        enter = body.index("enter_summary();")
        session_off = body.index("breath_idle_session(&s_idle, false)")
        dark_rest = body.index("breath_idle_dark_rest(&s_idle)")
        # enter_summary resets the idle stretch, so the restart must come
        # after it, and dark rest only after the stretch was ended
        self.assertLess(enter, session_off)
        self.assertLess(session_off, dark_rest)

    def test_boot_selects_last_mode_before_home(self) -> None:
        body = function_body(self.ui, "breath_ui_init")
        self.assertLess(body.index("s_save.last_mode"),
                        body.index("enter_home()"))

    def test_no_legacy_dimming_state(self) -> None:
        self.assertNotIn("s_idle_ms", self.ui)
        self.assertNotIn("s_dimmed", self.ui)

    def test_sleep_due_is_public(self) -> None:
        self.assertIn("bool breath_ui_sleep_due(void);",
                      read("main/breath_ui.h"))

    def test_wake_restores_the_screen_dim_level(self) -> None:
        # A key in a night or screen-off session peeks at 100%; ten seconds
        # later the screen must settle back to the glow level (v1.4 rule),
        # so wake() takes the level from the screen, not a fixed 30%.
        body = strip_comments(function_body(self.ui, "wake"))
        self.assertIn("s_dim_pct = dim_target();", body)
        self.assertNotIn("s_dim_pct = 30", body)
        target = strip_comments(function_body(self.ui, "dim_target"))
        for token in ("SCR_SESSION", "SCR_SUMMARY", "GLOW_PCT[s_save.glow]"):
            self.assertIn(token, target)

    def test_summary_dim_level_follows_the_glow_setting(self) -> None:
        # After enter_summary() the handler derives the DIM level the same
        # way, so the summary page cannot drift from the session rule.
        body = strip_comments(function_body(self.ui, "breath_ui_handle_audio"))
        self.assertIn("s_dim_pct = dim_target();", body)


if __name__ == "__main__":
    unittest.main()
