#!/usr/bin/env python3
"""otp_tool.py - manage the OTP app over the device's USB link console.

Usage:
  python tools/otp_tool.py --port COM3 add "SITE" "GEZDGNBVGY3TQOJQ"
  python tools/otp_tool.py --port COM3 add "otpauth://totp/Example:alice@example.com?secret=GEZDGNBV...&issuer=Example"
  python tools/otp_tool.py --port COM3 add --qr qr-screenshot.png
  python tools/otp_tool.py --port COM3 time          # sync from this PC's clock
  python tools/otp_tool.py --port COM3 timeget       # read device clock, show drift vs this PC
  python tools/otp_tool.py --port COM3 del "SITE"
  python tools/otp_tool.py --port COM3 list
  python tools/otp_tool.py --port COM3 export        # print otpauth:// links per account
                                                     # (aborts if rows < the device's count)
  python tools/otp_tool.py --port COM3 export --out backup.txt
  python tools/otp_tool.py --port COM3 batch cmds.txt  # console lines or export file, ONE port open

otpauth:// URIs are forwarded verbatim: the device derives the account
name and parameters (SHA-1/SHA-256/SHA-512 -- legacy "SHA" means SHA-1,
6-8 digits, 30 or 60 s) and rejects anything it cannot store. The device
only listens while its PC-link page is open (menu item 4).
`batch` accepts both console commands and export files directly: v1.7
otpauth:// URIs, v1.6 "NAME SECRET" rows, and "EXPORT NAME SECRET"
transcript rows are all mapped to ADD commands, and the whole file is
validated before the serial port is opened.
Any "ERR ..." reply from the device (e.g. storage unavailable) prints the
reason on stderr and fails the run with exit status 2.
One process holds one serial connection for every command it runs, so a
batch never re-opens the port (re-opening the port resets the ESP32-C3 on
Windows). `add` without --port prints the ADD line only. --port needs
pyserial; --qr needs zxing-cpp and Pillow (pip install zxing-cpp pillow).
"""
import argparse
import re
import sys
import time
from urllib.parse import quote, unquote, urlsplit, parse_qs

NAME_MAX = 16
ALGORITHMS = ("SHA1", "SHA256", "SHA512")
DIGITS = ("6", "7", "8")
PERIODS = ("30", "60")
DEVICE_LIMITS = "the device supports 6-8 digits / 30 or 60 s / SHA-1, SHA-256 or SHA-512"

# a-z -> A-Z, nothing else: the device's case folding only ever maps ASCII
# letters. str.upper() would rewrite non-ASCII letters into legal ones
# ("ß" -> "SS", "ı" -> "I", "ſ" -> "S") and silently change a name or
# secret the device would have rejected or stored differently.
_ASCII_UPPER = str.maketrans("abcdefghijklmnopqrstuvwxyz",
                             "ABCDEFGHIJKLMNOPQRSTUVWXYZ")


def ascii_upper(text):
    """ASCII-only uppercasing, matching the device instead of str.upper()."""
    return text.translate(_ASCII_UPPER)


# The device's Base32 secret alphabet: A-Z and 2-7, optional "=" padding.
BASE32_RE = re.compile(r"[A-Z2-7]+=*")

# Separators services print into grouped secrets ("JBSW Y3DP EHPK 3PXP",
# "JBSW-Y3DP-EHPK-3PXP"): the device's otp_base32_decode skips spaces,
# hyphens and padding, so the tool accepts them too and strips them from
# the ADD line instead of rejecting the whole secret. Tabs are stripped
# as well so pasted multi-line input cannot sneak one into the ADD line.
SECRET_SEPARATORS_RE = re.compile(r"[ \t-]+")


