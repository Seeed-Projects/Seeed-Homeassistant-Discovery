#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t ap_count;
    int8_t strongest_rssi;
    uint8_t busiest_ch;
    uint8_t cleanest_ch;
    uint8_t congestion;
} c5_rf_band_t;

typedef struct {
    bool valid;
    uint32_t scans;
    c5_rf_band_t band_2g;
    c5_rf_band_t band_5g;
    uint8_t rec_zigbee_ch;
    uint8_t rec_thread_ch;
} c5_rf_snapshot_t;

void c5_rf_survey_run(c5_rf_snapshot_t *out);

#ifdef __cplusplus
}
#endif
