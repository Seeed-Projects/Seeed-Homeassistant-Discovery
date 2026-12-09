#include "c5_rf_survey.h"

#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_wifi.h"

#define TAG "c5_rf_survey"
#define MAX_SCAN_APS_PER_BAND 128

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

static bool scan_band_aps(bool is_5g, wifi_ap_record_t *out_aps, uint16_t *out_count)
{
    *out_count = 0;

    wifi_scan_config_t cfg = {
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time = {
            .active = {.min = 0, .max = 75},
            .passive = 110,
        },
        .home_chan_dwell_time = 30,
        .max_scan_ap_num = MAX_SCAN_APS_PER_BAND,
    };
    if (is_5g) {
        // bit0 bypasses 2.4 GHz so connected 2.4 GHz or 5 GHz STA links stay up without band-mode switching.
        cfg.channel_bitmap.ghz_2_channels = 0x0001U;
        cfg.channel_bitmap.ghz_5_channels =
            WIFI_CHANNEL_36 | WIFI_CHANNEL_40 | WIFI_CHANNEL_44 | WIFI_CHANNEL_48 |
            WIFI_CHANNEL_52 | WIFI_CHANNEL_56 | WIFI_CHANNEL_60 | WIFI_CHANNEL_64 |
            WIFI_CHANNEL_100 | WIFI_CHANNEL_104 | WIFI_CHANNEL_116 | WIFI_CHANNEL_132 | WIFI_CHANNEL_140 |
            WIFI_CHANNEL_149 | WIFI_CHANNEL_153 | WIFI_CHANNEL_157 | WIFI_CHANNEL_161 | WIFI_CHANNEL_165;
    } else {
        cfg.channel_bitmap.ghz_2_channels = 0x3FFEU; // Channels 1..13
        cfg.channel_bitmap.ghz_5_channels = 0x00000001U; // bit0 bypasses 5 GHz
    }

    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s scan start failed: %s", is_5g ? "5 GHz" : "2.4 GHz", esp_err_to_name(err));
        return false;
    }

    uint16_t count = MAX_SCAN_APS_PER_BAND;
    err = esp_wifi_scan_get_ap_records(&count, out_aps);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s scan read failed: %s", is_5g ? "5 GHz" : "2.4 GHz", esp_err_to_name(err));
        return false;
    }
    *out_count = count;
    return true;
}

void c5_rf_survey_run(c5_rf_snapshot_t *out)
{
    wifi_ap_record_t *aps = calloc(MAX_SCAN_APS_PER_BAND, sizeof(wifi_ap_record_t));
    if (!aps) {
        ESP_LOGW(TAG, "Failed to allocate AP scan buffer");
        return;
    }

    wifi_band_mode_t prev_mode = WIFI_BAND_MODE_AUTO;
    esp_wifi_get_band_mode(&prev_mode);
    if (prev_mode != WIFI_BAND_MODE_AUTO) {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    }

    uint32_t load[200] = {0};
    uint32_t total_2g = 0, total_5g = 0;
    uint8_t n2 = 0, n5 = 0;
    int8_t max2 = -100, max5 = -100;
    const uint8_t kCand154[] = {15, 20, 25, 26};
    uint32_t pen[4] = {0};

    uint16_t count_2g = 0;
    bool ok_2g = scan_band_aps(false, aps, &count_2g);
    if (ok_2g) {
        for (uint16_t i = 0; i < count_2g; ++i) {
            const uint8_t ch = aps[i].primary;
            const int8_t rssi = aps[i].rssi;
            const uint32_t w = ap_weight(rssi);
            if (ch >= 1 && ch <= 14) {
                load[ch] += w;
                if (n2 < 255) ++n2;
                total_2g += w;
                if (rssi > max2) max2 = rssi;
                const int f2g = wifi_ch_center_mhz(ch);
                for (size_t k = 0; k < 4; ++k) {
                    const int dist = abs(z154_ch_center_mhz(kCand154[k]) - f2g);
                    if (dist <= 11) {
                        pen[k] += w * (uint32_t)(13 - dist);
                    }
                }
            }
        }
    }

    uint16_t count_5g = 0;
    bool ok_5g = scan_band_aps(true, aps, &count_5g);
    if (ok_5g) {
        for (uint16_t i = 0; i < count_5g; ++i) {
            const uint8_t ch = aps[i].primary;
            const int8_t rssi = aps[i].rssi;
            const uint32_t w = ap_weight(rssi);
            if (ch >= 36 && ch < 200) {
                load[ch] += w;
                if (n5 < 255) ++n5;
                total_5g += w;
                if (rssi > max5) max5 = rssi;
            }
        }
    }

    free(aps);
    if (prev_mode != WIFI_BAND_MODE_AUTO) {
        esp_wifi_set_band_mode(prev_mode);
    }

    if (!ok_2g && !ok_5g) {
        return;
    }

    out->band_2g.ap_count = n2;
    out->band_2g.strongest_rssi = max2;
    // Scale asymptote to non-overlapping channel capacity (3 channels in 2.4 GHz vs ~9+ in 5 GHz).
    uint32_t c2 = (total_2g > 0) ? ((total_2g * 100U) / (total_2g + 320U)) : 0U;
    out->band_2g.congestion = (uint8_t)(c2 > 100U ? 100U : c2);

    uint8_t busy2 = 1;
    uint32_t max_load2 = 0;
    for (uint8_t ch = 1; ch <= 13; ++ch) {
        if (load[ch] > max_load2) {
            max_load2 = load[ch];
            busy2 = ch;
        }
    }
    uint8_t clean2 = 1;
    for (size_t i = 0; i < sizeof(kCh2g); ++i) {
        uint8_t ch = kCh2g[i];
        if (load[ch] < load[clean2]) clean2 = ch;
    }
    out->band_2g.busiest_ch = busy2;
    out->band_2g.cleanest_ch = clean2;

    out->band_5g.ap_count = n5;
    out->band_5g.strongest_rssi = max5;
    uint32_t c5 = (total_5g > 0) ? ((total_5g * 100U) / (total_5g + 1600U)) : 0U;
    out->band_5g.congestion = (uint8_t)(c5 > 100U ? 100U : c5);
    ESP_LOGI(TAG, "Survey: 2.4G(%u APs, load=%lu -> %u%%) | 5G(%u APs, load=%lu -> %u%%)",
             n2, (unsigned long)total_2g, out->band_2g.congestion,
             n5, (unsigned long)total_5g, out->band_5g.congestion);

    uint8_t busy5 = 36, clean5 = 149;
    for (size_t i = 0; i < sizeof(kCh5g); ++i) {
        uint8_t ch = kCh5g[i];
        if (load[ch] > load[busy5]) busy5 = ch;
        if (load[ch] < load[clean5]) clean5 = ch;
    }
    out->band_5g.busiest_ch = busy5;
    out->band_5g.cleanest_ch = clean5;

    for (size_t k = 0; k < 4; ++k) {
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
