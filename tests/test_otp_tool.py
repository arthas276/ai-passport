#!/usr/bin/env python3
"""Host tests for tools/otp_tool.py: otpauth parameter ranges (including
the legacy algorithm=SHA alias), the device's otpauth label -> name rule,
verbatim ADD grouping, the new/legacy EXPORT row formats, EXPORT row-count
and parameter validation, ERR replies failing with exit status 2, empty
exports leaving backups untouched, re-import name warnings, ASCII-only
case folding, hand-typed secret Base32 validation with device-matching
separator skipping, batch export-file mapping and pre-flight validation,
LIST reply parsing and log filtering, serial framing and link lifecycle
banner handling, and non-resetting port setup.

otp_tool.py must stay importable without pyserial (it imports serial only
inside open_link), so these tests run on a plain Python installation.
"""

from __future__ import annotations

import argparse
import contextlib
import importlib.util
import io
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "otp_tool", ROOT / "tools" / "otp_tool.py"
)
assert SPEC and SPEC.loader
OTP = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = OTP
SPEC.loader.exec_module(OTP)


def add_args(name=None, secret=None, qr=None) -> argparse.Namespace:
    return argparse.Namespace(name=name, secret=secret, qr=qr)


class ParseOtpauthTest(unittest.TestCase):
    def test_plain_uri_defaults(self) -> None:
        # The name comes from the label after the last colon ("alice@..."
        # here, cleaned to A-Z 0-9), not from the issuer prefix -- the
        # device derives it the same way. The cleaned name is 17 chars, so
        # the 16-character cap truncates it.
        name, secret = OTP.parse_otpauth(
            "otpauth://totp/Example:alice@example.com?secret=GEZDGNBVGY3TQOJQ"
        )
        self.assertEqual(name, "ALICE EXAMPLE CO")
        self.assertEqual(secret, "GEZDGNBVGY3TQOJQ")

    def test_accepts_every_supported_algorithm_case_insensitive(self) -> None:
        for value in ("SHA1", "sha256", "Sha512", "SHA512"):
            name, _ = OTP.parse_otpauth(
                "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=%s" % value
            )
            self.assertEqual(name, "A")

    def test_accepts_digits_6_7_8(self) -> None:
        for value in ("6", "7", "8"):
            _, secret = OTP.parse_otpauth(
                "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=%s" % value
            )
            self.assertEqual(secret, "JBSWY3DPEHPK3PXP")

    def test_accepts_period_30_and_60(self) -> None:
        for value in ("30", "60"):
            OTP.parse_otpauth(
                "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&period=%s" % value
            )

    def test_accepts_all_parameters_combined(self) -> None:
        name, secret = OTP.parse_otpauth(
            "otpauth://totp/Example%3Aalice?secret=JBSWY3DPEHPK3PXP"
            "&algorithm=sha512&digits=8&period=60"
        )
        self.assertEqual(name, "ALICE")
        self.assertEqual(secret, "JBSWY3DPEHPK3PXP")

    def test_ignores_unknown_parameters_including_issuer(self) -> None:
        # The device names accounts from the label alone; issuer= and other
        # unknown parameters are ignored.
        name, secret = OTP.parse_otpauth(
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&issuer=Example"
            "&image=https%3A%2F%2Fexample.com%2Fx.png&lock=false&counter=1"
        )
        self.assertEqual(name, "A")
        self.assertEqual(secret, "JBSWY3DPEHPK3PXP")

    def test_rejects_non_totp_types(self) -> None:
        for uri in (
            "otpauth://hotp/A?secret=JBSWY3DPEHPK3PXP&counter=1",
            "https://totp/A?secret=JBSWY3DPEHPK3PXP",
            "otpauth://totp/A",
        ):
            with self.assertRaises(ValueError):
                OTP.parse_otpauth(uri)

    def test_rejects_missing_secret(self) -> None:
        with self.assertRaises(ValueError):
            OTP.parse_otpauth("otpauth://totp/A?issuer=Example")

    def test_rejects_digits_outside_6_to_8(self) -> None:
        for value in ("4", "5", "9", "abc"):
            with self.assertRaises(ValueError):
                OTP.parse_otpauth(
                    "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=%s" % value
                )

    def test_rejects_period_outside_30_and_60(self) -> None:
        for value in ("15", "45", "90"):
            with self.assertRaises(ValueError):
                OTP.parse_otpauth(
                    "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&period=%s" % value
                )

    def test_rejects_unsupported_algorithms(self) -> None:
        # Bare SHA is accepted as a SHA1 alias (see AlgorithmAliasTest);
        # everything else outside the three supported algorithms stays
        # rejected, including padded or suffixed spellings.
        for value in ("MD5", "sha1 ", "SHA512X"):
            with self.assertRaises(ValueError):
                OTP.parse_otpauth(
                    "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=%s" % value
                )


class DeviceNameRuleTest(unittest.TestCase):
    """parse_otpauth must derive names exactly like the device's
    derive_link_name: the part after the last colon, sanitized; fallback
    to the part before it when that is empty; empty rejects; 16 chars."""

    def test_issuer_prefix_uses_part_after_colon(self) -> None:
        self.assertEqual(
            OTP.derive_link_name("Example:alice@home"),
            "ALICE HOME",
        )

    def test_two_colons_use_part_after_last(self) -> None:
        self.assertEqual(OTP.derive_link_name("Foo:Bar:baz"), "BAZ")
        name, _ = OTP.parse_otpauth(
            "otpauth://totp/Foo%3ABar%3Abaz?secret=JBSWY3DPEHPK3PXP"
        )
        self.assertEqual(name, "BAZ")

    def test_label_is_cleaned(self) -> None:
        self.assertEqual(OTP.derive_link_name("My-Site #2 (git)"), "MY SITE 2 GIT")
        self.assertEqual(OTP.derive_link_name("  ok  "), "OK")
        name, _ = OTP.parse_otpauth(
            "otpauth://totp/My-Site%232?secret=JBSWY3DPEHPK3PXP"
        )
        self.assertEqual(name, "MY SITE 2")

    def test_empty_name_rejected(self) -> None:
        for label in ("###", ":", "::", ":###", "   "):
            self.assertEqual(OTP.derive_link_name(label), "")
        for label in ("###", "%3A"):
            with self.assertRaises(ValueError):
                OTP.parse_otpauth(
                    "otpauth://totp/%s?secret=JBSWY3DPEHPK3PXP" % label
                )

    def test_fallback_to_part_before_last_colon(self) -> None:
        # Tail cleans to empty -> the head (everything before the last
        # colon) is sanitized instead; without a colon there is no fallback.
        self.assertEqual(OTP.derive_link_name("Example:###"), "EXAMPLE")
        self.assertEqual(OTP.derive_link_name("a:b:###"), "A B")
        self.assertEqual(OTP.derive_link_name("###"), "")

    def test_long_name_truncated_to_16_chars(self) -> None:
        self.assertEqual(
            OTP.derive_link_name("abcdefghijklmnopqrstuvwxyz"),
            "ABCDEFGHIJKLMNOP",
        )
        # A truncation landing right after a merged space must not keep the
        # trailing space.
        self.assertEqual(
            OTP.derive_link_name("abcdefghijklmno pqrs"),
            "ABCDEFGHIJKLMNO",
        )
        name, _ = OTP.parse_otpauth(
            "otpauth://totp/abcdefghijklmnop?secret=JBSWY3DPEHPK3PXP"
        )
        self.assertEqual(name, "ABCDEFGHIJKLMNOP")


