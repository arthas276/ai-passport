#!/usr/bin/env python3
"""Layout contract for the English-default BREATHE build (BREATH_LANG=en).

The en build renders every UI string in the built-in Montserrat fonts:
BREATHE_TEXT_FONT is montserrat_20 and BREATHE_VALUE_FONT is
montserrat_14 (main/breath_text.h). The WenKai 20 px subset used by the
default build carries all digits plus '%', ',', '.', '/' and 23
uppercase letters (A-I, K-P, R-Y; missing J, Q, Z); it has no lowercase
letters and none of '- : +', so the en build cannot reuse it. This test pins

* the macro set of the hand-maintained main/breath_strings_en.h against
  the generated main/breath_strings.h (same 43 STR_* names, same order,
  non-empty printable-ASCII values),
* the language dispatch wiring (breath_text.h branches, breath_ui.c
  include, CMakeLists.txt compile definition), and
* the on-screen text widths of the en build against budgets frozen here
  (T1-T15 below), measured as the sum of per-glyph advance widths / 16,
  exactly like tests/test_hint_budget.py.

Frozen advance tables: parsed from the LVGL bundled font sources
managed_components/lvgl__lvgl/src/font/lv_font_montserrat_14.c and
lv_font_montserrat_20.c, LVGL 9.5.0
(managed_components/lvgl__lvgl/idf_component.yml, commit
85aa60d18b3d5e5588d7b247abf90198f07c8a63). Both fonts map the ASCII
range U+0020.. with a dense FORMAT0 cmap whose glyph_id_start is 1, so
glyph_id = codepoint - 31 and adv_w comes from glyph_dsc[glyph_id]
(1/16 px units). The tables cover the characters the English UI uses
(A-Z, a-z, 0-9, space, - / : . % +; the lowercase letters serve
STR_UNIT_SEC "s" and the hardcoded "... min  -  ... cycles" HOME stats
line).
Set BREATHE_LVGL_FONT_DIR to a directory containing those two font
files to re-parse them and assert they still match the frozen tables.

The Chinese default build overflows its 180 px SETTINGS row budget with
the same all-10-seconds YOURS row; that visual issue is recorded as a
known finding in PRD section 8 (left for the next version) and is
neither asserted nor printed here - the en build's
"10 + 10 + 10 + 10" row (177.44 px) fits both budgets and is asserted.
"""

from pathlib import Path
import os
import re
import sys
import unittest

sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / "main"

# T1-T14 budgets (px), from the en-build layout design.
BUDGET_HEADER_TITLE_PX = 134.0    # T1 header titles (battery starts ~x=193)
BUDGET_HINT_PX = 204.0            # T2 hint pill text (216 px label, margin)
BUDGET_HOME_ROW_PX = 194.0        # T3 HOME row: name (ms20) + sub (ms14)
BUDGET_SETTINGS_ROW_PX = 180.0    # T4 SETTINGS row: name (ms20) + value (ms14)
BUDGET_EDIT_ROW_PX = 180.0        # T5 EDIT row: name (ms20) + value (ms14)
BUDGET_SESSION_EDGE_PX = 170.0    # T6 session top-left hint, T8 cycle count
BUDGET_SESSION_MID_PX = 224.0     # T7 phase words, T9 unit, T10 pace line
BUDGET_SUMMARY_WIDE_PX = 232.0    # T11 totals, T12 milestone, T13 last line
BUDGET_STATS_ROW_PX = 196.0       # T14 STATS row: name (ms20) + minutes (ms14)
BUDGET_HOME_STATS_PX = 224.0      # T15 HOME bottom stats line (centered, y=302)

# Montserrat 14 advance widths (1/16 px), from
# managed_components/lvgl__lvgl/src/font/lv_font_montserrat_14.c (LVGL
# 9.5.0), glyph_dsc[].adv_w via the dense ASCII cmap (U+0020, glyph_id 1).
MS14_ADV16 = {
    " ": 60, "-": 86, "/": 79, ":": 51, ".": 51, "+": 130, "%": 189,
    "0": 149, "1": 83, "2": 129, "3": 128, "4": 150, "5": 129,
    "6": 138, "7": 134, "8": 144, "9": 138,
    "A": 164, "B": 170, "C": 162, "D": 185, "E": 150, "F": 142,
    "G": 173, "H": 182, "I": 69, "J": 115, "K": 161, "L": 133, "M": 214,
    "N": 182, "O": 188, "P": 162, "Q": 188, "R": 163, "S": 139, "T": 131,
    "U": 177, "V": 159, "W": 252, "X": 151, "Y": 145, "Z": 147,
    "a": 134, "b": 153, "c": 128, "d": 153, "e": 137, "f": 79,
    "g": 155, "h": 153, "i": 62, "j": 64, "k": 138, "l": 62, "m": 237,
    "n": 153, "o": 142, "p": 153, "q": 153, "r": 92, "s": 112, "t": 93,
    "u": 152, "v": 125, "w": 201, "x": 124, "y": 125, "z": 117,
}

