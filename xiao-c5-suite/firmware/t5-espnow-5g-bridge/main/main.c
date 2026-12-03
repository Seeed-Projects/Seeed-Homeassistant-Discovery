#include <stdio.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define TAG "t5_espnow_5g"

typedef struct __attribute__((packed)) {
    char magic[4];        // "D4EN"
    uint8_t version;
    uint8_t button_event; // 1=single, 2=double, 3=long
    uint16_t battery_mv;
    uint16_t seq;
} d4_espnow_btn_pkt_t;

typedef struct {
    uint8_t src_mac[6];
    int8_t rssi;
    uint8_t channel;
    uint8_t len;
    uint8_t data[64];
} rx_item_t;

static QueueHandle_t s_rx_q = NULL;
static uint32_t s_pkt_count = 0;

static void espnow_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (!info || !data || len <= 0 || !s_rx_q) {
        return;
    }
    rx_item_t item = {0};
    memcpy(item.src_mac, info->src_addr, 6);
    if (info->rx_ctrl) {
        item.rssi = info->rx_ctrl->rssi;
        item.channel = info->rx_ctrl->channel;
    }
    item.len = (uint8_t)(len < (int)sizeof(item.data) ? len : (int)sizeof(item.data));
    memcpy(item.data, data, item.len);
    xQueueSend(s_rx_q, &item, 0);
}

static const char *action_name(uint8_t ev)
{
    switch (ev) {
        case 1:  return "single_press";
        case 2:  return "double_press";
        case 3:  return "long_press";
        default: return "custom_packet";
    }
}

void app_main(void)
{
    const c5_ha_config_t cfg = {
        .role_slug = "espnow",
        .friendly_name = "XIAO C5 5G ESP-NOW Bridge",
        .model = "XIAO ESP32-C5",
        .version = "1.0.0",
        .sta_5g_only = true,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));

    int idx_cnt  = c5_ha_add_sensor("espnow_packets", "ESP-NOW Packets Received", NULL, "", 0, "mdi:counter");
    int idx_rssi = c5_ha_add_sensor("last_rssi", "Last Packet RSSI", "signal_strength", "dBm", 0, "mdi:signal");
    int idx_batt = c5_ha_add_sensor("sender_battery_mv", "Sender Battery Voltage", "voltage", "mV", 0, "mdi:battery-heart");
    int idx_ch   = c5_ha_add_sensor("espnow_channel", "ESP-NOW Active Channel", NULL, "", 0, "mdi:access-point-network");
    int idx_mac  = c5_ha_add_text_sensor("last_sender", "Last Sender MAC", "mdi:lan-connect");
    int idx_act  = c5_ha_add_text_sensor("last_action", "Last Button Action", "mdi:gesture-tap-button");

    s_rx_q = xQueueCreate(16, sizeof(rx_item_t));
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(espnow_recv_cb));

    c5_ha_set_sensor_float(idx_cnt, 0);
    c5_ha_set_sensor_text(idx_act, "idle", NULL);

    for (;;) {
        rx_item_t rx;
        if (xQueueReceive(s_rx_q, &rx, pdMS_TO_TICKS(5000)) == pdTRUE) {
            s_pkt_count++;
            char mac_s[20];
            snprintf(mac_s, sizeof(mac_s), "%02X:%02X:%02X:%02X:%02X:%02X",
                     rx.src_mac[0], rx.src_mac[1], rx.src_mac[2],
                     rx.src_mac[3], rx.src_mac[4], rx.src_mac[5]);

            const char *act = "custom_packet";
            uint16_t batt_mv = 0;
            uint16_t seq = (uint16_t)s_pkt_count;
            if (rx.len >= sizeof(d4_espnow_btn_pkt_t) && memcmp(rx.data, "D4EN", 4) == 0) {
                d4_espnow_btn_pkt_t p;
                memcpy(&p, rx.data, sizeof(p));
                act = action_name(p.button_event);
                batt_mv = p.battery_mv;
                seq = p.seq;
            }

            char attrs[160];
            snprintf(attrs, sizeof(attrs), "{\"src_mac\":\"%s\",\"rssi\":%d,\"channel\":%u,\"seq\":%u}",
                     mac_s, (int)rx.rssi, rx.channel, seq);

            c5_ha_set_sensor_float(idx_cnt, (float)s_pkt_count);
            c5_ha_set_sensor_float(idx_rssi, (float)rx.rssi);
            if (batt_mv > 0) {
                c5_ha_set_sensor_float(idx_batt, (float)batt_mv);
            }
            c5_ha_set_sensor_float(idx_ch, (float)(rx.channel ? rx.channel : c5_ha_get_wifi_channel()));
            c5_ha_set_sensor_text(idx_mac, mac_s, NULL);
            c5_ha_set_sensor_text(idx_act, act, attrs);
            ESP_LOGI(TAG, "5G ESP-NOW RX from %s: %s (%d dBm, ch %u)", mac_s, act, (int)rx.rssi, rx.channel);
        } else if (c5_ha_is_wifi_connected()) {
            c5_ha_set_sensor_float(idx_ch, (float)c5_ha_get_wifi_channel());
        }
    }
}
