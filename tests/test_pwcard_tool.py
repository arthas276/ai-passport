#!/usr/bin/env python3
"""Host tests for tools/pwcard_tool.py: site-name normalization and the
device's charset rules, mode/row/column/length ranges, seed + CRC-8
checking (including the "123456789" -> 0xF4 check value), EXPORT reply
validation (header, seed, SITE rows, row count, unnamed-site rows),
CARD reply validation (8 rows, row order, the 55-character card
alphabet), restore/batch backup-file mapping with pre-flight validation
(PWCARD 1 header and OK EXPORT n count checks, so batch accepts a full
export file), the restore LIST preflight that picks SET for names the
device already stores and reports progress when interrupted, "ERR 忙"
retry, reply/terminator matching (M5), seed masking in transcripts and
timeout messages, UTF-8(-sig)/UTF-16 backup file handling, SEED's 75 s
device-side OK wait, ERR replies failing with exit status 2, the
printable card HTML carrying the grid (and the optional CRC footer) but
never the seed, LIST reply parsing and log filtering, serial framing and
link lifecycle banner handling, and non-resetting port setup.

pwcard_tool.py must stay importable without pyserial (it imports serial
only inside open_link), so these tests run on a plain Python install.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import re
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "pwcard_tool", ROOT / "tools" / "pwcard_tool.py"
)
assert SPEC and SPEC.loader
PW = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = PW
SPEC.loader.exec_module(PW)


SEED_HEX = "0011223344556677889aabbccddeeff0"
SEED_CRC = "%02x" % PW.crc8(bytes.fromhex(SEED_HEX))
SEED_LINE = "SEED %s %s" % (SEED_HEX, SEED_CRC)

# 8 rows of 10 characters, all inside the 55-character card alphabet
CARD_ROWS = (
    "abcdefghjk",
    "mnpqrstuvw",
    "xyzABCDEFG",
    "HJKLMNPQRS",
    "TUVWXYZ234",
    "56789abcde",
    "fghjkmnpqr",
    "stuvwxyzAB",
)


def enc(*lines):
    return ("\n".join(lines) + "\n").encode("utf-8")


def chunked(payload, size=7, gap_after=3):
    """Serial reads arrive in small chunks with a read-timeout gap in the
    middle, exercising mid-line reassembly in exchange()."""
    chunks = [payload[i:i + size] for i in range(0, len(payload), size)]
    chunks.insert(gap_after, b"")
    return chunks


def export_reply(site_rows=("GITHUB PW 3 C 16",), seed_line=SEED_LINE, logs=()):
    """A well-formed EXPORT reply body: header, seed, SITE rows, count."""
    lines = ["PWCARD 1", seed_line] + ["SITE " + r for r in site_rows]
    lines.append("OK EXPORT %d" % len(site_rows))
    return enc(*(list(logs) + lines))


def device_exchange(stored=()):
    """An exchange() stand-in that answers the way the device would: LIST
    reports the given stored site names (a mock device store), SEED gets
    "OK SEED" and ADD/SET/DEL get their "OK <verb> <name>" echo. Used to
    drive restore/batch plans without hand-writing every reply."""
    def _exchange(ser, line, timeout=PW.DEFAULT_TIMEOUT):
        if line == "LIST":
            rows = ["LIST %d %s PW 3 C 16" % (i, name)
                    for i, name in enumerate(stored, 1)]
            return ("OK LIST %d" % len(rows), rows)
        tokens = line.split()
        verb = tokens[0]
        if verb == "SEED":
            return ("OK SEED", [])
        if verb in ("ADD", "SET"):
            return ("OK %s %s" % (verb, " ".join(tokens[1:-4])), [])
        return ("OK %s %s" % (verb, " ".join(tokens[1:])), [])
    return _exchange


class FakeSerial:
    """Minimal stand-in for a pyserial port: replays prepared byte chunks
    (possibly split mid-line) and records what was written."""

    def __init__(self, chunks):
        self._chunks = list(chunks)
        self.written = []
        self.closed = False

    def write(self, data):
        self.written.append(bytes(data))
        return len(data)

    def read(self, size=1):
        return self._chunks.pop(0) if self._chunks else b""

    def close(self):
        self.closed = True


class Crc8Test(unittest.TestCase):
    """The seed checksum must be CRC-8 with polynomial 0x07, init 0x00,
    not reflected; "123456789" is the standard check value 0xF4."""

    def test_check_value_123456789(self) -> None:
        self.assertEqual(PW.crc8(b"123456789"), 0xF4)

    def test_single_byte_vectors(self) -> None:
        # worked by hand from the shift table: 0x01 shifts up and picks up
        # the polynomial on the last step; 0x80 folds back immediately
        self.assertEqual(PW.crc8(b"\x00"), 0x00)
        self.assertEqual(PW.crc8(b"\x01"), 0x07)
        self.assertEqual(PW.crc8(b"\x80"), 0x89)

    def test_empty_input_is_zero(self) -> None:
        self.assertEqual(PW.crc8(b""), 0x00)

    def test_matches_the_exported_seed_line(self) -> None:
        self.assertEqual(PW.crc8(bytes.fromhex(SEED_HEX)), int(SEED_CRC, 16))


class SanitizeNameTest(unittest.TestCase):
    """Names: A-Z 0-9 "-. " with ASCII a-z folded to upper, space runs
    folded, ends trimmed, at most 8 characters; anything else is a hard
    error, not a silent rewrite."""

    def test_lowercase_is_folded_and_ends_trimmed(self) -> None:
        self.assertEqual(PW.sanitize_name("  github  "), "GITHUB")

    def test_space_runs_are_folded(self) -> None:
        self.assertEqual(PW.sanitize_name("my   site"), "MY SITE")

    def test_dash_and_dot_are_legal(self) -> None:
        self.assertEqual(PW.sanitize_name("git.hub"), "GIT.HUB")
        self.assertEqual(PW.sanitize_name("a-b"), "A-B")

    def test_internal_space_is_kept(self) -> None:
        self.assertEqual(PW.sanitize_name("my site"), "MY SITE")

    def test_eight_characters_pass_nine_rejected(self) -> None:
        self.assertEqual(PW.sanitize_name("12345678"), "12345678")
        with self.assertRaises(ValueError):
            PW.sanitize_name("123456789")

    def test_illegal_characters_rejected(self) -> None:
        for bad in ("git@hub", "site!", "a/b", "a#b", "a\\b", "a+b"):
            with self.assertRaises(ValueError):
                PW.sanitize_name(bad)

    def test_empty_or_space_only_rejected(self) -> None:
        for bad in ("", "   ", "\t"):
            with self.assertRaises(ValueError):
                PW.sanitize_name(bad)

    def test_non_ascii_is_not_folded_into_legal_characters(self) -> None:
        # "ß" must stay "ß" (illegal) instead of str.upper()'s "SS"; the
        # device folds only ASCII letters
        with self.assertRaises(ValueError):
            PW.sanitize_name("straße")
        with self.assertRaises(ValueError):
            PW.sanitize_name("tıp")
        self.assertEqual(PW.ascii_upper("abcXYZ0a9ßıſ"), "ABCXYZ0A9ßıſ")

    def test_stored_marginal_space_names_are_legal_but_folded(self) -> None:
        # a device keyboard can store " A" or "A  B": legal for validate
        # (the backup keeps them verbatim), folded by sanitize (the
        # outgoing ADD line, and what export warns about)
        for raw in (" A", "A ", "A  B"):
            PW.validate_site_name(raw)
        self.assertEqual(PW.sanitize_name(" A"), "A")
        self.assertEqual(PW.sanitize_name("A  B"), "A B")


class SiteArgTest(unittest.TestCase):
    """mode/row/col/length: PW or PIN; rows 1-8; columns A-J (either
    case); lengths 4-16 for PW and 4-6 for PIN. Only ASCII digits and
    letters are accepted, matching what the device parses."""

    def test_modes(self) -> None:
        for good, want in (("PW", "PW"), ("pw", "PW"), ("pin", "PIN"), ("PIN", "PIN")):
            self.assertEqual(PW.check_mode(good), want)
        for bad in ("WPA", "P", "", "PW "):
            with self.assertRaises(ValueError):
                PW.check_mode(bad)

    def test_rows(self) -> None:
        for good in ("1", "3", "8"):
            self.assertEqual(PW.check_row(good), int(good))
        for bad in ("0", "9", "08", " 3", "３", "a", ""):
            with self.assertRaises(ValueError):
                PW.check_row(bad)

    def test_columns_either_case(self) -> None:
        for raw in ("a", "C", "j", "J", "A"):
            col = PW.check_col(raw)
            self.assertIn(col, PW.COLS)
            self.assertEqual(col, raw.upper())
        for bad in ("k", "K", "aa", "1", "", "Ａ"):
            with self.assertRaises(ValueError):
                PW.check_col(bad)

    def test_length_per_mode(self) -> None:
        for mode, good, bad in (("PW", ("4", "8", "16"), ("3", "17", "0")),
                                ("PIN", ("4", "5", "6"), ("3", "7", "16"))):
            for value in good:
                self.assertEqual(PW.check_length(value, mode), int(value))
            for value in bad:
                with self.assertRaises(ValueError):
                    PW.check_length(value, mode)

    def test_length_rejects_non_ascii_digits(self) -> None:
        # int() would accept fullwidth "１６"; the device would not
        with self.assertRaises(ValueError):
            PW.check_length("１６", "PW")

    def test_site_tuple_canonical_strings(self) -> None:
        self.assertEqual(
            PW.site_tuple(" github ", "pw", "3", "c", "16"),
            ("GITHUB", "PW", "3", "C", "16"),
        )
        self.assertEqual(
            PW.build_site_line("ADD", PW.site_tuple("gitlab", "PIN", "8", "j", "6")),
            "ADD GITLAB PIN 8 J 6",
        )


class SeedCheckTest(unittest.TestCase):
    """SEED validation: 32 hex digits, optional 2-digit CRC that must
    match crc8 of the seed bytes, all-zero refused."""

    def test_good_seed_with_crc_is_lowercased(self) -> None:
        self.assertEqual(PW.check_seed(SEED_HEX.upper(), SEED_CRC.upper()),
                         SEED_HEX + " " + SEED_CRC)

    def test_good_seed_without_crc(self) -> None:
        self.assertEqual(PW.check_seed(SEED_HEX), SEED_HEX)

    def test_bad_hex_rejected(self) -> None:
        for bad in ("", "00" * 15, SEED_HEX[:-1] + "g", "xyz"):
            with self.assertRaises(ValueError):
                PW.check_seed(bad)

    def test_bad_crc_format_rejected(self) -> None:
        for bad in ("0", "000", "zz"):
            with self.assertRaises(ValueError):
                PW.check_seed(SEED_HEX, bad)

    def test_crc_mismatch_rejected(self) -> None:
        wrong = "%02x" % (int(SEED_CRC, 16) ^ 0xFF)
        with self.assertRaises(ValueError) as ctx:
            PW.check_seed(SEED_HEX, wrong)
        self.assertIn("does not match", str(ctx.exception))

    def test_all_zero_seed_rejected(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            PW.check_seed("0" * 32)
        self.assertIn("zero", str(ctx.exception))


class DryRunTest(unittest.TestCase):
    """Without --port the single-line commands only validate and print
    the line that would be sent; multi-line operations require a port."""

    def _run(self, argv):
        open_link = mock.MagicMock()
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", open_link), \
             mock.patch.object(sys, "argv", ["pwcard_tool.py"] + argv), \
             contextlib.redirect_stdout(out):
            PW.main()
        open_link.assert_not_called()
        return out.getvalue()

    def test_add_prints_normalized_line(self) -> None:
        self.assertEqual(self._run(["add", " github ", "pw", "3", "c", "16"]),
                         "ADD GITHUB PW 3 C 16\n")

    def test_add_with_spaced_name(self) -> None:
        self.assertEqual(self._run(["add", "my site", "PIN", "8", "j", "6"]),
                         "ADD MY SITE PIN 8 J 6\n")

    def test_set_prints_normalized_line(self) -> None:
        self.assertEqual(self._run(["set", " git-hub ", "PW", "1", "a", "4"]),
                         "SET GIT-HUB PW 1 A 4\n")

    def test_del_prints_line(self) -> None:
        self.assertEqual(self._run(["del", "old site"]), "DEL OLD SITE\n")

    def test_list_prints_line(self) -> None:
        self.assertEqual(self._run(["list"]), "LIST\n")

    def test_illegal_input_fails_without_port(self) -> None:
        for argv in (["add", "git@hub", "PW", "3", "C", "16"],
                     ["add", "ok", "PW", "9", "C", "16"],
                     ["add", "ok", "PW", "3", "K", "16"],
                     ["add", "ok", "PW", "3", "C", "17"],
                     ["add", "ok", "PIN", "3", "C", "7"],
                     ["del", "###"]):
            out = io.StringIO()
            with mock.patch.object(PW, "open_link") as open_link, \
                 mock.patch.object(sys, "argv", ["pwcard_tool.py"] + argv), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
            self.assertIsInstance(ctx.exception.code, str)
            open_link.assert_not_called()

    def test_set_del_empty_name_gets_the_unsupported_message(self) -> None:
        # M2: the link protocol locates a site by exact name, so an
        # unnamed site cannot be SET/DEL from the host at all
        for argv in (["set", "", "PW", "3", "C", "16"],
                     ["set", "   ", "PW", "3", "C", "16"],
                     ["del", ""], ["del", "  "]):
            with mock.patch.object(PW, "open_link") as open_link, \
                 mock.patch.object(sys, "argv", ["pwcard_tool.py"] + argv):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
            self.assertIn("空名站点", str(ctx.exception))
            open_link.assert_not_called()

    def test_multi_line_commands_require_port(self) -> None:
        for argv in (["export"], ["card"], ["restore", "x.txt"],
                     ["batch"], ["batch", "cmds.txt"]):
            with mock.patch.object(PW, "open_link") as open_link, \
                 mock.patch.object(sys, "argv", ["pwcard_tool.py"] + argv):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
            self.assertIn("--port is required", str(ctx.exception))
            open_link.assert_not_called()


class OpenLinkTest(unittest.TestCase):
    """open_link() must clear DTR and RTS before opening the port so
    Windows does not reset the ESP32-C3, set a write timeout so a full
    device input buffer fails instead of hanging, then flush and init
    _pw_rxbuf."""

    def test_sets_dtr_and_rts_false_before_open(self) -> None:
        events = []

        class StubSerial:
            def __init__(self):
                self.port = None
                self.baudrate = None
                self.timeout = None
                self.write_timeout = None
                self.dtr = True
                self.rts = True

            def open(self):
                events.append(("open", self.port, self.baudrate,
                               self.timeout, self.write_timeout,
                               self.dtr, self.rts))

            def reset_input_buffer(self):
                events.append(("reset_input_buffer",))

        fake_serial = types.SimpleNamespace(Serial=StubSerial)
        with mock.patch.dict(sys.modules, {"serial": fake_serial}):
            ser = PW.open_link("COM3", 115200)
        self.assertEqual(events, [
            ("open", "COM3", 115200, 0.5, 5.0, False, False),
            ("reset_input_buffer",),
        ])
        self.assertEqual(ser._pw_rxbuf, b"")

    def test_missing_pyserial_fails_with_hint(self) -> None:
        # import serial with None in sys.modules -> ImportError
        with mock.patch.dict(sys.modules, {"serial": None}):
            with self.assertRaises(SystemExit) as ctx:
                PW.open_link("COM3", 115200)
        self.assertIn("pyserial", str(ctx.exception))

    def test_open_failure_fails_with_hint(self) -> None:
        # a missing or occupied port must print one short line, not a
        # traceback (L4)
        class BrokenSerial:
            def __init__(self):
                self.port = None

            def open(self):
                raise OSError("permission denied")

        fake_serial = types.SimpleNamespace(Serial=BrokenSerial)
        with mock.patch.dict(sys.modules, {"serial": fake_serial}):
            with self.assertRaises(SystemExit) as ctx:
                PW.open_link("COM3", 115200)
        self.assertIn("无法打开串口", str(ctx.exception))
        self.assertIn("COM3", str(ctx.exception))


class ExchangeFramingAndBannerTest(unittest.TestCase):
    """exchange() must preserve bytes after a terminator across calls,
    ignore the device's spontaneous OK LINK OPEN banner (dropping what
    was collected before it), and fail loudly if the device emits
    OK LINK CLOSE before answering."""

    def test_coalesced_replies_in_single_read_preserve_remainder(self) -> None:
        # Both replies arrive in one read(256) chunk; neither byte nor line
        # may be dropped between the two exchange() calls.
        ser = FakeSerial([b"OK ADD GITHUB\nOK ADD GITLAB\n"])
        term1, data1 = PW.exchange(ser, "ADD GITHUB PW 3 C 16")
        term2, data2 = PW.exchange(ser, "ADD GITLAB PIN 8 J 6")
        self.assertEqual((term1, data1), ("OK ADD GITHUB", []))
        self.assertEqual((term2, data2), ("OK ADD GITLAB", []))
        self.assertEqual(ser.written, [
            b"ADD GITHUB PW 3 C 16\n",
            b"ADD GITLAB PIN 8 J 6\n",
        ])
        self.assertEqual(ser._pw_rxbuf, b"")

    def test_multi_line_reply_with_half_line_across_reads(self) -> None:
        rows = ["LIST %d SITE%02d PW 1 A 8" % (i, i) for i in range(1, 12)]
        payload = enc(*(rows + ["OK LIST 11"]))
        ser = FakeSerial(chunked(payload))
        term, data = PW.exchange(ser, "LIST")
        self.assertEqual(data, rows)
        self.assertEqual(term, "OK LIST 11")
        self.assertEqual(ser.written, [b"LIST\n"])

    def test_skips_link_open_banner_in_same_chunk_with_log(self) -> None:
        ser = FakeSerial([
            b"OK LINK OPEN\nI (1234) BLE_INIT: ready\nOK ADD GITHUB\n"
        ])
        term, data = PW.exchange(ser, "ADD GITHUB PW 3 C 16")
        self.assertEqual(term, "OK ADD GITHUB")
        self.assertEqual(data, ["I (1234) BLE_INIT: ready"])

    def test_skips_link_open_banner_split_across_chunks(self) -> None:
        ser = FakeSerial([
            b"OK LINK ",
            b"OPEN\r\n",
            b"I (5678) pw_link: rx\n",
            b"OK ADD GITHUB\n",
        ])
        term, data = PW.exchange(ser, "ADD GITHUB PW 3 C 16")
        self.assertEqual(term, "OK ADD GITHUB")
        self.assertEqual(data, ["I (5678) pw_link: rx"])

    def test_link_open_with_version_suffix_is_skipped(self) -> None:
        ser = FakeSerial([b"I (100) pre: stale\nOK LINK OPEN v1.3\nOK ADD GITHUB\n"])
        term, data = PW.exchange(ser, "ADD GITHUB PW 3 C 16")
        self.assertEqual((term, data), ("OK ADD GITHUB", []))

    def test_link_open_clears_prior_logs_and_stale_site_rows(self) -> None:
        # Anything buffered before OK LINK OPEN (boot logs, leftover SITE
        # rows from an aborted export) is discarded so collect_export()'s
        # count check sees only the current reply.
        ser = FakeSerial([
            ("I (1000) boot: stale log\n"
             "SITE STALE PW 3 C 8\n"
             "OK LINK OPEN\n"
             "I (1234) BLE_INIT: ready\n"
             "PWCARD 1\n"
             + SEED_LINE + "\n"
             "SITE GITHUB PW 3 C 16\n"
             "OK EXPORT 1\n").encode("utf-8")
        ])
        term, data = PW.exchange(ser, "EXPORT")
        self.assertEqual(term, "OK EXPORT 1")
        self.assertEqual(data, ["I (1234) BLE_INIT: ready", "PWCARD 1",
                                SEED_LINE, "SITE GITHUB PW 3 C 16"])
        self.assertEqual(PW.collect_export(data, term),
                         ["PWCARD 1", SEED_LINE, "SITE GITHUB PW 3 C 16"])

    def test_link_close_banner_raises_value_error(self) -> None:
        ser = FakeSerial([b"LIST 1 GITHUB PW 3 C 16\nOK LINK CLOSE\nTRAILING\n"])
        with self.assertRaises(ValueError) as ctx:
            PW.exchange(ser, "LIST")
        self.assertIn("closed", str(ctx.exception).lower())
        self.assertEqual(ser._pw_rxbuf, b"TRAILING\n")

    def test_link_close_with_whitespace_suffix_or_nul_raises_value_error(self) -> None:
        for payload in (
            b"  OK LINK CLOSE  \r\nTRAILING\n",
            b"OK LINK CLOSE\r\nTRAILING\n",
            b"OK LINK CLOSE idle\nTRAILING\n",
            b"OK LINK CLOSE\x00\nTRAILING\n",
        ):
            with self.subTest(payload=payload):
                ser = FakeSerial([payload])
                with self.assertRaises(ValueError) as ctx:
                    PW.exchange(ser, "LIST")
                self.assertIn("closed", str(ctx.exception).lower())
                self.assertEqual(ser._pw_rxbuf, b"TRAILING\n")

    def test_timeout_preserves_partial_buffer(self) -> None:
        ser = FakeSerial([b"OK ADD GI"])
        with self.assertRaises(TimeoutError) as ctx:
            PW.exchange(ser, "ADD GITHUB PW 3 C 16", timeout=0.01)
        self.assertIn("OK ADD GI", str(ctx.exception))
        self.assertEqual(ser._pw_rxbuf, b"OK ADD GI")

    def test_timeout_partial_buffer_reassembles_on_next_exchange(self) -> None:
        ser = FakeSerial([b"OK ADD GI"])
        with self.assertRaises(TimeoutError):
            PW.exchange(ser, "ADD GITHUB PW 3 C 16", timeout=0.01)
        ser._chunks.append(b"THUB\n")
        term, data = PW.exchange(ser, "ADD GITHUB PW 3 C 16", timeout=1.0)
        self.assertEqual((term, data), ("OK ADD GITHUB", []))
        self.assertEqual(ser._pw_rxbuf, b"")

    def test_empty_serial_raises_timeout_error(self) -> None:
        ser = FakeSerial([])
        with self.assertRaises(TimeoutError) as ctx:
            PW.exchange(ser, "LIST", timeout=0.01)
        self.assertIn("''", str(ctx.exception))
        self.assertEqual(ser._pw_rxbuf, b"")

    def test_unicode_across_chunk_boundary(self) -> None:
        # A multi-byte UTF-8 character split across two reads must
        # reassemble instead of turning into U+FFFD.
        line = "ERR 名称重复\n".encode("utf-8")
        cut = line.index("名".encode("utf-8")) + 1  # inside the character
        ser = FakeSerial([line[:cut], line[cut:]])
        term, _ = PW.exchange(ser, "ADD 名称 PW 3 C 16")
        self.assertEqual(term, "ERR 名称重复")

    def test_write_failure_raises_friendly_value_error(self) -> None:
        # cable pulled or port grabbed by another program (L4): one short
        # line, buffer untouched, no traceback
        class BrokenWriteSerial(FakeSerial):
            def write(self, data):
                raise OSError("port closed")

        ser = BrokenWriteSerial([])
        with self.assertRaises(ValueError) as ctx:
            PW.exchange(ser, "LIST", timeout=0.05)
        self.assertIn("写入设备失败", str(ctx.exception))
        self.assertEqual(ser._pw_rxbuf, b"")

    def test_read_failure_raises_friendly_value_error(self) -> None:
        class BrokenReadSerial(FakeSerial):
            def read(self, size=1):
                raise OSError("device gone")

        ser = BrokenReadSerial([])
        with self.assertRaises(ValueError) as ctx:
            PW.exchange(ser, "LIST", timeout=1.0)
        self.assertIn("读取设备失败", str(ctx.exception))
        self.assertEqual(ser._pw_rxbuf, b"")

    def test_timeout_message_masks_seed_fragments(self) -> None:
        # the partial SEED line of a timed-out EXPORT must not reach the
        # error message verbatim (L10)
        ser = FakeSerial([("SEED " + SEED_HEX[:12]).encode("utf-8")])
        with self.assertRaises(TimeoutError) as ctx:
            PW.exchange(ser, "EXPORT", timeout=0.01)
        self.assertNotIn(SEED_HEX[:12], str(ctx.exception))
        self.assertIn("<已遮蔽>", str(ctx.exception))
        self.assertEqual(ser._pw_rxbuf, ("SEED " + SEED_HEX[:12]).encode("utf-8"))

    def test_log_flood_is_capped_but_reply_still_parsed(self) -> None:
        # a firmware log flood must not grow the reply list without bound
        # before the timeout fires (L10); the real reply is still found
        # once it arrives
        flood = b"I (999) log flood line\n" * 2000 + b"OK ADD GITHUB\n"
        ser = FakeSerial([flood[:4096], flood[4096:8192], flood[8192:]])
        term, data = PW.exchange(ser, "ADD GITHUB PW 3 C 16", timeout=2.0)
        self.assertEqual(term, "OK ADD GITHUB")
        self.assertLessEqual(len(data), PW.RX_DATA_LIMIT)


class ListMainTest(unittest.TestCase):
    """Drive main()'s list branch end to end over a FakeSerial port."""

    def test_list_filters_interleaved_logs_and_link_open_banner(self) -> None:
        # Shared USB serial ports can interleave ESP-IDF log lines with
        # LIST rows after OK LINK OPEN; stdout must emit only LIST rows
        # and the OK LIST terminator.
        ser = FakeSerial([
            b"OK LINK OPEN\n"
            b"I (1234) BLE_INIT: ready\n"
            b"LIST 1 GITHUB PW 3 C 16\n"
            b"LIST 2 MY SITE PIN 8 J 6\n"
            b"OK LIST 2\n"
        ])
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            PW.main()
        self.assertEqual(ser.written, [b"LIST\n"])
        self.assertTrue(ser.closed)
        self.assertEqual(out.getvalue(),
                         "LIST 1 GITHUB PW 3 C 16\n"
                         "LIST 2 MY SITE PIN 8 J 6\n"
                         "OK LIST 2\n")

    def test_empty_list(self) -> None:
        ser = FakeSerial([b"", b"OK LIST 0\n"])
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            PW.main()
        self.assertEqual(out.getvalue(), "OK LIST 0\n")

    def test_list_err_reply_exits_2(self) -> None:
        ser = FakeSerial(["ERR 存储不可用\n".encode("utf-8")])
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as ctx:
                PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertEqual(out.getvalue(), "")
        self.assertIn("ERR 存储不可用", err.getvalue())
        self.assertTrue(ser.closed)

    def test_list_row_count_mismatch_fails(self) -> None:
        # a lost LIST row must not silently read as a short-but-complete
        # list (M5)
        ser = FakeSerial([b"LIST 1 GITHUB PW 3 C 16\nOK LIST 2\n"])
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            with self.assertRaises(ValueError) as ctx:
                PW.main()
        self.assertIn("行数 1", str(ctx.exception))
        self.assertIn("应答与指令不符", str(ctx.exception))
        self.assertEqual(out.getvalue(), "")
        self.assertTrue(ser.closed)

    def test_list_wrong_terminator_fails_with_mismatch_hint(self) -> None:
        # a leftover reply from an interrupted previous run must not read
        # as an empty list (M5)
        ser = FakeSerial([b"OK SEED\n"])
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            with self.assertRaises(ValueError) as ctx:
                PW.main()
        self.assertIn("应答与指令不符", str(ctx.exception))
        self.assertEqual(out.getvalue(), "")
        self.assertTrue(ser.closed)

    def test_list_uses_the_15s_timeout(self) -> None:
        # LIST rows can be slow on BLE-replayed links; the 8 s default is
        # not enough (M5)
        exch = mock.MagicMock(side_effect=lambda s, line, timeout:
                              ("OK LIST 0", []))
        ser = FakeSerial([])
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(PW, "exchange", exch), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            PW.main()
        self.assertEqual(exch.call_args_list,
                         [mock.call(mock.ANY, "LIST", timeout=PW.LIST_TIMEOUT)])


