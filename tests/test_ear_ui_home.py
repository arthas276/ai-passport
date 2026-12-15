#!/usr/bin/env python3
"""HOME mode-card contract and key UI statements for EAR BUDDY (v2.2).

Parses main/ear_ui.c, main/ear_audio.c, main/ear_game.h and main/main.c and
freezes the design v2.2 s5 integration rules plus the review round-2/3 pins:

1. MODE_NAMES has exactly one entry per ear_home_t constant (counted from
   the enum, never a hard-coded card count).
2. The OK dispatch (the `switch ((ear_home_t)s_mode_card)` body only - not
   the whole file, where mode_levels() has look-alike cases) names every
   EAR_HOME_* card.
3. The mode-card carousel wraps with EAR_HOME_COUNT, not a numeric literal.
4. Every function that deletes a screen calls ear_fx_stop() before its
   first lv_obj_delete (comments stripped before comparing, so a stop
   surviving only in a comment fails), and lv_obj_delete(h_scr) exists
   exactly once. The convention is a direct ear_fx_stop() call in the same
   function - a stop inside a helper called from enter_home() would fail.
5. Pinned key statements: solo-only accuracy counter, reset levels, the
   mode_level_slot() read/write-back pair, the review listen level, the
   10-combo gold sparkle, MODE_ACCENT order, the boot state-line format,
   the wrong-answer path queueing only the teach job, and the solo
   quiz/review headers formatting through ear_stats_quiz_hdr /
   ear_stats_review_hdr (v2.0 stray-zero "%s%u" regression).
6. Timing pins (review round 3, ported from the reviewer's pins.py): the
   quiz advances only on the PLAY_DONE of the awaited source (grading cue
   when correct, teach replay when wrong); every entry/exit path truncates
   playback before moving on; the worker posts exactly one PLAY_DONE per
   job with the right source and aborts in-flight playback before dropping
   the backlog.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]

# Control-flow keywords that must never be taken for a function definition.
_CONTROL = {"if", "for", "while", "switch", "return", "else"}


def strip_comments(src: str) -> str:
    """Remove /* */ and // comments so decoys in comments cannot pass."""
    src = re.sub(r"/\*.*?\*/", " ", src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


def home_cards() -> list[str]:
    """EAR_HOME_* constants of ear_home_t, in declaration order."""
    src = (ROOT / "main" / "ear_game.h").read_text(encoding="utf-8")
    match = re.search(r"typedef\s+enum\s*\{(.*?)\}\s*ear_home_t\s*;", src, re.S)
    if not match:
        raise AssertionError("ear_home_t enum not found in ear_game.h")
    names = [n for n in re.findall(r"\b(EAR_HOME_[A-Z0-9_]+)\b", match.group(1))
             if n != "EAR_HOME_COUNT"]
    if not names:
        raise AssertionError("no EAR_HOME_* constants inside ear_home_t")
    return names


def designated_names(ui_src: str, table: str) -> list[str]:
    """Designated-initializer names of a [EAR_HOME_COUNT] table, in order."""
    match = re.search(
        rf"{table}\s*\[\s*EAR_HOME_COUNT\s*\]\s*=\s*\{{(.*?)\}}\s*;",
        ui_src, re.S)
    if not match:
        raise AssertionError(f"{table}[EAR_HOME_COUNT] not found in ear_ui.c")
    return re.findall(r"\[\s*(EAR_HOME_[A-Z0-9_]+)\s*\]", match.group(1))


def mode_names_entries(ui_src: str) -> list[str]:
    """String literals of the MODE_NAMES table (declared [EAR_HOME_COUNT])."""
    match = re.search(
        r"MODE_NAMES\s*\[\s*EAR_HOME_COUNT\s*\]\s*=\s*\{(.*?)\}\s*;",
        ui_src, re.S)
    if not match:
        raise AssertionError(
            "MODE_NAMES[EAR_HOME_COUNT] table not found in ear_ui.c")
    return re.findall(r'"((?:[^"\\]|\\.)*)"', match.group(1))


def ok_dispatch_body(ui_src: str) -> str:
    """Brace-matched body of the HOME OK-dispatch switch."""
    match = re.search(r"switch\s*\(\(ear_home_t\)s_mode_card\)\s*\{", ui_src)
    if not match:
        raise AssertionError(
            "OK dispatch switch ((ear_home_t)s_mode_card) not found")
    start = match.end() - 1
    depth = 0
    for i in range(start, len(ui_src)):
        if ui_src[i] == "{":
            depth += 1
        elif ui_src[i] == "}":
            depth -= 1
            if depth == 0:
                return ui_src[start + 1:i]
    raise AssertionError("OK dispatch switch is never closed")


def function_bodies(ui_src: str) -> dict[str, str]:
    """Body of every function definition in the file, brace-matched."""
    bodies: dict[str, str] = {}
    pattern = re.compile(
        r"(?:^|[^\w])[ \t]*((?:static[ \t]+)?[A-Za-z_][\w \t\*]*?)"
        r"[ \t\*]([A-Za-z_]\w*)[ \t]*\(([^;{()]*)\)[ \t]*\{")
    for match in pattern.finditer(ui_src):
        decl, name = match.group(1), match.group(2)
        if name in _CONTROL or re.search(
                r"\b(?:if|for|while|switch|return|else)\b", decl):
            continue
        start = match.end() - 1
        depth = 0
        for i in range(start, len(ui_src)):
            if ui_src[i] == "{":
                depth += 1
            elif ui_src[i] == "}":
                depth -= 1
                if depth == 0:
                    bodies[name] = ui_src[start + 1:i]
                    break
    if not bodies:
        raise AssertionError("no function definitions found in ear_ui.c")
    return bodies


def first_statement(body: str) -> str:
    """First non-empty statement of a function body (text up to the first ;)."""
    return body.strip().split(";", 1)[0].strip() + ";"


class HomeEnumContract(unittest.TestCase):
    def setUp(self) -> None:
        self.ui_src = strip_comments(
            (ROOT / "main" / "ear_ui.c").read_text(encoding="utf-8"))
        self.bodies = function_bodies(self.ui_src)
        self.cards = home_cards()

    def body(self, name: str) -> str:
        self.assertIn(name, self.bodies, f"function {name}() disappeared")
        return self.bodies[name]

    # ---- rules 1-3: the HOME card is enum-driven ----

    def test_mode_names_entry_count_matches_ear_home_count(self) -> None:
        entries = mode_names_entries(self.ui_src)
        self.assertEqual(
            len(entries), len(self.cards),
            f"MODE_NAMES has {len(entries)} entries but ear_home_t defines "
            f"{len(self.cards)} cards: {entries}")

    def test_every_home_card_appears_in_the_ok_dispatch(self) -> None:
        dispatch = ok_dispatch_body(self.ui_src)
        missing = [c for c in self.cards
                   if not re.search(rf"\bcase\s+{c}\s*:", dispatch)]
        self.assertEqual(
            missing, [],
            "home cards with no 'case <CARD>:' in the OK dispatch switch")

    def test_carousel_wraps_with_ear_home_count(self) -> None:
        self.assertGreaterEqual(
            self.ui_src.count("% EAR_HOME_COUNT"), 2,
            "mode-card carousel must wrap with EAR_HOME_COUNT (up and down)")
        offenders = [line.strip() for line in self.ui_src.splitlines()
                     if "s_mode_card" in line and re.search(r"%\s*\d+", line)]
        self.assertEqual(
            offenders, [],
            "s_mode_card wrap must not use a numeric literal")

    # ---- rule 4: FX lifetime ----

    def test_every_screen_delete_stops_fx_first(self) -> None:
        offenders = []
        h_scr_deletes = 0
        for name, body in self.bodies.items():
            h_scr_deletes += body.count("lv_obj_delete(h_scr)")
            first_delete = body.find("lv_obj_delete")
            if first_delete == -1:
                continue   # no screen objects deleted here
            stop = body.find("ear_fx_stop()")
            if stop == -1 or stop > first_delete:
                offenders.append(name)
        self.assertEqual(
            offenders, [],
            "functions deleting a screen must call ear_fx_stop() before "
            "the first lv_obj_delete (direct call, not via a helper)")
        self.assertEqual(
            h_scr_deletes, 1,
            "lv_obj_delete(h_scr) must exist exactly once in ear_ui.c "
            "(HOME is the only screen deleted while FX pets may be armed)")

    # ---- rule 5: pinned statements (review round 2) ----

    def test_accuracy_counter_is_solo_only_first_statement(self) -> None:
        body = self.body("grade_answer")
        self.assertRegex(
            body,
            r"if \(!s_vs && !s_review\) \{\s*s_save\.acc\[s_sess\.mode\]\[0\]\+\+;",
            "the accuracy counter must be the first statement of the "
            "!s_vs && !s_review guard (solo answers only)")

    def test_reset_clears_the_listen_mode_levels(self) -> None:
        self.assertIn(
            "s_save.sclvl = s_save.cdlvl = 1;", self.body("reset_key"),
            "reset must put the SCALE / CADENCE levels back to 1")

    def test_quiz_level_reads_the_mode_save_slot(self) -> None:
        body = self.body("enter_quiz")
        self.assertIn("mode_level_slot(mode)", body,
                      "enter_quiz must read the level via mode_level_slot()")
        self.assertIn("if (slot) lvl = *slot;", body,
                      "enter_quiz must take the level from the save slot")

    def test_result_writes_back_through_the_same_slot(self) -> None:
        body = self.body("enter_result")
        self.assertIn("mode_level_slot(s_sess.mode)", body,
                      "enter_result must adjust the mode's own slot")
        self.assertIn("if (changed && slot) *slot = new_lvl;", body,
                      "enter_result must write the new level back through "
                      "the same pointer")

    def test_review_listens_at_level_two(self) -> None:
        self.assertIn(
            "s_review ? 2u : s_sess.level", self.body("quiz_play_question"),
            "review must play listen questions at level 2 (4-option geometry)")

    def test_ten_combo_sparkle_is_gold(self) -> None:
        body = self.body("grade_answer")
        self.assertEqual(
            body.count("bonus == 2 ? C_GOLD : C_OK"), 2,
            "both answer sparkles must use gold only on the 10-combo "
            "(bonus == 2), the 5-combo stays green")

    def test_mode_accent_table_matches_the_card_order(self) -> None:
        accents = designated_names(self.ui_src, "MODE_ACCENT")
        names = designated_names(self.ui_src, "MODE_NAMES")
        self.assertEqual(len(accents), len(self.cards),
                         "MODE_ACCENT must have one entry per card")
        self.assertEqual(accents, self.cards,
                         "MODE_ACCENT order must follow ear_home_t")
        self.assertEqual(names, self.cards,
                         "MODE_NAMES order must follow ear_home_t")

    def test_state_line_format_is_stable(self) -> None:
        self.assertIn(
            "xp=%lu ilvl=%u clvl=%u scl=%u cdl=%u miss=%lu",
            self.body("ear_ui_state_line"),
            "the boot state-line format is parsed by device-test tooling")

    def test_solo_headers_come_from_the_pure_formatters(self) -> None:
        """The quiz/review headers must not re-inline the old format.

        The v2.0 format strings ("Q %u/%u LV%u%s%u") printed a stray 0
        whenever the combo was short (Q 3/10 LV20 / R 1/10 MISS 90), so the
        solo headers must go through ear_stats_quiz_hdr /
        ear_stats_review_hdr, and neither body may keep a conditional
        "<prefix><number>" pattern. Scope is the two function bodies only -
        the duet note splicing elsewhere in ear_ui.c legitimately uses
        "%s%u" for names like C#4. Comments are stripped before matching.
        """
        quiz = self.body("quiz_refresh_hdr")
        review = self.body("review_refresh_hdr")
        self.assertIn(
            "ear_stats_quiz_hdr(", quiz,
            "the solo quiz header must format through ear_stats_quiz_hdr()")
        self.assertIn(
            "ear_stats_review_hdr(", review,
            "the review header must format through ear_stats_review_hdr()")
        for name, body in (("quiz_refresh_hdr", quiz),
                           ("review_refresh_hdr", review)):
            self.assertNotIn(
                "%s%u", body,
                f"{name}() must not re-inline a conditional "
                "\"prefix + number\" header format (v2.0 stray-zero bug)")

    def test_wrong_answer_queues_only_the_teach_job(self) -> None:
        body = self.body("grade_answer")
        self.assertIn("ear_audio_play_teach(", body,
                      "a wrong answer must queue the single teach job "
                      "(cue + pause + replay)")
        self.assertIn("s_review ? 2u : s_sess.level", body,
                      "the teach replay must follow quiz_play_question's "
                      "review level override")
        self.assertNotIn(
            "ear_audio_play_cue(1)", body,
            "the wrong-answer cue must live inside the teach job, not be "
            "queued separately (its PLAY_DONE used to advance the quiz "
            "mid-replay)")
        self.assertIn(
            "s_advancing = correct ? EAR_AUDIO_DONE_CUE : "
            "EAR_AUDIO_DONE_TEACH;", body,
            "grading must wait for the cue after a correct answer and for "
            "the teach replay after a wrong one")

    # ---- boot log ----

    def test_boot_line_keeps_the_ready_prefix_in_main_c(self) -> None:
        main_src = (ROOT / "main" / "main.c").read_text(encoding="utf-8")
        self.assertIn(
            '"EAR BUDDY ready (', main_src,
            "boot log must keep the EAR BUDDY ready prefix (device-test "
            "tooling greps for it)")

    # ---- STATS page 2 footnote ----

    def test_stats_footnote_is_filled_before_it_is_shown(self) -> None:
        # A fresh LVGL label reads "Text": the ACCURACY footnote must get its
        # text before the HIDDEN flag is cleared (the 2026-12-15 device test
        # saw the placeholder on the page).
        body = function_bodies(self.ui_src)["stats_refresh"]
        fill = body.find('lbl(st_note, "SOLO QUIZZES ONLY"')
        show = body.find("lv_obj_clear_flag(st_note")
        self.assertGreaterEqual(fill, 0, "stats_refresh never fills the footnote")
        self.assertGreaterEqual(show, 0, "stats_refresh never shows the footnote")
        self.assertLess(fill, show, "the footnote is unhidden before its text is set")
        # And no other label is unhidden or loaded without ever getting text:
        # every lv_label_create result in enter_stats is passed to lbl() or
        # hint_pill_set() somewhere in the file.
        for name in ("st_title", "st_rows", "st_note"):
            self.assertRegex(
                self.ui_src, rf"lbl\(\s*{name}\s*,",
                f"{name} is never given text")

    def test_chord_mixer_clamps_to_the_voice_array(self) -> None:
        # play_together starts one synth voice per chord tone. The voice array
        # is sized by EAR_TONE_MAX_VOICES and count is clamped to it: a 4-tone
        # seventh chord against a 3-voice array wrote past it onto the saved
        # return address (device crash 2026-12-15).
        audio_src = strip_comments(
            (ROOT / "main" / "ear_audio.c").read_text(encoding="utf-8"))
        body = function_bodies(audio_src)["play_together"]
        self.assertRegex(
            body, r"ear_tone_voice_t\s+vo\s*\[\s*EAR_TONE_MAX_VOICES\s*\]")
        clamp = body.find("if (count > EAR_TONE_MAX_VOICES)")
        first_use = body.find("ear_tone_start(")
        self.assertGreaterEqual(clamp, 0, "play_together does not clamp count")
        self.assertLess(clamp, first_use, "count is used before the clamp")


class QuizTimingPins(unittest.TestCase):
    """Answer/advance timing pins, on both sides of the audio job queue.

    UI side: the quiz waits for the PLAY_DONE of the source it queued
    (grading cue when correct, teach replay when wrong) and ignores every
    other source; leaving the quiz or grading an answer truncates whatever
    still plays. Worker side: every job posts exactly one PLAY_DONE carrying
    its own source, the teach job is cue + pause + replay with one format
    switch, and ear_audio_stop_all() aborts the in-flight playback before
    dropping the backlog. Comments are stripped before matching, so pins
    surviving only in comments fail.
    """

    def setUp(self) -> None:
        ui_src = (ROOT / "main" / "ear_ui.c").read_text(encoding="utf-8")
        au_src = (ROOT / "main" / "ear_audio.c").read_text(encoding="utf-8")
        self.au_src = strip_comments(au_src)
        self.ui_bodies = function_bodies(strip_comments(ui_src))
        self.au_bodies = function_bodies(self.au_src)

    def ui_body(self, name: str) -> str:
        self.assertIn(name, self.ui_bodies, f"function {name}() disappeared")
        return self.ui_bodies[name]

    def au_body(self, name: str) -> str:
        self.assertIn(name, self.au_bodies, f"function {name}() disappeared")
        return self.au_bodies[name]

    # ---- UI: the quiz advances only on the awaited source ----

    def test_quiz_audio_advances_only_on_the_awaited_source(self) -> None:
        body = self.ui_body("quiz_audio")
        self.assertRegex(
            body,
            r"if \(ev->pct != s_advancing\) return;\s*"
            r"s_advancing = ADV_NONE;\s*quiz_advance\(\);",
            "the PLAY_DONE handler must compare the source first, then clear "
            "the wait, then advance - in this order")
        self.assertEqual(
            body.count("quiz_advance();"), 1,
            "quiz_audio must advance exactly once (no fallback advance)")

    def test_quiz_key_stops_playback_once_before_entering_home(self) -> None:
        body = self.ui_body("quiz_key")
        stop = body.find("ear_audio_stop_all();")
        self.assertEqual(
            body.count("ear_audio_stop_all();"), 1,
            "leaving the quiz must abort playback exactly once")
        self.assertGreaterEqual(
            stop, 0, "leaving the quiz must abort playback")
        self.assertLess(
            stop, body.find("enter_home();"),
            "stop_all() must come before enter_home() so the HOME screen "
            "never inherits quiz playback")

    def test_grade_answer_truncates_playback_before_everything(self) -> None:
        body = self.ui_body("grade_answer")
        self.assertEqual(
            first_statement(body), "ear_audio_stop_all();",
            "grading must first truncate the question / replay still "
            "sounding, before any state or playback work")
        sends = [m.start() for m in re.finditer(r"ear_audio_play_\w+\(", body)]
        self.assertEqual(
            len(sends), 3,
            "grading must queue only the grading cue and (when wrong) the "
            "teach job - never a question playback")
        self.assertEqual(
            body.count("ear_audio_play_cue("), 2,
            "exactly the two correct-path cues (gold fanfare / plain cue)")
        self.assertEqual(
            body.count("ear_audio_play_teach("), 1,
            "a wrong answer must queue exactly one teach job")
        self.assertNotIn(
            "quiz_play_question(", body,
            "the replay must live inside the teach job - grading must not "
            "queue a second question")
        stop = body.find("ear_audio_stop_all();")
        self.assertGreaterEqual(
            stop, 0, "grading must truncate playback")
        for pos in sends:
            self.assertLess(
                stop, pos,
                "stop_all() must precede every playback request, or it "
                "would kill the job the quiz is about to wait for")

    def test_teach_job_replays_the_answered_question(self) -> None:
        body = self.ui_body("grade_answer")
        self.assertIn(
            "ear_audio_play_teach(s_q.root, s_q.answer, s_q.dir, s_q.inv,",
            body,
            "the teach replay must reuse the answered question's root/kind/"
            "dir/inv verbatim")
        self.assertRegex(
            body,
            r"ear_audio_play_teach\([^;]*s_review \? 2u : s_sess\.level\);",
            "the teach level must follow quiz_play_question's review "
            "override (review replays at L2 geometry)")

    def test_quiz_load_question_rearms_and_clears_the_wait(self) -> None:
        body = self.ui_body("quiz_load_question")
        self.assertIn(
            "s_awaiting_answer = true;", body,
            "a loaded question must re-arm OK grading")
        self.assertIn(
            "s_advancing = ADV_NONE;", body,
            "a loaded question must clear the PLAY_DONE wait source left "
            "over from grading")
        self.assertIn(
            "quiz_play_question();", body,
            "loading a question must start its playback")

    def test_enter_quiz_drops_previous_screen_playback(self) -> None:
        body = self.ui_body("enter_quiz")
        stop = body.find("ear_audio_stop_all();")
        self.assertGreaterEqual(
            stop, 0,
            "entering the quiz must abort the previous screen's playback "
            "(a truncated HOME horn posts PLAY_DONE(CUE) and would be "
            "mistaken for the grading cue on a blind first answer)")
        self.assertLess(
            stop, body.find("quiz_load_question();"),
            "the abort must happen before the first question is queued")

    # ---- worker: one PLAY_DONE per job, with the right source ----

    def test_run_teach_is_cue_pause_replay_with_one_done(self) -> None:
        body = self.au_body("run_teach")
        self.assertEqual(
            body.count("post_play_done("), 1,
            "the teach job must post exactly one PLAY_DONE (its cue and "
            "replay must not advance the quiz midway)")
        self.assertIn(
            "post_play_done(EAR_AUDIO_DONE_TEACH);", body,
            "the teach job's PLAY_DONE must carry the TEACH source")
        self.assertEqual(
            body.count("bsp_audio_set_format("), 1,
            "the teach job must not switch format twice (cue and replay "
            "share one tone format)")
        for stmt in ("play_cue(EAR_CUE_WRONG);", "play_gap(TEACH_PAUSE_MS);",
                     "play_listen_steps(job->kind, job->root, "
                     "(ear_dir_t)job->dir,",
                     "play_question(job->root, job->kind, job->dir, "
                     "job->inv);"):
            self.assertIn(stmt, body,
                          f"run_teach is missing {stmt.strip()}")
        cue = body.find("play_cue(EAR_CUE_WRONG);")
        pause = body.find("play_gap(TEACH_PAUSE_MS);")
        replay = body.find(
            "play_question(job->root, job->kind, job->dir, job->inv);")
        self.assertTrue(
            0 <= cue < pause < replay,
            "run_teach must play wrong cue, then pause, then replay")

    def test_play_listen_steps_is_a_bare_renderer(self) -> None:
        body = self.au_body("play_listen_steps")
        self.assertNotIn(
            "bsp_audio_set_format", body,
            "the listen-step renderer must not switch format (the teach "
            "job reuses it behind the wrong cue)")
        self.assertNotIn(
            "post_play_done", body,
            "the listen-step renderer must not post PLAY_DONE (only the "
            "job wrapper does)")
        self.assertIn(
            "!s_cancel", body,
            "the render loop must stay cancel-aware so stop_all() cuts it")

    def test_no_argument_less_play_done_anywhere(self) -> None:
        self.assertNotIn(
            "post_play_done()", self.au_src,
            "every PLAY_DONE must carry a source id")

    def test_audio_task_posts_the_matching_source_per_job(self) -> None:
        parts = re.split(r"case (CMD_\w+):", self.au_body("audio_task"))
        posted: dict[str, list[str]] = {}
        for i in range(1, len(parts) - 1, 2):
            posted[parts[i]] = re.findall(
                r"post_play_done\((EAR_AUDIO_DONE_\w+)\);", parts[i + 1])
        for cmd, src in (("CMD_QUESTION", "EAR_AUDIO_DONE_QUESTION"),
                         ("CMD_TARGET", "EAR_AUDIO_DONE_TARGET"),
                         ("CMD_CUE", "EAR_AUDIO_DONE_CUE")):
            self.assertEqual(
                posted.get(cmd), [src],
                f"audio_task {cmd} must post exactly one {src} PLAY_DONE "
                "(the UI waits on that source)")
        for cmd in ("CMD_LISTEN", "CMD_TEACH", "CMD_RHYTHM", "CMD_DUET_PLAY",
                    "CMD_MELODY"):
            self.assertEqual(
                posted.get(cmd), [],
                f"audio_task {cmd} must not post PLAY_DONE itself - its "
                "runner owns the source")

    def test_run_listen_keeps_its_set_format_steps_done_shape(self) -> None:
        body = self.au_body("run_listen")
        self.assertEqual(
            body.count("bsp_audio_set_format(EAR_TONE_SR, 16, 1)"), 1,
            "run_listen must set the tone format exactly once")
        self.assertIn(
            "play_listen_steps(job->kind, job->root, (ear_dir_t)job->dir, "
            "job->level);", body,
            "run_listen must render through the shared step renderer")
        self.assertEqual(
            body.count("post_play_done(EAR_AUDIO_DONE_LISTEN);"), 2,
            "run_listen posts LISTEN PLAY_DONE on both exits (format "
            "failure and end)")

    def test_stop_all_cancels_before_dropping_the_backlog(self) -> None:
        body = self.au_body("ear_audio_stop_all")
        self.assertIn(
            "if (s_job_q)", body,
            "stop_all must guard xQueueReset for the pre-init failure path "
            "(xQueueReset(NULL) hits a kernel assert)")
        cancel = body.find("s_cancel = true;")
        reset = body.find("xQueueReset(s_job_q);")
        self.assertGreaterEqual(
            cancel, 0, "stop_all must set s_cancel")
        self.assertLess(
            cancel, reset,
            "s_cancel must come before xQueueReset: the reset only drops "
            "queued jobs, the job being played ends only through s_cancel")


if __name__ == "__main__":
    unittest.main()
