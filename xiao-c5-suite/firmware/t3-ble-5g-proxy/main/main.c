#include <stdio.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "tracker.h"

#define TAG "t3_ble_5g"
#define MAX_TRACKED_BLE 8

typedef struct {
    bool used;
    uint8_t addr[6];
    int idx_rssi;
    int idx_temp;
    int idx_hum;
    int idx_batt;
    int idx_motion;
    int8_t last_rssi;
    int64_t last_seen_us;
} ble_peer_slot_t;

static volatile uint32_t s_adv_total = 0;
static int s_idx_adv_rate = -1;
static int s_idx_nearest_mac = -1;
static int s_idx_nearest_rssi = -1;
static int s_idx_peer_count = -1;
static ble_peer_slot_t s_peers[MAX_TRACKED_BLE];
static portMUX_TYPE s_ble_lock = portMUX_INITIALIZER_UNLOCKED;

static void start_ble_scan(void);

static ble_peer_slot_t *get_or_alloc_bthome_peer(const uint8_t addr[6])
{
    for (int i = 0; i < MAX_TRACKED_BLE; ++i) {
        if (s_peers[i].used && memcmp(s_peers[i].addr, addr, 6) == 0) {
            return &s_peers[i];
        }
    }
    for (int i = 0; i < MAX_TRACKED_BLE; ++i) {
        if (!s_peers[i].used) {
            memset(&s_peers[i], 0, sizeof(s_peers[i]));
            s_peers[i].used = true;
            memcpy(s_peers[i].addr, addr, 6);
            s_peers[i].idx_rssi = -1;
            s_peers[i].idx_temp = -1;
            s_peers[i].idx_hum = -1;
            s_peers[i].idx_batt = -1;
            s_peers[i].idx_motion = -1;
            return &s_peers[i];
        }
    }
    return NULL;
}