def base32_secret(raw):
    """Normalize a hand-typed secret (spaces/tabs/hyphens dropped first,
    then ASCII a-z -> A-Z, both like the device) and reject anything that
    is not Base32. str.upper() here would rewrite exotic input into legal
    characters (ß -> "SS") and the device would silently store a wrong
    key; rejecting is the honest failure."""
    secret = ascii_upper(SECRET_SEPARATORS_RE.sub("", raw))
    if not BASE32_RE.fullmatch(secret):
        raise SystemExit("secret is not Base32 (A-Z, 2-7, optional '=' "
                         "padding): %r" % secret[:40])
    return secret


def sanitize_name(raw):
    """Uppercase (ASCII a-z only, like the device), keep A-Z 0-9, map
    everything else to single spaces and trim; truncate to NAME_MAX
    characters and drop trailing spaces (the same outcome as the device's
    clean_label_part)."""
    upper = ascii_upper(unquote(raw))
    cleaned = re.sub(r"[^A-Z0-9 ]", " ", upper)
    cleaned = re.sub(" +", " ", cleaned).strip()
    return cleaned[:NAME_MAX].rstrip()


def derive_link_name(label):
    """Account name from a percent-decoded otpauth label, following the
    device's rule exactly: take the part after the last colon (the whole
    label when there is none), sanitized; when that is empty and a colon
    was present, sanitize the part before the last colon as well. Returns
    "" when nothing usable remains -- callers reject the URI then."""
    head, sep, tail = label.rpartition(":")
    name = sanitize_name(tail if sep else label)
    if not name and sep:
        name = sanitize_name(head)
    return name


def check_algorithm(raw):
    """SHA1/SHA256/SHA512, case-insensitive. Bare SHA is a legacy alias
    for SHA1 that v1.6 tools and some services still emit; the device
    accepts it too."""
    algorithm = ascii_upper(raw)
    if algorithm == "SHA":
        algorithm = "SHA1"
    if algorithm not in ALGORITHMS:
        raise ValueError("algorithm=%s; %s" % (raw, DEVICE_LIMITS))
    return algorithm


def parse_otpauth(uri):
    parts = urlsplit(uri)
    if parts.scheme != "otpauth" or parts.netloc.lower() != "totp":
        raise ValueError("not a TOTP otpauth:// URI (HOTP is unsupported)")
    params = {k: v[0] for k, v in parse_qs(parts.query).items()}
    secret = params.get("secret", "")
    if not secret:
        raise ValueError("URI has no secret parameter")
    digits = params.get("digits")
    if digits is not None and digits not in DIGITS:
        raise ValueError("digits=%s; %s" % (digits, DEVICE_LIMITS))
    period = params.get("period")
    if period is not None and period not in PERIODS:
        raise ValueError("period=%s; %s" % (period, DEVICE_LIMITS))
    algorithm = params.get("algorithm")
    if algorithm is not None:
        check_algorithm(algorithm)
    # The device derives the name from the label alone; issuer= is ignored.
    name = derive_link_name(unquote(parts.path.lstrip("/")))
    if not name:
        raise ValueError("could not derive an account name from the URI")
    return name, secret.upper()


def decode_qr(path):
    try:
        import zxingcpp
        from PIL import Image
    except ImportError as exc:
        raise SystemExit("missing %s; run: pip install zxing-cpp pillow" % exc.name)
    with Image.open(path) as img:
        results = zxingcpp.read_barcodes(img)
    if not results:
        raise SystemExit("no QR code found in %s" % path)
    return results[0].text


def build_add_line(args):
    """Return (summary, console line). An otpauth:// URI is sent verbatim:
    the device derives the account name and parameters from it."""
    if args.qr:
        uri = decode_qr(args.qr)
        if not uri.startswith("otpauth://"):
            raise SystemExit("QR does not contain an otpauth:// URI: %r" % uri[:60])
    elif args.name and args.name.startswith("otpauth://"):
        uri = args.name
    else:
        uri = None
    if uri is not None:
        parse_otpauth(uri)  # pre-flight check only; the device remains the authority
        return ("otpauth link sent verbatim; the device derives the account name",
                "ADD " + uri)
    if not (args.name and args.secret):
        raise SystemExit("add needs NAME SECRET, an otpauth:// URI, or --qr FILE")
    name, secret = sanitize_name(args.name), base32_secret(args.secret)
    if not name:
        raise SystemExit("account name is empty after sanitizing")
    return ("account: %s   secret: %s..." % (name, secret[:4]),
            "ADD %s %s" % (name, secret))