class AlgorithmAliasTest(unittest.TestCase):
    def test_bare_sha_accepted_as_sha1(self) -> None:
        # v1.6 accepted algorithm=SHA; restored as a backward-compatible
        # alias for SHA1 (the device accepts it too).
        for value in ("SHA", "sha", "Sha", "sHA"):
            name, secret = OTP.parse_otpauth(
                "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=%s" % value
            )
            self.assertEqual(name, "A")
            self.assertEqual(secret, "JBSWY3DPEHPK3PXP")

    def test_real_algorithms_still_accepted_case_insensitive(self) -> None:
        for value in ("SHA1", "sha1", "SHA256", "sha256", "SHA512", "sha512"):
            OTP.parse_otpauth(
                "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=%s" % value
            )


class BuildAddLineTest(unittest.TestCase):
    def test_otpauth_link_is_sent_verbatim(self) -> None:
        uri = ("otpauth://totp/Example%3Aalice?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=sha512&digits=8&period=60&issuer=Example")
        summary, line = OTP.build_add_line(add_args(name=uri))
        self.assertEqual(line, "ADD " + uri)
        self.assertIn("verbatim", summary)

    def test_name_and_secret_grouping_unchanged(self) -> None:
        summary, line = OTP.build_add_line(add_args(name="my site", secret="jbswy3dpehpk3pxp"))
        self.assertEqual(line, "ADD MY SITE JBSWY3DPEHPK3PXP")
        self.assertIn("MY SITE", summary)

    def test_hotp_link_rejected_before_grouping(self) -> None:
        with self.assertRaises(ValueError):
            OTP.build_add_line(
                add_args(name="otpauth://hotp/A?secret=JBSWY3DPEHPK3PXP&counter=1")
            )

    def test_link_with_out_of_range_digits_rejected_before_grouping(self) -> None:
        with self.assertRaises(ValueError):
            OTP.build_add_line(
                add_args(name="otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=9")
            )

    def test_missing_input_rejected(self) -> None:
        with self.assertRaises(SystemExit):
            OTP.build_add_line(add_args(name="SITE", secret=None))
        with self.assertRaises(SystemExit):
            OTP.build_add_line(add_args())


class TypedSecretValidationTest(unittest.TestCase):
    """Hand-typed secrets must be Base32: spaces, tabs and hyphens are
    dropped first (the device's otp_base32_decode skips spaces, hyphens
    and padding, and services print keys grouped, e.g. "JBSW Y3DP EHPK
    3PXP"), ascii_upper maps only a-z, and anything else is rejected
    before any ADD line exists -- exotic input (e.g. ß) must fail loudly
    instead of being rewritten into legal Base32 ("SS") and silently
    stored by the device as a wrong key."""

    def test_lowercase_secret_is_uppercased_and_accepted(self) -> None:
        summary, line = OTP.build_add_line(
            add_args(name="SITE", secret="jbswy3dpehpk3pxp"))
        self.assertEqual(line, "ADD SITE JBSWY3DPEHPK3PXP")

    def test_padded_secret_is_accepted(self) -> None:
        _, line = OTP.build_add_line(
            add_args(name="SITE", secret="jbswy3dpehpk3pxp="))
        self.assertEqual(line, "ADD SITE JBSWY3DPEHPK3PXP=")

    def test_grouped_secret_with_spaces_is_accepted(self) -> None:
        # Services print Base32 keys in groups of four; the device skips
        # the spaces, so the tool must too -- and the ADD line carries the
        # compacted uppercase form.
        summary, line = OTP.build_add_line(
            add_args(name="SITE", secret="JBSW Y3DP EHPK 3PXP"))
        self.assertEqual(line, "ADD SITE JBSWY3DPEHPK3PXP")
        self.assertIn("secret: JBSW...", summary)

    def test_hyphenated_secret_is_accepted(self) -> None:
        _, line = OTP.build_add_line(
            add_args(name="SITE", secret="JBSW-Y3DP-EHPK-3PXP"))
        self.assertEqual(line, "ADD SITE JBSWY3DPEHPK3PXP")

    def test_tabs_and_mixed_case_are_normalized(self) -> None:
        _, line = OTP.build_add_line(
            add_args(name="SITE", secret="jbsw\tY3dp-EHPK 3pxp"))
        self.assertEqual(line, "ADD SITE JBSWY3DPEHPK3PXP")

    def test_base32_secret_returns_the_compact_uppercase_form(self) -> None:
        self.assertEqual(OTP.base32_secret("jbsw y3dp-ehpk\t3pxp"),
                         "JBSWY3DPEHPK3PXP")

    def test_non_base32_characters_rejected(self) -> None:
        # ß (str.upper() would make it "SS") and the digit 1 (not in the
        # Base32 alphabet) stay refused even next to separators; the
        # separators themselves are no longer a reason to reject.
        for bad in ("jbswßy3dpehpk3pxp", "jbsw1y3dpehpk3pxp",
                    "jbsw ßy3dpehpk3pxp", "jbsw1 y3dpehpk3pxp"):
            with self.assertRaises(SystemExit) as ctx:
                OTP.build_add_line(add_args(name="SITE", secret=bad))
            self.assertIn("Base32", str(ctx.exception))

    def test_bad_secret_exits_nonzero_without_contacting_the_device(self) -> None:
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        out = io.StringIO()
        with mock.patch.object(OTP, "open_link", open_link), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "add",
                                "SITE", "jbswßy3dpehpk3pxp"]), \
             contextlib.redirect_stdout(out):
            with self.assertRaises(SystemExit) as ctx:
                OTP.main()
        # a SystemExit carrying a message leaves the process with status 1
        self.assertIsInstance(ctx.exception.code, str)
        self.assertIn("Base32", ctx.exception.code)
        open_link.assert_not_called()  # rejected before the port is opened
        self.assertEqual(ser.written, [])  # no ADD line was ever sent


