import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / "main"
problems = []
CLOSING = "，。：、；！？」）"
OPENING = "（「《【"


def fail(message):
    problems.append(message)


def parse_font(path):
    text = path.read_text(encoding="utf-8")
    adv = [int(x) for x in re.findall(r"\.adv_w = (\d+)", text)]
    lists = {}
    for name, body in re.findall(r"static const uint16_t (unicode_list_\d+)\[\] = \{([^}]*)\};", text):
        lists[name] = [int(v) for v in body.split(",") if v.strip()]
    widths = {}
    cmap_re = re.compile(
        r"\.range_start = 0x([0-9A-Fa-f]+), \.range_length = (\d+), \.glyph_id_start = (\d+),"
        r"\s*\.unicode_list = (\w+), \.glyph_id_ofs_list = (\w+), \.list_length = (\d+)"
    )
    for m in cmap_re.finditer(text):
        start, length, gid, ulist = int(m.group(1), 16), int(m.group(2)), int(m.group(3)), m.group(4)
        if ulist == "NULL":
            for i in range(length):
                widths[start + i] = adv[gid + i]
        else:
            for i, off in enumerate(lists[ulist]):
                widths[start + off] = adv[gid + i]
    if len(widths) != len(adv) - 1:
        fail("%s: the cmap maps %d code points but the font has %d glyphs" % (path.name, len(widths), len(adv) - 1))
    return widths


def parse_metrics():
    text = (MAIN / "slang_font_metrics.h").read_text(encoding="utf-8")
    marks = [int(value, 16) for value in re.findall(r"X\(0x([0-9A-Fa-f]+)\)", text)]
    tables = {}
    for kind, size in (("ASCII", 16), ("ASCII", 20), ("MARKS", 16), ("MARKS", 20)):
        found = re.search(r"SLANG_ADV_%s_%d\[[^\]]*\] = \{([^}]*)\};" % (kind, size), text)
        if not found:
            fail("slang_font_metrics.h has no %s %dpx table" % (kind, size))
            continue
        tables[(kind, size)] = [int(v) for v in re.findall(r"\d+", found.group(1))]
    return marks, tables


def parse_constants():
    text = (MAIN / "slang_view.h").read_text(encoding="utf-8")
    return {name: int(value) for name, value in re.findall(r"#define (SLANG_\w+) (\d+)", text)}


def parse_catalog():
    header = (MAIN / "slang_core.h").read_text(encoding="utf-8")
    enum_body = header.split("typedef enum {", 1)[1].split("} slang_cat_t;", 1)[0]
    enums = [name for name in re.findall(r"\b(SLANG_CAT_[A-Z_]+)\b", enum_body) if name != "SLANG_CAT_COUNT"]
    text = (MAIN / "slang_core.c").read_text(encoding="utf-8")
    names = {}
    hints = {}
    for enum, name, hint in re.findall(r"\[(SLANG_CAT_[A-Z_]+)\] = \{\"([^\"]*)\", \"([^\"]*)\"\}", text):
        names[enum] = name
        hints[enum] = hint
    if list(names) != enums:
        fail("the category table order does not match the slang_cat_t enum order")
    start = text.index("static const slang_entry_t ENTRIES[] = {")
    body = text[start:text.index("#define ENTRY_COUNT", start)]
    entry_re = re.compile(r'\{"([^"]*)", "([^"]*)", "([^"]*)", "([^"]*)", "([^"]*)", (SLANG_CAT_[A-Z_]+)\}')
    entries = []
    last_cat = -1
    for title, reading, pinyin, short, gloss, enum in entry_re.findall(body):
        if enum not in enums:
            fail("entry %s names an unknown category %s" % (title, enum))
            continue
        if enums.index(enum) < last_cat:
            fail("entry %s is outside its category block" % title)
        last_cat = enums.index(enum)
        entries.append((title, reading, pinyin, short, gloss, names.get(enum, "")))
    return entries, enums, names, hints


def parse_ui_text():
    text = (MAIN / "slang_ui_text.h").read_text(encoding="utf-8")
    return dict(re.findall(r"#define (SLANG_T_\w+) \"([^\"]*)\"", text))


class Width:
    def __init__(self, font16, font20, marks, tables, label):
        self.font = {16: font16, 20: font20}
        self.marks = marks
        self.tables = tables
        self.label = label

    def char(self, code, size):
        raise NotImplementedError

    def text(self, string, size):
        return sum(self.char(ord(ch), size) for ch in string)


class FontWidth(Width):
    def char(self, code, size):
        table = self.font[size]
        if code not in table:
            fail("U+%04X %s is missing from slang_font_%d" % (code, chr(code), size))
            return 0
        return table[code] / 16.0


class FirmwareWidth(Width):
    def char(self, code, size):
        if 0x20 <= code < 0x7F:
            return self.tables[("ASCII", size)][code - 0x20] / 16.0
        if code in self.marks:
            return self.tables[("MARKS", size)][self.marks.index(code)] / 16.0
        return float(size)


def wrap_like_firmware(text, max_w, width_of):
    if width_of(text, 16) <= max_w:
        return [text]
    best = None
    for k in range(1, len(text)):
        head, tail = text[:k], text[k:]
        before, after = width_of(head, 16), width_of(tail, 16)
        if before > max_w or after > max_w:
            continue
        if tail[0] in CLOSING or head[-1] in OPENING:
            continue
        natural = head[-1] in CLOSING
        diff = abs(before - after)
        if best is None or (natural and not best[0]) or (natural == best[0] and diff <= best[1]):
            best = (natural, diff, k)
    if best is None:
        return [text]
    return [text[:best[2]], text[best[2]:]]