static void parse_bthome_v2(const uint8_t addr[6], int8_t rssi, const uint8_t *svc, uint8_t len)
{
    // svc[0..1] = 0xD2 0xFC (UUID 0xFCD2), svc[2] = BTHome device info byte
    if (len < 4 || svc[0] != 0xD2 || svc[1] != 0xFC) {
        return;
    }
    if ((svc[2] & 0xE0) != 0x40 || (svc[2] & 0x01) != 0) {
        return; // Only unencrypted BTHome v2
    }

    ble_peer_slot_t *peer = get_or_alloc_bthome_peer(addr);
    if (!peer) {
        return;
    }
    peer->last_rssi = rssi;
    peer->last_seen_us = esp_timer_get_time();

    char short_id[8];
    snprintf(short_id, sizeof(short_id), "%02x%02x", addr[1], addr[0]);
    if (peer->idx_rssi < 0) {
        char id[32], nm[44];
        snprintf(id, sizeof(id), "ble_%s_rssi", short_id);
        snprintf(nm, sizeof(nm), "BLE %02X%02X RSSI", addr[1], addr[0]);
        peer->idx_rssi = c5_ha_add_sensor(id, nm, "signal_strength", "dBm", 0, "mdi:bluetooth-audio");
    }
    c5_ha_set_sensor_float(peer->idx_rssi, (float)rssi);

    size_t pos = 3;
    while (pos < len) {
        uint8_t obj = svc[pos++];
        if (obj == 0x01 && pos + 1 <= len) { // Battery %
            uint8_t v = svc[pos++];
            if (peer->idx_batt < 0) {
                char id[32], nm[44];
                snprintf(id, sizeof(id), "ble_%s_batt", short_id);
                snprintf(nm, sizeof(nm), "BLE %02X%02X Battery", addr[1], addr[0]);
                peer->idx_batt = c5_ha_add_sensor(id, nm, "battery", "%", 0, "mdi:battery");
            }
            c5_ha_set_sensor_float(peer->idx_batt, (float)v);
        } else if (obj == 0x02 && pos + 2 <= len) { // Temp sint16 * 0.01
            int16_t raw = (int16_t)(svc[pos] | (svc[pos + 1] << 8));
            pos += 2;
            if (peer->idx_temp < 0) {
                char id[32], nm[44];
                snprintf(id, sizeof(id), "ble_%s_temp", short_id);
                snprintf(nm, sizeof(nm), "BLE %02X%02X Temperature", addr[1], addr[0]);
                peer->idx_temp = c5_ha_add_sensor(id, nm, "temperature", "°C", 1, "mdi:thermometer");
            }
            c5_ha_set_sensor_float(peer->idx_temp, (float)raw * 0.01f);
        } else if (obj == 0x45 && pos + 2 <= len) { // Temp sint16 * 0.1
            int16_t raw = (int16_t)(svc[pos] | (svc[pos + 1] << 8));
            pos += 2;
            if (peer->idx_temp < 0) {
                char id[32], nm[44];
                snprintf(id, sizeof(id), "ble_%s_temp", short_id);
                snprintf(nm, sizeof(nm), "BLE %02X%02X Temperature", addr[1], addr[0]);
                peer->idx_temp = c5_ha_add_sensor(id, nm, "temperature", "°C", 1, "mdi:thermometer");
            }
            c5_ha_set_sensor_float(peer->idx_temp, (float)raw * 0.1f);
        } else if (obj == 0x03 && pos + 2 <= len) { // Humidity uint16 * 0.01
            uint16_t raw = (uint16_t)(svc[pos] | (svc[pos + 1] << 8));
            pos += 2;
            if (peer->idx_hum < 0) {
                char id[32], nm[44];
                snprintf(id, sizeof(id), "ble_%s_hum", short_id);
                snprintf(nm, sizeof(nm), "BLE %02X%02X Humidity", addr[1], addr[0]);
                peer->idx_hum = c5_ha_add_sensor(id, nm, "humidity", "%", 1, "mdi:water-percent");
            }
            c5_ha_set_sensor_float(peer->idx_hum, (float)raw * 0.01f);
        } else if (obj == 0x2E && pos + 1 <= len) { // Humidity uint8
            uint8_t raw = svc[pos++];
            if (peer->idx_hum < 0) {
                char id[32], nm[44];
                snprintf(id, sizeof(id), "ble_%s_hum", short_id);
                snprintf(nm, sizeof(nm), "BLE %02X%02X Humidity", addr[1], addr[0]);
                peer->idx_hum = c5_ha_add_sensor(id, nm, "humidity", "%", 0, "mdi:water-percent");
            }
            c5_ha_set_sensor_float(peer->idx_hum, (float)raw);
        } else if ((obj == 0x21 || obj == 0x20 || obj == 0x11 || obj == 0x0F) && pos + 1 <= len) {
            uint8_t raw = svc[pos++];
            if (peer->idx_motion < 0) {
                char id[32], nm[44];
                snprintf(id, sizeof(id), "ble_%s_motion", short_id);
                snprintf(nm, sizeof(nm), "BLE %02X%02X Motion", addr[1], addr[0]);
                peer->idx_motion = c5_ha_add_sensor(id, nm, NULL, "", 0, "mdi:motion-sensor");
            }
            c5_ha_set_sensor_float(peer->idx_motion, (float)raw);
        } else {
            break;
        }
    }
}

static uint8_t s_strongest_mac[6];
static int8_t s_strongest_rssi = -127;

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC) {
        s_adv_total++;
        const int8_t rssi = event->disc.rssi;
        const uint8_t *addr = event->disc.addr.val;

        taskENTER_CRITICAL(&s_ble_lock);
        if (rssi > s_strongest_rssi) {
            s_strongest_rssi = rssi;
            memcpy(s_strongest_mac, addr, 6);
        }
        taskEXIT_CRITICAL(&s_ble_lock);

        const uint8_t *ad = event->disc.data;
        const uint8_t ad_len = event->disc.length_data;
        tracker_on_adv(addr, event->disc.addr.type, rssi, ad, ad_len);
        size_t pos = 0;
        while (pos + 2 <= ad_len) {
            uint8_t flen = ad[pos];
            if (flen == 0 || pos + 1 + flen > ad_len) break;
            uint8_t ftype = ad[pos + 1];
            if (ftype == 0x16 && flen >= 4) { // 16-bit Service Data
                parse_bthome_v2(addr, rssi, &ad[pos + 2], flen - 1);
            }
            pos += 1 + flen;
        }
    } else if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        start_ble_scan();
    }
    return 0;
}

