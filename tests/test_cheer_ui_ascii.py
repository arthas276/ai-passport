#!/usr/bin/env python3
"""Panel-bound string literals stay ASCII.

The chrome font is a subset: Montserrat 14 does ship a few non-ASCII
glyphs (U+00B0 degree sign, U+2022 bullet) but not every one - the v1.4
aux line shipped a U+00B7 middle dot that renders as a placeholder box.
Rather than tracking the font's exact cmap, the test rejects every
non-ASCII byte and every \\uXXXX / \\UXXXXXXXX escape in the literals it
scans (an escape would smuggle a non-ASCII code point past a byte check).

Scope: every string literal of main/cheer_ui.c and main/cheer_status.c,
plus - in main/main.c - only the literals passed as arguments to
cheer_ui_set_hint() (main.c's ESP_LOG strings are Chinese and stay
allowed). Comments may stay Chinese."""

from __future__ import annotations

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
UI = ROOT / "main" / "cheer_ui.c"
STATUS = ROOT / "main" / "cheer_status.c"
MAIN = ROOT / "main" / "main.c"

U_ESCAPE_RE = re.compile(r"\\u[0-9a-fA-F]{4}|\\U[0-9a-fA-F]{8}")
HINT_CALL_RE = re.compile(r"cheer_ui_set_hint\(([^;]*)\);", re.DOTALL)


def string_literals(text: str) -> list[tuple[int, str]]:
    """Return (line, literal) for every double-quoted literal.

    Skips // and /* */ comments (they may hold Chinese) and char literals,
    and walks \\" escapes without decoding them."""

    out: list[tuple[int, str]] = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and text[i + 1 : i + 2] == "/":
            i = text.find("\n", i)
            if i < 0:
                break
        elif c == "/" and text[i + 1 : i + 2] == "*":
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
        elif c in ('"', "'"):
            quote = c
            line = text.count("\n", 0, i) + 1
            j = i + 1
            while j < n and text[j] != quote:
                j += 2 if text[j] == "\\" else 1
            if quote == '"':
                out.append((line, text[i + 1 : j]))
            i = j + 1
        else:
            i += 1
    return out


def literal_problems(line: int, literal: str) -> list[str]:
    found = []
    if any(b > 0x7F for b in literal.encode("utf-8")):
        found.append(f"non-ASCII in string literal {literal!r}")
    elif U_ESCAPE_RE.search(literal):
        found.append(f"\\u escape in string literal {literal!r}")
    return [f"line {line}: {p}" for p in found]


def problems_in(text: str, name: str) -> list[str]:
    """Every literal of one source must be ASCII without \\u escapes."""
    return [
        f"{name}:{problem}"
        for line, literal in string_literals(text)
        for problem in literal_problems(line, literal)
    ]


def hint_problems(text: str, name: str) -> list[str]:
    """Only the cheer_ui_set_hint() literals of a source are checked."""
    found = []
    for m in HINT_CALL_RE.finditer(text):
        base = text.count("\n", 0, m.start()) + 1
        for line, literal in string_literals(m.group(1)):
            for problem in literal_problems(base + line - 1, literal):
                found.append(f"{name}:{problem}")
    return found


class CheerUiAsciiTest(unittest.TestCase):
    def test_ui_and_status_literals_are_ascii(self) -> None:
        for path in (UI, STATUS):
            with self.subTest(source=path.name):
                self.assertEqual(
                    problems_in(path.read_text(encoding="utf-8"), path.name),
                    [],
                )

    def test_main_hints_are_ascii(self) -> None:
        text = MAIN.read_text(encoding="utf-8")
        self.assertEqual(hint_problems(text, "main.c"), [])
        # Guard against the scanner silently matching nothing: main.c has
        # several set_hint call sites with two literals each.
        total = sum(
            len(string_literals(m.group(1)))
            for m in HINT_CALL_RE.finditer(text)
        )
        self.assertGreaterEqual(total, 8)

    def test_chinese_comments_are_fine(self) -> None:
        source = "\n".join([
            '// 深睡阈值注释 stays out',
            '/* 达到深睡阈值后每秒回调一次 */',
            'static const char *ok = "OKL SCENE";',
        ]) + "\n"
        self.assertEqual(problems_in(source, "ui.c"), [])

    def test_non_ascii_string_fails_with_line(self) -> None:
        source = 'void f(void) {\n    lv_label_set_text_fmt(l, "PRAISE %lu · MAX", 1);\n}\n'
        problems = problems_in(source, "ui.c")
        self.assertEqual(len(problems), 1)
        self.assertIn("ui.c:line 2", problems[0])
        self.assertIn("·", problems[0])

    def test_u_escape_is_rejected(self) -> None:
        source = 'lv_label_set_text(l, "\\u00b7");\n'
        problems = problems_in(source, "ui.c")
        self.assertEqual(len(problems), 1)
        self.assertIn("\\u escape", problems[0])

    def test_escapes_and_char_literals_are_handled(self) -> None:
        source = "\n".join([
            r'snprintf(b, 8, "%d.%02dV\n", 4, 44);',
            """char q = '"';""",   # quote inside a char literal
            r'const char *s = "say \"hi\"";',
        ]) + "\n"
        self.assertEqual(problems_in(source, "ui.c"), [])

    def test_main_log_strings_allowed_but_hints_checked(self) -> None:
        source = "\n".join([
            'ESP_LOGI(TAG, "空闲 60 秒,进入深睡");',
            'cheer_ui_set_hint("OK PRAISE", "OKL SCENE");',
            'cheer_ui_set_hint("中文", "提示");',
        ]) + "\n"
        problems = hint_problems(source, "main.c")
        self.assertEqual(len(problems), 2)
        self.assertTrue(all(p.startswith("main.c:line 3") for p in problems))


if __name__ == "__main__":
    unittest.main()