def build_otpauth_uri(name, secret, algorithm="SHA1", digits=6, period=30):
    """One account as an otpauth:// URI with the parameters explicit."""
    return "otpauth://totp/%s?secret=%s&algorithm=%s&digits=%d&period=%d" % (
        quote(name, safe=""), secret, algorithm, digits, period)


def validate_export_uri(uri):
    """A new-format EXPORT row must carry all four parameters with values
    the device could have emitted, so a truncated or corrupted row is
    reported instead of silently ending up in the backup. Legacy rows
    never reach this."""
    params = {k: v[0] for k, v in parse_qs(urlsplit(uri).query).items()}
    for key in ("secret", "algorithm", "digits", "period"):
        if not params.get(key):
            raise ValueError("EXPORT row without %s: %r" % (key, uri[:60]))
    parse_otpauth(uri)  # scheme/type/name/ranges (tolerates the SHA alias)
    if params["algorithm"].upper() not in ALGORITHMS:
        raise ValueError("EXPORT algorithm=%s; %s"
                         % (params["algorithm"], DEVICE_LIMITS))
    if params["digits"] not in DIGITS:
        raise ValueError("EXPORT digits=%s; %s" % (params["digits"], DEVICE_LIMITS))
    if params["period"] not in PERIODS:
        raise ValueError("EXPORT period=%s; %s" % (params["period"], DEVICE_LIMITS))
    if not BASE32_RE.fullmatch(params["secret"]):
        raise ValueError("EXPORT secret is not Base32: %r" % params["secret"][:40])


def export_row_to_uri(row):
    """Device EXPORT row -> otpauth:// URI. New-format rows are validated
    and kept verbatim; legacy NAME SECRET rows become SHA-1 / 6 digits /
    30 s and skip the parameter checks."""
    row = row.strip()
    if row.lower().startswith("otpauth://"):
        validate_export_uri(row)
        return row
    name, sep, secret = row.rpartition(" ")
    if not sep or not BASE32_RE.fullmatch(secret):
        raise ValueError("unrecognized EXPORT row: %r" % row[:60])
    name = sanitize_name(name)
    if not name:
        raise ValueError("EXPORT row has no account name: %r" % row[:60])
    return build_otpauth_uri(name, secret.upper())


EXPORT_TERMINATOR_RE = re.compile(r"^OK EXPORT (\d+)$")


def collect_export(data, term):
    """EXPORT reply -> otpauth:// URIs. The terminator must be exactly
    "OK EXPORT n"; anything else (a truncated "OK EX", an "ERR ..." reply)
    raises, because without the device's own row count an export cannot be
    checked for completeness. BLE fragment loss or serial overrun drops
    whole lines, and the remaining rows are still syntactically valid, so
    only the count exposes the truncation. Raises ValueError on a
    mismatched count or an invalid new-format row."""
    match = EXPORT_TERMINATOR_RE.match(term)
    if not match:
        raise ValueError("EXPORT reply has no \"OK EXPORT n\" terminator: %r"
                         % term)
    rows = [export_row_to_uri(d[len("EXPORT "):])
            for d in data if d.startswith("EXPORT ")]
    reported = int(match.group(1))
    if len(rows) != reported:
        raise ValueError("EXPORT reply incomplete: received %d row(s), "
                         "the device reported %d" % (len(rows), reported))
    return rows


