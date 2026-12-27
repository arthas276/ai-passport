#!/usr/bin/env python3
"""Generate the slang entry table in main/slang_core.c from tools/slang/catalog.json.

catalog.json is the single source of the word list: its entries carry the five
on-screen strings plus a category index (the position in the categories list,
which mirrors slang_cat_t), and this script renders the ENTRIES[] table from it,
grouped into category segments in slang_cat_t order with one /* name */ comment
per segment. The category table (CATS[]) stays hand-maintained in slang_core.c;
the generator reads it, cross-checks the JSON categories against it and borrows
its enum names and segment comments.

Validation mirrors tests/test_slang_core.c, all in code points: title, reading
and pinyin are at most 8, the short gloss at most 6, the gloss at most 16 and
ending with a full stop; the pinyin is lowercase ASCII; titles and glosses are
unique; every entry names a valid category; the total stays within
SLANG_MATCH_MAX, parsed from main/slang_core.h. Nothing is written unless every
check passes.

--check renders the table in memory and compares it against the file on disk
(line endings normalised on both sides) without writing anything: exit 0 when
the table is current, exit 1 with a hint to rerun this generator when it is
stale. Without arguments the script rewrites main/slang_core.c and prints one
summary line.

Line endings: all three inputs are read with CRLF normalised to LF before any
pattern runs, so a clean checkout with core.autocrlf (every text file handed
out as CRLF) works the same as an LF working tree. When rewriting, the file's
own ending is detected before the normalisation and the whole file is written
back with it, so a CRLF checkout stays CRLF instead of being flipped to LF.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CORE = ROOT / "main" / "slang_core.c"
HEADER = ROOT / "main" / "slang_core.h"
CATALOG = ROOT / "tools" / "slang" / "catalog.json"

BLOCK_OPEN = "static const slang_entry_t ENTRIES[] = {"
BLOCK_RE = re.compile(re.escape(BLOCK_OPEN) + r".*?^\};$", re.DOTALL | re.MULTILINE)
CATS_RE = re.compile(r"static const slang_cat_info_t CATS\[SLANG_CAT_COUNT\] = \{(.*?)\n\};", re.DOTALL)
CAT_ITEM_RE = re.compile(r"\[(SLANG_CAT_[A-Z_]+)\] = \{\"([^\"]*)\", \"([^\"]*)\"\}")
MATCH_MAX_RE = re.compile(r"^#define SLANG_MATCH_MAX (\d+)u?$", re.MULTILINE)
CONTROL_RE = re.compile(r"[\x00-\x1f\x7f]")

TITLE_CAP = 8
READING_CAP = 8
PINYIN_CAP = 8
SHORT_CAP = 6
GLOSS_CAP = 16
FULL_STOP = "\u3002"
PINYIN_RE = re.compile(r"[a-z][a-z0-9]*\Z")
REQUIRED_KEYS = ("title", "reading", "pinyin", "short", "gloss", "cat")


def read_source(path: Path) -> tuple:
    """Read a UTF-8 source with CRLF normalised to LF so every pattern here can
    anchor on a bare newline. Also reports whether the file on disk uses CRLF,
    so a rewrite can keep that ending (a clean checkout with core.autocrlf
    hands every text file out as CRLF).

    Known limitation: the ending is detected on the whole file, so one stray
    CRLF anywhere flips the entire rewrite to CRLF; that never shows up in a
    commit here because the blob is LF and core.autocrlf normalises it back."""
    raw = path.read_bytes().decode("utf-8")
    return raw.replace("\r\n", "\n"), "\r\n" in raw


def parse_cats(text: str) -> list:
    found = CATS_RE.search(text)
    if not found:
        raise SystemExit("gen_catalog: no CATS table in slang_core.c")
    cats = CAT_ITEM_RE.findall(found.group(1))
    if not cats:
        raise SystemExit("gen_catalog: no categories inside the CATS table")
    return cats


def parse_match_max(text: str) -> int:
    found = MATCH_MAX_RE.search(text)
    if not found:
        raise SystemExit("gen_catalog: no SLANG_MATCH_MAX in slang_core.h")
    return int(found.group(1))


def validate(catalog: dict, cats: list, match_max: int) -> list:
    errors = []
    categories = catalog.get("categories")
    entries = catalog.get("entries")
    if not isinstance(categories, list) or not categories:
        errors.append("catalog.json has no categories list")
        categories = []
    if not isinstance(entries, list):
        errors.append("catalog.json has no entries list")
        entries = []
    elif not entries:
        errors.append("catalog.json has an empty entries list")
    if categories and len(categories) != len(cats):
        errors.append("catalog.json lists %d categories, slang_core.c has %d" % (len(categories), len(cats)))
    for index, (category, cat) in enumerate(zip(categories, cats)):
        enum, name, hint = cat
        for key, want in (("enum", enum), ("name", name), ("hint", hint)):
            got = category.get(key) if isinstance(category, dict) else None
            if got != want:
                errors.append(
                    "category %d: catalog.json %s is %r, slang_core.c says %r" % (index, key, got, want)
                )
    titles = set()
    glosses = set()
    for number, entry in enumerate(entries):
        if not isinstance(entry, dict):
            errors.append("entry %d must be a JSON object" % number)
            continue
        for key in REQUIRED_KEYS:
            if key not in entry:
                errors.append("entry %d: missing %s" % (number, key))
        if any(key not in entry for key in REQUIRED_KEYS):
            continue
        title = entry["title"]
        if isinstance(title, str):
            label = 'entry %d "%s"' % (number, title)
        else:
            label = "entry %d %r" % (number, title)
        fields = (
            ("title", title, TITLE_CAP),
            ("reading", entry["reading"], READING_CAP),
            ("pinyin", entry["pinyin"], PINYIN_CAP),
            ("short", entry["short"], SHORT_CAP),
            ("gloss", entry["gloss"], GLOSS_CAP),
        )
        if "src" in entry:  # src is optional provenance, checked when present
            fields += (("src", entry["src"], None),)
        for key, value, cap in fields:
            if not isinstance(value, str):
                errors.append('%s: field "%s" must be a string' % (label, key))
                continue
            if not value:
                errors.append("%s: %s must be a non-empty string" % (label, key))
                continue
            if cap is not None and len(value) > cap:
                errors.append("%s: %s is %d code points, over the %d limit" % (label, key, len(value), cap))
            if '"' in value or "\\" in value:
                errors.append("%s: %s holds a quote or backslash, which the C table cannot take" % (label, key))
            control = sorted({ord(ch) for ch in CONTROL_RE.findall(value)})
            if control:
                errors.append('%s: field "%s" holds control characters (%s)'
                              % (label, key, ", ".join("U+%04X" % code for code in control)))
        if not isinstance(entry["gloss"], str) or entry["gloss"][-1:] != FULL_STOP:
            errors.append("%s: gloss must end with %s" % (label, FULL_STOP))
        if not isinstance(entry["pinyin"], str) or not PINYIN_RE.fullmatch(entry["pinyin"]):
            errors.append('%s: pinyin must be lowercase ascii, got "%s"' % (label, entry["pinyin"]))
        if title in titles:
            errors.append("%s: duplicate title" % label)
        titles.add(title)
        if entry["gloss"] in glosses:
            errors.append("%s: duplicate gloss" % label)
        glosses.add(entry["gloss"])
        cat = entry["cat"]
        if isinstance(cat, bool) or not isinstance(cat, int) or not 0 <= cat < len(cats):
            errors.append("%s: cat %r is outside 0..%d" % (label, cat, len(cats) - 1))
    if len(entries) > match_max:
        errors.append("%d entries exceed SLANG_MATCH_MAX = %d" % (len(entries), match_max))
    return errors


def render(cats: list, entries: list) -> str:
    lines = [BLOCK_OPEN]
    current = None
    for entry in entries:
        cat = entry["cat"]
        if cat != current:
            if current is not None:
                lines.append("")
            lines.append("    /* %s */" % cats[cat][1])
            current = cat
        lines.append(
            '    {"%s", "%s", "%s", "%s", "%s", %s},'
            % (entry["title"], entry["reading"], entry["pinyin"], entry["short"], entry["gloss"], cats[cat][0])
        )
    lines.append("};")
    return "\n".join(lines)


def replace_block(text: str, block: str) -> str:
    found = BLOCK_RE.search(text)
    if not found:
        raise SystemExit("gen_catalog: no ENTRIES table in slang_core.c")
    return text[: found.start()] + block + text[found.end() :]


def main() -> int:
    parser = argparse.ArgumentParser(description="Regenerate the ENTRIES table in main/slang_core.c.")
    parser.add_argument("--check", action="store_true", help="compare against disk without writing")
    args = parser.parse_args()

    core_text, core_crlf = read_source(CORE)
    cats = parse_cats(core_text)
    header_text, _ = read_source(HEADER)
    match_max = parse_match_max(header_text)
    catalog_text, _ = read_source(CATALOG)
    catalog = json.loads(catalog_text)
    entries = catalog.get("entries") or []

    errors = validate(catalog, cats, match_max)
    if errors:
        for message in errors:
            print("catalog: %s" % message, file=sys.stderr)
        return 1

    # One segment per category, in slang_cat_t order; within a segment the JSON
    # order stands. sorted() is stable, so this is exactly that grouping.
    block = render(cats, sorted(entries, key=lambda entry: entry["cat"]))
    if args.check:
        # both sides are the normalised text, so the comparison ignores endings
        found = BLOCK_RE.search(core_text)
        if found and found.group(0) == block:
            print("slang_core.c is current: %d entries in %d categories" % (len(entries), len(cats)))
            return 0
        print("slang_core.c is stale: run python3 tools/slang/gen_catalog.py to refresh the entry table")
        return 1

    new_text = replace_block(core_text, block)
    if core_crlf:
        # keep the file's own ending: a CRLF checkout must not turn into LF
        new_text = new_text.replace("\n", "\r\n")
    CORE.write_bytes(new_text.encode("utf-8"))
    print("slang_core.c written: %d entries in %d categories" % (len(entries), len(cats)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
