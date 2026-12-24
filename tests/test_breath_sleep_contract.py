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
    # String literals are kept as they are (a "//" inside a string is not a
    # comment), comments are replaced by one space so offsets stay usable.
    token = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*.*?\*/', re.S)

    def keep(match: "re.Match[str]") -> str:
        return " " if match.group(0)[:2] in ("//", "/*") else match.group(0)

    return token.sub(keep, text)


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

    def test_refusal_paths_return_before_any_prepare(self) -> None:
        # Both refusals must leave the function: a dropped "return" walks
        # into the sleep flow with a key held or a session still running.
        key_if = "if (mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN) {"
        audio_if = "if (breath_audio_session_active()) {"
        handover = self.body.index("bsp_button_prepare_deep_sleep(")
        i_key = self.body.index(key_if)
        i_audio = self.body.index(audio_if)
        self.assertLess(i_key, i_audio)
        self.assertLess(i_audio, handover)
        self.assertRegex(self.body[i_key:i_audio],
                         r'snprintf\(why, sizeof\(why\), "key held \(%d mV\)", mv\);\s*'
                         r'log_sleep_refusal\(why\);\s*return;')
        self.assertRegex(self.body[i_audio:handover],
                         r'log_sleep_refusal\("audio session active"\);\s*return;')

    def test_refusal_log_is_rate_limited(self) -> None:
        # a refused sleep is re-reported by the next 1 Hz tick; without the
        # limit the log would grow one line per second
        body = strip_comments(function_body(read("main/main.c"), "log_sleep_refusal"))
        self.assertIn("now - last_refuse_us >= 10LL * 1000 * 1000", body)

    def test_timer_stop_is_guarded(self) -> None:
        # esp_timer_stop asserts on a NULL handle; the tick may never have
        # started when its creation failed
        self.assertLess(self.body.index("if (s_sec_timer)"),
                        self.body.index("esp_timer_stop(s_sec_timer)"))

    def test_restart_is_declared(self) -> None:
        self.assertIn('#include "esp_system.h"', read("main/main.c"))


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

    def test_codec_calls_stay_inside_the_session_paths(self) -> None:
        # Deep sleep relies on this: between sessions the worker blocks on
        # its job queue, so no bsp_audio call can be in flight when the
        # codec goes down. Every such call must live in the session path
        # (run_session and the two note helpers only it calls) or in the
        # one-time init. A call anywhere else would break that guarantee.
        owners = ("play_tri_note", "play_gap", "run_session", "breath_audio_init")
        source = strip_comments(self.source)
        for name in owners:
            body = function_body(source, name)
            self.assertEqual(source.count(body), 1, f"body of {name} is not unique")
            source = source.replace(body, "")
        self.assertNotIn("bsp_audio_", source)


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

    def test_sleep_due_reads_and_clears(self) -> None:
        body = strip_comments(function_body(self.ui, "breath_ui_sleep_due"))
        self.assertIn("if (!s_idle.sleep_due) return false;", body)
        self.assertLess(body.index("s_idle.sleep_due = false;"),
                        body.index("return true;"))

    def test_wake_resets_idle_and_rebrightens_in_order(self) -> None:
        # Any key restarts the idle stretch and brings a lowered backlight
        # back to 100%; the lowered flag is sampled before the reset.
        body = strip_comments(function_body(self.ui, "wake"))
        statements = [
            "bool low = s_backlight_low;",
            "breath_idle_reset(&s_idle);",
            "s_dim_pct = dim_target();",
            "if (low) bsp_display_backlight(100);",
            "s_backlight_low = false;",
        ]
        positions = [body.index(s) for s in statements]
        self.assertEqual(positions, sorted(positions))

    def test_session_entry_sets_the_glow_rules(self) -> None:
        body = strip_comments(function_body(self.ui, "enter_session"))
        for token in (
            "s_scr_id = SCR_SESSION;",
            "bsp_display_backlight(100);",
            "s_backlight_low = false;",
            "breath_idle_session(&s_idle, true);",
            "s_dim_pct = dim_target();",
        ):
            self.assertIn(token, body)

    def test_done_backlight_follows_each_glow_level(self) -> None:
        body = strip_comments(function_body(self.ui, "breath_ui_handle_audio"))
        self.assertEqual(body.count("bsp_display_backlight("), 3)
        # an aborted session (0 ms, nothing heard) is treated as bright
        self.assertIn("const uint8_t glow = (s_sum_ms == 0u) ? 0u : s_save.glow;", body)
        i_dark = body.index("if (glow == 2u) {")
        i_night = body.index("else if (glow == 1u) {")
        i_bright = body.index("else {", i_night)
        i_end = body.index("s_dim_pct = dim_target();", i_bright)
        self.assertLess(i_dark, i_night)
        self.assertLess(i_night, i_bright)
        # screen-off: stay dark, short sleep, the flag says "lowered"
        self.assertIn("bsp_display_backlight(0);", body[i_dark:i_night])
        self.assertIn("breath_idle_dark_rest(&s_idle);", body[i_dark:i_night])
        self.assertIn("s_backlight_low = true;", body[i_dark:i_night])
        # night glow: rest at 12%
        self.assertIn("bsp_display_backlight(GLOW_PCT[1]);", body[i_night:i_bright])
        self.assertIn("s_backlight_low = true;", body[i_night:i_bright])
        # bright: full brightness, as v1.4
        self.assertIn("bsp_display_backlight(100);", body[i_bright:i_end])
        self.assertIn("s_backlight_low = false;", body[i_bright:i_end])

    def test_dark_rest_has_one_site_inside_the_screen_off_branch(self) -> None:
        # The 2-minute sleep limit belongs to the screen-off ending alone: a
        # second, unconditional breath_idle_dark_rest (say right after the
        # session is closed) would hand every ending the short limit and, by
        # presetting dimmed, keep a bright summary at 100% until then.
        self.assertEqual(self.ui.count("breath_idle_dark_rest("), 1)
        body = function_body(self.ui, "breath_ui_handle_audio")
        i_dark = body.index("if (glow == 2u) {")
        i_night = body.index("else if (glow == 1u) {")
        self.assertIn("breath_idle_dark_rest(&s_idle);", body[i_dark:i_night])
        # The session flag flips in exactly two places, on at session entry
        # and off at EV_DONE: an extra flip would re-arm "never sleep" after
        # the end, or clear it while a session still runs.
        self.assertEqual(self.ui.count("breath_idle_session("), 2)
        self.assertIn("breath_idle_session(&s_idle, true);",
                      function_body(self.ui, "enter_session"))
        self.assertIn("breath_idle_session(&s_idle, false);", body)

    def test_done_judges_on_the_reported_elapsed_ms(self) -> None:
        # an aborted session stays bright because the engine reported
        # ~nothing, never because a constant forced it: s_sum_ms is stamped
        # once from the audio state, before the glow rules read it
        body = strip_comments(function_body(self.ui, "breath_ui_handle_audio"))
        self.assertEqual(body.count("s_sum_ms = ev->st.elapsed_ms;"), 1)
        self.assertLess(
            body.index("s_sum_ms = ev->st.elapsed_ms;"),
            body.index("const uint8_t glow = (s_sum_ms == 0u) ? 0u : s_save.glow;"))

    def test_dim_target_logic(self) -> None:
        target = strip_comments(function_body(self.ui, "dim_target"))
        self.assertIn(
            "if (s_scr_id == SCR_SESSION || s_scr_id == SCR_SUMMARY) {", target)
        # the summary of an aborted session ignores the glow level
        self.assertIn(
            "const bool aborted = (s_scr_id == SCR_SUMMARY && s_sum_ms == 0u);", target)
        self.assertIn("if (s_save.glow != 0u && !aborted) return GLOW_PCT[s_save.glow];",
                      target)
        self.assertIn("return s_scr_id == SCR_SESSION ? 100u : 30u;", target)
        self.assertTrue(target.rstrip().endswith("return 30u;"),
                        "screens other than session/summary dim to 30%")

    def test_boot_selection_is_bounded(self) -> None:
        # never-practised -> row 0; a corrupt last_mode -> row 0; SETUP (row
        # 7) can never be preselected
        body = strip_comments(function_body(self.ui, "breath_ui_init"))
        self.assertIn(
            "s_sel = (s_save.sessions != 0u && "
            "s_save.last_mode < BREATH_PATTERN_COUNT)", body)
        self.assertRegex(body, r"\? s_save\.last_mode : 0u;")

    def test_dim_helpers(self) -> None:
        apply_dim = strip_comments(function_body(self.ui, "apply_dim"))
        self.assertIn("if (s_dim_pct < 100u) {", apply_dim)
        self.assertIn("bsp_display_backlight(s_dim_pct);", apply_dim)
        self.assertIn("s_backlight_low = true;", apply_dim)
        on_second = strip_comments(function_body(self.ui, "breath_ui_on_second"))
        self.assertIn("refresh_battery();", on_second)
        self.assertRegex(on_second,
                         r"breath_idle_tick\(&s_idle, 1000u\) == BREATH_IDLE_DIM\)\s*apply_dim\(\);")
        create = strip_comments(function_body(self.ui, "screen_create"))
        self.assertIn("breath_idle_reset(&s_idle);", create)
        self.assertIn("s_dim_pct = 30;", create)


if __name__ == "__main__":
    unittest.main()