class ExportRowTest(unittest.TestCase):
    def test_new_format_row_kept_verbatim(self) -> None:
        row = ("otpauth://totp/My%20Site?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=SHA256&digits=7&period=60")
        self.assertEqual(OTP.export_row_to_uri(row), row)

    def test_legacy_row_becomes_sha1_6_digits_30_seconds(self) -> None:
        self.assertEqual(
            OTP.export_row_to_uri("MY SITE GEZDGNBVGY3TQOJQ"),
            "otpauth://totp/MY%20SITE?secret=GEZDGNBVGY3TQOJQ"
            "&algorithm=SHA1&digits=6&period=30",
        )

    def test_legacy_row_with_single_word_name(self) -> None:
        self.assertEqual(
            OTP.export_row_to_uri("SITE JBSWY3DPEHPK3PXP"),
            "otpauth://totp/SITE?secret=JBSWY3DPEHPK3PXP"
            "&algorithm=SHA1&digits=6&period=30",
        )

    def test_unrecognized_rows_rejected(self) -> None:
        for row in ("JUSTONETOKEN", "SITE not-base32!", ""):
            with self.assertRaises(ValueError):
                OTP.export_row_to_uri(row)

    def test_transcript_with_mixed_formats_and_empty_store(self) -> None:
        new_row = ("otpauth://totp/NEW?secret=JBSWY3DPEHPK3PXP"
                   "&algorithm=SHA512&digits=8&period=60")
        data = ["EXPORT " + new_row, "EXPORT OLD SITE GEZDGNBVGY3TQOJQ"]
        links = OTP.collect_export(data, "OK EXPORT 2")
        self.assertEqual(links, [
            new_row,
            "otpauth://totp/OLD%20SITE?secret=GEZDGNBVGY3TQOJQ"
            "&algorithm=SHA1&digits=6&period=30",
        ])
        self.assertEqual(OTP.collect_export([], "OK EXPORT 0"), [])
        self.assertEqual(
            OTP.parse_otpauth(links[0]),
            ("NEW", "JBSWY3DPEHPK3PXP"),
        )


class ExportCollectTest(unittest.TestCase):
    """EXPORT replies are checked against the device's own row count, the
    terminator must be exactly "OK EXPORT n", and every new-format row
    must carry legal secret/algorithm/digits/period parameters; legacy
    rows are exempt from the parameter checks."""

    GOOD = ("otpauth://totp/NEW?secret=JBSWY3DPEHPK3PXP"
            "&algorithm=SHA512&digits=8&period=60")

    def test_matching_count_passes(self) -> None:
        self.assertEqual(
            OTP.collect_export(["EXPORT " + self.GOOD], "OK EXPORT 1"),
            [self.GOOD],
        )

    def test_fewer_rows_than_reported_rejected(self) -> None:
        # BLE fragment loss or serial overrun drops whole lines; the count
        # in the terminator is what exposes the truncation.
        with self.assertRaises(ValueError) as ctx:
            OTP.collect_export([], "OK EXPORT 2")
        message = str(ctx.exception)
        self.assertIn("received 0", message)
        self.assertIn("device reported 2", message)

    def test_more_rows_than_reported_rejected(self) -> None:
        rows = ["EXPORT " + self.GOOD, "EXPORT SITE JBSWY3DPEHPK3PXP"]
        with self.assertRaises(ValueError):
            OTP.collect_export(rows, "OK EXPORT 1")

    def test_row_missing_a_parameter_rejected(self) -> None:
        for bad in (
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=SHA1&digits=6",
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=6&period=30",
            "otpauth://totp/A?algorithm=SHA1&digits=6&period=30",
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=SHA1&period=30",
        ):
            with self.assertRaises(ValueError):
                OTP.collect_export(["EXPORT " + bad], "OK EXPORT 1")

    def test_row_with_illegal_algorithm_rejected(self) -> None:
        bad = ("otpauth://totp/A?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=MD5&digits=6&period=30")
        with self.assertRaises(ValueError):
            OTP.collect_export(["EXPORT " + bad], "OK EXPORT 1")

    def test_row_with_illegal_digits_or_period_rejected(self) -> None:
        # period=3 is the mid-value truncation: a lost newline inside
        # "…&period=30" leaves a syntactically complete row whose count
        # still matches, so only the value check exposes it.
        for params in ("&algorithm=SHA1&digits=4&period=30",
                       "&algorithm=SHA1&digits=6&period=45",
                       "&algorithm=SHA1&digits=6&period=3"):
            bad = "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP" + params
            with self.assertRaises(ValueError):
                OTP.collect_export(["EXPORT " + bad], "OK EXPORT 1")

    def test_row_with_non_base32_secret_rejected(self) -> None:
        bad = ("otpauth://totp/A?secret=not%20base32!"
               "&algorithm=SHA1&digits=6&period=30")
        with self.assertRaises(ValueError):
            OTP.collect_export(["EXPORT " + bad], "OK EXPORT 1")

    def test_legacy_rows_skip_parameter_checks(self) -> None:
        # Legacy NAME SECRET rows stay compatible: no parameter validation.
        self.assertEqual(
            OTP.collect_export(["EXPORT OLD SITE GEZDGNBVGY3TQOJQ"],
                               "OK EXPORT 1"),
            ["otpauth://totp/OLD%20SITE?secret=GEZDGNBVGY3TQOJQ"
             "&algorithm=SHA1&digits=6&period=30"],
        )

    def test_err_terminator_rejected(self) -> None:
        # Only "OK EXPORT n" carries the row count an export is checked
        # against; an ERR reply (e.g. storage unavailable) must fail
        # instead of returning unchecked rows.
        with self.assertRaises(ValueError):
            OTP.collect_export([], "ERR export disabled")

    def test_truncated_ok_terminator_rejected(self) -> None:
        # "OK EX": the terminator itself was cut off mid-line (BLE fragment
        # loss), so the count is unknown and no row may pass unchecked.
        with self.assertRaises(ValueError) as ctx:
            OTP.collect_export(["EXPORT " + self.GOOD], "OK EX")
        self.assertIn("OK EXPORT n", str(ctx.exception))

    def test_err_terminator_with_rows_rejected(self) -> None:
        # Even with rows received, an ERR terminator is not a successful
        # export: it must raise rather than hand back the leftover rows.
        with self.assertRaises(ValueError):
            OTP.collect_export(["EXPORT " + self.GOOD], "ERR 带行")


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