class ExportCollectTest(unittest.TestCase):
    """EXPORT replies are checked against the device's own row count, the
    terminator must be exactly "OK EXPORT n", the header must be
    "PWCARD 1", the SEED line must carry a matching CRC-8, and every
    SITE row must be legal; firmware log lines in between are ignored."""

    def test_good_reply_passes_verbatim(self) -> None:
        data = ["PWCARD 1", SEED_LINE, "SITE GITHUB PW 3 C 16"]
        self.assertEqual(PW.collect_export(data, "OK EXPORT 1"),
                         ["PWCARD 1", SEED_LINE, "SITE GITHUB PW 3 C 16"])

    def test_empty_store_passes(self) -> None:
        self.assertEqual(PW.collect_export(["PWCARD 1", SEED_LINE], "OK EXPORT 0"),
                         ["PWCARD 1", SEED_LINE])

    def test_fewer_rows_than_reported_rejected(self) -> None:
        # BLE fragment loss or serial overrun drops whole lines; the count
        # in the terminator is what exposes the truncation.
        with self.assertRaises(ValueError) as ctx:
            PW.collect_export(["PWCARD 1", SEED_LINE], "OK EXPORT 2")
        self.assertIn("received 0", str(ctx.exception))
        self.assertIn("device reported 2", str(ctx.exception))
        with self.assertRaises(ValueError) as ctx:
            PW.collect_export(
                ["PWCARD 1", SEED_LINE, "SITE GITHUB PW 3 C 16"], "OK EXPORT 2")
        self.assertIn("received 1", str(ctx.exception))
        self.assertIn("device reported 2", str(ctx.exception))

    def test_more_rows_than_reported_rejected(self) -> None:
        data = ["PWCARD 1", SEED_LINE,
                "SITE GITHUB PW 3 C 16", "SITE GITLAB PIN 8 J 6"]
        with self.assertRaises(ValueError):
            PW.collect_export(data, "OK EXPORT 1")

    def test_missing_header_rejected(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            PW.collect_export([SEED_LINE, "SITE GITHUB PW 3 C 16"], "OK EXPORT 1")
        self.assertIn("PWCARD 1", str(ctx.exception))

    def test_wrong_header_version_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_export(["PWCARD 2", SEED_LINE], "OK EXPORT 0")

    def test_duplicate_header_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_export(["PWCARD 1", "PWCARD 1", SEED_LINE], "OK EXPORT 0")

    def test_missing_seed_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_export(["PWCARD 1"], "OK EXPORT 0")

    def test_duplicate_seed_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_export(["PWCARD 1", SEED_LINE, SEED_LINE], "OK EXPORT 0")

    def test_seed_without_crc_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_export(["PWCARD 1", "SEED " + SEED_HEX], "OK EXPORT 0")

    def test_seed_with_bad_crc_rejected(self) -> None:
        wrong = "%02x" % (int(SEED_CRC, 16) ^ 0xFF)
        with self.assertRaises(ValueError):
            PW.collect_export(["PWCARD 1", "SEED %s %s" % (SEED_HEX, wrong)],
                              "OK EXPORT 0")

    def test_seed_with_bad_hex_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_export(
                ["PWCARD 1", "SEED %s %s" % (SEED_HEX[:-1] + "g", SEED_CRC)],
                "OK EXPORT 0")

    def test_broken_site_row_rejected(self) -> None:
        for row in ("SITE GITHUB PW 9 C 16", "SITE GITHUB PW 3 K 16",
                    "SITE GITH@B PW 3 C 16", "SITE GITHUB PW 3 C 17",
                    "SITE GITHUB PW 3 C", "SITE PW 3 C 16"):
            with self.assertRaises(ValueError):
                PW.collect_export(["PWCARD 1", SEED_LINE, row], "OK EXPORT 1")

    def test_empty_name_site_row_is_accepted_verbatim(self) -> None:
        # a device keyboard can save an unnamed site; the row looks like
        # "SITE  PW 3 C 8" and must not abort the export (M2)
        row = "SITE  PW 3 C 8"
        self.assertEqual(PW.collect_export(["PWCARD 1", SEED_LINE, row],
                                           "OK EXPORT 1"),
                         ["PWCARD 1", SEED_LINE, row])

    def test_err_terminator_rejected(self) -> None:
        # Only "OK EXPORT n" carries the row count an export is checked
        # against; an ERR reply (e.g. storage unavailable) must fail.
        with self.assertRaises(ValueError):
            PW.collect_export([], "ERR 存储不可用")

    def test_truncated_ok_terminator_rejected(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            PW.collect_export(["PWCARD 1", SEED_LINE], "OK EX")
        self.assertIn("OK EXPORT n", str(ctx.exception))

    def test_log_lines_do_not_misjudge(self) -> None:
        # Typical ESP-IDF log lines interleaved between protocol lines
        # carry no PWCARD/SEED/SITE prefix and must not change the count.
        data = ["I (100) boot: ok",
                "PWCARD 1",
                "W (200) NimBLE: pairing",
                SEED_LINE,
                "I (300) pw_store: read",
                "SITE GITHUB PW 3 C 16",
                "E (400) i2c: nack"]
        self.assertEqual(
            PW.collect_export(data, "OK EXPORT 1"),
            ["PWCARD 1", SEED_LINE, "SITE GITHUB PW 3 C 16"])


class ExportMainTest(unittest.TestCase):
    """Drive main()'s export branch end to end over a FakeSerial port."""

    def test_stdout_mode_prints_backup_text_and_seed_warning(self) -> None:
        ser = FakeSerial(chunked(export_reply(site_rows=(
            "GITHUB PW 3 C 16", "gitlab PIN 8 J 6"))))
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "export"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            PW.main()
        self.assertTrue(ser.closed)
        # stdout is the backup text itself, verbatim, terminator included
        self.assertEqual(out.getvalue(),
                         "PWCARD 1\n" + SEED_LINE + "\n"
                         "SITE GITHUB PW 3 C 16\n"
                         "SITE gitlab PIN 8 J 6\n"
                         "OK EXPORT 2\n")
        self.assertIn("备份含种子明文，妥善保管", err.getvalue())

    def test_out_mode_writes_the_same_text_to_the_file(self) -> None:
        ser = FakeSerial(chunked(export_reply()))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                PW.main()
            self.assertEqual(backup.read_text(encoding="utf-8"),
                             "PWCARD 1\n" + SEED_LINE + "\n"
                             "SITE GITHUB PW 3 C 16\nOK EXPORT 1\n")
        self.assertIn("wrote 1 site(s)", out.getvalue())

    def test_out_mode_with_empty_store_still_writes_the_seed(self) -> None:
        # Unlike the OTP tool there is always content: the seed is the
        # point of the backup even with zero sites.
        ser = FakeSerial(chunked(export_reply(site_rows=())))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                PW.main()
            self.assertEqual(backup.read_text(encoding="utf-8"),
                             "PWCARD 1\n" + SEED_LINE + "\nOK EXPORT 0\n")
        self.assertIn("wrote 0 site(s)", out.getvalue())

    def test_count_mismatch_fails_without_output_or_file(self) -> None:
        # One SITE row was lost in transit; the survivor is still
        # syntactically valid, so only "OK EXPORT 2" exposes the loss.
        payload = enc("PWCARD 1", SEED_LINE,
                      "SITE GITHUB PW 3 C 16", "OK EXPORT 2")
        ser = FakeSerial(chunked(payload))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(ValueError) as ctx:
                    PW.main()
            self.assertFalse(backup.exists())
        self.assertIn("received 1", str(ctx.exception))
        self.assertIn("device reported 2", str(ctx.exception))
        self.assertEqual(out.getvalue(), "")  # nothing printed, not even the terminator
        self.assertTrue(ser.closed)

    def test_bad_seed_crc_fails_without_output_or_file(self) -> None:
        wrong = "%02x" % (int(SEED_CRC, 16) ^ 0xFF)
        ser = FakeSerial(chunked(export_reply(seed_line="SEED %s %s" % (SEED_HEX, wrong))))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(ValueError):
                    PW.main()
            self.assertFalse(backup.exists())
        self.assertEqual(out.getvalue(), "")
        self.assertTrue(ser.closed)

    def test_missing_header_fails_without_file(self) -> None:
        ser = FakeSerial(chunked(enc(SEED_LINE, "SITE GITHUB PW 3 C 16",
                                     "OK EXPORT 1")))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(ValueError):
                    PW.main()
            self.assertFalse(backup.exists())
        self.assertEqual(out.getvalue(), "")

    def test_marginal_space_name_warns_without_changing_rows(self) -> None:
        # " A" (device keyboard kept a leading space) is exported as-is;
        # restoring would store "A" instead, so export warns on stderr.
        ser = FakeSerial(chunked(export_reply(site_rows=(" A PW 3 C 8",))))
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "export"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            PW.main()
        self.assertIn("SITE  A PW 3 C 8", out.getvalue())  # row unchanged
        self.assertIn("' A' -> 'A'", err.getvalue())

    def test_empty_name_site_warns_but_export_succeeds(self) -> None:
        # M2: the unnamed site must not block backing up the seed and the
        # other sites; the row stays verbatim and a warning explains it
        ser = FakeSerial(chunked(export_reply(site_rows=(" PW 3 C 8",))))
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "export"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            PW.main()
        self.assertIn("SITE  PW 3 C 8", out.getvalue())  # row unchanged
        self.assertIn("站点名为空", err.getvalue())
        self.assertIn("OK EXPORT 1", out.getvalue())

    def test_export_err_reply_writes_nothing(self) -> None:
        ser = FakeSerial(["ERR 存储不可用\n".encode("utf-8")])
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
                self.assertEqual(ctx.exception.code, 2)
                self.assertFalse(backup.exists())
        self.assertEqual(out.getvalue(), "")
        self.assertIn("ERR 存储不可用", err.getvalue())
        self.assertTrue(ser.closed)


class CardCollectTest(unittest.TestCase):
    """CARD replies must carry exactly one row per number 1-8, each with
    10 characters from the 55-character card alphabet."""

    def test_good_reply(self) -> None:
        data = ["CARD %s %s" % (i, row) for i, row in enumerate(CARD_ROWS, 1)]
        self.assertEqual(PW.collect_card(data, "OK CARD"), list(CARD_ROWS))

    def test_rows_out_of_stream_order_but_complete(self) -> None:
        data = ["CARD %d %s" % (i, CARD_ROWS[i - 1]) for i in (8, 3, 1, 5, 2, 7, 4, 6)]
        self.assertEqual(PW.collect_card(data, "OK CARD"), list(CARD_ROWS))

    def test_wrong_terminator_rejected(self) -> None:
        with self.assertRaises(ValueError):
            PW.collect_card([], "OK LIST 0")

    def test_missing_row_rejected(self) -> None:
        data = ["CARD %d %s" % (i, row) for i, row in enumerate(CARD_ROWS[:7], 1)]
        with self.assertRaises(ValueError) as ctx:
            PW.collect_card(data, "OK CARD")
        self.assertIn("row 8", str(ctx.exception))

    def test_illegal_character_rejected(self) -> None:
        data = list(CARD_ROWS[:7])
        data.append("CARD 8 abcdefghjo")  # "o" is not in the alphabet
        with self.assertRaises(ValueError) as ctx:
            PW.collect_card(data, "OK CARD")
        self.assertIn("malformed", str(ctx.exception))

    def test_row_number_out_of_range_rejected(self) -> None:
        data = list(CARD_ROWS)
        data.append("CARD 9 abcdefghjk")
        with self.assertRaises(ValueError):
            PW.collect_card(data, "OK CARD")

    def test_wrong_row_length_rejected(self) -> None:
        data = list(CARD_ROWS[:7])
        data.append("CARD 8 abcdefghj")  # 9 characters
        with self.assertRaises(ValueError):
            PW.collect_card(data, "OK CARD")

    def test_duplicate_row_rejected(self) -> None:
        data = list(CARD_ROWS)
        data[7] = data[0]
        with self.assertRaises(ValueError):
            PW.collect_card(data, "OK CARD")

    def test_log_lines_are_ignored(self) -> None:
        data = ["I (1) x"]
        data += ["CARD %d %s" % (i, row) for i, row in enumerate(CARD_ROWS, 1)]
        data.append("I (2) NimBLE: idle")
        self.assertEqual(PW.collect_card(data, "OK CARD"), list(CARD_ROWS))


class CardMainTest(unittest.TestCase):
    """Drive main()'s card branch end to end over a FakeSerial port."""

    @staticmethod
    def _payload():
        lines = ["I (1234) BLE_INIT: ready"]
        lines += ["CARD %d %s" % (i, row) for i, row in enumerate(CARD_ROWS, 1)]
        lines.append("OK CARD")
        return chunked(enc(*lines))

    def test_stdout_grid(self) -> None:
        ser = FakeSerial(self._payload())
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "card"]), \
             contextlib.redirect_stdout(out):
            PW.main()
        self.assertEqual(ser.written, [b"CARD\n"])
        self.assertTrue(ser.closed)
        want = ["   ABCDEFGHIJ"]
        want += ["%d  %s" % (i, row) for i, row in enumerate(CARD_ROWS, 1)]
        self.assertEqual(out.getvalue(), "\n".join(want) + "\n")

    def test_card_err_reply_exits_2(self) -> None:
        ser = FakeSerial(["ERR 存储不可用\n".encode("utf-8")])
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "card"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as ctx:
                PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertEqual(out.getvalue(), "")
        self.assertIn("ERR 存储不可用", err.getvalue())

    def test_incomplete_card_writes_nothing(self) -> None:
        lines = ["CARD %d %s" % (i, row) for i, row in enumerate(CARD_ROWS[:6], 1)]
        ser = FakeSerial(chunked(enc(*(lines + ["OK CARD"]))))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            page = Path(tmp) / "card.html"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "card",
                      "--out", str(page)]), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(ValueError):
                    PW.main()
            self.assertFalse(page.exists())
        self.assertEqual(out.getvalue(), "")

    def test_out_writes_html_with_grid_and_without_seed(self) -> None:
        ser = FakeSerial(self._payload())
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            page = Path(tmp) / "card.html"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "card",
                      "--out", str(page)]), \
                 contextlib.redirect_stdout(out):
                PW.main()
            html = page.read_text(encoding="utf-8")
        self.assertIn("wrote", out.getvalue())
        # every one of the 80 characters reaches the file, one <td> per char
        for row in CARD_ROWS:
            self.assertIn("".join("<td>%s</td>" % ch for ch in row), html)
        for number in range(1, 9):
            self.assertIn("<th>%d</th>" % number, html)
        # card-sized print setup and the title, no seed anywhere; without
        # --crc there is no footer (M8)
        self.assertIn("@page { size: 85.6mm 54mm; margin: 0; }", html)
        self.assertIn("密码卡", html)
        self.assertNotIn("校验", html)
        self.assertNotIn("SEED", html)
        self.assertNotIn(SEED_HEX, html)

    def test_out_with_crc_writes_lowercase_footer(self) -> None:
        # M8: --crc XX (either case) adds the "校验 xx" footer, nothing else
        ser = FakeSerial(self._payload())
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            page = Path(tmp) / "card.html"
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "card",
                      "--out", str(page), "--crc", "A3"]), \
                 contextlib.redirect_stdout(out):
                PW.main()
            html = page.read_text(encoding="utf-8")
        self.assertIn("校验 a3", html)
        self.assertNotIn("校验 A3", html)

    def test_invalid_crc_fails_before_port(self) -> None:
        for bad in ("zz", "1", "123", "a3 "):
            ser = FakeSerial([])
            open_link = mock.MagicMock(return_value=ser)
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(
                     sys, "argv",
                     ["pwcard_tool.py", "--port", "COM9", "card",
                      "--crc", bad]):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
            self.assertIn("--crc", str(ctx.exception))
            open_link.assert_not_called()
            self.assertEqual(ser.written, [])


