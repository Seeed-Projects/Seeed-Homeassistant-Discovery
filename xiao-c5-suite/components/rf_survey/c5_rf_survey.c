#include "c5_rf_survey.h"

#include <stdlib.h>
#include <string.h>
#include "esp_wifi.h"

static const uint8_t kCh2g[] = {1, 6, 11};
static const uint8_t kCh5g[] = {36, 40, 44, 48, 149, 153, 157, 161, 165};
static uint32_t s_scan_seq = 0;

static uint32_t ap_weight(int8_t rssi)
{
    int w = (int)rssi + 95;
    return w > 0 ? (uint32_t)w : 1U;
}

static int wifi_ch_center_mhz(uint8_t ch)
{
    if (ch >= 1 && ch <= 13) return 2412 + ((int)ch - 1) * 5;
    if (ch == 14) return 2484;
    return 0;
}

static int z154_ch_center_mhz(uint8_t ch)
{
    return 2405 + ((int)ch - 11) * 5;
}

void c5_rf_survey_run(c5_rf_snapshot_t *out)
{
    wifi_scan_config_t cfg = {
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_PASSIVE,
    };
    cfg.scan_time.passive = 65;

    wifi_band_mode_t prev_mode = WIFI_BAND_MODE_AUTO;
    esp_wifi_get_band_mode(&prev_mode);
    if (prev_mode == WIFI_BAND_MODE_5G_ONLY) {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    }

    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) {
        if (prev_mode == WIFI_BAND_MODE_5G_ONLY) {
            esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY);
        }
        return;
    }

    uint16_t count = 64;
    wifi_ap_record_t *aps = calloc(count, sizeof(wifi_ap_record_t));
    if (!aps) {
        if (prev_mode == WIFI_BAND_MODE_5G_ONLY) {
            esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY);
        }
        return;
    }

    if (esp_wifi_scan_get_ap_records(&count, aps) == ESP_OK) {
        uint32_t load[200] = {0};
        uint32_t total_2g = 0, total_5g = 0;
        uint8_t n2 = 0, n5 = 0;
        int8_t max2 = -100, max5 = -100;

        for (uint16_t i = 0; i < count; ++i) {
            const uint8_t ch = aps[i].primary;
            const int8_t rssi = aps[i].rssi;
            const uint32_t w = ap_weight(rssi);
            if (ch < 200) {
                load[ch] += w;
            }
            if (ch >= 1 && ch <= 14) {
                ++n2;
                total_2g += w;
                if (rssi > max2) max2 = rssi;
            } else if (ch >= 36) {
                ++n5;
                total_5g += w;
                if (rssi > max5) max5 = rssi;
            }
        }

        out->band_2g.ap_count = n2;
        out->band_2g.strongest_rssi = max2;
        uint32_t c2 = (total_2g * 100U) / 380U;
        out->band_2g.congestion = (uint8_t)(c2 > 100U ? 100U : c2);

        uint8_t busy2 = 1, clean2 = 1;
        for (size_t i = 0; i < sizeof(kCh2g); ++i) {
            uint8_t ch = kCh2g[i];
            if (load[ch] > load[busy2]) busy2 = ch;
            if (load[ch] < load[clean2]) clean2 = ch;
        }
        out->band_2g.busiest_ch = busy2;
        out->band_2g.cleanest_ch = clean2;

        out->band_5g.ap_count = n5;
        out->band_5g.strongest_rssi = max5;
        uint32_t c5 = (total_5g * 100U) / 380U;
        out->band_5g.congestion = (uint8_t)(c5 > 100U ? 100U : c5);

        uint8_t busy5 = 36, clean5 = 149;
        for (size_t i = 0; i < sizeof(kCh5g); ++i) {
            uint8_t ch = kCh5g[i];
            if (load[ch] > load[busy5]) busy5 = ch;
            if (load[ch] < load[clean5]) clean5 = ch;
        }
        out->band_5g.busiest_ch = busy5;
        out->band_5g.cleanest_ch = clean5;

        const uint8_t kCand154[] = {15, 20, 25, 26};
        uint32_t pen[4] = {0};
        for (size_t k = 0; k < 4; ++k) {
            const int f154 = z154_ch_center_mhz(kCand154[k]);
            for (uint16_t i = 0; i < count; ++i) {
                const uint8_t ch = aps[i].primary;
                if (ch < 1 || ch > 14) continue;
                const int dist = abs(f154 - wifi_ch_center_mhz(ch));
                if (dist <= 11) {
                    pen[k] += ap_weight(aps[i].rssi) * (uint32_t)(13 - dist);
                }
            }
            if (kCand154[k] == 26) {
                pen[k] += 15;
            }
        }

        size_t best1 = 1, best2 = 2; // default CH20 + CH25
        for (size_t k = 0; k < 4; ++k) {
            if (pen[k] < pen[best1]) best1 = k;
        }
        uint32_t min2 = 0xFFFFFFFFU;
        for (size_t k = 0; k < 4; ++k) {
            if (k == best1) continue;
            if (abs((int)kCand154[k] - (int)kCand154[best1]) < 4) continue;
            if (pen[k] < min2) {
                min2 = pen[k];
                best2 = k;
            }
        }
        out->rec_zigbee_ch = kCand154[best1];
        out->rec_thread_ch = kCand154[best2];
        out->scans = ++s_scan_seq;
        out->valid = true;
    }

    free(aps);
    if (prev_mode == WIFI_BAND_MODE_5G_ONLY) {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY);
    }
}
