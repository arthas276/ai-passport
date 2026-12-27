#!/usr/bin/env python3
"""Self-test for tools/slang/gen_catalog.py: the generator's validation must
actually fire, and --check must stay read-only. Runs the script on a minimal
copy of the repository in a temp directory — tools/slang/catalog.json,
tools/slang/gen_catalog.py, main/slang_core.c and main/slang_core.h — which is
everything the generator reads or writes.

Cases: a fresh copy passes --check (exit 0); a table with one wrong character
fails --check (exit 1) without writing anything; a duplicate entry title fails
a real run (exit non-zero, "duplicate" in the output, slang_core.c untouched);
a gloss one code point over the cap fails with the field named in the output;
and a CRLF checkout (the way core.autocrlf hands files to a clean clone) still
passes --check and keeps its CRLF endings through a real run.
"""

from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

ROOT = Path(__file__).resolve().parents[1]
COPIED = ("tools/slang/catalog.json", "tools/slang/gen_catalog.py", "main/slang_core.c", "main/slang_core.h")


def copy_minimum(dest: Path) -> None:
    for rel in COPIED:
        target = dest / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(ROOT / rel, target)


def tree_hashes(dest: Path) -> dict:
    out = {}
    for path in sorted(dest.rglob("*")):
        if path.is_file():
            out[str(path.relative_to(dest))] = hashlib.sha256(path.read_bytes()).hexdigest()
    return out


def run_gen(dest: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, "tools/slang/gen_catalog.py", *args], cwd=dest,
        capture_output=True, text=True, encoding="utf-8", errors="backslashreplace",
        env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
    )


class GenCatalogSelfTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="gen_catalog_selftest_"))
        # a cleanup, not tearDown: it also runs when copy_minimum() raises below
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        copy_minimum(self.tmp)

    def test_fresh_copy_passes_check(self) -> None:
        # the committed table is exactly what the catalog rebuilds: --check is
        # green and its one output line is the freshness marker validate.sh prints
        run = run_gen(self.tmp, "--check")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("slang_core.c is current", run.stdout)
        print(run.stdout.strip())

    def test_stale_table_fails_check_without_writing(self) -> None:
        # one wrong character in the generated table must trip the gate, and the
        # gate must stay read-only: every file hash identical before and after
        core = self.tmp / "main" / "slang_core.c"
        text = core.read_text(encoding="utf-8")
        self.assertIn('"绝绝子", "绝绝子", "jjz"', text)
        core.write_text(text.replace('"绝绝子", "绝绝子", "jjz"', '"绝绝子", "绝绝子", "jxz"', 1), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp, "--check")
        self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
        self.assertIn("stale", run.stdout + run.stderr)
        self.assertEqual(tree_hashes(self.tmp), before, "--check must not write any file")

    def test_duplicate_title_fails_before_writing(self) -> None:
        # a second entry reusing a title must abort the real run with the
        # duplicate error - before anything is written, which the unchanged
        # hashes prove
        catalog = self.tmp / "tools" / "slang" / "catalog.json"
        text = catalog.read_text(encoding="utf-8")
        marker = '  "entries": [\n'
        self.assertIn(marker, text)
        duplicate = '    {"title": "绝绝子", "reading": "重复条目", "pinyin": "cf", "short": "重复", "gloss": "用来撞标题的重复条目。", "cat": 0},\n'
        catalog.write_text(text.replace(marker, marker + duplicate, 1), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp)
        combined = run.stdout + run.stderr
        self.assertNotEqual(run.returncode, 0, combined)
        self.assertIn("duplicate", combined)
        self.assertEqual(tree_hashes(self.tmp), before, "the duplicate must abort before anything is written")

    def test_overlong_gloss_names_the_field(self) -> None:
        # a gloss one code point over the 16 cap must fail and name the field;
        # slang_core.c must stay untouched
        catalog = self.tmp / "tools" / "slang" / "catalog.json"
        text = catalog.read_text(encoding="utf-8")
        gloss = "夸到词穷，也能带点玩笑。"
        self.assertIn(gloss, text)
        long_gloss = gloss[:-1] + "呀" * (17 - len(gloss)) + "。"
        self.assertEqual(len(long_gloss), 17)
        catalog.write_text(text.replace(gloss, long_gloss, 1), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp)
        combined = run.stdout + run.stderr
        self.assertNotEqual(run.returncode, 0, combined)
        self.assertIn("gloss", combined)
        self.assertEqual(tree_hashes(self.tmp), before, "an invalid catalog must not reach the table")

    def test_control_character_in_field_rejected(self) -> None:
        # a newline inside a field value (a JSON \n escape decodes to U+000A)
        # must be rejected by name: which entry, which field, which code point
        catalog = self.tmp / "tools" / "slang" / "catalog.json"
        text = catalog.read_text(encoding="utf-8")
        gloss = "夸到词穷，也能带点玩笑。"
        self.assertIn(gloss, text)
        catalog.write_text(text.replace(gloss, "夸到词穷，\\n也能带点玩笑。", 1), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp)
        combined = run.stdout + run.stderr
        self.assertNotEqual(run.returncode, 0, combined)
        self.assertIn("control character", combined)
        self.assertIn("U+000A", combined)
        self.assertIn('field "gloss"', combined)
        self.assertEqual(tree_hashes(self.tmp), before, "an invalid catalog must not reach the table")

    def test_empty_entries_rejected(self) -> None:
        # an entries list with zero items would render an empty table: refuse
        catalog = self.tmp / "tools" / "slang" / "catalog.json"
        data = json.loads(catalog.read_text(encoding="utf-8"))
        data["entries"] = []
        catalog.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp)
        combined = run.stdout + run.stderr
        self.assertNotEqual(run.returncode, 0, combined)
        self.assertIn("empty entries", combined)
        self.assertEqual(tree_hashes(self.tmp), before, "an invalid catalog must not reach the table")

    def test_non_string_gloss_clean_error(self) -> None:
        # "gloss": null must produce the named field error, not a traceback;
        # slang_core.c must stay untouched
        catalog = self.tmp / "tools" / "slang" / "catalog.json"
        text = catalog.read_text(encoding="utf-8")
        gloss = "夸到词穷，也能带点玩笑。"
        self.assertIn('"gloss": "%s"' % gloss, text)
        catalog.write_text(text.replace('"gloss": "%s"' % gloss, '"gloss": null', 1), encoding="utf-8")
        before = tree_hashes(self.tmp)
        run = run_gen(self.tmp)
        combined = run.stdout + run.stderr
        self.assertNotEqual(run.returncode, 0, combined)
        self.assertIn('field "gloss" must be a string', combined)
        self.assertNotIn("Traceback", combined)
        self.assertEqual(tree_hashes(self.tmp), before, "an invalid catalog must not reach the table")

    def to_crlf(self, rel: str) -> None:
        # simulate a clean checkout with core.autocrlf: every text file CRLF
        target = self.tmp / rel
        data = target.read_bytes().replace(b"\r\n", b"\n")
        target.write_bytes(data.replace(b"\n", b"\r\n"))

    def test_crlf_checkout_round_trip(self) -> None:
        # a clean checkout hands the generator CRLF files (repo sets
        # core.autocrlf and there is no .gitattributes); the patterns must
        # still match and a real run must keep the file's CRLF endings instead
        # of flipping slang_core.c to LF
        for rel in COPIED:
            self.to_crlf(rel)
        core = self.tmp / "main" / "slang_core.c"
        before = core.read_bytes()
        run = run_gen(self.tmp, "--check")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("slang_core.c is current", run.stdout)

        run = run_gen(self.tmp)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("slang_core.c written", run.stdout)
        data = core.read_bytes()
        self.assertEqual(data.count(b"\n"), data.count(b"\r\n"), "slang_core.c must keep CRLF endings, no bare LF")
        self.assertEqual(data, before, "an up-to-date CRLF file must come back byte-identical")
        run = run_gen(self.tmp, "--check")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