def warn_unstable_names(rows):
    """Non-fatal stderr warning for exported account names that the device
    will rewrite when the backup is re-imported: the on-device keyboard
    accepts leading/trailing and doubled spaces (" A", "A  B"), while an
    import sanitizes them away (exported percent-encoded, e.g. %20A).
    Lists each affected name and its re-imported form; the exported rows
    themselves are never changed."""
    renamed = []
    for uri in rows:
        label = unquote(urlsplit(uri).path.lstrip("/"))
        cleaned = re.sub(" +", " ", label).strip()
        if cleaned != label:
            renamed.append((label, cleaned))
    if renamed:
        print("warning: %d account name(s) will be rewritten when this "
              "backup is re-imported (the device trims and merges spaces):"
              % len(renamed), file=sys.stderr)
        for old, new in renamed:
            print("warning: %r -> %r" % (old, new), file=sys.stderr)


CONSOLE_COMMANDS = ("ADD", "TIME", "TIME?", "DEL", "LIST", "EXPORT")


def batch_command(raw):
    """Map one line from a batch file to a device console command, or None
    to skip blank/comment lines. Accepts console commands verbatim as well
    as export files directly: v1.7 otpauth:// URIs, v1.6 'NAME SECRET'
    rows, and 'EXPORT ...' transcript rows all become ADD lines."""
    line = raw.strip()
    if not line or line.startswith("#"):
        return None
    uri = None
    if ascii_upper(line).startswith("OTPAUTH://"):
        uri = line
    else:
        parts = line.split()
        head = ascii_upper(parts[0])
        if head == "EXPORT" and len(parts) >= 2:
            body = line[len(parts[0]):].lstrip()
            if ascii_upper(body).startswith("OTPAUTH://"):
                uri = body
            elif len(parts) < 3:
                return line
        elif head in CONSOLE_COMMANDS or len(parts) < 2:
            return line
        else:
            body = line
    if uri is not None:
        try:
            parse_otpauth(uri)
        except ValueError as exc:
            raise SystemExit(str(exc))
        return "ADD " + uri
    raw_name, raw_secret = body.rsplit(None, 1)
    name = sanitize_name(raw_name)
    if not name:
        raise SystemExit("account name is empty after sanitizing: %r"
                         % line[:60])
    secret = base32_secret(raw_secret)
    return "ADD %s %s" % (name, secret)


def open_link(port, baud):
    import serial

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.5
    ser.dtr = False
    ser.rts = False
    ser.open()
    ser.reset_input_buffer()
    ser._otp_rxbuf = b""
    return ser


def exchange(ser, line, timeout=8.0):
    """Send one console line; return (terminator, data lines before it)."""
    ser.write((line + "\n").encode("utf-8"))
    deadline = time.monotonic() + timeout
    buf = getattr(ser, "_otp_rxbuf", b"")
    data = []
    try:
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
            if time.monotonic() >= deadline:
                raise TimeoutError("device did not answer; is the PC-link "
                                   "page open? received: %r"
                                   % buf.decode("utf-8", "replace"))
            chunk = ser.read(256)
            if chunk:
                buf += chunk
    finally:
        # one writeback for every exit path (return, ValueError, timeout,
        # read errors): consumed bytes are never replayed on the next call
        ser._otp_rxbuf = buf


