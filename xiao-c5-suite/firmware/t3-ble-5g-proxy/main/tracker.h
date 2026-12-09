#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define TRACKER_MAX_TARGETS 4
#define TRACKER_LABEL_LEN   17

// Loads targets from NVS and registers one "Tracked <label> RSSI" entity per target.
// Call after c5_ha_init() and before any dynamically added entities.
esp_err_t tracker_init(void);

// Called from the NimBLE GAP discovery callback for every advertisement.
void tracker_on_adv(const uint8_t addr_le[6], uint8_t addr_type, int8_t rssi,
                    const uint8_t *ad, uint8_t ad_len, const char *proto_tag);

// Publishes smoothed RSSI of each target; call periodically from a normal task.
void tracker_publish(void);

// Settings form and live nearby BLE scanner rendered into the device status page.
const char *tracker_html_panel(void);

// Handles both live scan JSON queries (scan=1) and tracked-device form POSTs.
esp_err_t tracker_handle_post(const char *body, char *resp, size_t resp_cap);
