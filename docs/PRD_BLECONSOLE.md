<p align="right"><a href="PRD_BLECONSOLE.zh_CN.md">简体中文</a> | English</p>

# BLE CONSOLE - Bluetooth Serial Inspection Terminal

> Status: implemented - link setup, CCCD subscription and sends verified on
> BCL60-BLE (2026-12-02); notification echo pending a serial peer
> Hardware: FoloToy AI Passport (ESP32-C3, 240x320 ST7789P3, 3 ADC buttons); no audio use
> Target branch: feature/ble-console (from origin/main 1c9e8b1)
> PRD version: v1.0 (2026-11-13 initial: BLE central inspection terminal - scan
> and connect BLE transparent serial adapters, send the built-in ops command
> library to switch/router consoles, scroll the responses; feasibility
> conclusions in D:\claude\ai-passport-ble-serial-feasibility.md, 2026-10-21)
> PRD update: 2026-11-30/12-01 - discover all services then match (adapter
> tolerance), MTU-sized sends, 13-row OUTPUT, LINK status "SENT <command>"
> PRD update: 2026-12-02 - descriptor discovery runs from the notify value
> handle to the end of its definition (device-verified on BCL60-BLE:
> `cccd ok 17`), discovery return values checked, SVC/CHR/DSC TIMEOUT footer
> notes, OUTPUT long-press returns to SCAN even without a link, screen
> stays lit while output streams, dropped response chunks counted, escape
> filter state kept across chunks, indicate-only subscribe (02 00)
> Mode: creator-selected ops-tool play (direction B: device as central)

## 1. Product Overview

- The AI Passport becomes a pocket serial inspection terminal: as a BLE
  central it connects BLE transparent serial adapters (RS232/TTL) with
  automatic service detection across four adapter families (NUS / FFF0
  (JDY) / FFE0 (HM-10) / AE00 (Telink)) and pipes switch console commands.
- Fully offline; no pairing and no encryption in v1 (serial adapters ship
  with open links).
- Visuals follow the family night-navy baseline (EAR/OTP).

## 2. Hardware & Protocol Facts

- ESP32-C3 is BLE-only - classic SPP adapters (HC-05/06) are physically
  unconnectable; procurement must pick BLE transparent models with RS232
  levels.
- Firmware needs `CONFIG_BT_NIMBLE_ROLE_CENTRAL=y` + `ROLE_OBSERVER=y`
  (both default n in the base template); single connection.
