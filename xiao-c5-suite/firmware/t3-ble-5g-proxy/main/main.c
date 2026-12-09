// XIAO ESP32-C5 T3: 5 GHz Home Assistant Bluetooth Proxy
// Streams raw BLE advertisements (active scan: ADV + SCAN_RSP) over 5 GHz Wi-Fi
// WebSocket into Home Assistant's native Bluetooth stack via Seeed HA Discovery,
// while exposing universal proximity/health telemetry and optional room tracking.

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "c5_ha_idf.h"
#include "tracker.h"

#define TAG "t3_ble"

#define FWD_QUEUE_CAP       24
#define DEDUP_CACHE_CAP     32
#define SEEN_DEV_CAP        64
#define SEEN_EXPIRE_US      (60 * 1000000LL)
#define FWD_MIN_REFRESH_US  (1000 * 1000LL)
#define FWD_RSSI_REFRESH_US (250 * 1000LL)
#define FWD_BATCH_MAX       12

typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t rssi;
    uint8_t len;
    uint8_t data[31];
} fwd_item_t;

typedef struct {
    bool used;
    uint8_t addr[6];
    uint32_t hash;
    int8_t rssi;
    int64_t last_fwd_us;
} dedup_slot_t;

typedef struct {
    bool used;
    uint8_t addr[6];
    int8_t rssi;
    int64_t last_seen_us;
    char name[20];
} seen_dev_t;

static portMUX_TYPE s_ble_lock = portMUX_INITIALIZER_UNLOCKED;

static fwd_item_t s_fwd_q[FWD_QUEUE_CAP];
static uint8_t s_fwd_head = 0;
static uint8_t s_fwd_tail = 0;
static uint8_t s_fwd_count = 0;

static dedup_slot_t s_dedup[DEDUP_CACHE_CAP];
static seen_dev_t s_seen[SEEN_DEV_CAP];

static uint32_t s_adv_total = 0;
static uint32_t s_fwd_total = 0;

static uint8_t s_strongest_mac[6];
static int8_t s_strongest_rssi = -127;
static char s_strongest_name[20];

static int s_idx_proxy_status = -1;
static int s_idx_nearby_count = -1;
static int s_idx_adv_rate = -1;
static int s_idx_fwd_rate = -1;
static int s_idx_nearest_dev = -1;
static int s_idx_nearest_rssi = -1;

static char s_batch_json[2048];

static void start_ble_scan(void);

