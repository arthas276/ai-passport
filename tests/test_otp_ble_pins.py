#!/usr/bin/env python3
"""Static pins for the v1.8 BLE hardening contract in main/otp_ble.c.

otp_ble.c is firmware-only (no NimBLE host on the build machine), so these
pins hold the security contract at source level: encrypted-only TX
subscription, bond-aware RX errors, no device-initiated pairing, explicit
SM parameters, and the encryption gate ahead of every notification send.
Each pin has a mutation-verified counterpart (see patches/fw-progress.md).
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    # CRLF-safe: the checkout uses CRLF on disk; pins match against LF.
    return (ROOT / relative_path).read_text(encoding="utf-8").replace("\r\n", "\n")


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{re.escape(name)}\s*\([^;]*?\)\s*\{{", source)
    if not match:
        raise AssertionError(f"function not found: {name}")
    start = match.end() - 1
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start + 1:index]
    raise AssertionError(f"function is unterminated: {name}")


TX_FLAGS_PIN = (
    r"\.flags = BLE_GATT_CHR_F_NOTIFY\s*\|\s*BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC"
)
SDKCONFIG_PINS = (
    "CONFIG_BT_NIMBLE_MAX_BONDS=3",
    "CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1",
    "CONFIG_BT_NIMBLE_NVS_PERSIST=y",
    "CONFIG_BT_NIMBLE_SECURITY_ENABLE=y",
    "CONFIG_BT_NIMBLE_SM_SC=y",
)


class OtpBleSecurityPinsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = read("main/otp_ble.c")
        cls.sdkconfig = read("sdkconfig.defaults")

    def test_tx_flags_require_encrypted_subscription(self) -> None:
        # Unencrypted hosts must be refused by the stack when subscribing so
        # that pairing is initiated by the central side (contract 2.1).
        self.assertRegex(self.source, TX_FLAGS_PIN)

    def test_rx_flags_stay_plain_write(self) -> None:
        # RX keeps BLE_GATT_CHR_F_WRITE so the app callback sees the write and
        # answers with bond-aware ATT errors itself (contract 2.2).
        self.assertIn(".flags = BLE_GATT_CHR_F_WRITE,", self.source)
        self.assertNotRegex(self.source, r"BLE_GATT_CHR_F_WRITE\s*\|")

    def test_device_never_initiates_pairing(self) -> None:
        # s_pair_pending / ble_gap_security_initiate deadlocks Windows SMP
        # (v1.7 defect); the device only answers, never asks (contract 2.4).
        self.assertNotIn("ble_gap_security_initiate", self.source)
        self.assertNotIn("s_pair_pending", self.source)

    def test_reply_gate_drops_unencrypted_before_any_notification(self) -> None:
        # otp_ble_reply must check the link is encrypted before sending and
        # stay silent otherwise; the single notify call site must sit after
        # that gate in the file (contract 2.3).
        body = function_body(self.source, "otp_ble_reply")
        self.assertIn("ble_gap_conn_find(s_conn_handle, &desc)", body)
        self.assertIn("!desc.sec_state.encrypted", body)
        self.assertIn("reply dropped: link not encrypted", body)
        gate = self.source.index("reply dropped: link not encrypted")
        notify = self.source.index("ble_gatts_notify_custom(")
        self.assertLess(gate, notify)
        self.assertEqual(self.source.count("ble_gatts_notify_custom("), 1)

    def test_security_params_are_explicit_in_start(self) -> None:
        # Just Works stays (no MITM), but bonding, key distribution and the
        # evict-oldest store callback must be set explicitly (contract 2.5).
        body = function_body(self.source, "otp_ble_start")
        self.assertIn("ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;", body)
        self.assertIn("ble_hs_cfg.sm_bonding = 1;", body)
        self.assertIn("ble_hs_cfg.sm_mitm = 0;", body)
        self.assertIn(
            "ble_hs_cfg.sm_our_key_dist = "
            "BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;",
            body,
        )
        self.assertIn(
            "ble_hs_cfg.sm_their_key_dist = "
            "BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;",
            body,
        )
        self.assertIn(
            "ble_hs_cfg.store_status_cb = ble_store_util_status_rr;", body
        )
        self.assertIn("ble_store_config_init();", body)

    def test_repeat_pairing_deletes_old_bond_then_retries(self) -> None:
        # Stale bonds (reflash, cleared NVS) must be dropped and the new
        # pairing accepted, in that order (contract 2.5).
        body = function_body(self.source, "gap_event")
        self.assertIn("case BLE_GAP_EVENT_REPEAT_PAIRING:", body)
        self.assertIn("ble_store_util_delete_peer(", body)
        self.assertIn("return BLE_GAP_REPEAT_PAIRING_RETRY", body)
        self.assertLess(body.index("ble_store_util_delete_peer("),
                        body.index("return BLE_GAP_REPEAT_PAIRING_RETRY"))

    def test_rx_access_answers_bond_aware_errors(self) -> None:
        # Bonded-but-unencrypted peers get INSUFFICIENT_ENC so they resume
        # encryption with the stored key; unknown peers get INSUFFICIENT_AUTHEN
        # so they start pairing (contract 2.2).
        body = function_body(self.source, "rx_access")
        self.assertIn("ble_store_read_peer_sec(", body)
        self.assertIn("ltk_present", body)
        self.assertIn("BLE_ATT_ERR_INSUFFICIENT_ENC", body)
        self.assertIn("BLE_ATT_ERR_INSUFFICIENT_AUTHEN", body)
        self.assertRegex(
            body,
            r"bonded \? BLE_ATT_ERR_INSUFFICIENT_ENC\s*:\s*"
            r"BLE_ATT_ERR_INSUFFICIENT_AUTHEN",
        )

    def test_sdkconfig_pins_nimble_security_defaults(self) -> None:
        # Bond quota, persistence, SM and SC must be explicit in defaults, not
        # only in the generated sdkconfig (contract 2.6).
        for line in SDKCONFIG_PINS:
            self.assertIn(line, self.sdkconfig)

    def test_logging_stays_within_info_warn_error(self) -> None:
        # DEBUG/VERBOSE log levels can print key material; only I/W/E are
        # allowed in this file (contract 2.7).
        self.assertNotIn("ESP_LOG_DEBUG", self.source)
        levels = set(re.findall(r"ESP_LOG[A-Z]+", self.source))
        self.assertEqual(levels - {"ESP_LOGI", "ESP_LOGW", "ESP_LOGE"}, set())


if __name__ == "__main__":
    unittest.main()
