#include <stdio.h>
#include <string.h>
#include "c5_espnow_proto.h"
#include "c5_ha_idf.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define TAG "t5_espnow_5g"
#define ACTION_HOLD_US (1000 * 1000)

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
        case C5_ESPNOW_ACTION_SINGLE: return "single_press";
        case C5_ESPNOW_ACTION_DOUBLE: return "double_press";
        case C5_ESPNOW_ACTION_LONG:   return "long_press";
        default:                      return "custom_packet";
    }
}

static bool parse_frame(const rx_item_t *rx, c5_espnow_frame_t *out)
{
    if (rx->len < sizeof(*out) || memcmp(rx->data, C5_ESPNOW_MAGIC, 4) != 0) {
        return false;
    }
    memcpy(out, rx->data, sizeof(*out));
    return out->version == C5_ESPNOW_VERSION;
}

// Unicast reply lets the sender lock onto this bridge's current 5 GHz channel.
static void reply_probe(const uint8_t mac[6])
{
    if (!esp_now_is_peer_exist(mac)) {
        esp_now_peer_info_t peer = {0};
        memcpy(peer.peer_addr, mac, 6);
        peer.channel = 0; // follow the associated AP channel
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = false;
        if (esp_now_add_peer(&peer) != ESP_OK) {
            return;
        }
    }
    uint8_t ch = c5_ha_get_wifi_channel();
    if (ch >= 36) {
        esp_now_rate_config_t rate_cfg = {
            .phymode = WIFI_PHY_MODE_11A,
            .rate = WIFI_PHY_RATE_6M,
            .ersu = false,
            .dcm = false,
        };
        if (esp_now_set_peer_rate_config(mac, &rate_cfg) != ESP_OK) {
            rate_cfg.phymode = WIFI_PHY_MODE_11G;
            esp_now_set_peer_rate_config(mac, &rate_cfg);
        }
    }
    const c5_espnow_frame_t ack = {
        .magic = {'D', '4', 'E', 'N'},
        .version = C5_ESPNOW_VERSION,
        .type = C5_ESPNOW_TYPE_PROBE_ACK,
        .channel = ch,
    };
    esp_err_t tx_err = esp_now_send(mac, (const uint8_t *)&ack, sizeof(ack));
    ESP_LOGI(TAG, "5G ESP-NOW probe from %02X:%02X:%02X:%02X:%02X:%02X -> ACK CH%u (%s)",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             (unsigned)ch, esp_err_to_name(tx_err));
}

void app_main(void)
{
    const c5_ha_config_t cfg = {
        .role_slug = "espnow",
        .friendly_name = "XIAO C5 5G ESP-NOW Bridge",
        .model = "XIAO ESP32-C5",
        .version = "1.1.4",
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

    c5_ha_set_sensor_float(idx_cnt, 0);
    c5_ha_set_sensor_text(idx_act, "idle", NULL);

    // Each press shows as <action> for ACTION_HOLD_US and then returns to "idle", so
    // repeated presses of the same kind still produce a state change in Home Assistant.
    bool espnow_started = false;
    bool action_active = false;
    int64_t action_since_us = 0;
    int64_t last_ch_report_us = 0;

    for (;;) {
        if (!espnow_started && c5_ha_is_wifi_connected()) {
            ESP_ERROR_CHECK(esp_now_init());
            ESP_ERROR_CHECK(esp_now_register_recv_cb(espnow_recv_cb));
            espnow_started = true;
            ESP_LOGI(TAG, "5 GHz ESP-NOW receiver ready on CH%u", c5_ha_get_wifi_channel());
        }
        rx_item_t rx;
        if (xQueueReceive(s_rx_q, &rx, pdMS_TO_TICKS(200)) == pdTRUE) {
            c5_espnow_frame_t f;
            const bool known = parse_frame(&rx, &f);
            if (known && f.type == C5_ESPNOW_TYPE_PROBE) {
                reply_probe(rx.src_mac);
                continue;
            }
            if (known && f.type == C5_ESPNOW_TYPE_PROBE_ACK) {
                continue;
            }

            s_pkt_count++;
            char mac_s[20];
            snprintf(mac_s, sizeof(mac_s), "%02X:%02X:%02X:%02X:%02X:%02X",
                     rx.src_mac[0], rx.src_mac[1], rx.src_mac[2],
                     rx.src_mac[3], rx.src_mac[4], rx.src_mac[5]);

            const char *act = known ? action_name(f.action) : "custom_packet";
            const unsigned seq = known ? f.seq : (unsigned)(s_pkt_count & 0xFFFF);

            char attrs[160];
            snprintf(attrs, sizeof(attrs), "{\"src_mac\":\"%s\",\"rssi\":%d,\"channel\":%u,\"seq\":%u}",
                     mac_s, (int)rx.rssi, rx.channel, seq);

            c5_ha_set_sensor_float(idx_cnt, (float)s_pkt_count);
            c5_ha_set_sensor_float(idx_rssi, (float)rx.rssi);
            if (known && f.battery_mv > 0) {
                c5_ha_set_sensor_float(idx_batt, (float)f.battery_mv);
            }
            c5_ha_set_sensor_float(idx_ch, (float)(rx.channel ? rx.channel : c5_ha_get_wifi_channel()));
            c5_ha_set_sensor_text(idx_mac, mac_s, NULL);
            if (action_active) {
                c5_ha_set_sensor_text(idx_act, "idle", NULL);
            }
            c5_ha_set_sensor_text(idx_act, act, attrs);
            action_active = true;
            action_since_us = esp_timer_get_time();
            ESP_LOGI(TAG, "5G ESP-NOW RX from %s: %s (%d dBm, ch %u)", mac_s, act, (int)rx.rssi, rx.channel);
        } else if (c5_ha_is_wifi_connected() && esp_timer_get_time() - last_ch_report_us >= 5000000LL) {
            c5_ha_set_sensor_float(idx_ch, (float)c5_ha_get_wifi_channel());
            last_ch_report_us = esp_timer_get_time();
        }

        if (action_active && esp_timer_get_time() - action_since_us >= ACTION_HOLD_US) {
            c5_ha_set_sensor_text(idx_act, "idle", NULL);
            action_active = false;
        }
    }
}