# Montserrat 20 advance widths (1/16 px), same source and method as
# MS14_ADV16 but from lv_font_montserrat_20.c.
MS20_ADV16 = {
    " ": 86, "-": 123, "/": 113, ":": 73, ".": 73, "+": 186, "%": 270,
    "0": 213, "1": 118, "2": 184, "3": 183, "4": 214, "5": 184,
    "6": 197, "7": 191, "8": 206, "9": 197,
    "A": 234, "B": 242, "C": 231, "D": 264, "E": 214, "F": 203,
    "G": 247, "H": 260, "I": 99, "J": 164, "K": 230, "L": 190, "M": 306,
    "N": 260, "O": 269, "P": 231, "Q": 269, "R": 233, "S": 199, "T": 188,
    "U": 253, "V": 228, "W": 360, "X": 215, "Y": 207, "Z": 210,
    "a": 191, "b": 218, "c": 183, "d": 218, "e": 196, "f": 113,
    "g": 221, "h": 218, "i": 89, "j": 91, "k": 197, "l": 89, "m": 338,
    "n": 218, "o": 203, "p": 218, "q": 218, "r": 131, "s": 160, "t": 132,
    "u": 217, "v": 179, "w": 288, "x": 177, "y": 179, "z": 167,
}

# T-id -> (worst text, font table name, computed px, budget); filled by
# check() and printed with the optional --widths flag.
RECORDS: dict[str, tuple] = {}


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def str_macros(path: Path) -> dict:
    """Ordered STR_* -> value map from a breath_strings header."""
    out = {}
    for m in re.finditer(r'#define\s+(STR_[A-Z0-9_]+)\s+"((?:[^"\\]|\\.)*)"', path.read_text(encoding="utf-8")):
        out[m.group(1)] = m.group(2)
    return out


def width_px(text: str, adv: dict) -> float:
    """Sum of frozen advance widths / 16, same measure as test_hint_budget.py."""
    total = 0
    for ch in text:
        if ch not in adv:
            raise AssertionError(f"character not in frozen advance table: {ch!r}")
        total += adv[ch]
    return total / 16.0


def array_elements(source: str, decl: str, name: str) -> list:
    """Initializer elements of `const char *const <decl>` in breath_ui.c."""
    m = re.search(r"\bconst\s+char\s*\*\s*const\s+" + decl + r"\s*=\s*\{([^}]*)\}", source)
    if not m:
        raise AssertionError(f"array not found in breath_ui.c: {name}")
    return [e.strip() for e in m.group(1).split(",") if e.strip()]


def resolve_element(element: str, macros: dict) -> str:
    """Concatenate one initializer element's literals after STR_* lookup."""
    def sub(m: re.Match) -> str:
        if m.group(0) not in macros:
            raise AssertionError(f"{m.group(0)} not defined in breath_strings_en.h")
        return '"' + macros[m.group(0)] + '"'
    text = re.sub(r"\bSTR_[A-Z0-9_]+\b", sub, element)
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', text)
    if not parts:
        raise AssertionError(f"no string literal in element: {element!r}")
    return "".join(parts)


def function_body(source: str, name: str) -> str:
    m = re.search(rf"\b{name}\s*\([^;]*?\)\s*\{{", source)
    if not m:
        raise AssertionError(f"function not found: {name}")
    start = m.end() - 1
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start + 1:index]
    raise AssertionError(f"function is unterminated: {name}")


def engine_patterns() -> list:
    """(label, sub) pairs in table order from breath_engine.c."""
    src = (MAIN / "breath_engine.c").read_text(encoding="utf-8")
    pairs = re.findall(r'\.label\s*=\s*"([^"]+)",\s*\.sub\s*=\s*"([^"]+)"', src)
    if not pairs:
        raise AssertionError("no .label/.sub pairs parsed from breath_engine.c")
    return pairs


