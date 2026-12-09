#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#define TAG "t8_csi_motion"
#define SUBCARRIERS_USED 32
#define WINDOW_LEN       24

static float s_ring[WINDOW_LEN];
static size_t s_ring_pos = 0;
static size_t s_ring_fill = 0;
static float s_baseline_std = 1.8f;
static float s_threshold = 3.2f;
static volatile uint32_t s_csi_frames = 0;
static volatile float s_latest_energy = 0.0f;
static volatile bool s_recalibrating = true;
static volatile bool s_clear_ring_req = false;
static uint32_t s_cal_samples = 0;
static float s_cal_accum = 0.0f;

static uint8_t s_ap_bssid[6] = {0};
static volatile bool s_has_ap_bssid = false;

static int s_sw_recal = -1;

static inline bool is_zero_mac(const uint8_t mac[6])
{
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0;
}

static void csi_rx_cb(void *ctx, wifi_csi_info_t *info)
{
    (void)ctx;
    if (!info || !info->buf || info->len < 16) {
        return;
    }
    if (s_has_ap_bssid &&
        memcmp(info->mac, s_ap_bssid, sizeof(s_ap_bssid)) != 0 &&
        !is_zero_mac(info->mac)) {
        return;
    }
    if (s_clear_ring_req) {
        s_ring_pos = 0;
        s_ring_fill = 0;
        s_latest_energy = 0.0f;
        s_clear_ring_req = false;
    }

    const int8_t *iq = info->buf;
    size_t start = info->first_word_invalid ? 4 : 0;
    size_t pairs = (info->len > start) ? ((info->len - start) / 2) : 0;
    if (pairs < 8) {
        return;
    }
    if (pairs > SUBCARRIERS_USED) {
        pairs = SUBCARRIERS_USED;
    }

    float amp_sum = 0.0f;
    for (size_t k = 0; k < pairs; ++k) {
        float i_v = (float)iq[start + k * 2];
        float q_v = (float)iq[start + k * 2 + 1];
        amp_sum += sqrtf(i_v * i_v + q_v * q_v);
    }
    float mean_amp = amp_sum / (float)pairs;

    // Normalize against packet RSSI variations to isolate multipath spatial perturbation.
    float norm = mean_amp / (fmaxf(1.0f, (float)(info->rx_ctrl.rssi + 100)) * 0.25f);
    s_ring[s_ring_pos] = norm;
    s_ring_pos = (s_ring_pos + 1) % WINDOW_LEN;
    if (s_ring_fill < WINDOW_LEN) {
        s_ring_fill++;
    }
    s_csi_frames++;

    if (s_ring_fill >= 8) {
        float m = 0.0f;
        for (size_t i = 0; i < s_ring_fill; ++i) m += s_ring[i];
        m /= (float)s_ring_fill;
        float var = 0.0f;
        for (size_t i = 0; i < s_ring_fill; ++i) {
            float d = s_ring[i] - m;
            var += d * d;
        }
        s_latest_energy = sqrtf(var / (float)s_ring_fill) * 100.0f;
    }
}

static void on_recal_switch(const char *id, bool state, void *ctx)
{
    (void)id;
    (void)ctx;
    if (state) {
        s_cal_samples = 0;
        s_cal_accum = 0.0f;
        s_clear_ring_req = true;
        s_recalibrating = true;
        ESP_LOGI(TAG, "Starting 6-second CSI room baseline calibration");
    }
}

static void traffic_pulse_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    uint8_t dummy = 0x5A;
    for (;;) {
        if (c5_ha_is_wifi_connected() && sock >= 0) {
            esp_netif_ip_info_t ip;
            if (esp_netif_get_ip_info(c5_ha_get_sta_netif(), &ip) == ESP_OK && ip.gw.addr != 0) {
                struct sockaddr_in dst = {
                    .sin_family = AF_INET,
                    .sin_port = htons(9),
                    .sin_addr.s_addr = ip.gw.addr,
                };
                sendto(sock, &dummy, 1, 0, (struct sockaddr *)&dst, sizeof(dst));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50)); // 20 Hz lightweight packets elicit AP ACKs for steady CSI sampling
    }
}

static const char *status_str(int code)
{
    switch (code) {
        case 0:  return "calibrating";
        case 2:  return "moving";
        default: return "clear";
    }
}