static void start_ble_scan(void)
{
    // 50% duty cycle: 200 ms interval (320 * 0.625 ms), 100 ms window (160 * 0.625 ms)
    struct ble_gap_disc_params params = {
        .itvl = 320,
        .window = 160,
        .filter_policy = 0,
        .limited = 0,
        .passive = 0,
        .filter_duplicates = 0,
    };
    uint8_t own_addr_type = BLE_OWN_ADDR_PUBLIC;
    ble_hs_id_infer_auto(0, &own_addr_type);
    ble_gap_disc(own_addr_type, BLE_HS_FOREVER, &params, gap_event_cb, NULL);
}

static void nimble_on_sync(void)
{
    if (!c5_ha_is_wifi_connected()) {
        vTaskDelay(pdMS_TO_TICKS(4500));
    }
    ESP_LOGI(TAG, "NimBLE synced; starting 50%% duty-cycle BLE scan");
    start_ble_scan();
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static esp_err_t on_http_post(const char *uri, const char *body, char *resp, size_t cap, void *ctx)
{
    (void)uri;
    (void)ctx;
    return tracker_handle_post(body, resp, cap);
}

void app_main(void)
{
    const c5_ha_config_t cfg = {
        .role_slug = "ble",
        .friendly_name = "XIAO C5 5G BLE Proxy",
        .model = "XIAO ESP32-C5",
        .version = "1.1.0",
        .sta_5g_only = true,
        .on_http_post = on_http_post,
        .extra_html_panel = tracker_html_panel(),
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));
    ESP_ERROR_CHECK(tracker_init());

    s_idx_adv_rate     = c5_ha_add_sensor("ble_adv_rate", "BLE Adverts per Second", NULL, "adv/s", 1, "mdi:bluetooth-connect");
    s_idx_nearest_rssi = c5_ha_add_sensor("nearest_ble_rssi", "Nearest Beacon RSSI", "signal_strength", "dBm", 0, "mdi:map-marker-radius");
    s_idx_peer_count   = c5_ha_add_sensor("bthome_devices", "Discovered BTHome Sensors", NULL, "", 0, "mdi:devices");
    s_idx_nearest_mac  = c5_ha_add_text_sensor("nearest_ble_mac", "Nearest Beacon MAC", "mdi:cellphone-wireless");

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = nimble_on_sync;
    nimble_port_freertos_init(nimble_host_task);

    uint32_t prev_adv = 0;
    int64_t prev_us = esp_timer_get_time();

    for (uint32_t tick = 1;; ++tick) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (tick % 2 == 0) {
            tracker_publish();
        }
        if (tick % 5 != 0) {
            continue;
        }
        int64_t now_us = esp_timer_get_time();
        uint32_t cur_adv = s_adv_total;
        float dt = (float)(now_us - prev_us) / 1000000.0f;
        if (dt > 0.1f) {
            c5_ha_set_sensor_float(s_idx_adv_rate, (float)(cur_adv - prev_adv) / dt);
        }
        prev_adv = cur_adv;
        prev_us = now_us;

        uint8_t mac[6];
        int8_t best_rssi;
        taskENTER_CRITICAL(&s_ble_lock);
        memcpy(mac, s_strongest_mac, 6);
        best_rssi = s_strongest_rssi;
        s_strongest_rssi = -127;
        taskEXIT_CRITICAL(&s_ble_lock);

        if (best_rssi > -120) {
            char mac_str[20];
            snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                     mac[5], mac[4], mac[3], mac[2], mac[1], mac[0]);
            c5_ha_set_sensor_text(s_idx_nearest_mac, mac_str, NULL);
            c5_ha_set_sensor_float(s_idx_nearest_rssi, (float)best_rssi);
        }

        int active_peers = 0;
        for (int i = 0; i < MAX_TRACKED_BLE; ++i) {
            if (s_peers[i].used && (now_us - s_peers[i].last_seen_us) < 120000000LL) {
                active_peers++;
            }
        }
        c5_ha_set_sensor_float(s_idx_peer_count, (float)active_peers);
    }
}
