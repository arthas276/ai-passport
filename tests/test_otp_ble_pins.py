#!/usr/bin/env python3
r"""Static pins for the v1.8 BLE hardening contract in main/otp_ble.c.

otp_ble.c is firmware-only (no NimBLE host on the build machine), so these
pins hold the security contract at source level: encrypted-only TX
subscription, bond-aware RX errors, no device-initiated pairing, explicit
SM parameters, and an encryption gate (re-checked before every send against
a connection-generation snapshot) ahead of the single notification call
site. sdkconfig.defaults pins use ^KEY=value$ anchors so a prefix value
(CONFIG_BT_NIMBLE_MAX_BONDS=30), appended text or a commented line cannot
sneak past.

Mutation registry, self-contained (review p1 finding 2 + this rework): every
row was verified to make the listed test fail when the defect is injected
into copies of main/otp_ble.c / sdkconfig.defaults outside the checkout.

| ID  | Injected defect                                                 | Test that must fail |
| --- | --------------------------------------------------------------- | ------------------- |
| M1  | TX flags drop BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC                | test_tx_flags_require_encrypted_subscription |
| M2  | RX flags gain ENC (BLE_GATT_CHR_F_WRITE | ...)                  | test_rx_flags_stay_plain_write |
| M3  | otp_ble_pop_line calls ble_gap_security_initiate again          | test_device_never_initiates_pairing |
| M4a | otp_ble_reply encryption gate removed entirely                  | test_reply_gate_drops_unencrypted_before_any_notification |
| M4b | notification call moved before the gate                         | test_reply_gate_drops_unencrypted_before_any_notification |
| M5a | sm_bonding = 0                                                  | test_security_params_are_explicit_in_start |
| M5b | sm_our_key_dist drops BLE_SM_PAIR_KEY_DIST_ID                   | test_security_params_are_explicit_in_start |
| M5c | store_status_cb = NULL                                          | test_security_params_are_explicit_in_start |
| M6a | REPEAT_PAIRING returns without deleting the old bond            | test_repeat_pairing_deletes_old_bond_then_retries |
| M6b | returns RETRY before ble_store_util_delete_peer                 | test_repeat_pairing_deletes_old_bond_then_retries |
| M7a | rx_access answers INSUFFICIENT_AUTHEN for every peer            | test_rx_access_answers_bond_aware_errors |
| M7b | rx_access drops the ltk_present bond check                      | test_rx_access_answers_bond_aware_errors |
| M8a | CONFIG_BT_NIMBLE_MAX_BONDS=2                                    | test_sdkconfig_pins_nimble_security_defaults |
| M8b | CONFIG_BT_NIMBLE_SM_SC line deleted                             | test_sdkconfig_pins_nimble_security_defaults |
| M9  | ESP_LOGI downgraded to ESP_LOGD                                 | test_logging_stays_within_info_warn_error |
| A   | reply gate keeps the WARN but drops `return false;`             | test_reply_gate_drops_unencrypted_before_any_notification |
| B   | rx_access gate weakened to `if (fd != 0)`                       | test_rx_gate_checks_encryption_too |
| C   | NUS_RX_UUID / NUS_TX_UUID swapped in the characteristic table   | test_characteristic_bindings |
| D   | un-gated ble_gatts_indicate_custom added before the gate        | test_reply_gate_drops_unencrypted_before_any_notification |
| E   | CONFIG_BT_NIMBLE_MAX_BONDS=30 (=3 is only a prefix)             | test_sdkconfig_pins_nimble_security_defaults |
| F   | otp_ble_reply stops snapshotting handle/gen at entry            | test_reply_uses_connection_generation_snapshot |
| G   | send_one_notification reads s_conn_handle again                 | test_send_one_notification_uses_passed_handle |
| H   | per-send reply_link_valid re-check removed (chunk/newline path) | test_reply_uses_connection_generation_snapshot |
| I   | reply_link_valid drops the generation comparison                | test_reply_link_valid_rechecks_generation_and_handle |
| J   | one s_conn_gen++ removed (CONNECT/DISCONNECT/on_reset/stop)     | test_connection_generation_bumps_at_lifecycle_points |
| D1  | un-gated ble_gattc_notify added before the gate                 | test_reply_gate_drops_unencrypted_before_any_notification |
| D2  | un-gated ble_gattc_notify_custom added before the gate          | test_reply_gate_drops_unencrypted_before_any_notification |
| D3  | un-gated ble_gattc_indicate added before the gate               | test_reply_gate_drops_unencrypted_before_any_notification |
| D4  | un-gated ble_gattc_indicate_custom added before the gate        | test_reply_gate_drops_unencrypted_before_any_notification |
| K   | retry delay moved back between the check and the send           | test_reply_uses_connection_generation_snapshot |
| L   | `volatile` dropped from the s_conn_gen declaration              | test_conn_gen_is_volatile |
| N1  | DISCONNECT-branch host stack hwm log deleted                    | test_host_stack_watermark_logs_pinned |
| N2  | host_task host stack hwm log (after nimble_port_run) deleted    | test_host_stack_watermark_logs_pinned |
| N3  | host_task hwm log moved before nimble_port_run()                | test_host_stack_watermark_logs_pinned |
| P   | link task stops BLE right after writing OK LINK CLOSE (no wait) | test_close_banner_is_sent_before_the_link_goes_down |

The send-call census (mutations D/D1-D4) counts one regex over BOTH NimBLE
families, `ble_gatt[sc]_(notify|indicate)[a-z_]*\(`: IDF 5.5.3's
host/ble_gatt.h exports ble_gatts_{notify,notify_custom,notify_multiple_custom,
indicate,indicate_custom} and the client aliases ble_gattc_{notify,
notify_custom,indicate,indicate_custom}, where ble_gattc_notify_custom
forwards straight to ble_gatts_notify_custom -- naming a client alias
before the gate used to escape the old name-list census.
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


def between(text: str, start_marker: str, end_marker: str) -> str:
    start = text.index(start_marker)
    end = text.index(end_marker, start + len(start_marker))
    return text[start:end]


TX_FLAGS_PIN = (
    r"\.flags = BLE_GATT_CHR_F_NOTIFY\s*\|\s*BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC"
)
# uuid + access_cb + flags must stay bound to the same characteristic;
# swapping the uuid (mutation C) breaks these cross-line matches.
RX_CHR_PIN = re.compile(
    r"\.uuid = &NUS_RX_UUID\.u,\s*"
    r"\.access_cb = rx_access,\s*"
    r"\.flags = BLE_GATT_CHR_F_WRITE,"
)
TX_CHR_PIN = re.compile(
    r"\.uuid = &NUS_TX_UUID\.u,\s*"
    r"\.access_cb = tx_access,\s*"
    r"(?:/\*.*?\*/\s*)?"
    r"\.flags = BLE_GATT_CHR_F_NOTIFY\s*\|\s*BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC,",
    re.DOTALL,
)
# The reply gate pinned as a whole sentence: a WARN without the refusal is
# exactly mutation A.
GATE_SENTENCE_PIN = (
    r"if \(!reply_link_valid\(conn_handle, conn_gen\)\) \{"
    r"\s*ESP_LOGW\(TAG, \"reply dropped: link not encrypted\"\);"
    r"\s*return false;\s*\}"
)
# Every NimBLE call that can push bytes to the peer, counted by one regex
# over both families (server ble_gatts_* and client ble_gattc_* aliases;
# mutations D/D1-D4). Exactly one call site may exist in the file and it
# must sit after the gate.
SEND_CALL_PIN = re.compile(r"ble_gatt[sc]_(notify|indicate)[a-z_]*\(")
# Retry order in the chunk loop: delay first, then the re-check, then the
# send -- the check must be the statement immediately before the send, so
# its verdict is never stale by the 10 ms retry interval (mutation K).
RETRY_ORDER_PIN = re.compile(
    r"if \(attempt > 0u\) vTaskDelay\(pdMS_TO_TICKS\(10\)\);\s*"
    r"if \(!reply_link_valid\(conn_handle, conn_gen\)\) break;"
    r"(?: /\*[^*]*\*/)?\s*"
    r"sent = send_one_notification\(conn_handle, text \+ off, n\);"
)
SDKCONFIG_PINS = (
    "CONFIG_BT_NIMBLE_MAX_BONDS=3",
    "CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1",
    "CONFIG_BT_NIMBLE_NVS_PERSIST=y",
    "CONFIG_BT_NIMBLE_SECURITY_ENABLE=y",
    "CONFIG_BT_NIMBLE_SM_SC=y",
)
# Leaving the link page must first let the OK LINK CLOSE notification reach
# the peer: the banner write, then a wait while BLE is still connected, and
# only then otp_ble_stop (mutation P; on device 2026-12-31 the banner was
# queued and the link terminated in the same millisecond, so Windows never
# received it).
CLOSE_BANNER_PIN = re.compile(
    r'link_write\("OK LINK CLOSE\\n"\);\s*(?:/\*.*?\*/\s*)?'
    r"if \(otp_ble_ready\(\)\) vTaskDelay\(pdMS_TO_TICKS\(200\)\);\s*"
    r"otp_ble_stop\(\);",
    re.DOTALL,
)


class OtpBleSecurityPinsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = read("main/otp_ble.c")
        cls.sdkconfig = read("sdkconfig.defaults")
        cls.app = read("main/otp_app.c")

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

    def test_characteristic_bindings(self) -> None:
        # uuid + access_cb + flags must stay bound per characteristic; a
        # swapped uuid (mutation C) breaks both cross-line matches, so the
        # flags can no longer land on the wrong characteristic unnoticed.
        self.assertRegex(self.source, RX_CHR_PIN)
        self.assertRegex(self.source, TX_CHR_PIN)

    def test_reply_gate_drops_unencrypted_before_any_notification(self) -> None:
        # The gate must be the whole sentence -- re-check encryption and
        # refuse to send -- and no notification/indication may leave the
        # device outside of it: exactly one ble_gatts_*/ble_gattc_* send
        # call site in the file, after the gate (contract 2.3; mutations
        # A/M4a remove the refusal, D/D1-D4/M4b add or move a send around
        # the gate).
        self.assertRegex(self.source, GATE_SENTENCE_PIN)
        body = function_body(self.source, "otp_ble_reply")
        self.assertIn("reply dropped: link not encrypted", body)
        total_calls = len(SEND_CALL_PIN.findall(self.source))
        self.assertEqual(total_calls, 1)
        gate = self.source.index("reply dropped: link not encrypted")
        send_at = SEND_CALL_PIN.search(self.source).start()
        self.assertLess(gate, send_at)

    def test_rx_gate_checks_encryption_too(self) -> None:
        # rx_access must refuse on "no connection OR not encrypted" in a
        # single condition; dropping the encryption half (mutation B) would
        # accept unencrypted writes from bonded-looking peers.
        body = function_body(self.source, "rx_access")
        self.assertIn("if (fd != 0 || !desc.sec_state.encrypted) {", body)

    def test_reply_uses_connection_generation_snapshot(self) -> None:
        # Review p1 finding 5: gate and sends must talk about the same
        # connection. otp_ble_reply snapshots handle + generation once at
        # entry, and EVERY send (chunk send and newline fallback alike) must
        # be preceded by a fresh reply_link_valid() re-check of that snapshot
        # (mutations F/H).
        body = function_body(self.source, "otp_ble_reply")
        self.assertIn("const int conn_handle = s_conn_handle;", body)
        self.assertIn("const uint32_t conn_gen = s_conn_gen;", body)
        sends = [match.start() for match in
                 re.finditer(r"send_one_notification\(", body)]
        self.assertEqual(len(sends), 2)
        checks = [match.start() for match in
                  re.finditer(r"reply_link_valid\(conn_handle, conn_gen\)", body)]
        self.assertEqual(len(checks), 3)  # entry gate + one re-check per send
        lower = 0
        for send_at in sends:
            preceding = [at for at in checks if lower < at < send_at]
            self.assertTrue(
                preceding,
                "send call without a preceding generation/encryption re-check",
            )
            lower = send_at
        # The chunk retry delay sits BEFORE the re-check, never between the
        # check and the send: a check whose verdict is reused 10 ms later is
        # stale (review p2 finding 6, mutation K).
        self.assertRegex(body, RETRY_ORDER_PIN)

    def test_reply_link_valid_rechecks_generation_and_handle(self) -> None:
        # The shared gate compares the generation snapshot, the handle
        # snapshot and the live link encryption (mutation I drops any of the
        # comparisons; the callers above rely on it before every send).
        body = function_body(self.source, "reply_link_valid")
        self.assertIn("if (s_conn_gen != conn_gen) return false;", body)
        self.assertIn("if (s_conn_handle != conn_handle) return false;", body)
        self.assertRegex(
            body,
            r"ble_gap_conn_find\(conn_handle, &desc\) == 0\s*"
            r"&&\s*desc\.sec_state\.encrypted;",
        )

    def test_send_one_notification_uses_passed_handle(self) -> None:
        # The single notify call site must use the snapshot handle handed in
        # by otp_ble_reply, never re-read the global (mutation G).
        body = function_body(self.source, "send_one_notification")
        self.assertIn("ble_gatts_notify_custom(conn_handle, s_tx_handle, om)",
                      body)
        self.assertNotIn("s_conn_handle", body)

    def test_connection_generation_bumps_at_lifecycle_points(self) -> None:
        # The generation only moves where a connection can start or die:
        # successful CONNECT, DISCONNECT, host reset, otp_ble_stop -- exactly
        # these four bumps (mutation J removes one of them).
        self.assertEqual(self.source.count("s_conn_gen++"), 4)
        gap_body = function_body(self.source, "gap_event")
        connect_branch = between(gap_body,
                                 "case BLE_GAP_EVENT_CONNECT:",
                                 "case BLE_GAP_EVENT_DISCONNECT:")
        disconnect_branch = between(gap_body,
                                    "case BLE_GAP_EVENT_DISCONNECT:",
                                    "case BLE_GAP_EVENT_REPEAT_PAIRING:")
        self.assertIn("s_conn_gen++", connect_branch)
        self.assertIn("s_conn_gen++", disconnect_branch)
        self.assertIn("s_conn_gen++", function_body(self.source, "on_reset"))
        self.assertIn("s_conn_gen++", function_body(self.source, "otp_ble_stop"))

    def test_conn_gen_is_volatile(self) -> None:
        # s_conn_gen is written from NimBLE callbacks (host task) and read by
        # the link task in otp_ble_reply; without volatile (mutation L) the
        # compiler may cache a stale read and an in-flight send survives a
        # disconnect/reconnect that already happened.
        self.assertIn("static volatile uint32_t s_conn_gen;", self.source)

    def test_host_stack_watermark_logs_pinned(self) -> None:
        # Both host-task stack watermark logs must exist (review p2 finding
        # 6, mutations N1/N2): the NimBLE host task runs pairing, bonding and
        # NVS writes, so its worst-case high-water mark is the evidence for
        # the on-device acceptance run.
        hwm_log = (r'ESP_LOGI\(TAG, "host stack hwm bytes: %u",\s*'
                   r"\(unsigned\)\(uxTaskGetStackHighWaterMark\(NULL\) \* "
                   r"sizeof\(StackType_t\)\)\);")
        self.assertEqual(self.source.count("uxTaskGetStackHighWaterMark(NULL)"),
                         2)
        gap_body = function_body(self.source, "gap_event")
        disconnect_branch = between(gap_body,
                                    "case BLE_GAP_EVENT_DISCONNECT:",
                                    "case BLE_GAP_EVENT_REPEAT_PAIRING:")
        self.assertRegex(disconnect_branch, hwm_log)
        host_task = function_body(self.source, "host_task")
        self.assertRegex(host_task, hwm_log)
        # The host_task log must stay after nimble_port_run() returns: it
        # then covers the whole on-air window, worst case included
        # (mutation N3 moves it back before the run loop).
        self.assertLess(
            host_task.index("nimble_port_run();"),
            host_task.index('ESP_LOGI(TAG, "host stack hwm bytes: %u",'),
        )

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
        # only in the generated sdkconfig (contract 2.6). Anchored ^KEY=value$
        # so prefix values (mutation E: =30) or trailing text cannot pass.
        for line in SDKCONFIG_PINS:
            self.assertRegex(self.sdkconfig, rf"(?m)^{re.escape(line)}$")

    def test_logging_stays_within_info_warn_error(self) -> None:
        # DEBUG/VERBOSE log levels can print key material; only I/W/E are
        # allowed in this file (contract 2.7).
        self.assertNotIn("ESP_LOG_DEBUG", self.source)
        levels = set(re.findall(r"ESP_LOG[A-Z]+", self.source))
        self.assertEqual(levels - {"ESP_LOGI", "ESP_LOGW", "ESP_LOGE"}, set())

    def test_close_banner_is_sent_before_the_link_goes_down(self) -> None:
        # The link task writes OK LINK CLOSE, waits while BLE is connected so
        # the notification is actually transmitted, then stops the link.
        body = function_body(self.app, "link_task")
        self.assertRegex(body, CLOSE_BANNER_PIN)


if __name__ == "__main__":
    unittest.main()