class ExportMainTest(unittest.TestCase):
    """Drive main()'s export branch end to end over a FakeSerial port."""

    NEW_ROW = ("otpauth://totp/NEW?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=SHA512&digits=8&period=60")
    LEGACY_URI = ("otpauth://totp/OLD%20SITE?secret=GEZDGNBVGY3TQOJQ"
                  "&algorithm=SHA1&digits=6&period=30")

    @staticmethod
    def _chunked(payload, gap_after=3):
        # Serial reads arrive in 7-byte chunks with a read-timeout gap in
        # the middle, exercising mid-line reassembly in exchange().
        chunks = [payload[i:i + 7] for i in range(0, len(payload), 7)]
        chunks.insert(gap_after, b"")
        return chunks

    def test_success_prints_rows_then_terminator(self) -> None:
        payload = ("EXPORT " + self.NEW_ROW + "\n"
                   "EXPORT OLD SITE GEZDGNBVGY3TQOJQ\n"
                   "OK EXPORT 2\n").encode()
        ser = FakeSerial(self._chunked(payload))
        out = io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "export"]), \
             contextlib.redirect_stdout(out):
            OTP.main()
        self.assertEqual(ser.written, [b"EXPORT\n"])
        self.assertTrue(ser.closed)
        self.assertEqual(out.getvalue(),
                         "OK EXPORT 2\n" + self.NEW_ROW + "\n"
                         + self.LEGACY_URI + "\n")

    def test_row_count_mismatch_fails_without_output_or_file(self) -> None:
        # One EXPORT row was lost in transit; the survivor is still
        # syntactically valid, so only "OK EXPORT 2" exposes the loss.
        payload = ("EXPORT " + self.NEW_ROW + "\n"
                   "OK EXPORT 2\n").encode()
        ser = FakeSerial(self._chunked(payload))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(OTP, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["otp_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(ValueError) as ctx:
                    OTP.main()
            self.assertFalse(backup.exists())
        self.assertIn("received 1", str(ctx.exception))
        self.assertIn("device reported 2", str(ctx.exception))
        self.assertEqual(out.getvalue(), "")  # nothing printed, not even the terminator
        self.assertTrue(ser.closed)

    def test_invalid_row_fails_without_output_or_file(self) -> None:
        payload = ("EXPORT otpauth://totp/A?secret=JBSWY3DPEHPK3PXP"
                   "&algorithm=SHA1&digits=6\n"  # period missing
                   "OK EXPORT 1\n").encode()
        ser = FakeSerial(self._chunked(payload))
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            with mock.patch.object(OTP, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["otp_tool.py", "--port", "COM9", "export",
                      "--out", str(backup)]), \
                 contextlib.redirect_stdout(out):
                with self.assertRaises(ValueError):
                    OTP.main()
            self.assertFalse(backup.exists())
        self.assertEqual(out.getvalue(), "")
        self.assertTrue(ser.closed)


class ExchangeListReplyTest(unittest.TestCase):
    def test_multi_line_list_reply_with_32_accounts(self) -> None:
        # New firmware: one "LIST <i> <name>" row per account, ended by
        # "OK LIST 32". exchange must collect every row and stop at the
        # terminator (rows do not start with OK/ERR), never early, never
        # on timeout. Chunks are split every 7 bytes and include an empty
        # read, exercising mid-line reassembly.
        rows = ["LIST %d ACC%02d" % (i, i) for i in range(1, 33)]
        payload = ("\n".join(rows + ["OK LIST 32"]) + "\n").encode()
        chunks = [payload[i:i + 7] for i in range(0, len(payload), 7)]
        chunks.insert(4, b"")  # serial read timeout gap
        ser = FakeSerial(chunks)
        term, data = OTP.exchange(ser, "LIST")
        self.assertEqual(data, rows)
        self.assertEqual(term, "OK LIST 32")
        self.assertEqual(ser.written, [b"LIST\n"])

    def test_empty_list_reply(self) -> None:
        ser = FakeSerial([b"", b"OK LIST 0\n"])
        term, data = OTP.exchange(ser, "LIST")
        self.assertEqual(data, [])
        self.assertEqual(term, "OK LIST 0")

    def test_legacy_single_line_list_reply(self) -> None:
        # Old firmware packs all names into the terminator line itself.
        ser = FakeSerial([b"OK LIST 2: GITHUB MY SITE\n"])
        term, data = OTP.exchange(ser, "LIST")
        self.assertEqual(data, [])
        self.assertEqual(term, "OK LIST 2: GITHUB MY SITE")


class ListMainTest(unittest.TestCase):
    """Drive main()'s list branch end to end over a FakeSerial port."""

    def test_list_filters_interleaved_logs_and_link_open_banner(self) -> None:
        # Shared USB serial ports can interleave ESP-IDF log lines with
        # LIST rows after OK LINK OPEN; stdout must emit only LIST rows
        # and the OK LIST terminator.
        ser = FakeSerial([
            b"OK LINK OPEN\n"
            b"I (1234) BLE_INIT: ready\n"
            b"LIST 1 ALPHA\n"
            b"OK LIST 1\n"
        ])
        out = io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            OTP.main()
        self.assertEqual(ser.written, [b"LIST\n"])
        self.assertTrue(ser.closed)
        self.assertEqual(out.getvalue(), "LIST 1 ALPHA\nOK LIST 1\n")

    def test_list_legacy_single_line_reply_prints_terminator(self) -> None:
        # Legacy firmware packs names into the terminator with no data rows.
        ser = FakeSerial([b"OK LIST 2: ALPHA BRAVO\n"])
        out = io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "list"]), \
             contextlib.redirect_stdout(out):
            OTP.main()
        self.assertEqual(ser.written, [b"LIST\n"])
        self.assertTrue(ser.closed)
        self.assertEqual(out.getvalue(), "OK LIST 2: ALPHA BRAVO\n")