def header_titles(ui: str, macros: dict) -> list:
    """Resolved first arguments of every header() call in breath_ui.c."""
    titles = []
    for m in re.finditer(r"\bheader\(\s*scr\s*,\s*([^,()]+),\s*(?:true|false)\s*\)", ui):
        titles.append(resolve_element(m.group(1).strip(), macros))
    return titles


def breath_text_branches() -> tuple:
    """(en_branch, default_branch) source text of main/breath_text.h."""
    text = (MAIN / "breath_text.h").read_text(encoding="utf-8")
    en_start = text.index("#if defined(BREATH_LANG_EN) && BREATH_LANG_EN")
    else_at = text.index("#else", en_start)
    endif_at = text.index("#endif", else_at)
    return text[en_start:else_at], text[else_at:endif_at]


def en_summary_sep() -> str:
    en_branch, _ = breath_text_branches()
    m = re.search(r"#define\s+BREATHE_SUM_SEP\s+\"((?:[^\"\\]|\\.)*)\"", en_branch)
    if not m:
        raise AssertionError("BREATHE_SUM_SEP not found in the BREATH_LANG_EN branch")
    return m.group(1)


def parse_font_adv16(path: Path) -> dict:
    """codepoint -> adv_w (1/16 px) parsed live from a Montserrat font .c."""
    src = path.read_text(encoding="utf-8")
    m = re.search(r"glyph_dsc\[\]\s*=\s*\{(.*?)\n\};", src, re.DOTALL)
    if not m:
        raise AssertionError(f"no glyph_dsc table in {path}")
    adv = [int(x) for x in re.findall(r"\.adv_w\s*=\s*(\d+)", m.group(1))]
    cm = re.search(
        r"\.range_start\s*=\s*32,\s*\.range_length\s*=\s*(\d+),"
        r"\s*\.glyph_id_start\s*=\s*(\d+)", src)
    if not cm:
        raise AssertionError(f"no dense ASCII cmap in {path}")
    length, gid0 = int(cm.group(1)), int(cm.group(2))
    table = {}
    for cp in range(32, 32 + length):
        gid = cp - 32 + gid0
        if 0 <= gid < len(adv):
            table[chr(cp)] = adv[gid]
    return table


