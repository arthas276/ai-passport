#!/usr/bin/env python3
"""Pixel-width contract for the v2.2 generated text lines (EAR BUDDY).

Compiles a tiny helper that prints every HOME XP-line format, every STATS
accuracy-row format and the longest quiz/review headers, then measures each
printed line with lv_font_width.py, which reads the advance widths of the
Montserrat font the firmware actually bundles. Budgets come from the v2.2
design (section 3):

- HOME XP line: the 224 px label area. The design measured its six table
  formats at <= 180 px; this test also covers boundary samples (an XP value
  exactly on a tier floor), whose worst digit combos reach ~183 px, still
  40 px under the label.
- STATS accuracy row: montserrat_14, 216 px.
- Quiz/review header: the 240 px header label minus 8 px padding per side,
  i.e. 224 px; the samples are the widest real headers.

A fresh checkout has no managed_components/ (git-ignored); point
EAR_LVGL_FONT_DIR at a built tree's src/font directory, like the other
EAR width tests.
"""

from pathlib import Path
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from lv_font_width import assert_fits  # noqa: E402

XP_LINE_COUNT = 17
XP_BUDGET_PX = 224.0
ACC_LINE_COUNT = 8
ACC_BUDGET_PX = 216.0
HDR_LINE_COUNT = 2
# Quiz/review header label: the 240 px panel minus 8 px padding per side.
HDR_BUDGET_PX = 224.0
FONT_SIZE = 14


def run_compiler(args: list[str]) -> None:
    """Invoke ${CC:-cc} with args.

    A real cc on PATH (CI Linux) is executed directly. On a Windows checkout
    the workspace cc shim is a bash script CreateProcess cannot run, so the
    command goes through bash instead.
    """
    cc = os.environ.get("CC", "cc")
    exe = shutil.which(cc)
    if exe is not None:
        subprocess.run([exe] + args, cwd=ROOT, check=True)
        return
    bash = shutil.which("bash")
    if bash is None:
        raise RuntimeError(f"C compiler {cc!r} not found (set CC or PATH)")
    cmd = " ".join(shlex.quote(a.replace(os.sep, "/")) for a in [cc] + args)
    subprocess.run([bash, "-c", cmd], cwd=ROOT, check=True)


def build_rows_program() -> str:
    out = os.path.join(tempfile.gettempdir(), "ear_text_rows_host")
    run_compiler(["-std=c11", "-Wall", "-Wextra", "-Werror", "-Imain",
                  str(ROOT / "tests" / "ear_text_rows.c"),
                  str(ROOT / "main" / "ear_pet.c"),
                  str(ROOT / "main" / "ear_stats.c"),
                  "-o", out])
    return out


def generated_lines() -> list[str]:
    prog = build_rows_program()
    res = subprocess.run([prog], capture_output=True, text=True, check=True)
    lines = res.stdout.splitlines()
    if len(lines) != XP_LINE_COUNT + ACC_LINE_COUNT + HDR_LINE_COUNT:
        raise AssertionError(
            f"ear_text_rows printed {len(lines)} lines, expected "
            f"{XP_LINE_COUNT + ACC_LINE_COUNT + HDR_LINE_COUNT} "
            f"(17 XP + 4 rows at 100% + 4 empty rows + 2 quiz headers)")
    return lines


class TextWidthTest(unittest.TestCase):
    def test_xp_lines_fit_the_home_label(self) -> None:
        lines = generated_lines()
        for i, line in enumerate(lines[:XP_LINE_COUNT]):
            assert_fits(FONT_SIZE, line, XP_BUDGET_PX,
                        what=f"XP line {i + 1}")

    def test_accuracy_rows_fit_the_stats_label(self) -> None:
        lines = generated_lines()
        for i, line in enumerate(
                lines[XP_LINE_COUNT:XP_LINE_COUNT + ACC_LINE_COUNT]):
            assert_fits(FONT_SIZE, line, ACC_BUDGET_PX,
                        what=f"accuracy row {i + 1}")

    def test_quiz_headers_fit_the_header_label(self) -> None:
        lines = generated_lines()
        for i, line in enumerate(lines[XP_LINE_COUNT + ACC_LINE_COUNT:]):
            assert_fits(FONT_SIZE, line, HDR_BUDGET_PX,
                        what=f"quiz header {i + 1}")


if __name__ == "__main__":
    unittest.main()