class ExchangeFramingAndBannerTest(unittest.TestCase):
    """exchange() must preserve bytes after a terminator across calls,
    ignore the device's spontaneous OK LINK OPEN banner, and fail loudly
    if the device emits OK LINK CLOSE before answering."""

    def test_coalesced_replies_in_single_read_preserve_remainder(self) -> None:
        # Both replies arrive in one read(256) chunk; neither byte nor line
        # may be dropped between the two exchange() calls.
        ser = FakeSerial([b"OK ADD ALPHA\nOK ADD BRAVO\n"])
        term1, data1 = OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP")
        term2, data2 = OTP.exchange(ser, "ADD BRAVO GEZDGNBVGY3TQOJQ")
        self.assertEqual((term1, data1), ("OK ADD ALPHA", []))
        self.assertEqual((term2, data2), ("OK ADD BRAVO", []))
        self.assertEqual(ser.written, [
            b"ADD ALPHA JBSWY3DPEHPK3PXP\n",
            b"ADD BRAVO GEZDGNBVGY3TQOJQ\n",
        ])
        self.assertEqual(ser._otp_rxbuf, b"")

    def test_skips_link_open_banner_in_same_chunk_with_log(self) -> None:
        # Opening the PC-link page emits OK LINK OPEN (and BLE init logs);
        # exchange() must ignore the banner and wait for the real reply.
        ser = FakeSerial([
            b"OK LINK OPEN\nI (1234) BLE_INIT: ready\nOK ADD ALPHA\n"
        ])
        term, data = OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP")
        self.assertEqual(term, "OK ADD ALPHA")
        self.assertNotIn("OK LINK OPEN", data)
        self.assertEqual(data, ["I (1234) BLE_INIT: ready"])

    def test_skips_link_open_banner_split_across_chunks(self) -> None:
        ser = FakeSerial([
            b"OK LINK ",
            b"OPEN\r\n",
            b"I (5678) otp_link: rx\n",
            b"OK ADD ALPHA\n",
        ])
        term, data = OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP")
        self.assertEqual(term, "OK ADD ALPHA")
        self.assertNotIn("OK LINK OPEN", data)
        self.assertEqual(data, ["I (5678) otp_link: rx"])

    def test_link_close_banner_raises_value_error(self) -> None:
        # Exiting the PC-link page mid-command emits OK LINK CLOSE; it
        # must raise ValueError instead of being treated as success.
        ser = FakeSerial([b"LIST 1 ALPHA\nOK LINK CLOSE\nTRAILING\n"])
        with self.assertRaises(ValueError) as ctx:
            OTP.exchange(ser, "LIST")
        self.assertIn("closed", str(ctx.exception).lower())
        self.assertEqual(ser._otp_rxbuf, b"TRAILING\n")

    def test_timeout_preserves_partial_buffer(self) -> None:
        ser = FakeSerial([b"OK ADD AL"])
        with self.assertRaises(TimeoutError) as ctx:
            OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP", timeout=0.01)
        self.assertIn("OK ADD AL", str(ctx.exception))
        self.assertEqual(ser._otp_rxbuf, b"OK ADD AL")

    def test_timeout_partial_buffer_reassembles_on_next_exchange(self) -> None:
        ser = FakeSerial([b"OK ADD AL"])
        with self.assertRaises(TimeoutError) as ctx:
            OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP", timeout=0.01)
        self.assertIn("OK ADD AL", str(ctx.exception))
        self.assertEqual(ser._otp_rxbuf, b"OK ADD AL")
        ser._chunks.append(b"PHA\n")
        term, data = OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP", timeout=1.0)
        self.assertEqual((term, data), ("OK ADD ALPHA", []))
        self.assertEqual(ser._otp_rxbuf, b"")

    def test_empty_serial_raises_timeout_error(self) -> None:
        ser = FakeSerial([])
        with self.assertRaises(TimeoutError) as ctx:
            OTP.exchange(ser, "LIST", timeout=0.01)
        self.assertIn("''", str(ctx.exception))
        self.assertEqual(ser._otp_rxbuf, b"")

    def test_link_open_clears_prior_logs_and_stale_export_rows(self) -> None:
        # Anything buffered before OK LINK OPEN (boot logs, leftover EXPORT
        # rows from an aborted command) is discarded so collect_export()'s
        # count check sees only the current reply.
        fresh = ("otpauth://totp/FRESH?secret=GEZDGNBVGY3TQOJQ"
                 "&algorithm=SHA256&digits=7&period=60")
        ser = FakeSerial([
            ("I (1000) boot: stale log\n"
             "EXPORT STALE JBSWY3DPEHPK3PXP\n"
             "OK LINK OPEN\n"
             "I (1234) BLE_INIT: ready\n"
             "EXPORT " + fresh + "\n"
             "OK EXPORT 1\n").encode("utf-8")
        ])
        term, data = OTP.exchange(ser, "EXPORT")
        self.assertEqual(term, "OK EXPORT 1")
        self.assertEqual(data, ["I (1234) BLE_INIT: ready", "EXPORT " + fresh])
        self.assertEqual(OTP.collect_export(data, term), [fresh])

    def test_link_open_with_version_suffix_is_skipped(self) -> None:
        ser = FakeSerial([
            b"I (100) pre: stale\nOK LINK OPEN v1.8\nOK ADD ALPHA\n"
        ])
        term, data = OTP.exchange(ser, "ADD ALPHA JBSWY3DPEHPK3PXP")
        self.assertEqual((term, data), ("OK ADD ALPHA", []))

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
                    OTP.exchange(ser, "LIST")
                self.assertIn("closed", str(ctx.exception).lower())
                self.assertEqual(ser._otp_rxbuf, b"TRAILING\n")

    def test_batch_handles_link_open_and_two_replies_in_single_chunk(self) -> None:
        ser = FakeSerial([b"OK LINK OPEN\nOK ADD ALPHA\nOK ADD BRAVO\n"])
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / "cmds.txt"
            script.write_text(
                "ALPHA JBSWY3DPEHPK3PXP\nBRAVO GEZDGNBVGY3TQOJQ\n",
                encoding="utf-8",
            )
            with mock.patch.object(OTP, "open_link", return_value=ser), \
                 mock.patch.object(
                     sys, "argv",
                     ["otp_tool.py", "--port", "COM9", "batch", str(script)]), \
                 contextlib.redirect_stdout(out):
                OTP.main()
        self.assertTrue(ser.closed)
        self.assertEqual(ser.written, [
            b"ADD ALPHA JBSWY3DPEHPK3PXP\n",
            b"ADD BRAVO GEZDGNBVGY3TQOJQ\n",
        ])
        transcript = out.getvalue()
        self.assertNotIn("OK LINK OPEN", transcript)
        self.assertEqual(
            transcript,
            "> ADD ALPHA JBSWY3DPEHPK3PXP\n"
            "OK ADD ALPHA\n"
            "> ADD BRAVO GEZDGNBVGY3TQOJQ\n"
            "OK ADD BRAVO\n",
        )


class OpenLinkTest(unittest.TestCase):
    """open_link() must clear DTR and RTS before opening the port so
    Windows does not reset the ESP32-C3, then flush and init _otp_rxbuf."""

    def test_sets_dtr_and_rts_false_before_open(self) -> None:
        events = []

        class StubSerial:
            def __init__(self):
                self.port = None
                self.baudrate = None
                self.timeout = None
                self.dtr = True
                self.rts = True

            def open(self):
                events.append(("open", self.port, self.baudrate,
                               self.timeout, self.dtr, self.rts))

            def reset_input_buffer(self):
                events.append(("reset_input_buffer",))

        fake_serial = types.SimpleNamespace(Serial=StubSerial)
        with mock.patch.dict(sys.modules, {"serial": fake_serial}):
            ser = OTP.open_link("COM3", 115200)
        self.assertEqual(events, [
            ("open", "COM3", 115200, 0.5, False, False),
            ("reset_input_buffer",),
        ])
        self.assertEqual(ser._otp_rxbuf, b"")