class EnBuildWiringTest(unittest.TestCase):
    """Structure pins: the en build is wired as designed and the default
    (Chinese) build keeps breath_strings.h and breath_font_20."""

    def test_en_strings_match_generated_macro_set(self) -> None:
        zh = str_macros(MAIN / "breath_strings.h")
        en = str_macros(MAIN / "breath_strings_en.h")
        self.assertEqual(len(zh), 43, "breath_strings.h must define 43 STR_* macros")
        self.assertEqual(len(en), 43, "breath_strings_en.h must define 43 STR_* macros")
        self.assertEqual(
            sorted(zh), sorted(en),
            "STR_* macro name sets differ between breath_strings.h and breath_strings_en.h")
        self.assertEqual(
            list(zh), list(en),
            "breath_strings_en.h macro order differs from breath_strings.h")
        for name, value in en.items():
            self.assertTrue(value, f"{name} has an empty English value")
            for ch in value:
                self.assertTrue(
                    0x20 <= ord(ch) <= 0x7E,
                    f"{name} value has a non-printable-ASCII character: {ch!r}")

    def test_every_en_character_is_measurable(self) -> None:
        en = str_macros(MAIN / "breath_strings_en.h")
        covered = set(MS14_ADV16) | set(MS20_ADV16)
        for name, value in en.items():
            for ch in value:
                self.assertIn(
                    ch, covered,
                    f"{name} uses {ch!r}: add it to the frozen advance tables")

    def test_breath_ui_uses_the_dispatch_header(self) -> None:
        ui = read("main/breath_ui.c")
        self.assertNotIn("breath_font_20", ui,
                         "breath_ui.c must use the breath_text.h font aliases")
        self.assertIn('#include "breath_text.h"', ui)
        self.assertNotIn('#include "breath_strings.h"', ui,
                         "breath_ui.c must not include breath_strings.h directly")

    def test_breath_text_h_branches(self) -> None:
        en_branch, default_branch = breath_text_branches()
        self.assertIn('#include "breath_strings_en.h"', en_branch)
        self.assertRegex(
            en_branch,
            r"#define\s+BREATHE_TEXT_FONT\s+\(&lv_font_montserrat_20\)")
        self.assertRegex(
            en_branch,
            r"#define\s+BREATHE_VALUE_FONT\s+\(&lv_font_montserrat_14\)")
        self.assertIn('" - "', en_branch, "en BREATHE_SUM_SEP must be \" - \"")
        self.assertIn('#include "breath_strings.h"', default_branch)
        self.assertRegex(default_branch,
                         r"#define\s+BREATHE_TEXT_FONT\s+\(&breath_font_20\)")
        self.assertRegex(default_branch,
                         r"#define\s+BREATHE_VALUE_FONT\s+\(&breath_font_20\)")
        self.assertIn('" \u00b7 "', default_branch,
                      "zh BREATHE_SUM_SEP must be byte-identical to the "
                      "breath_ui.c summary separator")

    def test_alias_assignment_matches_the_design(self) -> None:
        # Every lv_obj_set_style_text_font call in breath_ui.c must use the
        # designed alias on the designed object, in this order: TEXT is the
        # primary text (titles, row names, phase words), VALUE the
        # sub-lines/values/hint pill.
        expected = [
            ("t", "BREATHE_TEXT_FONT"),             # header()
            ("label", "BREATHE_VALUE_FONT"),        # hint_pill_create()
            ("primary", "BREATHE_TEXT_FONT"),       # enter_home()
            ("s_subs", "BREATHE_VALUE_FONT"),       # enter_home() sub row
            ("primary", "BREATHE_TEXT_FONT"),       # enter_settings()
            ("s_set_subs", "BREATHE_VALUE_FONT"),   # enter_settings() sub row
            ("primary", "BREATHE_TEXT_FONT"),       # enter_edit()
            ("s_edit_subs", "BREATHE_VALUE_FONT"),  # enter_edit() sub row
            ("hint", "BREATHE_TEXT_FONT"),          # enter_session()
            ("s_phase", "BREATHE_TEXT_FONT"),       # enter_session()
            ("s_cyc", "BREATHE_TEXT_FONT"),         # enter_session()
            ("unit", "BREATHE_TEXT_FONT"),          # enter_summary()
            ("pace", "BREATHE_VALUE_FONT"),         # enter_summary()
            ("tot", "BREATHE_VALUE_FONT"),          # enter_summary()
            ("ms_val", "BREATHE_VALUE_FONT"),       # enter_summary()
            ("s_stats_last", "BREATHE_TEXT_FONT"),  # enter_stats()
            ("name", "BREATHE_TEXT_FONT"),          # enter_stats()
            ("val", "BREATHE_VALUE_FONT"),          # enter_stats()
        ]
        # The object may carry a subscript (s_subs[i]) and header() selects
        # through a ternary (zh ? BREATHE_TEXT_FONT : ...); capture the
        # object's name without the subscript and the chosen alias.
        found = re.findall(
            r"lv_obj_set_style_text_font\(\s*(\w+)(?:\[[^\]]*\])?\s*,\s*"
            r"(?:[^,]*?\?\s*)?(BREATHE_TEXT_FONT|BREATHE_VALUE_FONT)",
            read("main/breath_ui.c"))
        self.assertEqual(
            found, expected,
            "BREATHE_TEXT_FONT/BREATHE_VALUE_FONT assignment in breath_ui.c "
            "differs from the design (missing, extra, or wrong-alias call)")

    def test_cmake_language_switch_statements(self) -> None:
        cmake = (MAIN / "CMakeLists.txt").read_text(encoding="utf-8")
        for statement in (
            "idf_component_get_property(main_lib main COMPONENT_LIB)",
            "target_compile_definitions(${main_lib} PRIVATE BREATH_LANG_EN=1)",
        ):
            self.assertIn(statement, cmake,
                          f"main/CMakeLists.txt must contain verbatim: {statement}")
        self.assertIn('message(FATAL_ERROR "BREATH_LANG must be \'zh\' or \'en\'")',
                      cmake)

    def test_ci_workflow_pins_firmware_en_job(self) -> None:
        # Pins the CI wiring in .github/workflows/firmware-checks.yml that
        # the required checks depend on: the firmware-en job id and its
        # display name, the three steps guarded by the language switch
        # (ccache, build, upload), the BREATH_LANG=en build command, both
        # artifact names, and the absence of a build matrix. All matches are
        # whole lines (compared after strip); line endings are normalized.
        text = (ROOT / ".github" / "workflows" / "firmware-checks.yml"
                ).read_text(encoding="utf-8").replace("\r\n", "\n")
        stripped = [line.strip() for line in text.split("\n")]

        # 1. The job id and its display name.
        job_ids = stripped.count("firmware-en:")
        self.assertEqual(
            job_ids, 1,
            f"workflow must define the firmware-en: job id exactly once, "
            f"found {job_ids}")
        en_at = stripped.index("firmware-en:")
        en = stripped[en_at:]
        en_name = "name: ESP-IDF 5.5.3 firmware (English default)"
        self.assertEqual(
            en.count(en_name), 1,
            f"firmware-en must declare the name line {en_name!r} exactly "
            f"once, found {en.count(en_name)}")

        # 2. Exactly three language-switch guards, all inside firmware-en.
        guard = "if: hashFiles('main/breath_text.h') != ''"
        guards = [i for i, line in enumerate(stripped) if line == guard]
        self.assertEqual(
            len(guards), 3,
            f"the language-switch guard must appear exactly 3 times "
            f"(ccache, build, upload), found {len(guards)}")
        self.assertEqual(
            [i for i in guards if i <= en_at], [],
            "every language-switch guard must sit inside firmware-en (after "
            f"the 'firmware-en:' line), found at lines {guards}")

        # 3. The en build env and command inside the firmware-en job.
        env_lines = en.count("-e BREATH_LANG=en")
        self.assertEqual(
            env_lines, 1,
            f"firmware-en must pass -e BREATH_LANG=en to the build container "
            f"exactly once, found {env_lines}")
        commands = en.count("command: ./tools/validate.sh --firmware")
        self.assertEqual(
            commands, 1,
            f"firmware-en must run './tools/validate.sh --firmware' exactly "
            f"once, found {commands}")

        # 4. Both artifact names: the en one and the untouched default one.
        en_artifact = "name: firmware-en-${{ github.run_id }}"
        base_artifact = "name: firmware-${{ github.run_id }}"
        self.assertEqual(
            stripped.count(en_artifact), 1,
            f"the en artifact must be named {en_artifact!r} exactly once, "
            f"found {stripped.count(en_artifact)}")
        self.assertIn(en_artifact, en,
                      "the en artifact must be uploaded inside firmware-en")
        self.assertEqual(
            stripped.count(base_artifact), 1,
            f"the default build's artifact must stay named {base_artifact!r} "
            f"exactly once, found {stripped.count(base_artifact)}")
        self.assertLess(
            stripped.index(base_artifact), en_at,
            "the default build's artifact must stay in the job before "
            "firmware-en:")

        # 5. The default job keeps its suffix-less display name, before en.
        base_name = "name: ESP-IDF 5.5.3 firmware"
        self.assertEqual(
            stripped.count(base_name), 1,
            f"the default job's name line {base_name!r} (no suffix) must "
            f"appear exactly once, found {stripped.count(base_name)}")
        self.assertLess(
            stripped.index(base_name), en_at,
            "the default job's name line must precede firmware-en:")

        # 6. No build matrix anywhere: it would rename the jobs that the
        # required checks refer to.
        self.assertNotIn(
            "matrix:", text,
            "workflow must not contain 'matrix:' (a matrix would rename the "
            "jobs required checks refer to)")

    def test_dependencies_lock_lvgl_version(self) -> None:
        lock = ROOT / "dependencies.lock"
        if not lock.is_file():
            self.skipTest("no dependencies.lock; frozen tables assumed current")
        entry = re.search(r"^  lvgl/lvgl:\n((?:    .*\n)*)",
                          lock.read_text(encoding="utf-8"), re.M)
        self.assertIsNotNone(entry,
                             "lvgl/lvgl entry not found in dependencies.lock")
        version = re.search(r"^    version: (.*)$", entry.group(1), re.M)
        self.assertIsNotNone(version,
                             "version not found for lvgl/lvgl in dependencies.lock")
        self.assertEqual(
            version.group(1).strip(), "9.5.0",
            "dependencies.lock pins a different LVGL: re-derive the frozen "
            "advance-width tables in tests/test_breath_en_layout.py from the "
            "new lv_font_montserrat_14.c / lv_font_montserrat_20.c")

    def test_frozen_font_tables_match_lvgl_sources(self) -> None:
        font_dir = os.environ.get("BREATHE_LVGL_FONT_DIR")
        if not font_dir:
            self.skipTest("BREATHE_LVGL_FONT_DIR not set; frozen tables only")
        base = Path(font_dir)
        files = [base / "lv_font_montserrat_14.c",
                 base / "lv_font_montserrat_20.c"]
        missing = [f.name for f in files if not f.is_file()]
        if missing:
            self.skipTest(
                f"BREATHE_LVGL_FONT_DIR has no {', '.join(missing)}: point it "
                f"at a directory containing both LVGL font sources to verify "
                f"the frozen tables")
        live14 = parse_font_adv16(files[0])
        live20 = parse_font_adv16(files[1])
        for name, frozen, live in (("ms14", MS14_ADV16, live14),
                                   ("ms20", MS20_ADV16, live20)):
            for ch, adv in frozen.items():
                self.assertEqual(
                    live.get(ch), adv,
                    f"Montserrat {name} advance for {ch!r} changed upstream "
                    f"(frozen {adv}, live {live.get(ch)}); refresh the table")


