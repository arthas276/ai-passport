// main/pw_ble.h - Nordic UART Service transport for the 电脑联机 console.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

/* BLE (Nordic UART Service) transport for the link console protocol.
 *
 * While the PC-link page is open the device advertises as PWCARD-LINK and
 * accepts the same ADD/SET/DEL/LIST/EXPORT/SEED/CARD lines over BLE writes.
 * The link page is the physical presence gate for BOTH transports; on top of
 * that the BLE transport refuses writes until the connection is encrypted.
 * Pairings are remembered in NVS (up to CONFIG_BT_NIMBLE_MAX_BONDS hosts,
 * oldest evicted when full), so a paired host re-encrypts on reconnect
 * without pairing again; the device never initiates pairing itself - the
 * central does after being refused on an unencrypted link.
 * Replies are notified back and also keep flowing over USB. */

esp_err_t pw_ble_start(void);
esp_err_t pw_ble_stop(void);

/* True while a central is connected (connection handle valid). Subscription
 * is not tracked; a freshly connected peer may not yet receive notifications. */
bool pw_ble_ready(void);

/* Line-queue sentinel first byte: a queued buffer starting with 0x01 means
 * "one over-long line was dropped". Protocol verbs always start with an ASCII
 * letter, so a real host never sends a line beginning with 0x01. The receive
 * callback cannot send replies, so it queues this sentinel instead and the
 * link task answers "ERR 行太长" on its behalf, once per over-long line. */
#define PW_BLE_TOO_LONG_MARK 0x01u

/* Non-blocking: pop one completed console line received over BLE. A buffer
 * whose first byte is PW_BLE_TOO_LONG_MARK is the sentinel above, not a
 * command. */
bool pw_ble_pop_line(char *buf, size_t cap);

/* Drop everything received but not yet consumed: the queued complete lines
 * (sentinels included) and, via a request flag consumed by the NimBLE host
 * task, the partial-line accumulator. Called from the link task; the
 * accumulator itself is only ever reset in host-task context. Used on session
 * start and after the SEED handshake, so commands that arrived while nobody
 * was consuming them are never executed. */
void pw_ble_purge_lines(void);

/* Notify one reply line to the connected phone; no-op when not ready or when
 * the connection is not encrypted (an unencrypted central must never receive
 * replies - the seed rows of EXPORT are the secret of the whole channel).
 * Returns true only when every chunk was delivered; on failure the receiver
 * is left an incomplete line (a best-effort newline is appended) rather than
 * a line glued to the next reply. */
bool pw_ble_reply(const char *text);