static uint32_t fnv1a_32(const uint8_t *data, uint8_t len)
{
    uint32_t h = 2166136261u;
    for (uint8_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static void extract_local_name(const uint8_t *ad, uint8_t ad_len, char *out, size_t cap)
{
    out[0] = '\0';
    size_t pos = 0;
    while (pos + 2 <= ad_len) {
        uint8_t flen = ad[pos];
        if (flen == 0 || pos + 1 + flen > ad_len) break;
        uint8_t ftype = ad[pos + 1];
        if ((ftype == 0x09 || ftype == 0x08) && flen > 1) {
            size_t n = (size_t)(flen - 1);
            if (n >= cap) n = cap - 1;
            size_t o = 0;
            for (size_t i = 0; i < n; ++i) {
                uint8_t c = ad[pos + 2 + i];
                if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\') {
                    out[o++] = (char)c;
                }
            }
            out[o] = '\0';
            if (ftype == 0x09) return;
        }
        pos += 1 + flen;
    }
}

static const char *detect_generic_proto_tag(const uint8_t *ad, uint8_t ad_len)
{
    size_t pos = 0;
    while (pos + 2 <= ad_len) {
        uint8_t flen = ad[pos];
        if (flen == 0 || pos + 1 + flen > ad_len) break;
        uint8_t ftype = ad[pos + 1];
        if (ftype == 0x16 && flen >= 3) {
            uint16_t uuid16 = (uint16_t)ad[pos + 2] | ((uint16_t)ad[pos + 3] << 8);
            if (uuid16 == 0xFCD2 || uuid16 == 0x181C || uuid16 == 0x181A ||
                uuid16 == 0xFE95 || uuid16 == 0xFDCD) {
                return "Sensor";
            }
        }
        pos += 1 + flen;
    }
    return NULL;
}

static void record_seen_device_locked(const uint8_t addr[6], int8_t rssi, const char *name, int64_t now_us)
{
    int slot = -1;
    int oldest_idx = 0;
    int64_t oldest_us = INT64_MAX;

    for (int i = 0; i < SEEN_DEV_CAP; ++i) {
        if (s_seen[i].used) {
            if (memcmp(s_seen[i].addr, addr, 6) == 0) {
                slot = i;
                break;
            }
            if (s_seen[i].last_seen_us < oldest_us) {
                oldest_us = s_seen[i].last_seen_us;
                oldest_idx = i;
            }
        } else if (slot < 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        slot = oldest_idx;
        memset(&s_seen[slot], 0, sizeof(s_seen[slot]));
    }

    seen_dev_t *d = &s_seen[slot];
    if (!d->used) {
        memset(d, 0, sizeof(*d));
        d->used = true;
        memcpy(d->addr, addr, 6);
    }
    d->rssi = rssi;
    d->last_seen_us = now_us;
    if (name && name[0]) {
        snprintf(d->name, sizeof(d->name), "%s", name);
    }
    if (rssi > s_strongest_rssi) {
        s_strongest_rssi = rssi;
        memcpy(s_strongest_mac, addr, 6);
        snprintf(s_strongest_name, sizeof(s_strongest_name), "%s", d->name);
    }
}

static bool should_forward_locked(const uint8_t addr[6], int8_t rssi, uint32_t hash, int64_t now_us)
{
    int slot = -1;
    int oldest_idx = 0;
    int64_t oldest_us = INT64_MAX;

    for (int i = 0; i < DEDUP_CACHE_CAP; ++i) {
        if (s_dedup[i].used) {
            if (memcmp(s_dedup[i].addr, addr, 6) == 0) {
                slot = i;
                break;
            }
            if (s_dedup[i].last_fwd_us < oldest_us) {
                oldest_us = s_dedup[i].last_fwd_us;
                oldest_idx = i;
            }
        } else if (slot < 0) {
            slot = i;
        }
    }

    if (slot < 0) {
        slot = oldest_idx;
        s_dedup[slot].used = false;
    }

    dedup_slot_t *c = &s_dedup[slot];
    if (c->used) {
        int64_t dt = now_us - c->last_fwd_us;
        int dr = (int)rssi - (int)c->rssi;
        if (dr < 0) dr = -dr;
        if (c->hash == hash && dt < FWD_MIN_REFRESH_US && !(dr >= 4 && dt >= FWD_RSSI_REFRESH_US)) {
            return false;
        }
    }

    c->used = true;
    memcpy(c->addr, addr, 6);
    c->hash = hash;
    c->rssi = rssi;
    c->last_fwd_us = now_us;
    return true;
}

static void enqueue_fwd_locked(const uint8_t addr[6], uint8_t addr_type, int8_t rssi,
                               const uint8_t *ad, uint8_t ad_len)
{
    if (s_fwd_count >= FWD_QUEUE_CAP) {
        // Drop oldest packet so HA always gets the freshest advertisement.
        s_fwd_head = (uint8_t)((s_fwd_head + 1) % FWD_QUEUE_CAP);
        s_fwd_count--;
    }
    fwd_item_t *it = &s_fwd_q[s_fwd_tail];
    memcpy(it->addr, addr, 6);
    it->addr_type = addr_type;
    it->rssi = rssi;
    it->len = ad_len;
    memcpy(it->data, ad, ad_len);
    s_fwd_tail = (uint8_t)((s_fwd_tail + 1) % FWD_QUEUE_CAP);
    s_fwd_count++;
}

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC) {
        s_adv_total++;
        const int8_t rssi = event->disc.rssi;
        const uint8_t *addr = event->disc.addr.val;
        const uint8_t addr_type = event->disc.addr.type;
        const uint8_t *ad = event->disc.data;
        const uint8_t ad_len = event->disc.length_data;
        const int64_t now_us = esp_timer_get_time();

        char name[20];
        extract_local_name(ad, ad_len, name, sizeof(name));

        const bool ws_ready = c5_ha_is_ws_connected();
        const bool can_fwd = ws_ready && ad_len > 0 && ad_len <= 31;
        const uint32_t hash = can_fwd ? fnv1a_32(ad, ad_len) : 0;

        taskENTER_CRITICAL(&s_ble_lock);
        record_seen_device_locked(addr, rssi, name, now_us);
        if (can_fwd && should_forward_locked(addr, rssi, hash, now_us)) {
            enqueue_fwd_locked(addr, addr_type, rssi, ad, ad_len);
        }
        taskEXIT_CRITICAL(&s_ble_lock);

        const char *proto_tag = detect_generic_proto_tag(ad, ad_len);
        tracker_on_adv(addr, addr_type, rssi, ad, ad_len, proto_tag);
    } else if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        start_ble_scan();
    }
    return 0;
}

