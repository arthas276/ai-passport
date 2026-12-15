#!/usr/bin/env python3
"""EAR BUDDY answer-label width contract (v2.2).

Quiz answer tiles are 100x44 with a 92 px text budget at montserrat_20.
Every EAR_KINDS label - all 28 kinds after the v2.2 scales/cadences -
is measured with the advance widths of the font the firmware actually
builds, via tests/lv_font_width.py (EAR_LVGL_FONT_DIR points at a built
tree's font folder; see that module's docstring).
"""

from pathlib import Path
import re
import unittest

from lv_font_width import assert_fits

ROOT = Path(__file__).resolve().parents[1]
MAX_LABEL_PX = 92.0
# 18 frozen kinds (through v2.1) + 6 scales + 4 cadences (v2.2).
EXPECTED_LABELS = 28


def kind_labels() -> list[str]:
    src = (ROOT / "main" / "ear_model.c").read_text(encoding="utf-8")
    table = re.search(r"EAR_KINDS\[EAR_KIND_COUNT\]\s*=\s*\{(.*?)\n\};",
                      src, re.S)
    if not table:
        raise AssertionError("EAR_KINDS table not found in ear_model.c")
    labels = re.findall(r'"([^"]*)"', table.group(1))
    if len(labels) != EXPECTED_LABELS:
        raise AssertionError(
            f"expected {EXPECTED_LABELS} kind labels, found {len(labels)}")
    return labels


class LabelBudgetTest(unittest.TestCase):
    def test_every_kind_label_fits_the_tile_budget(self) -> None:
        labels = kind_labels()
        for label in labels:
            assert_fits(20, label, MAX_LABEL_PX, what="kind label")
        self.assertEqual(len(set(labels)), EXPECTED_LABELS)


if __name__ == "__main__":
    unittest.main()
