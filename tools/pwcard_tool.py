#!/usr/bin/env python3
"""pwcard_tool.py - manage the password-card app over the device's USB link console.

Usage:
  python tools/pwcard_tool.py --port COM3 list
  python tools/pwcard_tool.py --port COM3 add "GITHUB" PW 3 C 16
  python tools/pwcard_tool.py --port COM3 set "GITHUB" PIN 5 J 6
  python tools/pwcard_tool.py --port COM3 del "GITHUB"
  python tools/pwcard_tool.py --port COM3 export                  # backup text, seed in clear!
  python tools/pwcard_tool.py --port COM3 export --out backup.txt
  python tools/pwcard_tool.py --port COM3 restore backup.txt      # seed needs an OK press on the device
  python tools/pwcard_tool.py --port COM3 card                    # print the 8x10 grid as text
  python tools/pwcard_tool.py --port COM3 card --out wallet.html            # printable card-sized HTML
  python tools/pwcard_tool.py --port COM3 card --out wallet.html --crc a3   # footer "校验 a3"
  python tools/pwcard_tool.py --port COM3 batch cmds.txt          # console lines or backup, ONE port open

A site stores "row + column + length + mode + name" only; the password
or PIN is derived from the card on the device. Names are A-Z 0-9 "-. "
with ASCII lowercase folded to upper, trimmed, runs of spaces folded to
one, at most 8 characters; rows are 1-8, columns A-J; lengths are 4-16
(PW) or 4-6 (PIN). The device processes commands only while its PC-link
page is open -- input that arrived while the page was closed is
discarded when the page opens, so a command sent then is not executed
later -- and the same USB port also carries firmware logs, so
non-protocol lines are ignored.

`restore`/`batch` accept backup files directly: "PWCARD 1" headers,
"SEED ..."/"SITE ..." rows and "OK EXPORT n" terminators are validated
(header version and the row count must match) and mapped to SEED and
ADD-or-SET commands; the whole file is validated before the serial port
is opened. Before the sites are sent, a LIST preflight collects the
names already stored on the device: a backup site whose name is already
stored is restored with SET (in-place overwrite) instead of ADD, so a
re-run after an interrupted restore converges instead of stopping on
"ERR 名称重复". The SEED command waits for the user to press OK on the
device: hosts must allow 75 s before timing out.

Any "ERR ..." reply from the device (e.g. storage unavailable) prints
the reason on stderr and fails the run with exit status 2. A reply that
does not match the command it answers (a leftover answer from an
interrupted run, or rows lost in transit) fails with a non-zero exit
status too. One process holds one serial connection for every command
it runs, so a batch never re-opens the port (re-opening resets the
ESP32-C3 on Windows). Commands that send one line
(`add`/`set`/`del`/`list`) print that line instead when --port is
omitted. --port needs pyserial.
"""
import argparse
import re
import sys
import time

NAME_MAX = 8
MODES = ("PW", "PIN")
MODE_LENGTHS = {"PW": (4, 16), "PIN": (4, 6)}
COLS = "ABCDEFGHIJ"
# the card's 55 unambiguous characters (main/pw_core.c PW_ALPHABET):
# lowercase without i/l/o, uppercase without I/O, digits without 0/1.
ALPHABET = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789"

DEFAULT_TIMEOUT = 8.0
LIST_TIMEOUT = 15.0
SEED_TIMEOUT = 75.0  # SEED waits for the user to press OK on the device
WRITE_TIMEOUT = 5.0  # the device buffers only a few hundred bytes of input
                     # while its link page is closed; a full buffer must fail
                     # with a clear error instead of hanging the tool forever

CONSOLE_COMMANDS = ("ADD", "SET", "DEL", "LIST", "CARD", "EXPORT")

# a-z -> A-Z, nothing else: the device's case folding only ever maps ASCII
# letters. str.upper() would rewrite non-ASCII letters into illegal-looking
# ones ("ß" stays "ß" here, "ı" is not turned into "I") and silently change
# a name or seed the device would have rejected.
_ASCII_UPPER = str.maketrans("abcdefghijklmnopqrstuvwxyz",
                             "ABCDEFGHIJKLMNOPQRSTUVWXYZ")

# legal in tool input before folding: ASCII letters fold to upper, so a
# hand-typed or hand-edited lowercase name is accepted and stored upper
NAME_CHARS = set("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-. ")

EXPORT_TERMINATOR_RE = re.compile(r"^OK EXPORT (\d+)$")
LIST_TERMINATOR_RE = re.compile(r"^OK LIST (\d+)$")
CARD_ROW_RE = re.compile(r"^CARD ([1-8]) ([%s]{10})$" % ALPHABET)
# "ERR 忙" means the device's UI lock did not clear in its grace period and
# the store is untouched: safe to wait a second and resend the same line
BUSY_TERM_RE = re.compile(r"^ERR 忙\s*$")
# any run of 8+ hex characters after "SEED" is seed material: full lines,
# truncated lines and the hex fragments an error message may echo back
SEED_MASK_RE = re.compile(r"(?i)(SEED\s+)[0-9a-fA-F]{8,}")
SEED_MASK = "<已遮蔽>"
REPLY_MISMATCH_HINT = "应答与指令不符（设备上可能有上一条指令的应答残留）"
EMPTY_NAME_SETDEL_MSG = ("空名站点无法通过联机 SET/DEL 修改或删除：设备按名称精确"
                         "定位站点，无法定位空名站点；请在设备上改名或删除")