static void flush_ble_forward_batch(void)
{
    if (!c5_ha_is_ws_connected()) {
        taskENTER_CRITICAL(&s_ble_lock);
        s_fwd_head = 0;
        s_fwd_tail = 0;
        s_fwd_count = 0;
        taskEXIT_CRITICAL(&s_ble_lock);
        return;
    }

    fwd_item_t batch[FWD_BATCH_MAX];
    int n = 0;
    taskENTER_CRITICAL(&s_ble_lock);
    while (s_fwd_count > 0 && n < FWD_BATCH_MAX) {
        batch[n++] = s_fwd_q[s_fwd_head];
        s_fwd_head = (uint8_t)((s_fwd_head + 1) % FWD_QUEUE_CAP);
        s_fwd_count--;
    }
    taskEXIT_CRITICAL(&s_ble_lock);
    if (n == 0) {
        return;
    }

    size_t pos = 0;
    pos += (size_t)snprintf(s_batch_json + pos, sizeof(s_batch_json) - pos, "{\"type\":\"ble_adv\",\"advs\":[");
    static const char k_hex[] = "0123456789abcdef";

    for (int i = 0; i < n && pos + 110 < sizeof(s_batch_json); ++i) {
        const fwd_item_t *it = &batch[i];
        char hex[64];
        for (uint8_t b = 0; b < it->len; ++b) {
            hex[2 * b] = k_hex[it->data[b] >> 4];
            hex[2 * b + 1] = k_hex[it->data[b] & 0x0F];
        }
        hex[2 * it->len] = '\0';

        pos += (size_t)snprintf(
            s_batch_json + pos, sizeof(s_batch_json) - pos,
            "%s[\"%02X:%02X:%02X:%02X:%02X:%02X\",%d,%u,\"%s\"]",
            i > 0 ? "," : "",
            it->addr[5], it->addr[4], it->addr[3], it->addr[2], it->addr[1], it->addr[0],
            (int)it->rssi, (unsigned)it->addr_type, hex);
    }
    snprintf(s_batch_json + pos, sizeof(s_batch_json) - pos, "]}");

    if (c5_ha_send_raw_json(s_batch_json)) {
        s_fwd_total += (uint32_t)n;
    }
}

static int cmp_seen_desc(const void *a, const void *b)
{
    const seen_dev_t *pa = (const seen_dev_t *)a;
    const seen_dev_t *pb = (const seen_dev_t *)b;
    int sa = (int)pa->rssi + (pa->name[0] ? 15 : 0);
    int sb = (int)pb->rssi + (pb->name[0] ? 15 : 0);
    return sb - sa;
}