- Service detection: discover all services (`ble_gattc_disc_all_svcs`,
  ATT Read By Group Type) and keep the highest-priority candidate present:
  NUS `6e400001-b5a3-f393-e0a9-e50e24dcca9e` → `FFF0` → `FFE0` → `AE00`.
  Find By Type Value is not used: the BCL60-BLE adapter ends it in an error
  that NimBLE reports as `SVC ERR`, while Read By Group Type succeeds.
  Characteristics are chosen by property, not by UUID: write = first
  characteristic with WRITE/WRITE_NR, notify = first with NOTIFY/INDICATE
  (subscribe by writing 01 00 to the first 0x2902 CCCD after the notify
  value - 02 00 when the characteristic only indicates - or to the
  value handle + 1 when none is listed; the descriptors
  are read from the handle after the notify value to the last handle of
  that characteristic's definition).
- Every discovery call's return value is checked: a synchronous failure
  starts no ATT procedure, so neither a callback nor NimBLE's 30 s
  unresponsive timeout would follow. A discovery the peer never answers ends
  the link with the footer note SVC/CHR/DSC TIMEOUT.
- Response bytes arrive as 96-byte events. The bridge task forwards every
  event to the dispatch queue without dropping; a chunk the BLE queue
  cannot take is dropped in the host task and counted, and OUTPUT shows
  the count ("N LINES - N LOST").
- A rescan requested while a scan window is open is ignored: the list is
  not cleared without a new window.
- After connect: `ble_gattc_exchange_mtu`; a line with `\r\n` appended is
  sent as consecutive ATT writes of at most MTU - 3 bytes (NimBLE truncates
  a longer PDU silently; `cc_cmd_tx_plan` is host-tested, and NimBLE queues
  ATT requests per connection so chunks keep their order). Macro lines pace
  at 300 ms.
- No RTC and no NVS use in v1 (no history kept).

## 3. Screens & Buttons (240x320, Montserrat 14/20, ASCII only)

| Screen | Layout (pixel budget) | Keys |
| --- | --- | --- |
| SCAN | title "SCAN" y10 (20px) + battery top-right; stats line y36 "N FOUND - SCAN/IDLE/<reason>" (14px, 216px box, LV_LABEL_LONG_DOT); device rows y56+30i h28 (pad 2; name 20px LV_LABEL_LONG_DOT capped at 150px, right RSSI 14px), a 7-row window over the 8-row table; pill "OK: LINK   LONG: RESCAN" | UP/DOWN select; OK connect; long OK rescan; auto-scan 8 s at boot |
| LINK | title = peer name (20px centered, LONG_DOT 150px, clear of the battery); status y36 in a fixed 216x16 box (14px muted): "LINK -67dBm MTU 247" until the first send, then "SENT <command>" (both within the 204px frozen-glyph budget); command rows y56+33i h30 in a 6-row window (left = command text 14px, ≤21 chars; right = group tag GEN/HW/CS/MAC; together ≤194px inside a selected row); pill "OK: SEND   LONG: VIEW" | UP/DOWN scroll list; OK send (macros line-by-line); long OK opens OUTPUT |
| OUTPUT | title "OUTPUT" y10; sub y36 "%u LINES" (14px; "- %u LOST" appended when response chunks were dropped); response area x8 y56 w224 h208: 13 logical lines per window, one 224x16 clipped cell per line (14px text, 16px line height); lines are soft-wrapped at 28 columns in the pure module, and a row still wider than 224px is cut at the right edge; pill "OK: CMD   LONG: UNLINK" | UP/DOWN page scroll (DOWN clamps to last window); OK back to LINK; long OK disconnect to SCAN |

- Back rule: every screen has exactly one gesture back up the stack
  (LINK long-press = OUTPUT, OUTPUT long-press = disconnect and return to
  SCAN, even when the link is already gone; see the pill hints).
- Empty scan state: centered "NO DEVICES - LONG OK TO SCAN".
- Power: SCAN idles dim 30% after 10 s and deep-sleeps after 60 s (button
  wake, key_guard wiring mandatory); SCANNING/LINK/OUTPUT never sleep.
  LINK and OUTPUT dim 30% after 10 s without a key press or output;
  incoming output and a finished send keep the screen lit.

## 4. Command Library (cc_cmd, [PURE], frozen by host tests)

Single-command display text ≤21 chars (row-width budget), sent line ≤32
bytes, ASCII only. Groups: GEN (PROMPT = a bare CR / enable / logout),
HW (disp version / device / environment / power / fan / cpu-usage /
memory-usage / int brief / ip int brief / lldp ne brief / alarm), CS (show
version / inventory / env all / int status / ip int brief / cdp ne / log),
MAC (PATROL HW = screen-length 0 temporary + five Huawei checks; PATROL CS
= terminal length 0 + five Cisco checks). A successful link sends one CR
to fetch the prompt. Response bytes are filtered to printable 7-bit, ANSI
escapes stripped (ESC through alphabetic), \r dropped, soft-wrapped at 28
columns.

## 5. Technical Architecture

```text
main/
  cc_cmd.h/.c    - [PURE] command table (group tags / single commands /
                   macros) + integrity accessors + MTU-sized write plan
  cc_rxbuf.h/.c  - [PURE] response ring buffer: ANSI stripping, \r drop,
                   28-column soft wrap, line counting, window slicing
  cc_ble.h/.c    - NimBLE central engine: scan (name+RSSI, skip unnamed)
                   → connect → MTU exchange → candidate service discovery
                   → property-based write/notify picks → CCCD subscribe →
                   send queue (single line / 300ms-paced macros) → events
                   posted to the app queue (96-byte response events; a
                   dropped chunk is counted)
  cc_ui.h/.c     - SCAN / LINK / OUTPUT screens (family night-navy: bg
                   0x1B263B / card 0x24344D / edge 0x3A4C6E / muted
                   0x8D99AE / cyan 0x4EA8DE)
  main.c         - BSP init → event queues (keys / 1 Hz / BLE, 32 items
                   each) → BLE bridge task (forwards without dropping) + single
                   dispatch task (mutates UI under bsp_lvgl_lock) + idle
                   power policy + key_guard
tests/test_cc_cmd.c, tests/test_cc_rxbuf.c
```

Threads: NimBLE host callbacks never touch LVGL; all UI mutation flows
through the event queue into the dispatch task holding bsp_lvgl_lock; the
send pump is a separate low-priority task pacing with vTaskDelay.

## 6. Risks & Default Decisions

| Decision | Value | Rationale |
| --- | --- | --- |
| No pairing / encryption | adapters ship open | central-side pairing adds failure modes for zero gain here |
| Characteristics by property, not UUID | four adapter families differ | one pass covers NUS/JDY/HM-10/Telink |
| Abbreviated display commands (disp ip int brief etc.) | row budget + ops habit | VRP/IOS prefix abbreviations are equivalent |
| 28-column soft wrap + one clipped cell per row | 224px; Montserrat 14 is 3.9-15.8px per glyph | exact window-scroll arithmetic; an over-wide row is cut, never wraps rows under the pill |
| Deep sleep only on SCAN | never sleep mid-inspection | OTP link-screen sleep lesson |
| Risk: central + LVGL memory on C3 | double gate + device check | NimBLE already coexists with LVGL (OTP v1.5); central adds little |

## 7. Delivery Report Format

Build / Host tests / Device tests / Unverified reported separately. Device
checklist: adapter discovered in scan, connect + auto-CR, single-command
round trip, macro pacing, scrolling, disconnect/reconnect, SCAN deep-sleep
wake. Peer since 2026-11-30: BCL60-BLE (FFE0 service, FFE1 write + notify).