def main():
    font16 = parse_font(MAIN / "slang_font_16.c")
    font20 = parse_font(MAIN / "slang_font_20.c")
    marks, tables = parse_metrics()
    k = parse_constants()
    entries, enums, names, hints = parse_catalog()
    ui = parse_ui_text()
    if problems:
        for line in problems:
            print("FAIL: " + line)
        return 1

    for size, font in ((16, font16), (20, font20)):
        if len(tables[("MARKS", size)]) != len(marks):
            fail("the %dpx mark table has %d entries, the mark list has %d" % (size, len(tables[("MARKS", size)]), len(marks)))
        if len(tables[("ASCII", size)]) != 95:
            fail("the %dpx ASCII table has %d entries, expected 95" % (size, len(tables[("ASCII", size)])))
        for code, value in zip(range(0x20, 0x7F), tables[("ASCII", size)]):
            if code in font and font[code] != value:
                fail("metrics table disagrees with slang_font_%d for %s: table %s, font %s" % (size, chr(code), value, font[code]))
        for code, value in zip(marks, tables[("MARKS", size)]):
            if code in font and font[code] != value:
                fail("metrics table disagrees with slang_font_%d for U+%04X: table %s, font %s" % (size, code, value, font.get(code)))

    real = FontWidth(font16, font20, marks, tables, "font")
    firmware = FirmwareWidth(font16, font20, marks, tables, "firmware")
    worst = {}

    def shown(text, size, slot):
        font_w = real.text(text, size)
        if abs(font_w - firmware.text(text, size)) > 0.01:
            fail("the firmware width disagrees with the font for %r at %dpx: %.1f vs %.1f" % (text, size, firmware.text(text, size), font_w))
        worst[slot] = max(worst.get(slot, 0.0), font_w)
        return font_w

    sep = ui["SLANG_T_SEPARATOR"]
    for title, reading, pinyin, short, gloss, name in entries:
        if shown(title, 20, "title") > k["SLANG_TEXT_W"]:
            fail("title too wide: %s" % title)
        meta = pinyin if reading == title else (reading if pinyin.lower() == title.lower() else reading + sep + pinyin)
        if shown(meta, 16, "meta") > k["SLANG_TEXT_W"]:
            fail("meta line too wide: %s" % title)
        row = 2 * k["SLANG_CHIP_PAD"] + shown(name, 16, "tag")
        if short not in (title, reading):
            row += k["SLANG_ROW_GAP"] + shown(short, 16, "short")
        worst["tag row"] = max(worst.get("tag row", 0.0), row)
        if row > k["SLANG_ROW_W"]:
            fail("tag row too wide: %s" % title)
        lines = wrap_like_firmware(gloss, k["SLANG_GLOSS_W"], firmware.text)
        if len(lines) > 2:
            fail("gloss needs more than two lines: %s" % gloss)
        if len(lines) == 2:
            # a break between two ASCII alphanumerics splits a word (the China+
            # gloss once broke inside "China"): the firmware wraps on width only,
            # but the deck must not hand it a line pair that reads broken
            if re.match(r"[A-Za-z0-9]\Z", lines[0][-1]) and re.match(r"[A-Za-z0-9]\Z", lines[1][0]):
                fail("gloss breaks between two ASCII alphanumerics (%s|%s): %s" % (lines[0][-1], lines[1][0], gloss))
        for line in lines:
            if shown(line, 16, "gloss line") > k["SLANG_GLOSS_W"]:
                fail("gloss line too wide: %s" % line)

    for key in ("SLANG_T_HINT_BROWSE", "SLANG_T_PICK_LETTER", "SLANG_T_PICK_CATEGORY"):
        if shown(ui[key], 16, "hint row 1") > k["SLANG_HINT1_W"]:
            fail("%s is wider than the upper footer row" % key)
    for key in ("SLANG_T_HINT_LETTER", "SLANG_T_HINT_CATEGORY", "SLANG_T_HINT_JUMP", "SLANG_T_PICK_BACK"):
        if shown(ui[key], 16, "hint row 2") > k["SLANG_HINT2_W"]:
            fail("%s is wider than the lower footer row" % key)
    if shown("100%", 16, "battery") > k["SLANG_BATTERY_INK_W"]:
        fail("the battery readout is wider than its ink budget")
    position = shown("291/291", 16, "position")
    for head in [ui["SLANG_T_APP"], "W"] + list(names.values()):
        if shown(head + sep + "291/291", 16, "top bar") > k["SLANG_TOP_LEFT_W"]:
            fail("top bar text too wide: %s" % head)
        if shown(head + sep + "999" + ui["SLANG_T_UNIT"], 16, "top bar") > k["SLANG_TOP_LEFT_W"]:
            fail("top bar text too wide on a picker page: %s" % head)
    for text in list(hints.values()) + [ui["SLANG_T_LETTER_SUB"]]:
        if shown(text, 16, "picker line") > k["SLANG_TEXT_W"]:
            fail("picker text too wide: %s" % text)
    for name in names.values():
        if shown(name, 20, "picker headline") > k["SLANG_TEXT_W"]:
            fail("picker headline too wide: %s" % name)

    order = ["title", "meta", "tag row", "gloss line", "hint row 1", "hint row 2", "top bar"]
    print("Slang layout: %d entries, %d categories, %d glyphs at 16px; widest " % (len(entries), len(enums), len(font16)) +
          ", ".join("%s %.0fpx" % (slot, worst.get(slot, 0.0)) for slot in order))
    if problems:
        for line in problems:
            print("FAIL: " + line)
        print("Slang layout tests: %d problem(s)" % len(problems))
        return 1
    print("Slang layout tests: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
