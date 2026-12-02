// cc_ble.h - NimBLE central engine for BLE CONSOLE: scan -> connect ->
// discover a transparent-UART service -> subscribe -> paced send queue.
//
// Threading contract: every callback runs on the NimBLE host task and only
// posts events to the app queue; the dispatch task owns all UI and the
// cc_rx response buffer. Nothing here touches LVGL.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define CC_BLE_DEV_MAX 8u

typedef enum {
    CC_BLE_EV_SCAN = 0,   // scan list changed / scan window ended
    CC_BLE_EV_LINKED,     // link usable: name/rssi/mtu valid
    CC_BLE_EV_RX,         // payload bytes arrived from the peer
    CC_BLE_EV_SENT,       // the queued command batch finished
    CC_BLE_EV_CLOSED,     // link lost or terminated (note = why)
    CC_BLE_EV_NOTE,       // progress/diagnostic text (note)
} cc_ble_ev_kind_t;

typedef struct {
    uint8_t kind;         // cc_ble_ev_kind_t
    uint8_t dev_count;    // SCAN: devices in the list
    uint8_t scanning;     // SCAN: 1 while the window is open
    int8_t rssi;          // LINKED
    uint16_t mtu;         // LINKED
    uint16_t len;         // RX payload length
    uint8_t data[96];     // RX payload chunk
    char name[24];        // LINKED peer name
    char note[20];        // CLOSED/NOTE reason text
} cc_ble_ev_t;

typedef struct {
    char name[24];
    int8_t rssi;
} cc_ble_dev_t;

// Register the app event queue, then boot the NimBLE host; scanning starts
// automatically on host sync.
void cc_ble_init(QueueHandle_t app_q);
void cc_ble_boot(void);

// Copy the current scan list (first-seen order, stable during a window).
uint8_t cc_ble_scan_snapshot(cc_ble_dev_t *out, uint8_t max);

// Open a fresh scan window; also clears the list.
void cc_ble_scan_start(uint16_t duration_ms);

// Connect to the i-th device of the current list (0-based).
void cc_ble_connect(uint8_t idx);

// Link state and outgoing traffic.
bool cc_ble_ready(void);
// Response chunks a full event queue dropped (0 while nothing was lost).
uint16_t cc_ble_rx_dropped(void);
void cc_ble_send(uint8_t cmd_idx);   // queues one command (or macro batch)
// Returns false when there is no connection to end: no CLOSED event follows.
bool cc_ble_disconnect(void);