class EnBuildLayoutTest(unittest.TestCase):
    """T1-T14 text-width budgets for the English default build."""

    def check(self, tid: str, label: str, text: str, adv: dict, budget: float) -> None:
        w = width_px(text, adv)
        if tid not in RECORDS or w > RECORDS[tid][2]:
            RECORDS[tid] = (text, "ms14" if adv is MS14_ADV16 else "ms20", w, budget)
        self.assertLessEqual(
            w, budget,
            f"{tid} ({label}): {text!r} measures {w:.2f} px > {budget} px budget")

    def setUp(self) -> None:
        self.zh = str_macros(MAIN / "breath_strings.h")
        self.en = str_macros(MAIN / "breath_strings_en.h")
        self.ui = read("main/breath_ui.c")

    def mode_names(self) -> list:
        elements = array_elements(self.ui, "MODE_ZH\\[BREATH_PATTERN_COUNT\\]", "MODE_ZH")
        return [resolve_element(e, self.en) for e in elements]

    def test_t1_header_titles(self) -> None:
        titles = header_titles(self.ui, self.en)
        self.assertEqual(
            len(titles), 6, f"expected 6 header() titles, found {len(titles)}")
        for title in titles:
            self.check("T1", "header title", title, MS20_ADV16, BUDGET_HEADER_TITLE_PX)

    def test_t2_hint_lines(self) -> None:
        for name in ("STR_HINT_SET", "STR_HINT_EDIT", "STR_HINT_SAVE",
                     "STR_HINT_VOL", "STR_HINT_OKHOME", "STR_HINT_BACK"):
            self.check("T2", name, self.en[name], MS14_ADV16, BUDGET_HINT_PX)

    def test_t3_home_rows(self) -> None:
        names = self.mode_names()
        pairs = engine_patterns()
        self.assertEqual(
            len(names), len(pairs),
            "MODE_ZH and the breath_engine.c table must have one entry per pattern")
        subs = {}
        for name, (label, sub) in zip(names, pairs):
            self.assertEqual(
                name, label,
                "MODE_ZH order must match the breath_engine.c table order")
            subs[name] = sub
        # YOURS shows the live editor values; the widest editable row is
        # 10 s per phase and it must fit both the HOME and the SETTINGS
        # row budget.
        subs["YOURS"] = "10 + 10 + 10 + 10"
        # Each row is a ms20 name plus a ms14 sub; assert the combined
        # budget per row.
        for name in names:
            w = width_px(name, MS20_ADV16) + width_px(subs[name], MS14_ADV16)
            RECORDS[f"T3 {name}"] = (f"{name} + {subs[name]}", "ms20+ms14", w,
                                     BUDGET_HOME_ROW_PX)
            self.assertLessEqual(
                w, BUDGET_HOME_ROW_PX,
                f"T3 (HOME row {name}): {name!r} + {subs[name]!r} measures "
                f"{w:.2f} px > {BUDGET_HOME_ROW_PX} px budget")
            if name == "YOURS":
                # The editor's widest row is shared with the SETTINGS row:
                # assert both budgets on the same measurement.
                self.assertLessEqual(
                    w, BUDGET_SETTINGS_ROW_PX,
                    f"T3 (YOURS row vs SETTINGS budget): 'YOURS' + "
                    f"'10 + 10 + 10 + 10' measures {w:.2f} px > "
                    f"{BUDGET_SETTINGS_ROW_PX} px budget")
        # SETUP row: duration name and glow name joined with one space
        # (refresh_home "%s %s"); every combination must fit.
        dur = [resolve_element(e, self.en)
               for e in array_elements(self.ui, "DUR_NAMES\\[4\\]", "DUR_NAMES")]
        glow = [resolve_element(e, self.en)
                for e in array_elements(self.ui, "GLOW_NAMES\\[GLOW_LEVELS\\]", "GLOW_NAMES")]
        setup_name = resolve_element("STR_SETUP", self.en)
        worst, worst_w = "", -1.0
        for d in dur:
            for g in glow:
                w = width_px(setup_name, MS20_ADV16) + width_px(f"{d} {g}", MS14_ADV16)
                if w > worst_w:
                    worst, worst_w = f"{d} {g}", w
        RECORDS["T3 SETUP"] = (f"{setup_name} + {worst}", "ms20+ms14", worst_w,
                               BUDGET_HOME_ROW_PX)
        self.assertLessEqual(
            worst_w, BUDGET_HOME_ROW_PX,
            f"T3 (HOME SETUP row): {setup_name!r} + {worst!r} measures "
            f"{worst_w:.2f} px > {BUDGET_HOME_ROW_PX} px budget")
        # The Chinese default build overflows its 180 px SETTINGS budget
        # with this same all-10 s row (184.88 px); that visual issue is
        # recorded as the PRD section 8 finding left for the next version,
        # not printed or asserted here - the en build (177.44 px) stays
        # within both budgets.

    def test_t4_settings_rows(self) -> None:
        names = [resolve_element(e, self.en)
                 for e in array_elements(self.ui, "NAMES\\[SETTINGS_ROWS\\]", "NAMES")]
        self.assertEqual(len(names), 5, "SETTINGS must have five rows")
        dur = [resolve_element(e, self.en)
               for e in array_elements(self.ui, "DUR_NAMES\\[4\\]", "DUR_NAMES")]
        glow = [resolve_element(e, self.en)
                for e in array_elements(self.ui, "GLOW_NAMES\\[GLOW_LEVELS\\]", "GLOW_NAMES")]
        values = [
            max(dur, key=lambda t: width_px(t, MS14_ADV16)),   # DURATION value
            max(glow, key=lambda t: width_px(t, MS14_ADV16)),  # GLOW value
            "100%",                                            # VOLUME "%u%%"
            "10 + 10 + 10 + 10",                               # YOURS live sub
            "",                                                # STATS: no value
        ]
        for name, value in zip(names, values):
            w = width_px(name, MS20_ADV16) + width_px(value, MS14_ADV16)
            RECORDS[f"T4 {name}"] = (f"{name} + {value}", "ms20+ms14", w,
                                     BUDGET_SETTINGS_ROW_PX)
            self.assertLessEqual(
                w, BUDGET_SETTINGS_ROW_PX,
                f"T4 (SETTINGS row {name}): {name!r} + {value!r} measures "
                f"{w:.2f} px > {BUDGET_SETTINGS_ROW_PX} px budget")

    def test_t5_edit_rows(self) -> None:
        names = [resolve_element(e, self.en)
                 for e in array_elements(self.ui, "NAMES\\[EDIT_ROWS\\]", "NAMES")]
        self.assertEqual(len(names), 4, "EDIT must have four rows")
        # Widest editable value: "10 " + STR_UNIT_SEC (bounds cap at 10 s).
        value = f"10 {self.en['STR_UNIT_SEC']}"
        for name in names:
            w = width_px(name, MS20_ADV16) + width_px(value, MS14_ADV16)
            RECORDS[f"T5 {name}"] = (f"{name} + {value}", "ms20+ms14", w,
                                     BUDGET_EDIT_ROW_PX)
            self.assertLessEqual(
                w, BUDGET_EDIT_ROW_PX,
                f"T5 (EDIT row {name}): {name!r} + {value!r} measures "
                f"{w:.2f} px > {BUDGET_EDIT_ROW_PX} px budget")

    def test_t6_session_hint(self) -> None:
        self.check("T6", "session top-left hint", self.en["STR_SESSION_END"],
                   MS20_ADV16, BUDGET_SESSION_EDGE_PX)

    def test_t7_phase_words(self) -> None:
        body = function_body(self.ui, "phase_word")
        words = []
        for m in re.finditer(r"\b(STR_[A-Z0-9_]+)\b", body):
            words.append(resolve_element(m.group(1), self.en))
        self.assertEqual(
            sorted(set(words)),
            sorted({"GET READY", "TOP UP", "IN", "HOLD", "OUT"}),
            "phase_word() must resolve to the five en phase words")
        for word in sorted(set(words)):
            self.check("T7", "phase word", word, MS20_ADV16, BUDGET_SESSION_MID_PX)

    def test_t8_cycle_count(self) -> None:
        text = f"9999 {self.en['STR_SESSION_CYC']}"
        self.check("T8", "session cycle count", text, MS20_ADV16,
                   BUDGET_SESSION_EDGE_PX)

    def test_t9_summary_unit(self) -> None:
        self.check("T9", "summary unit line", self.en["STR_SUM_CYC_UNIT"],
                   MS20_ADV16, BUDGET_SESSION_MID_PX)

    def test_t10_summary_pace(self) -> None:
        # STR_SUM_PACE " %lu.%lu " STR_UNIT_PER_MIN; the widest digit.tenth
        # shapes the design freezes are 40.4 and 99.9.
        for digits in ("40.4", "99.9"):
            text = f"{self.en['STR_SUM_PACE']} {digits} {self.en['STR_UNIT_PER_MIN']}"
            self.check("T10", "summary pace line", text, MS14_ADV16,
                       BUDGET_SESSION_MID_PX)

    def test_t11_summary_totals(self) -> None:
        # STR_SUM_TOTAL " %lu " STR_UNIT_MIN BREATHE_SUM_SEP "%lu " STR_UNIT_TIMES
        sep = en_summary_sep()
        text = (f"{self.en['STR_SUM_TOTAL']} 12000 {self.en['STR_UNIT_MIN']}"
                f"{sep}3000 {self.en['STR_UNIT_TIMES']}")
        self.check("T11", "summary totals line", text, MS14_ADV16,
                   BUDGET_SUMMARY_WIDE_PX)

    def test_t12_summary_milestone(self) -> None:
        text = (f"{self.en['STR_SUM_MILESTONE']} 24000 {self.en['STR_UNIT_MIN']}")
        self.check("T12", "summary milestone line", text, MS14_ADV16,
                   BUDGET_SUMMARY_WIDE_PX)

    def test_t13_stats_last_line(self) -> None:
        prefix = self.en["STR_STATS_LAST"]
        suffix = f" 9999 {self.en['STR_UNIT_MIN']}"
        worst, worst_w = "", -1.0
        for name in self.mode_names():
            text = f"{prefix} {name}{suffix}"
            w = width_px(text, MS20_ADV16)
            if w > worst_w:
                worst, worst_w = text, w
        self.check("T13", "stats last-session line", worst, MS20_ADV16,
                   BUDGET_SUMMARY_WIDE_PX)
        self.check("T13", "stats empty line", self.en["STR_STATS_EMPTY"],
                   MS20_ADV16, BUDGET_SUMMARY_WIDE_PX)

    def test_t14_stats_rows(self) -> None:
        value = f"9999 {self.en['STR_UNIT_MIN']}"
        for name in self.mode_names():
            w = width_px(name, MS20_ADV16) + width_px(value, MS14_ADV16)
            RECORDS[f"T14 {name}"] = (f"{name} + {value}", "ms20+ms14", w,
                                      BUDGET_STATS_ROW_PX)
            self.assertLessEqual(
                w, BUDGET_STATS_ROW_PX,
                f"T14 (STATS row {name}): {name!r} + {value!r} measures "
                f"{w:.2f} px > {BUDGET_STATS_ROW_PX} px budget")

    def test_t15_home_stats_line(self) -> None:
        # The HOME bottom stats line ("... min  -  ... cycles") is fixed
        # English in both languages; read the format string from
        # refresh_home() instead of duplicating it here.
        body = function_body(self.ui, "refresh_home")
        m = re.search(
            r"lv_label_set_text_fmt\s*\(\s*s_stats\s*,\s*"
            r"((?:\"(?:[^\"\\]|\\.)*\"\s*)+),", body)
        if not m:
            raise AssertionError(
                "s_stats lv_label_set_text_fmt call not found in refresh_home()")
        template = resolve_element(m.group(1), self.en)

        def render(values: list) -> str:
            chunks = template.split("%lu")
            if len(chunks) != len(values) + 1:
                raise AssertionError(
                    f"unexpected specifiers in the s_stats format string: "
                    f"{template!r}")
            return ("".join(chunk + str(v)
                            for chunk, v in zip(chunks, values))
                    + chunks[-1])

        self.check("T15", "HOME stats line (five digits)",
                   render([12000, 3000]), MS14_ADV16, BUDGET_HOME_STATS_PX)
        self.check("T15", "HOME stats line (six digits)",
                   render([120000, 30000]), MS14_ADV16, BUDGET_SUMMARY_WIDE_PX)


def main() -> int:
    show_widths = "--widths" in sys.argv
    if show_widths:
        sys.argv.remove("--widths")
    result = unittest.main(exit=False).result
    if show_widths and result.wasSuccessful():
        print("T-id  worst text                                   font      px     budget")
        for tid, (text, font, w, budget) in RECORDS.items():
            print(f"{tid:<12} {text:<44} {font:<9} {w:>6.2f}  {budget:>6.1f}")
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
