#!/usr/bin/env python3
"""Screen text-width contracts for BLE CONSOLE, measured against the frozen
montserrat_14 advance-width table (same pattern as the family apps, e.g.
feature/breathe tests/test_hint_budget.py).

- Hint pill: 232 px wide with a 216 px label area; every hint line stays
  within a 204 px budget.
- LINK status: a fixed 216 px single-line box above the first command card;
  both status texts stay within the same 204 px budget, otherwise the label
  wraps onto the card.

Regenerate ADV16 from
managed_components/lvgl__lvgl/src/font/lv_font_montserrat_14.c
(glyph_dsc[].adv_w, 1/16 px units) whenever the bundled font changes.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
MAX_HINT_LINE_PX = 204.0
MAX_STATUS_LINE_PX = 204.0

ADV16 = {
    " ": 60, "!": 60, '"': 88, "#": 157, "$": 139, "%": 189, "&": 154,
    "'": 47, "(": 75, ")": 76, "*": 90, "+": 130, ",": 51, "-": 86, ".": 51,
    "/": 79, "0": 149, "1": 83, "2": 129, "3": 128, "4": 150, "5": 129,
    "6": 138, "7": 134, "8": 144, "9": 138, ":": 51, ";": 51, "<": 130,
    "=": 130, ">": 130, "?": 128, "@": 232, "A": 164, "B": 170, "C": 162,
    "D": 185, "E": 150, "F": 142, "G": 173, "H": 182, "I": 69, "J": 115,
    "K": 161, "L": 133, "M": 214, "N": 182, "O": 188, "P": 162, "Q": 188,
    "R": 163, "S": 139, "T": 131, "U": 177, "V": 159, "W": 252, "X": 151,
    "Y": 145, "Z": 147, "[": 75, "\\": 79, "]": 75, "^": 131, "_": 112,
    "`": 134, "a": 134, "b": 153, "c": 128, "d": 153, "e": 137, "f": 79,
    "g": 155, "h": 153, "i": 62, "j": 64, "k": 138, "l": 62, "m": 237,
    "n": 153, "o": 142, "p": 153, "q": 153, "r": 92, "s": 112, "t": 93,
    "u": 152, "v": 125, "w": 201, "x": 124, "y": 125, "z": 117, "{": 79,
    "|": 67, "}": 79, "~": 130,
}


def line_width_px(text: str) -> float:
    unknown = set(text) - set(ADV16)
    if unknown:
        raise AssertionError(f"charset not in frozen table: {sorted(unknown)}")
    return sum(ADV16[ch] for ch in text) / 16.0


def hint_lines(source: str) -> list[str]:
    lines: list[str] = []
    for match in re.finditer(r"hint_pill_set\(\s*\w+\s*,((?:[^;()]|\([^()]*\))*)\);", source):
        args = match.group(1)
        strings = re.findall(r'"((?:[^"\\]|\\.)*)"', args)
        if not strings:
            raise AssertionError("hint_pill_set call without a string literal")
        lines.extend(strings)
    if not lines:
        raise AssertionError("no hint_pill_set calls found in cc_ui.c")
    return lines


def status_formats(source: str) -> list[str]:
    formats = re.findall(
        r'lv_label_set_text_fmt\(\s*s_link_status\s*,\s*"((?:[^"\\]|\\.)*)"',
        source,
    )
    if not formats:
        raise AssertionError("no status text formats found in cc_ui.c")
    return formats


def command_labels() -> list[str]:
    source = (ROOT / "main" / "cc_cmd.c").read_text(encoding="utf-8")
    labels = re.findall(r'\{\s*"((?:[^"\\]|\\.)*)"\s*,\s*CC_GRP_', source)
    if not labels:
        raise AssertionError("no command labels found in cc_cmd.c")
    return labels


def widest_number_px(values: range) -> float:
    return max(line_width_px(str(v)) for v in values)


def status_worst_px(fmt: str) -> float:
    arg_worst_px = {
        "%d": lambda: widest_number_px(range(-128, 128)),
        "%u": lambda: widest_number_px(range(23, 528)),
        "%s": lambda: max(line_width_px(label) for label in command_labels()),
    }
    total = 0.0
    for match in re.finditer(r"%[dus]|[^%]+|.", fmt):
        token = match.group(0)
        total += arg_worst_px[token]() if token in arg_worst_px else line_width_px(token)
    return total


class HintBudgetTest(unittest.TestCase):
    def test_every_hint_line_fits_the_pill_budget(self) -> None:
        source = (ROOT / "main" / "cc_ui.c").read_text(encoding="utf-8")
        over = [
            (line, line_width_px(line))
            for line in hint_lines(source)
            if line_width_px(line) > MAX_HINT_LINE_PX
        ]
        self.assertEqual(
            over, [],
            f"hint lines exceed {MAX_HINT_LINE_PX} px text budget: {over}")


class StatusBudgetTest(unittest.TestCase):
    def test_every_status_text_fits_one_line(self) -> None:
        source = (ROOT / "main" / "cc_ui.c").read_text(encoding="utf-8")
        over = [
            (fmt, status_worst_px(fmt))
            for fmt in status_formats(source)
            if status_worst_px(fmt) > MAX_STATUS_LINE_PX
        ]
        self.assertEqual(
            over, [],
            f"status texts exceed {MAX_STATUS_LINE_PX} px line budget: {over}")


if __name__ == "__main__":
    unittest.main()
