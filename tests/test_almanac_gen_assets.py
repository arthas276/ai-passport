#!/usr/bin/env python3
"""Self-test for tools/almanac/gen_assets.mjs: the generator's own validation must
actually fire. Runs the script on a minimal copy of the repository in a temp
directory — tools/almanac/content.txt, tools/almanac/gen_assets.mjs and the
main/almanac*.c/h sources, but no font files: every case here must end before
the font stage, so a copy without them doubles as proof of that.

Cases: an up-to-date copy passes --check (exit 0); a stale almanac_content.c
fails --check (exit 1) without writing anything; a duplicated deck entry fails
a real run (exit non-zero, "duplicate" in the output, never reaching
lv_font_conv). With no node on PATH the whole file is reported as SKIPPED.
"""

from pathlib import Path
import hashlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

ROOT = Path(__file__).resolve().parents[1]
NODE = shutil.which("node")


def copy_minimum(dest: Path) -> None:
    for rel in ("tools/almanac/content.txt", "tools/almanac/gen_assets.mjs"):
        target = dest / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(ROOT / rel, target)
    main = dest / "main"
    main.mkdir()
    for source in sorted((ROOT / "main").glob("almanac*.[ch]")):
        if source.name.startswith("almanac_font_"):
            continue  # the font stage must never be reached in this self-test
        shutil.copy(source, main / source.name)


def tree_hashes(dest: Path) -> dict:
    out = {}
    for path in sorted(dest.rglob("*")):
        if path.is_file():
            out[str(path.relative_to(dest))] = hashlib.sha256(path.read_bytes()).hexdigest()
    return out


def run_gen(dest: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run([NODE, "tools/almanac/gen_assets.mjs", *args], cwd=dest,
                          capture_output=True, text=True, encoding="utf-8",
                          errors="backslashreplace")


@unittest.skipIf(NODE is None, "node not found; report it as not run")
class GenAssetsSelfTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="gen_assets_selftest_"))
        # a cleanup, not tearDown: it also runs when copy_minimum() raises below
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        copy_minimum(self.tmp)

    def test_fresh_copy_passes_check(self) -> None:
        # the committed tables are exactly what the deck rebuilds: --check is
        # green and its one output line is the freshness marker validate.sh prints
        run = run_gen(self.tmp, "--check")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("almanac_content.c is current", run.stdout)
        print(run.stdout.strip())

    def test_stale_content_fails_check_without_writing(self) -> None:
        # one wrong character in the generated table must trip the gate, and the
        # gate must stay read-only: every file hash identical before and after
        target = self.tmp / "main" / "almanac_content.c"
        text = target.read_text(encoding="utf-8")
        self.assertIn('"巡机房"', text)
        target.write_text(text.replace('"巡机房"', '"巡机房x"', 1), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp, "--check")
        self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
        self.assertIn("stale", run.stdout + run.stderr)
        self.assertEqual(tree_hashes(self.tmp), before, "--check must not write any file")

    def test_duplicate_deck_entry_fails_before_fonts(self) -> None:
        # the same text twice on one side must abort the real run with the
        # duplicate error - before the font stage, which the fontless copy
        # proves: reaching lv_font_conv would fail with "font file not found"
        deck = self.tmp / "tools" / "almanac" / "content.txt"
        lines = deck.read_text(encoding="utf-8").splitlines(keepends=True)
        start = next(i for i, line in enumerate(lines) if line.rstrip() == "1. 巡机房")
        end = next(i for i in range(start + 1, len(lines)) if re.match(r"^#{2,3} ", lines[i]))
        lines.insert(end, "27. 巡机房\n")
        deck.write_text("".join(lines), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp)
        combined = run.stdout + run.stderr
        self.assertNotEqual(run.returncode, 0, combined)
        self.assertIn("duplicate", combined)
        self.assertNotIn("font file not found", combined)
        self.assertEqual(tree_hashes(self.tmp), before,
                         "the duplicate must abort before anything is written")


if __name__ == "__main__":
    if NODE is None:
        print("gen_assets self-test: SKIPPED (node not found; report it as not run)")
        sys.exit(0)
    unittest.main()