static void publish_summary_metrics(float dt, uint32_t adv_delta, uint32_t fwd_delta)
{
    const int64_t now_us = esp_timer_get_time();
    const bool ws_ok = c5_ha_is_ws_connected();
    const uint8_t ch = c5_ha_get_wifi_channel();
    const char *proxy_state = !ws_ok ? "Standby" : (ch >= 36 ? "Active (5 GHz)" : "Active (2.4 GHz)");
    c5_ha_set_sensor_text(s_idx_proxy_status, proxy_state, NULL);

    if (dt > 0.1f) {
        c5_ha_set_sensor_float(s_idx_adv_rate, (float)adv_delta / dt);
        c5_ha_set_sensor_float(s_idx_fwd_rate, (float)fwd_delta / dt);
    }

    uint8_t best_mac[6];
    int8_t best_rssi;
    char best_name[20];
    seen_dev_t active_snap[SEEN_DEV_CAP];
    int active_count = 0;

    taskENTER_CRITICAL(&s_ble_lock);
    memcpy(best_mac, s_strongest_mac, 6);
    best_rssi = s_strongest_rssi;
    snprintf(best_name, sizeof(best_name), "%s", s_strongest_name);
    s_strongest_rssi = -127;
    s_strongest_name[0] = '\0';

    for (int i = 0; i < SEEN_DEV_CAP; ++i) {
        if (s_seen[i].used && (now_us - s_seen[i].last_seen_us) <= SEEN_EXPIRE_US) {
            active_snap[active_count++] = s_seen[i];
        }
    }
    taskEXIT_CRITICAL(&s_ble_lock);

    if (active_count > 1) {
        qsort(active_snap, (size_t)active_count, sizeof(seen_dev_t), cmp_seen_desc);
    }

    char attrs[188];
    size_t ap = (size_t)snprintf(attrs, sizeof(attrs), "{\"top_devices\":[");
    int listed = active_count > 5 ? 5 : active_count;
    for (int i = 0; i < listed; ++i) {
        const seen_dev_t *d = &active_snap[i];
        char item[36];
        if (d->name[0]) {
            snprintf(item, sizeof(item), "%s\"%.16s (%d dBm)\"",
                     i > 0 ? "," : "", d->name, (int)d->rssi);
        } else {
            snprintf(item, sizeof(item), "%s\"%02X:%02X:%02X:%02X:%02X:%02X (%d)\"",
                     i > 0 ? "," : "",
                     d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0],
                     (int)d->rssi);
        }
        size_t ilen = strlen(item);
        if (ap + ilen + 3 >= sizeof(attrs)) {
            break;
        }
        memcpy(attrs + ap, item, ilen);
        ap += ilen;
    }
    snprintf(attrs + ap, sizeof(attrs) - ap, "]}");
    c5_ha_set_sensor_float_attrs(s_idx_nearby_count, (float)active_count, attrs);

    if (best_rssi > -120) {
        char dev_str[36];
        if (best_name[0]) {
            snprintf(dev_str, sizeof(dev_str), "%s (%02X:%02X)", best_name, best_mac[1], best_mac[0]);
        } else {
            snprintf(dev_str, sizeof(dev_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                     best_mac[5], best_mac[4], best_mac[3], best_mac[2], best_mac[1], best_mac[0]);
        }
        c5_ha_set_sensor_text(s_idx_nearest_dev, dev_str, NULL);
        c5_ha_set_sensor_float(s_idx_nearest_rssi, (float)best_rssi);
    }
}

static void start_ble_scan(void)
{
    // Active scan at 50% duty cycle (100 ms interval, 50 ms window) so HA receives
    // both primary advertisements and SCAN_RSP device names without starving Wi-Fi.
    struct ble_gap_disc_params params = {
        .itvl = 160,
        .window = 80,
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
    ESP_LOGI(TAG, "NimBLE synced; starting active BLE proxy scan");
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
        .version = "2.1.0",
        .sta_5g_only = true,
        .ble_proxy = true,
        .on_http_post = on_http_post,
        .extra_html_panel = tracker_html_panel(),
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));
    ESP_ERROR_CHECK(tracker_init());

    s_idx_proxy_status = c5_ha_add_text_sensor("ble_proxy_status", "HA Bluetooth Proxy", "mdi:bluetooth-transfer");
    s_idx_nearby_count = c5_ha_add_sensor("nearby_ble_devices", "Nearby BLE Devices", NULL, "", 0, "mdi:devices");
    s_idx_adv_rate     = c5_ha_add_sensor("ble_adv_rate", "BLE Adverts per Second", NULL, "adv/s", 1, "mdi:bluetooth-connect");
    s_idx_fwd_rate     = c5_ha_add_sensor("ble_fwd_rate", "BLE Forwarded Rate", NULL, "adv/s", 1, "mdi:upload-network");
    s_idx_nearest_dev  = c5_ha_add_text_sensor("nearest_ble_device", "Nearest BLE Device", "mdi:radar");
    s_idx_nearest_rssi = c5_ha_add_sensor("nearest_ble_rssi", "Nearest BLE RSSI", "signal_strength", "dBm", 0, "mdi:map-marker-radius");

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = nimble_on_sync;
    nimble_port_freertos_init(nimble_host_task);

    uint32_t prev_adv = 0;
    uint32_t prev_fwd = 0;
    int64_t prev_us = esp_timer_get_time();

    for (uint32_t tick = 1;; ++tick) {
        vTaskDelay(pdMS_TO_TICKS(250));
        flush_ble_forward_batch();

        if (tick % 8 == 0) {
            tracker_publish();
        }
        if (tick % 20 == 0) {
            int64_t now_us = esp_timer_get_time();
            uint32_t cur_adv = s_adv_total;
            uint32_t cur_fwd = s_fwd_total;
            float dt = (float)(now_us - prev_us) / 1000000.0f;
            publish_summary_metrics(dt, cur_adv - prev_adv, cur_fwd - prev_fwd);
            prev_adv = cur_adv;
            prev_fwd = cur_fwd;
            prev_us = now_us;
        }
    }
}