# the reply buffer and reply-line caps keep a firmware log flood from
# growing without bound before the timeout fires (L10); the largest
# legitimate reply (a full EXPORT) stays far below both
RX_BUF_LIMIT = 16384
RX_DATA_LIMIT = 512

ERR_HINTS = (
    ("忙", "设备界面正忙（菜单或向导未退出），稍候重试"),
    ("名称重复", "设备上已有同名站点：restore 会自动改用 SET 覆盖，add 请先改名或删除"),
    ("站点已满", "设备站点已存满，请先删除一些站点"),
    ("无此站点", "设备上没有这个名称的站点（注意首尾空格）"),
    ("种子非法", "种子必须是 32 位十六进制且不全为零"),
    ("已取消", "设备上按了取消，种子未更换"),
    ("存储不可用", "设备存储读写失败，请重试；反复出现请检查设备"),
    ("保存失败", "设备存储写入失败，请重试"),
)


def ascii_upper(text):
    """ASCII-only uppercasing, matching the device instead of str.upper()."""
    return text.translate(_ASCII_UPPER)


def validate_site_name(name):
    """Device-side rules for a site name: ASCII letters (folded to upper
    on the way in), digits, "-. " and spaces, at least one non-space
    character, at most NAME_MAX characters after trimming. A name the
    device kept with leading/trailing or doubled spaces (" A", "A  B") is
    still legal here -- it only gets folded on the way back in (see
    sanitize_name and warn_space_names)."""
    stripped = name.strip()
    if not stripped:
        raise ValueError("site name is empty: %r" % name)
    illegal = sorted({ch for ch in stripped if ch not in NAME_CHARS})
    if illegal:
        raise ValueError("site name has illegal characters %r: %r"
                         % ("".join(illegal), name))
    if len(stripped) > NAME_MAX:
        raise ValueError("site name is longer than %d characters: %r"
                         % (NAME_MAX, stripped))


def sanitize_name(raw):
    """Normalize a hand-typed name the way an outgoing ADD/SET/DEL line
    does: ASCII a-z -> A-Z, runs of spaces folded to one, ends trimmed,
    then the device's charset and length rules. Nothing is rewritten
    silently beyond that: anything the device would reject is rejected
    here, before the port is opened."""
    name = re.sub(" +", " ", ascii_upper(raw).strip())
    validate_site_name(name)
    return name


def check_mode(raw):
    mode = ascii_upper(raw)
    if mode not in MODES:
        raise ValueError("mode=%s; use PW or PIN" % raw)
    return mode


def check_row(raw):
    if not re.fullmatch(r"[1-8]", raw):
        raise ValueError("row=%s; use 1-8" % raw)
    return int(raw)


def check_col(raw):
    col = ascii_upper(raw)
    if not re.fullmatch(r"[A-J]", col):
        raise ValueError("col=%s; use A-J" % raw)
    return col


def check_length(raw, mode):
    # ASCII digits only: int() would also accept "１" or Arabic-Indic
    # digits, which the device would reject as an illegal parameter.
    if not re.fullmatch(r"[0-9]+", raw):
        raise ValueError("length=%s; use a decimal number" % raw)
    length = int(raw)
    lo, hi = MODE_LENGTHS[mode]
    if not lo <= length <= hi:
        raise ValueError("length=%d; %s needs %d-%d" % (length, mode, lo, hi))
    return length


def site_tuple(name, mode, row, col, length):
    """Validate and normalize the five site arguments into the canonical
    strings of an outgoing ADD/SET line."""
    name = sanitize_name(name)
    mode = check_mode(mode)
    row = check_row(row)
    col = check_col(col)
    length = check_length(length, mode)
    return name, mode, str(row), col, str(length)


def build_site_line(verb, site):
    return verb + " " + " ".join(site)


def crc8(data):
    """CRC-8, polynomial 0x07, init 0x00, not reflected: the checksum the
    device appends to the exported seed ("123456789" -> 0xF4)."""
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def check_seed(hex_text, crc_text=None):
    """Validate a seed given as 32 hex digits with an optional 2-digit
    CRC hex; return the canonical lowercase "hex[ crc]" text. Rejects
    non-hex input, wrong lengths and the all-zero seed the device would
    answer with ERR 种子非法."""
    if not re.fullmatch(r"[0-9a-fA-F]{32}", hex_text or ""):
        raise ValueError("seed is not 32 hex digits: %r" % hex_text)
    seed = bytes.fromhex(hex_text)
    if seed == b"\x00" * 16:
        raise ValueError("seed is all zeroes; the device would refuse it")
    if crc_text is not None:
        if not re.fullmatch(r"[0-9a-fA-F]{2}", crc_text):
            raise ValueError("seed CRC is not 2 hex digits: %r" % crc_text)
        computed = crc8(seed)
        if int(crc_text, 16) != computed:
            raise ValueError("seed CRC %s does not match the computed %02X"
                             % (crc_text, computed))
        return hex_text.lower() + " " + crc_text.lower()
    return hex_text.lower()


