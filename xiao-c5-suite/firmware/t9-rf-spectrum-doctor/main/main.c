#include <stdbool.h>
#include <stdio.h>
#include "c5_ha_idf.h"
#include "c5_rf_survey.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TAG "t9_rf_doctor"
#define XIAO_BOOT_GPIO GPIO_NUM_28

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

static void boot_button_task(void *arg)
{
    (void)arg;
    bool was_pressed = false;
    uint32_t hold_ms = 0;

    for (;;) {
        bool pressed = (gpio_get_level(XIAO_BOOT_GPIO) == 0);
        if (pressed) {
            was_pressed = true;
            hold_ms += 50;
        } else {
            if (was_pressed && hold_ms >= 50 && hold_ms < 2000) {
                s_force_scan = true;
                if (s_sw_rescan >= 0) {
                    c5_ha_set_switch_state(s_sw_rescan, true);
                }
                ESP_LOGI(TAG, "BOOT short-press -> triggering immediate spectrum rescan");
            }
            was_pressed = false;
            hold_ms = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main(void)
{
    const c5_ha_config_t cfg = {
        .role_slug = "spectrum",
        .friendly_name = "XIAO C5 RF Spectrum Doctor",
        .model = "XIAO ESP32-C5",
        .version = "1.0.6",
        .sta_5g_only = false,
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

    xTaskCreate(boot_button_task, "t9_boot_btn", 2048, NULL, 3, NULL);

    c5_rf_snapshot_t snap = {0};
    int elapsed_ms = 0;
    bool settled = false;

    for (;;) {
        if (!c5_ha_is_wifi_connected()) {
            settled = false;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (!settled) {
            // Allow Improv completion and initial HA WebSocket discovery before the first off-channel scan.
            vTaskDelay(pdMS_TO_TICKS(3000));
            settled = true;
            elapsed_ms = 60000;
        }
        if (s_force_scan || elapsed_ms >= 60000) {
            bool was_forced = s_force_scan;
            s_force_scan = false;
            elapsed_ms = 0;
            if (was_forced && s_sw_rescan >= 0) {
                c5_ha_set_switch_state(s_sw_rescan, true);
            }
            snap.valid = false;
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
            } else {
                ESP_LOGW(TAG, "RF spectrum survey produced no valid scan result");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        elapsed_ms += 500;
    }
}