void app_main(void)
{
    const c5_ha_config_t cfg = {
        .role_slug = "csi",
        .friendly_name = "XIAO C5 Wi-Fi Wave Motion",
        .model = "XIAO ESP32-C5",
        .version = "1.0.4",
        .sta_5g_only = false,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));

    int idx_motion = c5_ha_add_sensor("wifi_motion", "Wi-Fi Motion", NULL, "", 0, "mdi:motion-sensor");
    int idx_score  = c5_ha_add_sensor("movement_score", "Movement Score", NULL, "%", 1, "mdi:sine-wave");
    int idx_rate   = c5_ha_add_sensor("csi_fps", "CSI Sample Rate", NULL, "pkt/s", 1, "mdi:pulse");
    int idx_state  = c5_ha_add_text_sensor("motion_status", "Room Wave Status", "mdi:walk");
    s_sw_recal     = c5_ha_add_switch("recalibrate", "Recalibrate Baseline", "mdi:tune", false, on_recal_switch, NULL);

    xTaskCreate(traffic_pulse_task, "csi_pulse", 3072, NULL, 4, NULL);

    bool csi_started = false;
    uint32_t prev_frames = 0;
    uint32_t tick = 0;
    int hold_hits = 0;
    int prev_status = -1;

    for (;;) {
        if (!csi_started && c5_ha_is_wifi_connected()) {
            wifi_ap_record_t ap_info;
            if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
                memcpy(s_ap_bssid, ap_info.bssid, sizeof(s_ap_bssid));
                s_has_ap_bssid = true;
                ESP_LOGI(TAG, "Tracking AP BSSID %02x:%02x:%02x:%02x:%02x:%02x (CH %u)",
                         s_ap_bssid[0], s_ap_bssid[1], s_ap_bssid[2],
                         s_ap_bssid[3], s_ap_bssid[4], s_ap_bssid[5], ap_info.primary);
            }
            wifi_csi_config_t csi_cfg = {
                .enable = 1,
                .acquire_csi_legacy = 1,
                .acquire_csi_ht20 = 1,
                .acquire_csi_ht40 = 1,
#if CONFIG_SOC_WIFI_MAC_VERSION_NUM == 3
                .acquire_csi_force_lltf = 1,
                .acquire_csi_vht = 1,
                .acquire_csi_he_stbc_mode = ESP_CSI_ACQUIRE_STBC_HELTF1,
                .lltf_bit_mode = 1,
#else
                .acquire_csi_he_stbc = ESP_CSI_ACQUIRE_STBC_HELTF1,
#endif
                .acquire_csi_su = 1,
                .acquire_csi_mu = 1,
                .acquire_csi_dcm = 1,
                .acquire_csi_beamformed = 1,
                .dump_ack_en = 1,
            };
            ESP_ERROR_CHECK(esp_wifi_set_csi_config(&csi_cfg));
            ESP_ERROR_CHECK(esp_wifi_set_csi_rx_cb(csi_rx_cb, NULL));
            ESP_ERROR_CHECK(esp_wifi_set_csi(true));
            csi_started = true;
            ESP_LOGI(TAG, "Wi-Fi CSI motion capture active (8-bit L-LTF)");
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint32_t cur = s_csi_frames;
        float fps = (float)(cur - prev_frames);
        prev_frames = cur;

        float e = s_latest_energy;
        if (s_recalibrating && fps >= 3.0f) {
            s_cal_accum += e;
            if (++s_cal_samples >= 6) {
                s_baseline_std = fmaxf(0.8f, s_cal_accum / (float)s_cal_samples);
                s_recalibrating = false;
                c5_ha_set_switch_state(s_sw_recal, false);
                ESP_LOGI(TAG, "CSI baseline calibrated: %.2f", s_baseline_std);
            }
        }

        float ratio = e / fmaxf(0.5f, s_baseline_std);
        float score = fminf(100.0f, fmaxf(0.0f, (ratio - 1.0f) * 28.0f));
        if (ratio >= s_threshold) {
            hold_hits = 3;
        } else if (hold_hits > 0) {
            hold_hits--;
        }
        bool motion = !s_recalibrating && (hold_hits > 0);
        int status_code = s_recalibrating ? 0 : (motion ? 2 : 1);
        if (status_code != prev_status) {
            ESP_LOGI(TAG, "Status -> %s (fps=%.0f, energy=%.2f, base=%.2f, ratio=%.2f)",
                     status_str(status_code), fps, e, s_baseline_std, ratio);
        }
        if (status_code != prev_status || (++tick % 5) == 0) {
            c5_ha_set_sensor_float(idx_motion, motion ? 1.0f : 0.0f);
            c5_ha_set_sensor_text(idx_state, status_str(status_code), NULL);
            prev_status = status_code;
        }
        c5_ha_set_sensor_float(idx_score, score);
        c5_ha_set_sensor_float(idx_rate, fps);
    }
}