def mask_seed_text(text):
    """Mask seed material in anything the tool echoes to the console
    (restore/batch transcripts, timeout messages): a full or truncated
    "SEED <hex>[ <crc>]" line becomes "SEED <已遮蔽>[ <crc>]", so a
    redirected transcript or a pasted error message cannot leak the seed
    (M7/L10)."""
    return SEED_MASK_RE.sub(lambda m: m.group(1) + SEED_MASK, text)


def parse_site_row(line, what="SITE", allow_empty=False):
    """Parse "<WHAT> <name> <mode> <row> <col> <length>" -- the name is
    everything before the last four tokens and may contain spaces,
    including the leading/trailing/doubled ones a device keyboard can
    keep. With allow_empty=True the name may also be empty: the device
    can save an unnamed site and the row then looks like "SITE  PW 3 C 8"
    (M2). Returns (name, mode, row, col, length); raises ValueError on
    any illegal part (an empty name only passes with allow_empty)."""
    prefix = what + " "
    if ascii_upper(line[:len(prefix)]) == prefix:
        body = line[len(prefix):]
    else:
        parts = line.split(None, 1)  # unusual verb case; spaces lost anyway
        body = parts[1] if len(parts) > 1 else ""
    fields = body.rsplit(" ", 4)
    if len(fields) != 5:
        raise ValueError("%s row needs a name plus mode/row/col/length: %r"
                         % (what, line[:60]))
    name = fields[0]
    mode = check_mode(fields[1])
    row = check_row(fields[2])
    col = check_col(fields[3])
    length = check_length(fields[4], mode)
    if allow_empty and not name.strip():
        return name, mode, row, col, length
    validate_site_name(name)
    return name, mode, row, col, length


def parse_list_row(line):
    """A "LIST <index> <name> <mode> <row> <col> <length>" reply row ->
    the site name: "" for an unnamed site (M2), None for any line that is
    not a LIST row (firmware logs interleaved on the shared port). The
    index is split off first; splitting the rest from the right keeps
    spaces inside the name intact."""
    if not line.startswith("LIST "):
        return None
    fields = line[len("LIST "):].rsplit(" ", 4)
    if len(fields) != 5:
        return None
    try:
        mode = check_mode(fields[1])
        check_row(fields[2])
        check_col(fields[3])
        check_length(fields[4], mode)
    except ValueError:
        return None
    head = fields[0]
    return head.split(" ", 1)[1] if " " in head else ""


def collect_export(data, term):
    """EXPORT reply -> backup source lines (header, SEED, SITE rows, in
    reply order, kept verbatim). The terminator must be exactly
    "OK EXPORT n" and every row must check out; BLE fragment loss or
    serial overrun drops whole lines, so the count is what exposes a
    truncation. Firmware log lines interleaved in the reply carry none of
    the PWCARD/SEED/SITE prefixes and are ignored. An empty site name is
    accepted (M2, reported by warn_unnamed_sites). Raises ValueError on
    anything incomplete or inconsistent."""
    match = EXPORT_TERMINATOR_RE.match(term)
    if not match:
        raise ValueError('EXPORT reply has no "OK EXPORT n" terminator: %r'
                         % term)
    header = None
    seed = None
    sites = []
    for line in data:
        if line.startswith("PWCARD"):
            if header is not None:
                raise ValueError("EXPORT reply has more than one PWCARD header")
            if line != "PWCARD 1":
                raise ValueError("unsupported backup header: %r" % line[:40])
            header = line
        elif line.startswith("SEED "):
            if seed is not None:
                raise ValueError("EXPORT reply has more than one SEED line")
            tokens = line.split()
            if len(tokens) != 3:
                raise ValueError("SEED line needs 32 hex digits and a "
                                 "2-digit CRC: %r" % line[:60])
            check_seed(tokens[1], tokens[2])  # raises on bad hex/CRC/zeroes
            seed = line
        elif line.startswith("SITE "):
            parse_site_row(line, allow_empty=True)  # raises on a broken row
            sites.append(line)
    if header is None:
        raise ValueError('EXPORT reply has no "PWCARD 1" header')
    if seed is None:
        raise ValueError("EXPORT reply has no SEED line")
    reported = int(match.group(1))
    if len(sites) != reported:
        raise ValueError("EXPORT reply incomplete: received %d site row(s), "
                         "the device reported %d" % (len(sites), reported))
    return [header, seed] + sites


def warn_unnamed_sites(site_lines):
    """Non-fatal stderr warning for the unnamed sites a device keyboard
    can save (M2): the backup keeps their rows verbatim, but the link
    protocol addresses sites by name, so they can neither be restored,
    SET nor DEL from the host."""
    unnamed = 0
    for line in site_lines:
        if not parse_site_row(line, allow_empty=True)[0].strip():
            unnamed += 1
    if unnamed:
        print("warning: %d 个站点名为空（设备键盘可能存出空名站点），已原样保留在"
              "备份里；恢复时将跳过，联机 SET/DEL 也无法定位它们" % unnamed,
              file=sys.stderr)


