#include <stdio.h>
#include "c5_ha_idf.h"
#include "c5_rf_survey.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TAG "t9_rf_doctor"

static volatile bool s_force_scan = true;
static int s_sw_rescan = -1;

static void on_rescan_switch(const char *id, bool state, void *ctx)
{
    (void)id;
    (void)ctx;
    if (state) {
        s_force_scan = true;
    }
}

void app_main(void)
{
    const c5_ha_config_t cfg = {
        .role_slug = "spectrum",
        .friendly_name = "XIAO C5 RF Spectrum Doctor",
        .model = "XIAO ESP32-C5",
        .version = "1.0.2",
        .sta_5g_only = true,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));

    int idx_c2   = c5_ha_add_sensor("congestion_2g", "2.4 GHz Congestion", NULL, "%", 0, "mdi:wifi-alert");
    int idx_c5   = c5_ha_add_sensor("congestion_5g", "5 GHz Congestion", NULL, "%", 0, "mdi:wifi-check");
    int idx_ap2  = c5_ha_add_sensor("nearby_aps_2g", "Nearby APs 2.4G", NULL, "", 0, "mdi:access-point-network");
    int idx_ap5  = c5_ha_add_sensor("nearby_aps_5g", "Nearby APs 5G", NULL, "", 0, "mdi:access-point-plus");
    int idx_b2   = c5_ha_add_sensor("busiest_2g_ch", "Busiest 2.4G Channel", NULL, "", 0, "mdi:alert-octagon-outline");
    int idx_cl5  = c5_ha_add_sensor("cleanest_5g_ch", "Cleanest 5G Channel", NULL, "", 0, "mdi:check-decagram");
    int idx_zb   = c5_ha_add_sensor("rec_zigbee_ch", "Recommended Zigbee Channel", NULL, "", 0, "mdi:zigbee");
    int idx_th   = c5_ha_add_sensor("rec_thread_ch", "Recommended Thread Channel", NULL, "", 0, "mdi:hubspot");
    int idx_sum  = c5_ha_add_text_sensor("rf_advice", "Channel Separation Advice", "mdi:stethoscope");
    s_sw_rescan  = c5_ha_add_switch("rescan_now", "Rescan Spectrum Now", "mdi:radar", false, on_rescan_switch, NULL);

    c5_rf_snapshot_t snap = {0};
    int elapsed_s = 0;

    for (;;) {
        if (c5_ha_is_wifi_connected() && (s_force_scan || elapsed_s >= 60)) {
            s_force_scan = false;
            elapsed_s = 0;
            c5_rf_survey_run(&snap);
            c5_ha_set_switch_state(s_sw_rescan, false);

            if (snap.valid) {
                c5_ha_set_sensor_float(idx_c2,  (float)snap.band_2g.congestion);
                c5_ha_set_sensor_float(idx_c5,  (float)snap.band_5g.congestion);
                c5_ha_set_sensor_float(idx_ap2, (float)snap.band_2g.ap_count);
                c5_ha_set_sensor_float(idx_ap5, (float)snap.band_5g.ap_count);
                c5_ha_set_sensor_float(idx_b2,  (float)snap.band_2g.busiest_ch);
                c5_ha_set_sensor_float(idx_cl5, (float)snap.band_5g.cleanest_ch);
                c5_ha_set_sensor_float(idx_zb,  (float)snap.rec_zigbee_ch);
                c5_ha_set_sensor_float(idx_th,  (float)snap.rec_thread_ch);

                char advice[88];
                snprintf(advice, sizeof(advice), "Zigbee CH%u + Thread CH%u · 5G CH%u (%u%% vs 2.4G %u%%)",
                         snap.rec_zigbee_ch, snap.rec_thread_ch, snap.band_5g.cleanest_ch,
                         snap.band_5g.congestion, snap.band_2g.congestion);
                c5_ha_set_sensor_text(idx_sum, advice, NULL);
                ESP_LOGI(TAG, "%s", advice);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        elapsed_s += 2;
    }
}