class CardHtmlTest(unittest.TestCase):
    """The standalone card file shares the page's print-view design and
    never carries a seed; the CRC footer only appears when known."""

    def _html(self, crc=None):
        return PW.card_html(list(CARD_ROWS), crc=crc)

    def test_structure(self) -> None:
        html = self._html()
        self.assertIn("@page { size: 85.6mm 54mm; margin: 0; }", html)
        self.assertIn("密码卡", html)
        for col in PW.COLS:
            self.assertIn("<th>%s</th>" % col, html)
        for number, row in enumerate(CARD_ROWS, 1):
            self.assertIn("<th>%d</th>" % number, html)
            self.assertIn("".join("<td>%s</td>" % ch for ch in row), html)
        self.assertNotIn("校验", html)  # no CRC known -> no footer

    def test_crc_footer_when_known(self) -> None:
        self.assertIn("校验 a3", self._html(crc="a3"))

    def test_never_carries_a_seed(self) -> None:
        html = self._html()
        self.assertNotIn("SEED", html.upper())
        self.assertNotIn(SEED_HEX, html)
        self.assertNotIn("种子", html)


class RestoreMainTest(unittest.TestCase):
    """restore: validate the whole backup first, then LIST-preflight the
    stored names (a backup site already on the device is restored with
    SET), send SEED (75 s, with the on-device OK hint) and the site lines
    in order; an "ERR 忙" is retried once, any other ERR stops with exit
    status 2 plus a progress line, and the transcript masks the seed."""

    BACKUP_TEXT = ("# wallet backup\n"
                   "\n"
                   "PWCARD 1\n"
                   + SEED_LINE + "\n"
                   "SITE github PW 3 c 16\n"
                   "SITE GITLAB PIN 8 J 6\n"
                   "OK EXPORT 2\n")

    def _run(self, backup_text, exchange_mock):
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text(backup_text, encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(PW, "exchange", exchange_mock), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                PW.main()
        open_link.assert_called_once_with("COM9", 115200)
        self.assertTrue(ser.closed)
        return out.getvalue(), err.getvalue()

    def test_sends_seed_with_75s_and_adds_with_15s(self) -> None:
        exch = mock.MagicMock(side_effect=device_exchange(stored=()))
        out, err = self._run(self.BACKUP_TEXT, exch)
        # order: preflight LIST, SEED (file order), then the two ADD lines
        self.assertEqual(
            exch.call_args_list,
            [mock.call(mock.ANY, "LIST", timeout=15.0),
             mock.call(mock.ANY, "SEED " + SEED_HEX + " " + SEED_CRC, timeout=75.0),
             mock.call(mock.ANY, "ADD GITHUB PW 3 C 16", timeout=15.0),
             mock.call(mock.ANY, "ADD GITLAB PIN 8 J 6", timeout=15.0)])
        self.assertIn("请在设备上按 OK 确认恢复种子", err)
        self.assertIn("预检：设备上已有 0 个站点", err)
        self.assertIn("恢复完成：已处理 2/2 个站点；种子已应用", err)
        # M7: the transcript masks the seed instead of leaking the hex
        self.assertIn("> SEED <已遮蔽> " + SEED_CRC, out)
        self.assertNotIn(SEED_HEX, out)
        self.assertIn("> ADD GITHUB PW 3 C 16", out)

    def test_stored_same_name_site_is_restored_with_set(self) -> None:
        # M1: a name the device already stores is overwritten in place,
        # so a re-run after an interrupted restore converges
        exch = mock.MagicMock(side_effect=device_exchange(stored=("GITHUB",)))
        out, err = self._run(self.BACKUP_TEXT, exch)
        self.assertEqual(
            exch.call_args_list,
            [mock.call(mock.ANY, "LIST", timeout=15.0),
             mock.call(mock.ANY, "SEED " + SEED_HEX + " " + SEED_CRC, timeout=75.0),
             mock.call(mock.ANY, "SET GITHUB PW 3 C 16", timeout=15.0),
             mock.call(mock.ANY, "ADD GITLAB PIN 8 J 6", timeout=15.0)])
        self.assertIn("覆盖同名站点 GITHUB", err)
        self.assertIn("> SET GITHUB PW 3 C 16", out)

    def test_stored_names_update_within_one_run(self) -> None:
        # after a successful ADD the name counts as stored, so a repeated
        # row in the same backup turns into SET instead of a dup ERR
        exch = mock.MagicMock(side_effect=device_exchange(stored=()))
        out, err = self._run("SITE GITHUB PW 3 C 16\n"
                             "SITE GITHUB PIN 8 J 6\n", exch)
        self.assertEqual(
            exch.call_args_list,
            [mock.call(mock.ANY, "LIST", timeout=15.0),
             mock.call(mock.ANY, "ADD GITHUB PW 3 C 16", timeout=15.0),
             mock.call(mock.ANY, "SET GITHUB PIN 8 J 6", timeout=15.0)])

    def test_seedless_backup_only_sends_adds(self) -> None:
        exch = mock.MagicMock(side_effect=device_exchange(stored=()))
        out, err = self._run("SITE GITHUB PW 3 C 16\n", exch)
        self.assertEqual(exch.call_args_list,
                         [mock.call(mock.ANY, "LIST", timeout=15.0),
                          mock.call(mock.ANY, "ADD GITHUB PW 3 C 16", timeout=15.0)])
        self.assertNotIn("请在设备上按 OK", err)
        self.assertNotIn("种子", err)  # no seed in the plan, no seed talk
        self.assertIn("> ADD GITHUB PW 3 C 16", out)
        self.assertIn("恢复完成：已处理 1/1 个站点", err)

    def test_backup_without_seed_line_is_accepted_as_commands(self) -> None:
        # A raw command file (no backup header, no SITE rows) needs no
        # preflight and restores fine.
        exch = mock.MagicMock(side_effect=device_exchange(stored=()))
        out, err = self._run("ADD GITHUB PW 3 C 16\nDEL GITLAB\n", exch)
        self.assertEqual(
            exch.call_args_list,
            [mock.call(mock.ANY, "ADD GITHUB PW 3 C 16", timeout=15.0),
             mock.call(mock.ANY, "DEL GITLAB", timeout=15.0)])

    def test_first_err_stops_with_exit_2_and_progress(self) -> None:
        # Real exchange(): the preflight LIST passes, the seed gets ERR,
        # so no ADD line is ever sent and the progress says so (M1).
        ser = FakeSerial([b"OK LIST 0\n", "ERR 种子非法\n".encode("utf-8")])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text(self.BACKUP_TEXT, encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertEqual(ser.written, [b"LIST\n",
                                       ("SEED " + SEED_HEX + " " + SEED_CRC + "\n").encode()])
        self.assertTrue(ser.closed)
        self.assertIn("ERR 种子非法", out.getvalue())
        self.assertIn("恢复中断：已处理 0/2 个站点；种子未应用", err.getvalue())

    def test_err_after_seed_reports_seed_applied(self) -> None:
        ser = FakeSerial([b"OK LIST 0\n", b"OK SEED\n",
                          "ERR 站点已满\n".encode("utf-8")])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text(self.BACKUP_TEXT, encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertEqual(ser.written, [b"LIST\n",
                                       ("SEED " + SEED_HEX + " " + SEED_CRC + "\n").encode(),
                                       b"ADD GITHUB PW 3 C 16\n"])
        self.assertIn("恢复中断：已处理 0/2 个站点；种子已应用", err.getvalue())

    def test_busy_reply_is_retried_once_then_succeeds(self) -> None:
        # "ERR 忙" leaves the store untouched: wait 1 s, resend (M1)
        ser = FakeSerial([b"OK LIST 0\n", "ERR 忙\n".encode("utf-8"),
                          b"OK ADD GITHUB\n"])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text("SITE GITHUB PW 3 C 16\n", encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(PW.time, "sleep") as sleep_mock, \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                PW.main()
        sleep_mock.assert_called_once_with(1.0)
        self.assertEqual(ser.written, [b"LIST\n", b"ADD GITHUB PW 3 C 16\n",
                                       b"ADD GITHUB PW 3 C 16\n"])
        self.assertIn("ERR 忙：设备界面正忙，1 秒后重试同一条指令", err.getvalue())
        self.assertIn("恢复完成：已处理 1/1 个站点", err.getvalue())

    def test_second_busy_reply_stops_with_exit_2(self) -> None:
        ser = FakeSerial([b"OK LIST 0\n", "ERR 忙\n".encode("utf-8"),
                          "ERR 忙\n".encode("utf-8")])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text("SITE GITHUB PW 3 C 16\n", encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(PW.time, "sleep"), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertIn("恢复中断：已处理 0/1 个站点", err.getvalue())

    def test_seed_warning_before_restore(self) -> None:
        # M7: restore prints the same plaintext-seed warning as export
        exch = mock.MagicMock(side_effect=device_exchange(stored=()))
        out, err = self._run(self.BACKUP_TEXT, exch)
        self.assertIn("备份含种子明文，妥善保管", err)

    def test_utf8_bom_backup_is_accepted(self) -> None:
        # L1: Notepad's "UTF-8 with BOM" must not break the header check
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        exch = mock.MagicMock(side_effect=device_exchange(stored=()))
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_bytes(b"\xef\xbb\xbfSITE GITHUB PW 3 C 16\n")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(PW, "exchange", exch), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                PW.main()
        self.assertEqual(exch.call_args_list,
                         [mock.call(mock.ANY, "LIST", timeout=15.0),
                          mock.call(mock.ANY, "ADD GITHUB PW 3 C 16", timeout=15.0)])

    def test_utf16_backup_fails_with_short_message(self) -> None:
        # L1: PowerShell 5.1 redirection produces UTF-16; one short line,
        # before the port is opened
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_bytes("SITE GITHUB PW 3 C 16\n".encode("utf-16"))
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertIn("UTF-16", str(ctx.exception))
        open_link.assert_not_called()

    def test_wrong_header_version_fails_before_port(self) -> None:
        self._assert_fails_before_port("PWCARD 2\n" + SEED_LINE + "\nOK EXPORT 0\n")

    def test_export_count_mismatch_fails_before_port(self) -> None:
        self._assert_fails_before_port(
            "PWCARD 1\n" + SEED_LINE + "\nSITE GITHUB PW 3 C 16\nOK EXPORT 2\n")

    def test_bad_seed_crc_fails_before_port(self) -> None:
        self._assert_fails_before_port("PWCARD 1\nSEED %s ff\nOK EXPORT 0\n" % SEED_HEX)

    def test_unknown_line_fails_before_port(self) -> None:
        self._assert_fails_before_port("HELLO WORLD\n")

    def test_illegal_add_line_fails_before_port(self) -> None:
        self._assert_fails_before_port("ADD ok PW 9 C 16\n")

    def test_empty_backup_never_opens_the_port(self) -> None:
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        err = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text("\n# only a comment\n   \n", encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]), \
                 contextlib.redirect_stderr(err):
                PW.main()
        open_link.assert_not_called()
        self.assertEqual(ser.written, [])
        self.assertFalse(ser.closed)
        self.assertIn("没有可恢复的站点", err.getvalue())

    def _assert_fails_before_port(self, backup_text):
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text(backup_text, encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "restore", str(backup)]):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertIsInstance(ctx.exception.code, str)
        open_link.assert_not_called()
        self.assertEqual(ser.written, [])


class BatchCommandTest(unittest.TestCase):
    """batch_command maps backup rows to device commands while passing
    console commands through verbatim; invalid lines raise SystemExit."""

    def test_blank_and_comment_lines_return_none(self) -> None:
        for raw in ("", "   ", "\t\r\n", "# comment", "  # indented comment"):
            self.assertIsNone(PW.batch_command(raw))

    def test_pwcard_header_lines_are_skipped(self) -> None:
        self.assertIsNone(PW.batch_command("PWCARD 1"))
        self.assertIsNone(PW.batch_command("pwcard 1"))

    def test_site_rows_become_site_payloads(self) -> None:
        # the runner picks ADD or SET after the preflight LIST (M1), so a
        # SITE row plans the normalized arguments instead of an ADD line
        self.assertEqual(PW.batch_command("SITE github PW 3 c 16"),
                         ("site", ("GITHUB", "PW", "3", "C", "16")))
        self.assertEqual(PW.batch_command("SITE  MY SITE  PIN 8 j 6"),
                         ("site", ("MY SITE", "PIN", "8", "J", "6")))

    def test_marginal_space_name_is_folded_for_site(self) -> None:
        # " A" keeps the spaces in the backup but folds to "A" on the way
        # back in (export warns about exactly this rewrite)
        self.assertEqual(PW.batch_command("SITE  A PW 3 C 8"),
                         ("site", ("A", "PW", "3", "C", "8")))

    def test_empty_name_site_row_is_skipped_with_warning(self) -> None:
        # M2: the link protocol cannot address an unnamed site
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertIsNone(PW.batch_command("SITE  PW 3 C 8"))
        self.assertIn("空名站点", err.getvalue())

    def test_broken_site_row_raises_system_exit(self) -> None:
        for raw in ("SITE GITHUB PW 9 C 16", "SITE PW 3 C 16",
                    "SITE GIT@B PW 3 C 16", "SITE GITHUB PW 3 C"):
            with self.assertRaises(SystemExit) as ctx:
                PW.batch_command(raw)
            self.assertIsInstance(ctx.exception.code, str)

    def test_seed_lines_are_validated_and_normalized(self) -> None:
        self.assertEqual(PW.batch_command("SEED " + SEED_HEX.upper()),
                         ("seed", "SEED " + SEED_HEX))
        self.assertEqual(
            PW.batch_command("SEED %s %s" % (SEED_HEX.upper(), SEED_CRC.upper())),
            ("seed", "SEED " + SEED_HEX + " " + SEED_CRC))

    def test_bad_seed_raises_system_exit(self) -> None:
        for raw in ("SEED 1234", "SEED %s 00" % SEED_HEX, "SEED",
                    "SEED %s zz" % SEED_HEX, "SEED " + "0" * 32):
            with self.assertRaises(SystemExit):
                PW.batch_command(raw)

    def test_console_commands_pass_through_verbatim(self) -> None:
        for line in ("ADD GITHUB PW 3 C 16", "ADD MY SITE PW 1 A 8",
                     "SET GITLAB PIN 8 J 6", "DEL GITHUB", "DEL OLD SITE",
                     "LIST", "CARD", "EXPORT", "list", "card", "export"):
            self.assertEqual(PW.batch_command(line), ("send", line))

    def test_console_commands_are_normalized_to_canonical_form(self) -> None:
        # L7: the device's parser splits on single spaces, so a tab- or
        # double-space separated line would be answered with ERR; batch
        # rebuilds ADD/SET/DEL lines canonically like add/set/del do
        self.assertEqual(PW.batch_command("ADD\tGITHUB PW 3 C 16"),
                         ("send", "ADD GITHUB PW 3 C 16"))
        self.assertEqual(PW.batch_command("ADD A  B PW 1 A 8"),
                         ("send", "ADD A B PW 1 A 8"))
        self.assertEqual(PW.batch_command("DEL  OLD  SITE"),
                         ("send", "DEL OLD SITE"))
        self.assertEqual(PW.batch_command("SET github pw 3 c 16"),
                         ("send", "SET GITHUB PW 3 C 16"))

    def test_console_commands_with_bad_args_raise_system_exit(self) -> None:
        for line in ("ADD GITHUB PW 9 C 16", "SET GITLAB PIN 8 J 7",
                     "DEL", "LIST now", "CARD all", "EXPORT file.txt"):
            with self.assertRaises(SystemExit):
                PW.batch_command(line)

    def test_unknown_line_raises_system_exit(self) -> None:
        # "PWCARD ..." lines are backup headers and always skipped, so
        # they are not "unknown"; everything else outside the known verbs
        # (including reply lines like "OK EXPORT 1") is refused.
        for line in ("HELLO", "OK EXPORT 1", "PING 1 2"):
            with self.assertRaises(SystemExit) as ctx:
                PW.batch_command(line)
            self.assertIn(line.split()[0], str(ctx.exception))


class BatchMainTest(unittest.TestCase):
    """Drive main()'s batch branch end to end: one port open, whole-file
    validation first (a full export file is accepted, M4), a LIST
    preflight before SITE rows, masked transcript on stdout, first ERR
    stops with exit 2 plus a progress line."""

    def test_batch_runs_backup_and_console_lines_over_one_open(self) -> None:
        script = "\n".join([
            "# restore and verify",
            "",
            "PWCARD 1",
            "SEED " + SEED_HEX + " " + SEED_CRC,
            "SITE github PW 3 c 16",
            "LIST",
            "CARD",
        ]) + "\n"
        card_reply = b"".join(
            ("CARD %d %s\n" % (i, row)).encode("utf-8")
            for i, row in enumerate(CARD_ROWS, 1)) + b"OK CARD\n"
        ser = FakeSerial([b"OK LIST 0\n", b"OK SEED\n", b"OK ADD GITHUB\n",
                          b"OK LIST 0\n", card_reply])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            script_file = Path(tmp) / "cmds.txt"
            script_file.write_text(script, encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "batch", str(script_file)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                PW.main()
        open_link.assert_called_once_with("COM9", 115200)
        self.assertTrue(ser.closed)
        self.assertEqual(ser.written, [
            b"LIST\n",  # preflight before the SITE rows
            ("SEED " + SEED_HEX + " " + SEED_CRC + "\n").encode("utf-8"),
            b"ADD GITHUB PW 3 C 16\n",
            b"LIST\n",
            b"CARD\n",
        ])
        transcript = out.getvalue()
        self.assertNotIn("PWCARD 1", transcript)  # header line skipped
        self.assertIn("请在设备上按 OK 确认恢复种子", err.getvalue())
        # M7: the seed is masked in the transcript
        self.assertIn("> SEED <已遮蔽> " + SEED_CRC, transcript)
        self.assertNotIn(SEED_HEX, transcript)
        self.assertIn("OK SEED", transcript)
        self.assertIn("> ADD GITHUB PW 3 C 16", transcript)
        self.assertIn("> CARD", transcript)
        self.assertIn("OK CARD", transcript)
        self.assertIn("备份含种子明文，妥善保管", err.getvalue())
        self.assertIn("恢复完成：已处理 1/1 个站点；种子已应用", err.getvalue())

    def test_batch_accepts_a_full_export_file(self) -> None:
        # M4: header, SEED/SITE rows and the OK EXPORT n terminator feed
        # batch directly; the terminator count is checked at plan time
        script = "\n".join(["PWCARD 1", SEED_LINE,
                            "SITE github PW 3 c 16", "OK EXPORT 1"]) + "\n"
        ser = FakeSerial([b"OK LIST 0\n", b"OK SEED\n", b"OK ADD GITHUB\n"])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            script_file = Path(tmp) / "backup.txt"
            script_file.write_text(script, encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "batch", str(script_file)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                PW.main()
        self.assertEqual(ser.written, [
            b"LIST\n",
            ("SEED " + SEED_HEX + " " + SEED_CRC + "\n").encode("utf-8"),
            b"ADD GITHUB PW 3 C 16\n",
        ])
        self.assertNotIn("OK EXPORT", out.getvalue())
        self.assertNotIn("PWCARD 1", out.getvalue())

    def test_batch_export_count_mismatch_fails_before_port(self) -> None:
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / "backup.txt"
            script.write_text("PWCARD 1\n" + SEED_LINE +
                              "\nSITE GITHUB PW 3 C 16\nOK EXPORT 2\n",
                              encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "batch", str(script)]):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertIn("OK EXPORT 2", str(ctx.exception))
        open_link.assert_not_called()

    def test_batch_reads_commands_from_stdin(self) -> None:
        ser = FakeSerial([b"OK LIST 0\n", b"OK ADD GITHUB\n", b"OK DEL GITHUB\n"])
        out = io.StringIO()
        stdin = io.StringIO("SITE github PW 3 c 16\nDEL GITHUB\n")
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "stdin", stdin), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "batch"]), \
             contextlib.redirect_stdout(out):
            PW.main()
        self.assertEqual(ser.written, [
            b"LIST\n",
            b"ADD GITHUB PW 3 C 16\n",
            b"DEL GITHUB\n",
        ])
        self.assertTrue(ser.closed)

    def test_invalid_line_fails_before_opening_port(self) -> None:
        for bad_line in ("HELLO", "SITE ok PW 9 C 16", "SEED 1234",
                         "ADD ok PW 3 C", "OK EXPORT 1"):
            ser = FakeSerial([b"OK ADD GITHUB\n"])
            open_link = mock.MagicMock(return_value=ser)
            out = io.StringIO()
            with tempfile.TemporaryDirectory() as tmp:
                script = Path(tmp) / "cmds.txt"
                script.write_text("LIST\n" + bad_line + "\n", encoding="utf-8")
                with mock.patch.object(PW, "open_link", open_link), \
                     mock.patch.object(sys, "argv",
                                       ["pwcard_tool.py", "--port", "COM9",
                                        "batch", str(script)]), \
                     contextlib.redirect_stdout(out):
                    with self.assertRaises(SystemExit) as ctx:
                        PW.main()
            self.assertIsInstance(ctx.exception.code, str)
            self.assertTrue(ctx.exception.code)
            open_link.assert_not_called()
            self.assertEqual(ser.written, [])

    def test_empty_and_comments_only_sends_nothing(self) -> None:
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        out, err = io.StringIO(), io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / "empty.txt"
            script.write_text("\n# only a comment\n   \nPWCARD 1\n", encoding="utf-8")
            with mock.patch.object(PW, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "batch", str(script)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                PW.main()
        open_link.assert_not_called()
        self.assertEqual(ser.written, [])
        self.assertFalse(ser.closed)
        self.assertEqual(out.getvalue(), "")
        self.assertIn("没有可发送的指令", err.getvalue())

    def test_batch_stops_at_first_err(self) -> None:
        # The transcript keeps the reason on stdout, the batch stops before
        # the next line, and the exit status is 2 with a progress line.
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / "cmds.txt"
            script.write_text("# one ok line, then one failing\n"
                              "SITE ALPHA PW 1 A 8\nSITE BRAVO PW 2 B 8\n",
                              encoding="utf-8")
            ser = FakeSerial([b"OK LINK OPEN\n", b"OK LIST 0\n", b"OK ADD ALPHA\n",
                              "ERR 站点已满\n".encode("utf-8")])
            out, err = io.StringIO(), io.StringIO()
            with mock.patch.object(PW, "open_link", return_value=ser), \
                 mock.patch.object(sys, "argv",
                                   ["pwcard_tool.py", "--port", "COM9",
                                    "batch", str(script)]), \
                 contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with self.assertRaises(SystemExit) as ctx:
                    PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertEqual(ser.written, [
            b"LIST\n",
            b"ADD ALPHA PW 1 A 8\n",
            b"ADD BRAVO PW 2 B 8\n",
        ])
        transcript = out.getvalue()
        self.assertNotIn("OK LINK OPEN", transcript)
        self.assertIn("OK ADD ALPHA", transcript)
        self.assertIn("ERR 站点已满", transcript)
        self.assertIn("恢复中断：已处理 1/2 个站点", err.getvalue())


class AddMainErrTest(unittest.TestCase):
    """An "ERR ..." reply ends single-command runs with exit status 2 and
    the reason (plus a known-reason hint) on stderr; a terminator that
    does not answer the command fails loudly instead (M5)."""

    def test_add_err_reply(self) -> None:
        ser = FakeSerial(["ERR 名称重复\n".encode("utf-8")])
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "add",
                                "GITHUB", "PW", "3", "C", "16"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as ctx:
                PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertEqual(out.getvalue(), "")
        self.assertIn("ERR 名称重复", err.getvalue())
        self.assertIn("（提示：", err.getvalue())  # L5: known-reason hint
        self.assertTrue(ser.closed)

    def test_del_err_reply(self) -> None:
        ser = FakeSerial(["ERR 无此站点\n".encode("utf-8")])
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "del",
                                "GONE"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as ctx:
                PW.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertIn("ERR 无此站点", err.getvalue())

    def test_add_wrong_terminator_fails_with_mismatch_hint(self) -> None:
        # a leftover reply from an interrupted previous run must not read
        # as success (M5)
        ser = FakeSerial([b"OK LIST 0\n"])
        out = io.StringIO()
        with mock.patch.object(PW, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["pwcard_tool.py", "--port", "COM9", "add",
                                "GITHUB", "PW", "3", "C", "16"]), \
             contextlib.redirect_stdout(out):
            with self.assertRaises(ValueError) as ctx:
                PW.main()
        self.assertIn("应答与指令不符", str(ctx.exception))
        self.assertEqual(out.getvalue(), "")
        self.assertTrue(ser.closed)


class SerialImportTest(unittest.TestCase):
    def test_module_imports_without_pyserial(self) -> None:
        # Re-exec the module in a process where serial was never imported;
        # a top-level `import serial` would make the whole tool unusable
        # for dry runs on machines without pyserial.
        self.assertNotIn("serial", sys.modules)
        spec = importlib.util.spec_from_file_location(
            "pwcard_tool_fresh", ROOT / "tools" / "pwcard_tool.py"
        )
        assert spec and spec.loader
        fresh = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = fresh
        spec.loader.exec_module(fresh)
        self.assertNotIn("serial", sys.modules)


class ParseListRowTest(unittest.TestCase):
    """LIST reply rows: the name is split from the right (inner spaces
    survive), an unnamed site comes back as "" (M2), and log lines come
    back as None so the restore preflight ignores them."""

    def test_named_row(self) -> None:
        self.assertEqual(PW.parse_list_row("LIST 1 GITHUB PW 3 C 16"), "GITHUB")

    def test_name_with_inner_space(self) -> None:
        self.assertEqual(PW.parse_list_row("LIST 2 MY SITE PIN 8 J 6"),
                         "MY SITE")

    def test_empty_name_row(self) -> None:
        # the device keyboard can save an unnamed site; the row then has a
        # double space after the index
        self.assertEqual(PW.parse_list_row("LIST 1  PW 3 C 8"), "")

    def test_marginal_space_name_kept_verbatim(self) -> None:
        # "LIST 1  A PW 3 C 8" stores the name " A"
        self.assertEqual(PW.parse_list_row("LIST 1  A PW 3 C 8"), " A")

    def test_log_lines_and_broken_rows_return_none(self) -> None:
        for line in ("I (123) boot: ok", "LIST", "LIST x",
                     "LIST 1 GITHUB PW 9 C 16", "LIST 1 GITHUB PW 3 K 16"):
            self.assertIsNone(PW.parse_list_row(line))


class MaskSeedTextTest(unittest.TestCase):
    """Seed masking for transcripts and error messages (M7/L10): full
    "SEED <hex>[ crc]" lines collapse to "SEED <已遮蔽>[ crc]", truncated
    lines and echoed fragments (8+ hex digits) are masked too."""

    def test_full_line_with_crc(self) -> None:
        self.assertEqual(PW.mask_seed_text("> " + SEED_LINE),
                         "> SEED <已遮蔽> " + SEED_CRC)

    def test_full_line_without_crc(self) -> None:
        self.assertEqual(PW.mask_seed_text("SEED " + SEED_HEX), "SEED <已遮蔽>")

    def test_partial_seed_line_is_masked(self) -> None:
        self.assertEqual(PW.mask_seed_text("← SEED 00112233445"),
                         "← SEED <已遮蔽>")

    def test_uppercase_hex_is_masked(self) -> None:
        self.assertEqual(PW.mask_seed_text("SEED " + SEED_HEX.upper()),
                         "SEED <已遮蔽>")

    def test_short_hex_after_seed_is_kept(self) -> None:
        self.assertEqual(PW.mask_seed_text("SEED abc"), "SEED abc")

    def test_non_seed_text_is_untouched(self) -> None:
        self.assertEqual(PW.mask_seed_text("I (1) boot: crc=0xF4"),
                         "I (1) boot: crc=0xF4")


class CheckReplyTest(unittest.TestCase):
    """M5: the terminator must answer exactly this command; anything else
    (a leftover reply, dropped rows) raises with the mismatch hint."""

    def test_add_echo_matches(self) -> None:
        PW.check_reply("ADD GITHUB PW 3 C 16", "OK ADD GITHUB", [])

    def test_add_spaced_name_echo_matches(self) -> None:
        PW.check_reply("ADD MY SITE PW 1 A 8", "OK ADD MY SITE", [])

    def test_add_wrong_terminator_rejected(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            PW.check_reply("ADD GITHUB PW 3 C 16", "OK LIST 0", [])
        self.assertIn("应答与指令不符", str(ctx.exception))

    def test_del_echo(self) -> None:
        PW.check_reply("DEL OLD SITE", "OK DEL OLD SITE", [])
        with self.assertRaises(ValueError):
            PW.check_reply("DEL OLD SITE", "OK DEL OLD", [])

    def test_seed_needs_exact_ok_seed(self) -> None:
        PW.check_reply("SEED abcd", "OK SEED", [])
        with self.assertRaises(ValueError):
            PW.check_reply("SEED abcd", "OK LIST 0", [])

    def test_card_needs_exact_ok_card(self) -> None:
        PW.check_reply("CARD", "OK CARD", [])
        with self.assertRaises(ValueError):
            PW.check_reply("CARD", "OK LIST 0", [])

    def test_list_count_mismatch(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            PW.check_reply("LIST", "OK LIST 3", ["LIST 1 A PW 1 A 4"])
        self.assertIn("行数 1", str(ctx.exception))
        self.assertIn("应答与指令不符", str(ctx.exception))

    def test_list_ignores_log_lines_for_the_count(self) -> None:
        PW.check_reply("LIST", "OK LIST 1",
                       ["I (1) log", "LIST 1 A PW 1 A 4"])

    def test_export_count_mismatch(self) -> None:
        with self.assertRaises(ValueError):
            PW.check_reply("EXPORT", "OK EXPORT 2",
                           ["PWCARD 1", "SEED abcd", "SITE A PW 1 A 4"])

    def test_export_ok(self) -> None:
        PW.check_reply("EXPORT", "OK EXPORT 1",
                       ["PWCARD 1", "SEED abcd", "SITE A PW 1 A 4"])


class ReadLinesTest(unittest.TestCase):
    """Backup/batch files: UTF-8 with or without BOM; UTF-16 and invalid
    bytes fail with a short message before the port is opened (L1)."""

    def _write(self, tmp, raw):
        path = Path(tmp) / "in.txt"
        path.write_bytes(raw)
        return path

    def test_utf8_with_bom(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = self._write(tmp, b"\xef\xbb\xbfPWCARD 1\nSITE A PW 1 A 4\n")
            self.assertEqual(PW.read_lines(str(path)),
                             ["PWCARD 1", "SITE A PW 1 A 4"])

    def test_plain_utf8(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = self._write(tmp, "SITE A PW 1 A 4\n".encode("utf-8"))
            self.assertEqual(PW.read_lines(str(path)), ["SITE A PW 1 A 4"])

    def test_utf16_rejected_with_hint(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = self._write(tmp, "SITE A PW 1 A 4\n".encode("utf-16"))
            with self.assertRaises(SystemExit) as ctx:
                PW.read_lines(str(path))
            self.assertIn("UTF-16", str(ctx.exception))

    def test_invalid_bytes_rejected_with_hint(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = self._write(tmp, b"\xff\xfb\x01not really utf-8")
            with self.assertRaises(SystemExit) as ctx:
                PW.read_lines(str(path))
            self.assertIn("UTF-8", str(ctx.exception))

    def test_missing_file_friendly_error(self) -> None:
        missing = Path(tempfile.gettempdir()) / "no-such-pwcard-file.txt"
        with self.assertRaises(SystemExit) as ctx:
            PW.read_lines(str(missing))
        self.assertIn("无法读取", str(ctx.exception))


class PlanLinesTest(unittest.TestCase):
    """The planner feeds restore and batch alike: it validates PWCARD
    headers and OK EXPORT terminators (so batch accepts a full export
    file, M4), warns about space-folded and empty names (L2/M2) and
    raises on the first invalid line."""

    def test_full_export_file_plans_seed_and_sites(self) -> None:
        lines = ["PWCARD 1", SEED_LINE, "SITE github PW 3 c 16", "OK EXPORT 1"]
        self.assertEqual(PW.plan_lines(lines),
                         [("seed", "SEED " + SEED_HEX + " " + SEED_CRC),
                          ("site", ("GITHUB", "PW", "3", "C", "16"))])

    def test_terminator_count_mismatch_raises(self) -> None:
        with self.assertRaises(SystemExit):
            PW.plan_lines(["PWCARD 1", SEED_LINE, "OK EXPORT 2"])

    def test_wrong_header_version_raises(self) -> None:
        with self.assertRaises(SystemExit):
            PW.plan_lines(["PWCARD 2", SEED_LINE, "OK EXPORT 0"])

    def test_bare_verb_line_raises_value_error_not_indexerror(self) -> None:
        # L1: "SITE" with no arguments must fail with the usage message,
        # not with an uncaught IndexError traceback
        with self.assertRaises(SystemExit) as ctx:
            PW.plan_lines(["SITE"])
        self.assertIn("SITE", str(ctx.exception))

    def test_folded_space_names_warn(self) -> None:
        # L2: restore/batch warn when restoring would store another name
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            PW.plan_lines(["SITE  A PW 3 C 8"])
        self.assertIn("' A' -> 'A'", err.getvalue())

    def test_empty_name_row_warns_and_is_skipped(self) -> None:
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            plan = PW.plan_lines([SEED_LINE, "SITE  PW 3 C 8", "OK EXPORT 1"])
        self.assertEqual([kind for kind, _ in plan], ["seed"])
        self.assertIn("空名站点", err.getvalue())


class BlePageTest(unittest.TestCase):
    """The BLE page must keep the device name prefix, the NUS-based flow,
    the print-view card CSS and every control the README points at; the
    card alphabet must be identical to the tool's."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.html = (ROOT / "tools" / "pwcard_ble.html").read_text(encoding="utf-8")

    def test_required_controls_and_prefix(self) -> None:
        for marker in (
            "PWCARD-LINK",
            'id="btn-connect"', 'id="btn-list"', 'id="btn-export"',
            'id="btn-card"', 'id="btn-add"', 'id="btn-set"', 'id="btn-del"',
            'id="btn-restore"', 'id="btn-copy"', 'id="site-name"',
            'id="site-mode"', 'id="site-row"', 'id="site-col"',
            'id="site-len"', 'id="export-out"', 'id="export-warn"',
            'id="restore-in"', 'id="print-area"', 'id="log"',
            "6e400001-b5a3-f393-e0a9-e50e24dcca9e",
            "OK LINK OPEN", "OK LINK CLOSE",
            "75000",  # SEED waits for the on-device OK press
            "@page { size: 85.6mm 54mm; margin: 0; }",
            "备份含种子明文，妥善保管",
            "请在设备上按 OK 确认恢复种子",
        ):
            self.assertIn(marker, self.html, marker)

    def test_card_alphabet_matches_the_tool(self) -> None:
        self.assertIn('const ALPHABET = "%s"' % PW.ALPHABET, self.html)


if __name__ == "__main__":
    unittest.main()