def warn_space_names(site_lines):
    """Non-fatal stderr warning for exported site names that keep
    leading/trailing or doubled spaces: an ADD/SET line folds them away,
    so restoring the backup would store a different name. The exported
    rows themselves are never changed."""
    renamed = []
    for line in site_lines:
        name = parse_site_row(line, allow_empty=True)[0]
        cleaned = re.sub(" +", " ", name).strip()
        if cleaned != name:
            renamed.append((name, cleaned))
    if renamed:
        print("warning: %d site name(s) will change when this backup is "
              "restored (leading/trailing/doubled spaces are folded):"
              % len(renamed), file=sys.stderr)
        for old, new in renamed:
            print("warning: %r -> %r" % (old, new), file=sys.stderr)


def collect_card(data, term):
    """CARD reply -> the 8 card rows. The terminator must be exactly
    "OK CARD"; exactly one row per number 1-8 must arrive and every row
    must be 10 characters of the card alphabet. Raises ValueError on
    anything incomplete or out of bounds."""
    if term != "OK CARD":
        raise ValueError('CARD reply has no "OK CARD" terminator: %r' % term)
    found = {}
    for line in data:
        if not line.startswith("CARD "):
            continue  # firmware log line
        match = CARD_ROW_RE.match(line)
        if not match:
            raise ValueError("malformed CARD row (bad number or a "
                             "character outside the card alphabet): %r"
                             % line[:40])
        number = int(match.group(1))
        if number in found:
            raise ValueError("duplicate CARD row %d" % number)
        found[number] = match.group(2)
    rows = []
    for number in range(1, 9):
        if number not in found:
            raise ValueError("CARD reply incomplete: missing row %d "
                             "(received %d row(s))"
                             % (number, len(found)))
        rows.append(found[number])
    return rows


CARD_TEMPLATE = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<title>密码卡</title>
<style>
@page {{ size: 85.6mm 54mm; margin: 0; }}
html, body {{ margin: 0; padding: 0; }}
body {{ background: #e9e9e9; min-height: 100vh; display: flex; align-items: center; justify-content: center;
       font-family: system-ui, "Segoe UI", "PingFang SC", "Microsoft YaHei", sans-serif; }}