class ErrTerminatorExitTest(unittest.TestCase):
    """T1: an "ERR ..." terminator ends every subcommand with exit status
    2 and the reason on stderr, while the success-path stdout format stays
    unchanged."""

    def _run(self, argv, payload):
        # payload: one read chunk, or a list of read chunks (batch).
        chunks = payload if isinstance(payload, list) else [payload]
        ser = FakeSerial(chunks)
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9"] + argv), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as ctx:
                OTP.main()
        self.assertEqual(ctx.exception.code, 2)
        self.assertTrue(ser.closed)
        return out.getvalue(), err.getvalue()

    def test_add_err_reply(self) -> None:
        out, err = self._run(["add", "SITE", "JBSWY3DPEHPK3PXP"],
                             b"ERR STORE FULL\n")
        self.assertIn("ERR STORE FULL", err)
        self.assertNotIn("ERR STORE FULL", out)  # the reason lives on stderr
        self.assertIn("account: SITE", out)      # pre-flight summary, as before

    def test_time_err_reply(self) -> None:
        out, err = self._run(["time"], b"ERR RTC WRITE\n")
        self.assertEqual(out, "")
        self.assertIn("ERR RTC WRITE", err)

    def test_timeget_err_reply(self) -> None:
        # The ERR check comes before TIME parsing, so an ERR reply must not
        # fall into the "no TIME line" path.
        out, err = self._run(["timeget"], b"ERR CLOCK\n")
        self.assertIn("ERR CLOCK", err)
        self.assertNotIn("no TIME line", err)

    def test_del_err_reply(self) -> None:
        out, err = self._run(["del", "GONE"], b"ERR NO ACCOUNT\n")
        self.assertEqual(out, "")
        self.assertIn("ERR NO ACCOUNT", err)

    def test_list_err_reply(self) -> None:
        # v1.7 firmware answers "ERR 存储不可用" when storage is broken.
        out, err = self._run(["list"], "ERR 存储不可用\n".encode("utf-8"))
        self.assertEqual(out, "")  # no rows, no terminator on stdout
        self.assertIn("ERR 存储不可用", err)

    def test_export_err_reply_writes_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            out, err = self._run(["export", "--out", str(backup)],
                                 "ERR 存储不可用\n".encode("utf-8"))
            self.assertFalse(backup.exists())
        self.assertEqual(out, "")
        self.assertIn("ERR 存储不可用", err)

    def test_batch_stops_at_first_err(self) -> None:
        # The transcript keeps the reason on stdout, the batch stops before
        # the next line, and the exit status is 2.
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / "cmds.txt"
            script.write_text("# one ok line, then one failing\nLIST\nDEL GONE\n",
                              encoding="utf-8")
            out, err = self._run(["batch", str(script)],
                                 [b"OK LIST 0\n", b"ERR NO ACCOUNT\n"])
        self.assertIn("OK LIST 0", out)
        self.assertIn("DEL GONE", out)
        self.assertIn("ERR NO ACCOUNT", out)
        self.assertNotIn("ERR NO ACCOUNT", err)


class ExportZeroAccountsTest(unittest.TestCase):
    """T1: an empty store must not clobber a backup with an empty file --
    nothing is created or truncated, and the note replaces the write."""

    @staticmethod
    def _export_out(backup):
        ser = FakeSerial([b"OK EXPORT 0\n"])
        out = io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "export",
                                "--out", str(backup)]), \
             contextlib.redirect_stdout(out):
            OTP.main()  # no SystemExit: an empty store is not a failure
        return out.getvalue()

    def test_existing_backup_is_left_untouched(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text("OLD CONTENT\n", encoding="utf-8")
            out = self._export_out(backup)
            self.assertEqual(backup.read_text(encoding="utf-8"),
                             "OLD CONTENT\n")
        self.assertIn("OK EXPORT 0", out)
        self.assertIn("not written", out)
        self.assertNotIn("wrote", out)

    def test_no_backup_file_is_created(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            out = self._export_out(backup)
            self.assertFalse(backup.exists())
        self.assertIn("not written", out)

    def test_empty_export_to_stdout_prints_terminator_only(self) -> None:
        # stdout mode keeps its format: just the terminator, no note.
        ser = FakeSerial([b"OK EXPORT 0\n"])
        out = io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "export"]), \
             contextlib.redirect_stdout(out):
            OTP.main()
        self.assertEqual(out.getvalue(), "OK EXPORT 0\n")


class UnstableNameWarningTest(unittest.TestCase):
    """T4: names the on-device keyboard stored with leading/trailing or
    doubled spaces are rewritten on re-import; export warns on stderr
    (non-fatal) without changing the exported rows."""

    def test_warns_and_lists_rewrites(self) -> None:
        rows = [
            "otpauth://totp/%20A?secret=JBSWY3DPEHPK3PXP"
            "&algorithm=SHA1&digits=6&period=30",
            "otpauth://totp/A%20%20B?secret=GEZDGNBVGY3TQOJQ"
            "&algorithm=SHA256&digits=7&period=60",
            "otpauth://totp/CLEAN?secret=JBSWY3DPEHPK3PXP"
            "&algorithm=SHA1&digits=6&period=30",
        ]
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            OTP.warn_unstable_names(rows)
        text = err.getvalue()
        self.assertIn("' A' -> 'A'", text)
        self.assertIn("'A  B' -> 'A B'", text)
        self.assertNotIn("CLEAN", text)

    def test_clean_names_are_silent(self) -> None:
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            OTP.warn_unstable_names(
                ["otpauth://totp/MY%20SITE?secret=JBSWY3DPEHPK3PXP"
                 "&algorithm=SHA1&digits=6&period=30"])
        self.assertEqual(err.getvalue(), "")

    def test_export_main_warns_without_changing_rows(self) -> None:
        ser = FakeSerial([b"EXPORT otpauth://totp/%20A?secret=JBSWY3DPEHPK3PXP"
                          b"&algorithm=SHA1&digits=6&period=30\nOK EXPORT 1\n"])
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "export"]), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            OTP.main()
        self.assertIn("OK EXPORT 1\n", out.getvalue())
        self.assertIn("otpauth://totp/%20A?", out.getvalue())  # row unchanged
        self.assertIn("' A' -> 'A'", err.getvalue())


class AsciiUpperTest(unittest.TestCase):
    """T5: case folding must match the device -- only a-z maps to A-Z, so
    non-ASCII letters cannot be silently turned into legal characters
    ("ß" -> "SS", "ı" -> "I", "ſ" -> "S" via str.upper())."""

    def test_ascii_upper_maps_only_ascii_letters(self) -> None:
        self.assertEqual(OTP.ascii_upper("abcXYZ0a9ßıſ"), "ABCXYZ0A9ßıſ")

    def test_sharp_s_is_treated_as_an_unknown_character(self) -> None:
        # str.upper() would grow "straße" into "STRASSE"; the device maps
        # only a-z and turns every other character into a space.
        self.assertEqual(OTP.sanitize_name("straße"), "STRA E")

    def test_dotless_i_is_treated_as_an_unknown_character(self) -> None:
        self.assertEqual(OTP.sanitize_name("tıp"), "T P")

    def test_name_via_device_rule(self) -> None:
        # "ſ".upper() is "S"; the device leaves it alone, so it becomes a
        # space and the name is "TREET", not "STREET".
        self.assertEqual(OTP.derive_link_name("ſtreet"), "TREET")

    def test_algorithm_ascii_only(self) -> None:
        self.assertEqual(OTP.check_algorithm("sha512"), "SHA512")
        self.assertEqual(OTP.check_algorithm("Sha"), "SHA1")
        # str.upper() would accept "ſha1" as SHA1; the device would not.
        with self.assertRaises(ValueError):
            OTP.check_algorithm("ſha1")

    def test_ascii_inputs_unchanged(self) -> None:
        self.assertEqual(OTP.sanitize_name("my site 2"), "MY SITE 2")
        self.assertEqual(OTP.check_algorithm("SHA256"), "SHA256")