def require_ok(term):
    """Every subcommand treats an "ERR ..." terminator as a failure: print
    the reason on stderr and exit with status 2 so calling scripts can
    tell the run apart from a successful one (exit status 0)."""
    if term.startswith("ERR"):
        print(term, file=sys.stderr)
        raise SystemExit(2)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", help="serial port, e.g. COM3 (omit to only print the command)")
    ap.add_argument("--baud", type=int, default=115200)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("add", help="add an account (name+secret, otpauth:// URI, or --qr FILE)")
    a.add_argument("name", nargs="?", help="account name or otpauth:// URI")
    a.add_argument("secret", nargs="?", help="Base32 secret")
    a.add_argument("--qr", metavar="FILE", help="image containing the service's QR code")
    sub.add_parser("time", help="sync device clock from this PC")
    sub.add_parser("timeget", help="read the device clock and show drift vs this PC")
    d = sub.add_parser("del", help="delete an account by name")
    d.add_argument("name")
    sub.add_parser("list", help="list account names (never secrets)")
    e = sub.add_parser("export", help="print every account as an otpauth:// link (secrets echo!)")
    e.add_argument("--out", metavar="FILE", help="write accounts to FILE instead of stdout")
    b = sub.add_parser("batch", help="run console lines or an export file from FILE (or stdin) over one connection")
    b.add_argument("file", nargs="?", help="console lines or export rows (otpauth://, NAME SECRET, EXPORT NAME SECRET); # comments and blanks skipped")
    args = ap.parse_args()

    if args.cmd == "add":
        summary, line = build_add_line(args)
        print(summary)
        if not args.port:
            print(line)
            return
    elif not args.port:
        raise SystemExit("--port is required for %s" % args.cmd)

    batch_cmds = None
    if args.cmd == "batch":
        if args.file:
            with open(args.file, encoding="utf-8") as f:
                raw_lines = f.read().splitlines()
        else:
            raw_lines = sys.stdin.read().splitlines()
        batch_cmds = []
        for raw in raw_lines:
            cmd = batch_command(raw)
            if cmd is not None:
                batch_cmds.append(cmd)
        if not batch_cmds:
            return

    ser = open_link(args.port, args.baud)
    try:
        if args.cmd == "add":
            term, _ = exchange(ser, line)
            require_ok(term)
            print(term)
            print("check the code now shown on the device's PC-link page against the phone app")
        elif args.cmd == "time":
            term = exchange(ser, "TIME %d" % int(time.time()))[0]
            require_ok(term)
            print(term)
        elif args.cmd == "timeget":
            t0 = time.time()
            term, data = exchange(ser, "TIME?")
            t1 = time.time()
            require_ok(term)
            dev = None
            for d in data:
                if d.startswith("TIME "):
                    dev = int(d[5:])
            if dev is None:
                raise SystemExit("device sent no TIME line (got %r)" % ([term] + data))
            if dev <= 0:
                raise SystemExit("device clock was never calibrated; run 'time' or on-device 设置时间 first")
            mid = (t0 + t1) / 2.0
            print("device %d  host %d  drift %+.1f s" % (dev, int(mid), mid - dev))
        elif args.cmd == "del":
            term = exchange(ser, "DEL %s" % sanitize_name(args.name))[0]
            require_ok(term)
            print(term)
        elif args.cmd == "list":
            term, data = exchange(ser, "LIST")
            require_ok(term)
            for d in data:  # new firmware: "LIST <i> <name>" rows, in device order
                if d.startswith("LIST "):
                    print(d)  # drop log lines a shared port mixes into the reply
            print(term)  # legacy firmware packs names into "OK LIST n: names"
        elif args.cmd == "export":
            term, data = exchange(ser, "EXPORT", timeout=15.0)
            require_ok(term)  # report the ERR reason (exit 2) before T2's check
            rows = collect_export(data, term)  # raises before any output/file
            warn_unstable_names(rows)
            print(term)
            if not args.out:
                for row in rows:
                    print(row)
            elif rows:
                with open(args.out, "w", encoding="utf-8") as sink:
                    for row in rows:
                        sink.write(row + "\n")
                print("wrote %d account(s) to %s" % (len(rows), args.out))
            else:
                # never create or truncate a backup with an empty export
                print("the device store is empty; %s was not written" % args.out)
        elif args.cmd == "batch":
            for cmd in batch_cmds:
                term, data = exchange(ser, cmd, timeout=15.0)
                print("> " + cmd)
                for d in data:
                    print(d)
                print(term)
                if term.startswith("ERR"):
                    # the transcript above already shows the reason; stop
                    # the batch and report failure via the exit status
                    raise SystemExit(2)
    finally:
        ser.close()


if __name__ == "__main__":
    try:
        main()
    except (TimeoutError, ValueError) as exc:
        raise SystemExit(str(exc))