.noprint {{ position: fixed; top: 8px; left: 0; right: 0; text-align: center; font-size: 13px; color: #555; }}
.card {{ width: 85.6mm; height: 54mm; box-sizing: border-box; background: #fff; color: #000;
        border: 1px solid #333; border-radius: 3mm; padding: 3mm; display: flex; flex-direction: column; }}
.card h1 {{ margin: 0 0 1mm; font-size: 4.2mm; line-height: 1.1; letter-spacing: 1.5mm; font-weight: 700; color: #000; }}
.card table {{ width: 100%; border-collapse: collapse; table-layout: fixed; }}
.card th, .card td {{ padding: 0; text-align: center; }}
.card thead th {{ font-size: 2.4mm; line-height: 1.3; color: #555; font-weight: 600; }}
.card tbody th {{ font-size: 2.4mm; line-height: 1.3; color: #555; font-weight: 600; width: 4mm; }}
.card td {{ font-size: 3.4mm; line-height: 1.3; font-weight: 600;
           font-family: Arial, "Helvetica Neue", Helvetica, sans-serif; }}
.card .foot {{ margin-top: 0.8mm; font-size: 2.2mm; line-height: 1.3; color: #333; text-align: right; }}
@media print {{ body {{ background: #fff; display: block; min-height: 0; }} .noprint {{ display: none; }} }}
</style>
</head>
<body>
<div class="noprint">打印时选择纸张 85.6×54 mm（名片/银行卡）、缩放 100%、无边距</div>
<div class="card">
<h1>密码卡</h1>
<table>
<thead><tr><th></th>{cols}</tr></thead>
<tbody>
{rows}
</tbody>
</table>
{foot}
</div>
</body>
</html>
"""


def card_html(rows, crc=None):
    """The 8x10 grid as one self-contained printable HTML file (the same
    structure and CSS the BLE page's print view uses). The card carries
    the grid only: a seed never appears anywhere on it. The optional crc
    (two lowercase hex digits, from --crc) adds the "校验 xx" footer."""
    cols = "".join("<th>%s</th>" % c for c in COLS)
    body = "\n".join(
        "<tr><th>%d</th>%s</tr>"
        % (number, "".join("<td>%s</td>" % ch for ch in row))
        for number, row in enumerate(rows, 1))
    foot = '<div class="foot">校验 %s</div>' % crc if crc else ""
    return CARD_TEMPLATE.format(cols=cols, rows=body, foot=foot)


def rebuild_console_line(verb, line):
    """Validate a passthrough console command's arguments and return the
    line in canonical single-space form, so the device's parser (which
    splits on single spaces) accepts it: ADD/SET/DEL names go through the
    same normalization and checks as the add/set/del subcommands (L7);
    LIST/CARD/EXPORT pass through verbatim. Raises ValueError on bad
    arguments, before the port is opened."""
    tokens = line.split()
    if verb in ("ADD", "SET"):
        # the name may contain spaces: the device (and parse_site_row)
        # read the last four tokens as "mode row col length"
        if len(tokens) < 6:
            raise ValueError("%s needs NAME MODE ROW COL LENGTH: %r"
                             % (verb, line[:60]))
        site = site_tuple(" ".join(tokens[1:-4]), tokens[-4], tokens[-3],
                          tokens[-2], tokens[-1])
        return build_site_line(verb, site)
    if verb == "DEL":
        if len(tokens) < 2:
            raise ValueError("DEL needs a site name: %r" % line[:60])
        return "DEL " + sanitize_name(" ".join(tokens[1:]))
    if len(tokens) != 1:  # LIST/CARD/EXPORT take no arguments
        raise ValueError("%s takes no arguments: %r" % (verb, line[:60]))
    return line


def batch_command(raw):
    """Map one batch/backup line to (kind, payload), or None to skip it.
    kind is "seed" for a SEED line (needs the device-side OK press and
    the long timeout), "site" for a SITE row (the normalized arguments;
    the runner picks ADD or SET after the preflight LIST) and "send" for
    a console command. Blank lines and comments are skipped, the
    "PWCARD 1" header is skipped (the planner validates the version), an
    empty-name SITE row is skipped with a warning (the link protocol
    cannot address an unnamed site, M2). Raises SystemExit on an invalid
    or unrecognized line."""
    line = raw.strip()
    if not line or line.startswith("#"):
        return None
    verb = ascii_upper(line.split(None, 1)[0])
    if verb == "PWCARD":
        return None  # backup header line; the planner validates the version
    try:
        if verb == "SITE":
            name, mode, row, col, length = parse_site_row(line, allow_empty=True)
            if not name.strip():
                print("warning: 已跳过空名站点行 %r（设备联机协议无法定位空名站点）"
                      % line[:60], file=sys.stderr)
                return None
            # the same fold an outgoing ADD/SET line does: case folded to
            # upper, marginal spaces dropped (export warns about it)
            return ("site", (sanitize_name(name), mode, str(row), col,
                             str(length)))
        if verb == "SEED":
            tokens = line.split()
            if len(tokens) not in (2, 3):
                raise ValueError("SEED needs 32 hex digits and an optional "
                                 "2-digit CRC: %r" % line[:60])
            body = check_seed(tokens[1], tokens[2] if len(tokens) == 3 else None)
            return ("seed", "SEED " + body)
        if verb in CONSOLE_COMMANDS:
            return ("send", rebuild_console_line(verb, line))
    except ValueError as exc:
        raise SystemExit(str(exc))
    raise SystemExit("unrecognized batch line: %r" % line[:60])


def plan_lines(raw_lines):
    """Whole batch/backup file -> [(kind, payload)] in file order.
    "PWCARD 1" headers and "OK EXPORT n" terminators are checked (version
    1, the count matching the SITE rows before them) but not sent, so a
    complete export file can be fed to restore and batch alike (M4).
    SITE rows become site payloads, SEED lines are validated for the 75 s
    device-side OK wait, and console commands pass through normalized.
    The first invalid line raises, so nothing is sent from a partly valid
    file. Site names that would change by space folding draw a stderr
    warning (L2)."""
    items = []
    site_lines = []
    site_count = 0
    for number, raw in enumerate(raw_lines, 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        verb = ascii_upper(line.split(None, 1)[0])
        if verb == "PWCARD":
            if line != "PWCARD 1":
                raise SystemExit("line %d: unsupported backup header %r"
                                 % (number, line[:40]))
            continue
        if EXPORT_TERMINATOR_RE.match(line):
            reported = int(line.split()[2])
            if reported != site_count:
                raise SystemExit("line %d: OK EXPORT %d does not match the "
                                 "%d SITE row(s) before it"
                                 % (number, reported, site_count))
            continue
        if verb == "SITE":
            site_count += 1  # the device counts unnamed rows too
            site_lines.append(line)
        mapped = batch_command(line)
        if mapped is not None:
            items.append(mapped)
    if site_lines:
        warn_space_names(site_lines)
    return items


def open_link(port, baud):
    try:
        import serial
    except ImportError:
        raise SystemExit("未安装 pyserial，无法访问串口；请先安装："
                         "pip install pyserial")
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.5
    ser.write_timeout = WRITE_TIMEOUT
    # default assert levels would reset the ESP32-C3 on Windows: both
    # control lines must be de-asserted *before* open()
    ser.dtr = False
    ser.rts = False
    try:
        ser.open()
    except OSError as exc:
        raise SystemExit("无法打开串口 %s：%s（端口可能不存在或已被占用）"
                         % (port, exc))
    ser.reset_input_buffer()
    ser._pw_rxbuf = b""
    return ser


def exchange(ser, line, timeout=DEFAULT_TIMEOUT):
    """Send one console line; return (terminator, data lines before it)."""
    buf = getattr(ser, "_pw_rxbuf", b"")
    data = []
    try:
        try:
            ser.write((line + "\n").encode("utf-8"))
        except OSError as exc:
            raise ValueError("写入设备失败：%s（设备可能已断开，或端口被其他"
                             "程序占用）" % exc)
        deadline = time.monotonic() + timeout
        while True:
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                text = raw.decode("utf-8", "replace").strip()
                if not text:
                    continue
                if text.startswith("OK LINK OPEN"):
                    # the page (re)opening replays logs and can leave rows
                    # from an aborted command in flight: drop everything
                    # collected before it and wait for the real answer
                    data.clear()
                    continue
                if text.startswith("OK LINK CLOSE"):
                    raise ValueError("device closed the PC-link page before answering")
                if text.startswith(("OK", "ERR")):
                    return text, data
                data.append(text)
                if len(data) > RX_DATA_LIMIT:
                    del data[0]  # a log flood must not grow the reply list
            if len(buf) > RX_BUF_LIMIT:
                buf = buf[-RX_BUF_LIMIT // 2:]
            if time.monotonic() >= deadline:
                received = mask_seed_text(buf[-160:].decode("utf-8", "replace"))
                raise TimeoutError(
                    "device did not answer; is the PC-link page open? "
                    "received: %r -- 若当时设备不在联机页，该指令不会被执行"
                    "（设备打开联机页时会丢弃之前积压的输入）" % received)
            try:
                chunk = ser.read(256)
            except OSError as exc:
                raise ValueError("读取设备失败：%s（设备可能已断开）" % exc)
            if chunk:
                buf += chunk
    finally:
        # one writeback for every exit path (return, ValueError, timeout,
        # read errors): consumed bytes are never replayed on the next call
        ser._pw_rxbuf = buf


def check_reply(cmd, term, data):
    """The terminator must answer *this* command (M5): a leftover reply
    from an interrupted previous run must not read as success. LIST needs
    "OK LIST n" with exactly n LIST rows, ADD/SET/DEL the "OK <verb>
    <normalized name>" echo, SEED "OK SEED", CARD "OK CARD" and EXPORT
    "OK EXPORT n" with n SITE rows. Raises ValueError (non-zero exit) on
    any mismatch."""
    tokens = cmd.split()
    verb = ascii_upper(tokens[0])
    if verb == "LIST":
        match = LIST_TERMINATOR_RE.match(term)
        if not match:
            raise ValueError("期望 \"OK LIST n\" 终止行，实收 %r：%s"
                             % (term, REPLY_MISMATCH_HINT))
        rows = sum(1 for d in data if d.startswith("LIST "))
        if rows != int(match.group(1)):
            raise ValueError("LIST 行数 %d 与 %r 不符：%s"
                             % (rows, term, REPLY_MISMATCH_HINT))
        return
    if verb == "EXPORT":
        match = EXPORT_TERMINATOR_RE.match(term)
        if not match:
            raise ValueError("期望 \"OK EXPORT n\" 终止行，实收 %r：%s"
                             % (term, REPLY_MISMATCH_HINT))
        rows = sum(1 for d in data if d.startswith("SITE "))
        if rows != int(match.group(1)):
            raise ValueError("SITE 行数 %d 与 %r 不符：%s"
                             % (rows, term, REPLY_MISMATCH_HINT))
        return
    if verb in ("ADD", "SET"):
        want = "OK %s %s" % (verb, " ".join(tokens[1:-4]))
    elif verb == "DEL":
        want = "OK DEL " + " ".join(tokens[1:])
    elif verb == "SEED":
        want = "OK SEED"
    elif verb == "CARD":
        want = "OK CARD"
    else:
        return  # unknown verb: the device remains the authority
    if term != want:
        raise ValueError("期望 %r，实收 %r：%s" % (want, term, REPLY_MISMATCH_HINT))


def err_hint(term):
    """One-line hint for the device's known "ERR <reason>" strings (L5);
    unknown reasons get no hint."""
    reason = term[3:].strip()
    for key, hint in ERR_HINTS:
        if reason == key:
            return "（提示：%s）" % hint
    return ""


def require_ok(term):
    """Every subcommand treats an "ERR ..." terminator as a failure: print
    the reason (plus a hint for the known reasons) on stderr and exit with
    status 2 so calling scripts can tell the run apart from a successful
    one (exit status 0)."""
    if term.startswith("ERR"):
        print(term + err_hint(term), file=sys.stderr)
        raise SystemExit(2)


def read_lines(path):
    """Batch/backup input: FILE, or stdin when no path is given. Files
    are read as UTF-8 (a leading BOM is tolerated); a UTF-16 file or
    invalid bytes fail with a short message instead of a traceback (L1)."""
    if path:
        try:
            with open(path, "rb") as f:
                data = f.read()
        except OSError as exc:
            raise SystemExit("无法读取 %s：%s" % (path, exc.strerror or exc))
        if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
            raise SystemExit("%s 是 UTF-16 编码；请另存为 UTF-8 后重试" % path)
        try:
            text = data.decode("utf-8-sig")
        except UnicodeDecodeError:
            raise SystemExit("%s 不是有效的 UTF-8 文本；请检查文件编码"
                             "（PowerShell 重定向请改用 UTF-8）" % path)
        return text.splitlines()
    return sys.stdin.read().splitlines()


def send_with_busy_retry(ser, cmd, timeout):
    """Send one line of a batch/restore; on "ERR 忙" (the device's UI lock
    did not clear in its grace period, the store is untouched) wait a
    second and resend the same line once (M1)."""
    term, data = exchange(ser, cmd, timeout=timeout)
    if BUSY_TERM_RE.match(term):
        print("ERR 忙：设备界面正忙，1 秒后重试同一条指令", file=sys.stderr)
        time.sleep(1.0)
        term, data = exchange(ser, cmd, timeout=timeout)
    return term, data


def _progress_line(done, total, has_seed, seed_applied):
    text = "已处理 %d/%d 个站点" % (done, total)
    if has_seed:
        text += "；种子已应用" if seed_applied else "；种子未应用"
    return text


def run_plan(ser, items):
    """Run a validated plan over one connection (restore and batch).

    Before the first site a LIST preflight collects the names already
    stored on the device: a backup site with the same name is restored
    with SET (in-place overwrite, announced on stderr) instead of ADD, so
    re-running an interrupted restore converges instead of stopping on
    "ERR 名称重复" (M1). An "ERR 忙" is retried once after a second. Any
    other ERR, or a reply that does not match the command, stops the run:
    the reason and the progress (sites done, seed applied or not) go to
    stderr and the exit status is 2."""
    site_total = sum(1 for kind, _ in items if kind == "site")
    has_seed = any(kind == "seed" for kind, _ in items)
    stored = set()
    if site_total:
        term, data = exchange(ser, "LIST", timeout=LIST_TIMEOUT)
        print("> LIST")
        print(term)
        require_ok(term)
        check_reply("LIST", term, data)
        for dline in data:
            name = parse_list_row(dline)
            if name is not None:
                stored.add(name)
        print("预检：设备上已有 %d 个站点，同名站点将覆盖" % len(stored),
              file=sys.stderr)
    done = 0
    seed_applied = False
    for kind, payload in items:
        if kind == "seed":
            print("请在设备上按 OK 确认恢复种子", file=sys.stderr)
            cmd, timeout = payload, SEED_TIMEOUT
        elif kind == "site":
            verb = "SET" if payload[0] in stored else "ADD"
            if verb == "SET":
                print("覆盖同名站点 %s" % payload[0], file=sys.stderr)
            cmd, timeout = build_site_line(verb, payload), LIST_TIMEOUT
        else:
            cmd, timeout = payload, LIST_TIMEOUT
        term, data = send_with_busy_retry(ser, cmd, timeout)
        print("> " + mask_seed_text(cmd))
        for dline in data:
            print(mask_seed_text(dline))
        print(mask_seed_text(term))
        if term.startswith("ERR"):
            print(term + err_hint(term), file=sys.stderr)
            print("恢复中断：%s" % _progress_line(done, site_total, has_seed,
                                                 seed_applied),
                  file=sys.stderr)
            raise SystemExit(2)
        try:
            check_reply(cmd, term, data)
        except ValueError as exc:
            print(str(exc), file=sys.stderr)
            print("恢复中断：%s" % _progress_line(done, site_total, has_seed,
                                                 seed_applied),
                  file=sys.stderr)
            raise SystemExit(2)
        if kind == "seed":
            seed_applied = True
        elif kind == "site":
            done += 1
            stored.add(payload[0])
    if site_total or has_seed:
        print("恢复完成：%s" % _progress_line(done, site_total, has_seed,
                                             seed_applied),
              file=sys.stderr)


def _add_site_parser(parser):
    parser.add_argument("name", help="site name (A-Z 0-9 - . space, <=8 characters)")
    parser.add_argument("mode", help="PW or PIN")
    parser.add_argument("row", help="1-8")
    parser.add_argument("col", help="A-J")
    parser.add_argument("length", help="4-16 for PW, 4-6 for PIN")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", help="serial port, e.g. COM3 (omit to only print the command)")
    ap.add_argument("--baud", type=int, default=115200)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list", help="list stored sites")
    a = sub.add_parser("add", help="add a site")
    _add_site_parser(a)
    s = sub.add_parser("set", help="modify a site in place")
    _add_site_parser(s)
    d = sub.add_parser("del", help="delete a site by name")
    d.add_argument("name")
    e = sub.add_parser("export", help="print the backup text (the seed is in clear!)")
    e.add_argument("--out", metavar="FILE", help="write the backup to FILE instead of stdout")
    r = sub.add_parser("restore", help="restore a backup file (seed needs an OK press on the device)")
    r.add_argument("file", help="backup file (PWCARD/SEED/SITE lines, # comments allowed)")
    c = sub.add_parser("card", help="print the 8x10 grid as text")
    c.add_argument("--out", metavar="FILE.html", help="write a printable card-sized HTML file")
    c.add_argument("--crc", metavar="XX",
                   help="two hex digits (the export's seed CRC): put 「校验 xx」 in the HTML footer")
    b = sub.add_parser("batch", help="run console lines or a backup file from FILE (or stdin) over one connection")
    b.add_argument("file", nargs="?", help="console lines or backup rows; # comments and blanks skipped")
    args = ap.parse_args()

    if args.cmd == "card" and args.crc is not None:
        if not re.fullmatch(r"[0-9a-fA-F]{2}", args.crc):
            raise SystemExit("--crc needs exactly two hex digits: %r" % args.crc)
        args.crc = args.crc.lower()

    if args.cmd in ("set", "del") and not args.name.strip():
        # the link protocol locates a site by exact name; an unnamed site
        # cannot be addressed from the host at all (M2)
        raise SystemExit(EMPTY_NAME_SETDEL_MSG)

    direct = None
    try:
        if args.cmd in ("add", "set"):
            site = site_tuple(args.name, args.mode, args.row, args.col, args.length)
            direct = build_site_line(args.cmd.upper(), site)
        elif args.cmd == "del":
            direct = "DEL " + sanitize_name(args.name)
    except ValueError as exc:
        # input validation happens before the port is opened and fails
        # the run cleanly (exit status 1) like the other usage errors
        raise SystemExit(str(exc))

    if direct is not None:
        if not args.port:
            print(direct)
            return
    elif args.cmd == "list":
        if not args.port:
            print("LIST")
            return
    elif not args.port:
        raise SystemExit("--port is required for %s" % args.cmd)

    plan = None
    if args.cmd == "batch":
        plan = plan_lines(read_lines(args.file))
        if not plan:
            print("没有可发送的指令（输入为空或只有注释/头行）", file=sys.stderr)
            return
    elif args.cmd == "restore":
        plan = plan_lines(read_lines(args.file))
        if not plan:
            print("没有可恢复的站点（备份里没有 SEED 或 SITE 行）", file=sys.stderr)
            return
    if plan is not None and any(kind == "seed" for kind, _ in plan):
        # the transcript is masked, but the plan still carries the seed:
        # warn like export does, before anything is sent (M7)
        print("备份含种子明文，妥善保管", file=sys.stderr)

    ser = open_link(args.port, args.baud)
    try:
        if direct is not None:
            term, _ = exchange(ser, direct)
            require_ok(term)
            check_reply(direct, term, [])
            print(term)
        elif args.cmd == "list":
            term, data = exchange(ser, "LIST", timeout=LIST_TIMEOUT)
            require_ok(term)
            check_reply("LIST", term, data)
            for dline in data:
                if dline.startswith("LIST "):
                    print(dline)  # drop log lines a shared port mixes into the reply
            print(term)
        elif args.cmd == "export":
            term, data = exchange(ser, "EXPORT", timeout=LIST_TIMEOUT)
            require_ok(term)  # report the ERR reason (exit 2) before validating
            if not EXPORT_TERMINATOR_RE.match(term):
                raise ValueError("期望 \"OK EXPORT n\" 终止行，实收 %r：%s"
                                 % (term, REPLY_MISMATCH_HINT))
            lines = collect_export(data, term)  # raises before any output/file
            warn_unnamed_sites(lines[2:])
            warn_space_names(lines[2:])
            text = "\n".join(lines + [term]) + "\n"
            if not args.out:
                print("备份含种子明文，妥善保管", file=sys.stderr)
                sys.stdout.write(text)  # the backup text itself, verbatim
            else:
                try:
                    with open(args.out, "w", encoding="utf-8") as sink:
                        sink.write(text)
                except OSError as exc:
                    raise SystemExit("无法写入 %s：%s"
                                     % (args.out, exc.strerror or exc))
                print("wrote %d site(s) + seed to %s" % (len(lines) - 2, args.out))
        elif args.cmd == "card":
            term, data = exchange(ser, "CARD", timeout=LIST_TIMEOUT)
            require_ok(term)
            if term != "OK CARD":
                raise ValueError("期望 \"OK CARD\" 终止行，实收 %r：%s"
                                 % (term, REPLY_MISMATCH_HINT))
            rows = collect_card(data, term)  # raises before any output/file
            print("   " + COLS)
            for number, chars in enumerate(rows, 1):
                print("%d  %s" % (number, chars))
            if args.out:
                try:
                    with open(args.out, "w", encoding="utf-8") as sink:
                        sink.write(card_html(rows, crc=args.crc))
                except OSError as exc:
                    raise SystemExit("无法写入 %s：%s"
                                     % (args.out, exc.strerror or exc))
                print("wrote %s" % args.out)
        else:  # restore / batch
            run_plan(ser, plan)
    finally:
        ser.close()


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")
        except (AttributeError, ValueError):
            pass
    try:
        sys.stdin.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass  # e.g. a mocked or non-standard stdin (L11)
    try:
        main()
    except (TimeoutError, ValueError, OSError, UnicodeError) as exc:
        # usage and conversation errors print one short line, never a
        # traceback: pyserial's SerialException and file/encoding errors
        # are all caught here too (L4)
        raise SystemExit(str(exc))
