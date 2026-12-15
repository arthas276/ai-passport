#!/usr/bin/env python3
"""Text width in px for the bundled LVGL Montserrat fonts (EAR BUDDY).

Layout tests measure labels with the advance widths of the font the firmware
actually builds:

    managed_components/lvgl__lvgl/src/font/lv_font_montserrat_<size>.c

so no budget depends on a hand-copied table. Only the cmap type LVGL's
converter emits for ASCII (FORMAT0_TINY) is handled; other ranges raise
NotImplementedError because this app draws ASCII only. Kerning is not
applied: Montserrat's kern classes contain widening pairs as well as
narrowing ones, so treat the result as an approximation of the rendered
width (well within 1 px for this app's strings); the budgets leave ample
margin on top.
"""

from functools import lru_cache
from pathlib import Path
import os
import re

ROOT = Path(__file__).resolve().parents[1]
# managed_components/ is build output (git-ignored): a fresh checkout that has
# not built yet points EAR_LVGL_FONT_DIR at a built tree's font folder.
FONT_DIR = Path(
    os.environ.get("EAR_LVGL_FONT_DIR")
    or ROOT / "managed_components" / "lvgl__lvgl" / "src" / "font"
)

_CMAP = re.compile(
    r"\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+),"
    r"\s*\.unicode_list = (\w+), \.glyph_id_ofs_list = (\w+),"
    r"\s*\.list_length = (\d+), \.type = (\w+)"
)


@lru_cache(maxsize=None)
def _advance16(size: int) -> dict[int, int]:
    src = (FONT_DIR / f"lv_font_montserrat_{size}.c").read_text(encoding="utf-8")
    dsc = re.search(
        r"lv_font_fmt_txt_glyph_dsc_t glyph_dsc\[\] = \{(.*?)\n\};", src, re.S
    )
    if not dsc:
        raise AssertionError(f"montserrat {size}: glyph_dsc not found")
    adv = [int(v) for v in re.findall(r"\.adv_w = (\d+)", dsc.group(1))]
    widths: dict[int, int] = {}
    for m in _CMAP.finditer(src):
        start, length, gid_start, _ul, _ofs, _n, ctype = m.groups()
        if ctype != "LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY":
            if ctype == "LV_FONT_FMT_TXT_CMAP_SPARSE_TINY":
                continue   # non-ASCII range; not measured
            raise NotImplementedError(f"unhandled cmap type {ctype}")
        start, length, gid_start = int(start), int(length), int(gid_start)
        for i in range(length):
            gid = gid_start + i
            if gid < len(adv):
                widths[start + i] = adv[gid]
    return widths


def width_px(size: int, text: str) -> float:
    """Advance width of text in montserrat_<size>, in px (no kerning)."""
    table = _advance16(size)
    missing = sorted({ch for ch in text if ord(ch) not in table})
    if missing:
        raise AssertionError(
            f"montserrat {size} has no glyph for {missing!r} in {text!r}"
        )
    return sum(table[ord(ch)] for ch in text) / 16.0


def assert_fits(size: int, text: str, budget_px: float, what: str = "") -> None:
    """Fail with a readable message when text is wider than budget_px."""
    w = width_px(size, text)
    if w > budget_px:
        raise AssertionError(
            f"{what or 'text'} {text!r} is {w:.2f} px at montserrat {size},"
            f" budget {budget_px:.0f} px"
        )


if __name__ == "__main__":
    import sys

    for arg in sys.argv[1:]:
        if ":" in arg:
            size, _, s = arg.partition(":")
            print(f"{size:>2} {s!r}: {width_px(int(size), s):.2f} px")