class BatchCommandTest(unittest.TestCase):
    """batch_command maps export files (v1.7 otpauth:// URIs, v1.6
    NAME SECRET rows, and EXPORT NAME SECRET transcript rows) to ADD
    lines while passing console commands and single-token unknown lines
    through verbatim."""

    def test_blank_and_comment_lines_return_none(self) -> None:
        for raw in ("", "   ", "\t\r\n", "# comment", "  # indented comment"):
            self.assertIsNone(OTP.batch_command(raw))

    def test_otpauth_line_becomes_add_case_insensitive(self) -> None:
        uri = ("otpauth://totp/Example%3Aalice?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=SHA256&digits=7&period=60")
        self.assertEqual(OTP.batch_command(uri), "ADD " + uri)
        upper = "OTPAUTH://totp/A?secret=JBSWY3DPEHPK3PXP"
        self.assertEqual(OTP.batch_command("  " + upper + "  "), "ADD " + upper)

    def test_name_secret_row_becomes_add(self) -> None:
        self.assertEqual(
            OTP.batch_command("SITE JBSWY3DPEHPK3PXP"),
            "ADD SITE JBSWY3DPEHPK3PXP",
        )
        self.assertEqual(
            OTP.batch_command("my-site jbswy3dpehpk3pxp"),
            "ADD MY SITE JBSWY3DPEHPK3PXP",
        )

    def test_spaced_name_row_splits_on_last_space(self) -> None:
        self.assertEqual(
            OTP.batch_command("ACME MAIL JBSWY3DPEHPK3PXP"),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP",
        )
        self.assertEqual(
            OTP.batch_command("A B C GEZDGNBVGY3TQOJQ"),
            "ADD A B C GEZDGNBVGY3TQOJQ",
        )

    def test_tab_between_spaced_name_and_secret(self) -> None:
        self.assertEqual(
            OTP.batch_command("ACME MAIL\tJBSWY3DPEHPK3PXP"),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP",
        )
        self.assertEqual(
            OTP.batch_command("EXPORT ACME MAIL\tJBSWY3DPEHPK3PXP"),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP",
        )

    def test_export_prefix_rows_become_add(self) -> None:
        self.assertEqual(
            OTP.batch_command("EXPORT SITE JBSWY3DPEHPK3PXP"),
            "ADD SITE JBSWY3DPEHPK3PXP",
        )
        self.assertEqual(
            OTP.batch_command("EXPORT ACME MAIL JBSWY3DPEHPK3PXP"),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP",
        )
        self.assertEqual(
            OTP.batch_command("export acme mail jbswy3dpehpk3pxp"),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP",
        )

    def test_export_otpauth_rows_become_add(self) -> None:
        uri = ("otpauth://totp/Example%3Aalice?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=SHA256&digits=7&period=60")
        self.assertEqual(
            OTP.batch_command("EXPORT " + uri),
            "ADD " + uri,
        )
        self.assertEqual(
            OTP.batch_command("export  " + uri),
            "ADD " + uri,
        )
        upper = "OTPAUTH://totp/A?secret=JBSWY3DPEHPK3PXP"
        self.assertEqual(
            OTP.batch_command("EXPORT\t" + upper),
            "ADD " + upper,
        )

    def test_secret_separators_and_lowercase_are_normalized(self) -> None:
        self.assertEqual(
            OTP.batch_command("SITE jbsw-y3dp-ehpk-3pxp"),
            "ADD SITE JBSWY3DPEHPK3PXP",
        )
        self.assertEqual(
            OTP.batch_command("ACME MAIL\tjbsw-y3dp-ehpk-3pxp="),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP=",
        )
        self.assertEqual(
            OTP.batch_command("  SITE   jbsw-y3dp-ehpk-3pxp=  "),
            "ADD SITE JBSWY3DPEHPK3PXP=",
        )
        self.assertEqual(
            OTP.batch_command("EXPORT  ACME MAIL\tjbsw-y3dp-ehpk-3pxp  "),
            "ADD ACME MAIL JBSWY3DPEHPK3PXP",
        )

    def test_console_commands_passed_through_verbatim(self) -> None:
        for line in (
            "ADD X Y",
            "TIME 1796743812",
            "TIME?",
            "DEL NAME",
            "LIST",
            "EXPORT",
            "EXPORT ONLYONE",
            "list",
            "time 1796743812",
            "export",
        ):
            self.assertEqual(OTP.batch_command(line), line)

    def test_single_token_unknown_line_passed_through(self) -> None:
        for line in ("PING", "UNKNOWN", "FOO"):
            self.assertEqual(OTP.batch_command(line), line)

    def test_invalid_otpauth_raises_system_exit(self) -> None:
        bad_uris = (
            "otpauth://hotp/A?secret=JBSWY3DPEHPK3PXP&counter=1",
            "otpauth://totp/A?issuer=Example",
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=9",
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=MD5",
            "otpauth://totp/###?secret=JBSWY3DPEHPK3PXP",
        )
        for uri in bad_uris:
            for raw in (uri, "EXPORT " + uri, "export " + uri):
                with self.assertRaises(SystemExit) as ctx:
                    OTP.batch_command(raw)
                self.assertIsInstance(ctx.exception.code, str)
                self.assertTrue(ctx.exception.code)

    def test_invalid_secret_raises_system_exit(self) -> None:
        for raw in (
            "SITE not-base32!",
            "SITE jbswßy3dpehpk3pxp",
            "EXPORT ACME MAIL bad1secret",
        ):
            with self.assertRaises(SystemExit) as ctx:
                OTP.batch_command(raw)
            self.assertIn("Base32", str(ctx.exception))

    def test_empty_sanitized_name_raises_system_exit_with_line(self) -> None:
        for raw in (
            "--- JBSWY3DPEHPK3PXP",
            "@@@ JBSWY3DPEHPK3PXP",
            "EXPORT ### JBSWY3DPEHPK3PXP",
        ):
            with self.assertRaises(SystemExit) as ctx:
                OTP.batch_command(raw)
            self.assertIn(raw, str(ctx.exception))


