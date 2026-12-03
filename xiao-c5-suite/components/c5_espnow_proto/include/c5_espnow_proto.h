#pragma once

#include <stdint.h>

// Frame shared by the T5 5 GHz ESP-NOW bridge and its companion button.
// Senders learn the bridge's 5 GHz channel by broadcasting C5_ESPNOW_TYPE_PROBE on each
// candidate channel; the bridge answers with a unicast C5_ESPNOW_TYPE_PROBE_ACK.

#define C5_ESPNOW_MAGIC "D4EN"
#define C5_ESPNOW_VERSION 2

typedef enum {
    C5_ESPNOW_TYPE_EVENT = 1,
    C5_ESPNOW_TYPE_PROBE = 2,
    C5_ESPNOW_TYPE_PROBE_ACK = 3,
} c5_espnow_type_t;

typedef enum {
    C5_ESPNOW_ACTION_SINGLE = 1,
    C5_ESPNOW_ACTION_DOUBLE = 2,
    C5_ESPNOW_ACTION_LONG = 3,
} c5_espnow_action_t;

typedef struct __attribute__((packed)) {
    char magic[4];
    uint8_t version;
    uint8_t type;        // c5_espnow_type_t
    uint8_t action;      // c5_espnow_action_t, EVENT frames only
    uint8_t channel;     // sender's current channel
    uint16_t battery_mv; // 0 when the sender has no battery measurement
    uint16_t seq;
} c5_espnow_frame_t;