class BatchMainTest(unittest.TestCase):
    """End-to-end checks for main()'s batch branch: export-file import over
    one port open, pre-flight validation before open_link, stdin input, and
    empty/comment-only scripts."""

    def test_batch_imports_export_and_console_lines_over_one_open(self) -> None:
        uri = ("otpauth://totp/NEW?secret=JBSWY3DPEHPK3PXP"
               "&algorithm=SHA256&digits=7&period=60")
        exp_uri = ("otpauth://totp/EXP?secret=GEZDGNBVGY3TQOJQ"
                   "&algorithm=SHA512&digits=8&period=30")
        script_text = "\n".join([
            "# restore backup and sync time",
            "",
            uri,
            "EXPORT " + exp_uri,
            "ACME MAIL\tgezd-gnbv-gy3t-qojq",
            "EXPORT OLD SITE JBSWY3DPEHPK3PXP",
            "TIME 1796743812",
        ]) + "\n"
        ser = FakeSerial([b"OK ADD\n", b"OK ADD\n", b"OK ADD\n",
                          b"OK ADD\n", b"OK TIME\n"])
        open_link = mock.MagicMock(return_value=ser)
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "backup.txt"
            backup.write_text(script_text, encoding="utf-8")
            with mock.patch.object(OTP, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["otp_tool.py", "--port", "COM9",
                                    "batch", str(backup)]), \
                 contextlib.redirect_stdout(out):
                OTP.main()
        open_link.assert_called_once_with("COM9", 115200)
        self.assertTrue(ser.closed)
        self.assertEqual(ser.written, [
            ("ADD " + uri + "\n").encode("utf-8"),
            ("ADD " + exp_uri + "\n").encode("utf-8"),
            b"ADD ACME MAIL GEZDGNBVGY3TQOJQ\n",
            b"ADD OLD SITE JBSWY3DPEHPK3PXP\n",
            b"TIME 1796743812\n",
        ])
        self.assertIn("OK TIME", out.getvalue())

    def test_invalid_line_fails_before_opening_port(self) -> None:
        for bad_line, expected in (
            ("BAD not-base32!", "Base32"),
            ("--- JBSWY3DPEHPK3PXP", "--- JBSWY3DPEHPK3PXP"),
        ):
            ser = FakeSerial([b"OK ADD\n"])
            open_link = mock.MagicMock(return_value=ser)
            out = io.StringIO()
            with tempfile.TemporaryDirectory() as tmp:
                backup = Path(tmp) / "backup.txt"
                backup.write_text("SITE JBSWY3DPEHPK3PXP\n" + bad_line + "\n",
                                  encoding="utf-8")
                with mock.patch.object(OTP, "open_link", open_link), \
                     mock.patch.object(sys, "argv",
                                       ["otp_tool.py", "--port", "COM9",
                                        "batch", str(backup)]), \
                     contextlib.redirect_stdout(out):
                    with self.assertRaises(SystemExit) as ctx:
                        OTP.main()
            self.assertIn(expected, str(ctx.exception))
            open_link.assert_not_called()
            self.assertEqual(ser.written, [])

    def test_invalid_otpauth_fails_before_opening_port(self) -> None:
        bad_lines = (
            "otpauth://hotp/A?secret=JBSWY3DPEHPK3PXP&counter=1",
            "otpauth://totp/A?issuer=Example",
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=9",
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&algorithm=MD5",
            "otpauth://totp/###?secret=JBSWY3DPEHPK3PXP",
            "EXPORT otpauth://hotp/A?secret=JBSWY3DPEHPK3PXP&counter=1",
            "export otpauth://totp/A?secret=JBSWY3DPEHPK3PXP&digits=9",
        )
        for bad_line in bad_lines:
            ser = FakeSerial([b"OK ADD\n"])
            open_link = mock.MagicMock(return_value=ser)
            out = io.StringIO()
            with tempfile.TemporaryDirectory() as tmp:
                backup = Path(tmp) / "backup.txt"
                backup.write_text("SITE JBSWY3DPEHPK3PXP\n" + bad_line + "\n",
                                  encoding="utf-8")
                with mock.patch.object(OTP, "open_link", open_link), \
                     mock.patch.object(sys, "argv",
                                       ["otp_tool.py", "--port", "COM9",
                                        "batch", str(backup)]), \
                     contextlib.redirect_stdout(out):
                    with self.assertRaises(SystemExit) as ctx:
                        OTP.main()
            self.assertIsInstance(ctx.exception.code, str)
            self.assertTrue(ctx.exception.code)
            open_link.assert_not_called()
            self.assertEqual(ser.written, [])

    def test_batch_reads_export_rows_from_stdin(self) -> None:
        ser = FakeSerial([b"OK ADD\n", b"OK ADD\n"])
        out = io.StringIO()
        stdin = io.StringIO(
            "otpauth://totp/A?secret=JBSWY3DPEHPK3PXP\n"
            "SITE GEZDGNBVGY3TQOJQ\n"
        )
        with mock.patch.object(OTP, "open_link", return_value=ser), \
             mock.patch.object(sys, "stdin", stdin), \
             mock.patch.object(sys, "argv",
                               ["otp_tool.py", "--port", "COM9", "batch"]), \
             contextlib.redirect_stdout(out):
            OTP.main()
        self.assertEqual(ser.written, [
            b"ADD otpauth://totp/A?secret=JBSWY3DPEHPK3PXP\n",
            b"ADD SITE GEZDGNBVGY3TQOJQ\n",
        ])
        self.assertTrue(ser.closed)

    def test_batch_empty_and_comments_only_sends_nothing(self) -> None:
        ser = FakeSerial([])
        open_link = mock.MagicMock(return_value=ser)
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            backup = Path(tmp) / "empty.txt"
            backup.write_text("\n# only a comment\n   \n", encoding="utf-8")
            with mock.patch.object(OTP, "open_link", open_link), \
                 mock.patch.object(sys, "argv",
                                   ["otp_tool.py", "--port", "COM9",
                                    "batch", str(backup)]), \
                 contextlib.redirect_stdout(out):
                OTP.main()
        open_link.assert_not_called()
        self.assertEqual(ser.written, [])
        self.assertFalse(ser.closed)
        self.assertEqual(out.getvalue(), "")


class SerialImportTest(unittest.TestCase):
    def test_module_imports_without_pyserial(self) -> None:
        # Re-exec the module in a process where serial was never imported;
        # a top-level `import serial` would make the whole tool unusable for
        # --qr / dry-run use on machines without pyserial.
        self.assertNotIn("serial", sys.modules)
        spec = importlib.util.spec_from_file_location(
            "otp_tool_fresh", ROOT / "tools" / "otp_tool.py"
        )
        assert spec and spec.loader
        fresh = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = fresh
        spec.loader.exec_module(fresh)
        self.assertNotIn("serial", sys.modules)


if __name__ == "__main__":
    unittest.main()
