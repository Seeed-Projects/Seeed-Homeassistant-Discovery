#include "tracker.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "aes/esp_aes.h"
#include "c5_ha_idf.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"

#define TAG "t3_tracker"

#define NVS_NS            "t3_track"
#define NVS_KEY           "cfg"
#define ABSENT_AFTER_US   (15 * 1000000LL)
#define ABSENT_RSSI       (-100)
#define ID_STR_LEN        48

typedef enum {
    TGT_MAC = 0,
    TGT_UUID,
    TGT_IRK,
} target_kind_t;

typedef struct {
    target_kind_t kind;
    char label[TRACKER_LABEL_LEN];
    char id_str[ID_STR_LEN];       // canonical "mac:<hex>", "uuid:<hex>" or "irk:<hex>"
    uint8_t mac[6];                // MSB first, as printed
    uint8_t uuid[16];
    esp_aes_context aes[2];        // IRK as printed and byte-reversed; tools disagree on order
    uint8_t cached_rpa[6];
    bool cached_rpa_valid;
    int entity_idx;
    // Guarded by s_lock; written from the NimBLE host task, read by tracker_publish().
    int32_t ema_x16;
    int64_t last_seen_us;
    uint8_t last_addr_le[6];
} target_t;

static target_t s_targets[TRACKER_MAX_TARGETS];
static int s_target_count = 0;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_panel[2600];
static esp_timer_handle_t s_restart_timer = NULL;

static const char *kind_name(target_kind_t k)
{
    switch (k) {
        case TGT_UUID: return "uuid";
        case TGT_IRK:  return "irk";
        default:       return "mac";
    }
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        int hi = hex_nibble(hex[2 * i]);
        int lo = hex_nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

// Accepts "AA:BB:CC:DD:EE:FF", iBeacon UUID "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx",
// 32-hex IRK, or any of them with an explicit "mac:", "uuid:" or "irk:" prefix.
static bool parse_target_id(const char *in, target_t *t)
{
    char buf[64];
    size_t n = 0;
    for (const char *p = in; *p && n < sizeof(buf) - 1; ++p) {
        if (!isspace((unsigned char)*p)) buf[n++] = (char)tolower((unsigned char)*p);
    }
    buf[n] = '\0';

    int forced = -1;
    const char *body = buf;
    if (strncmp(buf, "mac:", 4) == 0)       { forced = TGT_MAC;  body = buf + 4; }
    else if (strncmp(buf, "uuid:", 5) == 0) { forced = TGT_UUID; body = buf + 5; }
    else if (strncmp(buf, "irk:", 4) == 0)  { forced = TGT_IRK;  body = buf + 4; }

    char hex[40];
    size_t hn = 0;
    bool has_dash = false;
    for (const char *p = body; *p; ++p) {
        if (*p == ':' || *p == '-') {
            has_dash |= (*p == '-');
            continue;
        }
        if (hex_nibble(*p) < 0 || hn >= sizeof(hex) - 1) return false;
        hex[hn++] = *p;
    }
    hex[hn] = '\0';

    target_kind_t kind;
    if (forced >= 0) {
        kind = (target_kind_t)forced;
    } else if (hn == 12) {
        kind = TGT_MAC;
    } else if (hn == 32) {
        kind = has_dash ? TGT_UUID : TGT_IRK;
    } else {
        return false;
    }

    if ((kind == TGT_MAC && hn != 12) || (kind != TGT_MAC && hn != 32)) return false;

    t->kind = kind;
    snprintf(t->id_str, sizeof(t->id_str), "%s:%s", kind_name(kind), hex);
    if (kind == TGT_MAC) return hex_to_bytes(hex, t->mac, 6);
    if (kind == TGT_UUID) return hex_to_bytes(hex, t->uuid, 16);

    uint8_t irk[16], rev[16];
    if (!hex_to_bytes(hex, irk, 16)) return false;
    for (int i = 0; i < 16; ++i) rev[i] = irk[15 - i];
    esp_aes_init(&t->aes[0]);
    esp_aes_init(&t->aes[1]);
    return esp_aes_setkey(&t->aes[0], irk, 128) == 0 && esp_aes_setkey(&t->aes[1], rev, 128) == 0;
}

static void sanitize_label(const char *in, int row, char *out)
{
    size_t n = 0;
    for (const char *p = in; *p && n < TRACKER_LABEL_LEN - 1; ++p) {
        char c = (char)tolower((unsigned char)*p);
        out[n++] = (isalnum((unsigned char)c)) ? c : '_';
    }
    out[n] = '\0';
    if (n == 0) {
        memcpy(out, "target", 6);
        out[6] = (char)('1' + (row % TRACKER_MAX_TARGETS));
        out[7] = '\0';
    }
}

// BLE Core Spec Vol 3 Part H 2.2.2: ah(k, r) = e(k, 0^104 || prand) mod 2^24.
static bool rpa_matches(esp_aes_context *ctx, const uint8_t addr_le[6])
{
    uint8_t pt[16] = {0}, out[16];
    pt[13] = addr_le[5];
    pt[14] = addr_le[4];
    pt[15] = addr_le[3];
    if (esp_aes_crypt_ecb(ctx, ESP_AES_ENCRYPT, pt, out) != 0) return false;
    return out[15] == addr_le[0] && out[14] == addr_le[1] && out[13] == addr_le[2];
}

static const uint8_t *find_ibeacon_uuid(const uint8_t *ad, uint8_t ad_len)
{
    size_t pos = 0;
    while (pos + 2 <= ad_len) {
        uint8_t flen = ad[pos];
        if (flen == 0 || pos + 1 + flen > ad_len) break;
        const uint8_t *d = &ad[pos + 2];
        // 0xFF manufacturer data: Apple 0x004C, iBeacon type 0x02, length 0x15
        if (ad[pos + 1] == 0xFF && flen >= 26 && d[0] == 0x4C && d[1] == 0x00 && d[2] == 0x02 && d[3] == 0x15) {
            return &d[4];
        }
        pos += 1 + flen;
    }
    return NULL;
}

void tracker_on_adv(const uint8_t addr_le[6], uint8_t addr_type, int8_t rssi,
                    const uint8_t *ad, uint8_t ad_len)
{
    if (s_target_count == 0) return;

    const uint8_t *uuid = NULL;
    bool uuid_scanned = false;
    const bool is_rpa = (addr_type == 1) && ((addr_le[5] & 0xC0) == 0x40);

    for (int i = 0; i < s_target_count; ++i) {
        target_t *t = &s_targets[i];
        bool hit = false;
        switch (t->kind) {
            case TGT_MAC:
                hit = true;
                for (int b = 0; b < 6; ++b) {
                    if (addr_le[5 - b] != t->mac[b]) { hit = false; break; }
                }
                break;
            case TGT_UUID:
                if (!uuid_scanned) {
                    uuid = find_ibeacon_uuid(ad, ad_len);
                    uuid_scanned = true;
                }
                hit = uuid && memcmp(uuid, t->uuid, 16) == 0;
                break;
            case TGT_IRK:
                if (!is_rpa) break;
                if (t->cached_rpa_valid && memcmp(t->cached_rpa, addr_le, 6) == 0) {
                    hit = true;
                } else if (rpa_matches(&t->aes[0], addr_le) || rpa_matches(&t->aes[1], addr_le)) {
                    memcpy(t->cached_rpa, addr_le, 6);
                    t->cached_rpa_valid = true;
                    hit = true;
                }
                break;
        }
        if (!hit) continue;

        const int64_t now = esp_timer_get_time();
        taskENTER_CRITICAL(&s_lock);
        if (now - t->last_seen_us > ABSENT_AFTER_US) {
            t->ema_x16 = rssi * 16;
        } else {
            t->ema_x16 += ((int32_t)rssi * 16 - t->ema_x16) * 3 / 10;
        }
        t->last_seen_us = now;
        memcpy(t->last_addr_le, addr_le, 6);
        taskEXIT_CRITICAL(&s_lock);
    }
}

void tracker_publish(void)
{
    const int64_t now = esp_timer_get_time();
    for (int i = 0; i < s_target_count; ++i) {
        target_t *t = &s_targets[i];
        int32_t ema;
        int64_t seen;
        uint8_t a[6];
        taskENTER_CRITICAL(&s_lock);
        ema = t->ema_x16;
        seen = t->last_seen_us;
        memcpy(a, t->last_addr_le, 6);
        taskEXIT_CRITICAL(&s_lock);

        const bool present = seen > 0 && (now - seen) <= ABSENT_AFTER_US;
        char attrs[160];
        if (seen > 0) {
            snprintf(attrs, sizeof(attrs),
                     "{\"present\":%s,\"last_seen_s\":%d,\"match\":\"%s\",\"address\":\"%02X:%02X:%02X:%02X:%02X:%02X\"}",
                     present ? "true" : "false", (int)((now - seen) / 1000000LL), kind_name(t->kind),
                     a[5], a[4], a[3], a[2], a[1], a[0]);
        } else {
            snprintf(attrs, sizeof(attrs), "{\"present\":false,\"match\":\"%s\"}", kind_name(t->kind));
        }
        c5_ha_set_sensor_float_attrs(t->entity_idx, present ? (float)ema / 16.0f : (float)ABSENT_RSSI, attrs);
    }
}

static void build_panel(void)
{
    int n = snprintf(s_panel, sizeof(s_panel),
        "<div class='card'><h2>Tracked Devices (Room Presence)</h2>"
        "<p style='color:#94a3b8;font-size:13px'>Each tracked device reports its own RSSI at this node as "
        "<b>Tracked &lt;label&gt; RSSI</b> (-100 dBm when absent). Accepted IDs: fixed MAC "
        "(<code>AA:BB:CC:DD:EE:FF</code>), iBeacon UUID from the HA Companion App BLE Transmitter "
        "(<code>xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx</code>), or a 32-hex IRK for iPhone / Apple Watch. "
        "Use the same labels on every room node. Saving restarts the node.</p>"
        "<form method='POST' action='/action'>");
    for (int i = 0; i < TRACKER_MAX_TARGETS && n > 0 && n < (int)sizeof(s_panel); ++i) {
        const bool used = i < s_target_count;
        n += snprintf(s_panel + n, sizeof(s_panel) - n,
            "<div style='display:flex;gap:8px'>"
            "<input name='l%d' placeholder='label (e.g. xiaodu_phone)' value='%s' style='flex:1'>"
            "<input name='i%d' placeholder='MAC / iBeacon UUID / IRK' value='%s' style='flex:2'></div>",
            i, used ? s_targets[i].label : "", i, used ? s_targets[i].id_str : "");
    }
    if (n > 0 && n < (int)sizeof(s_panel)) {
        snprintf(s_panel + n, sizeof(s_panel) - n,
                 "<button type='submit'>Save Tracked Devices</button></form></div>");
    }
}

static void load_targets(void)
{
    char cfg[400] = {0};
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(cfg);
        if (nvs_get_str(h, NVS_KEY, cfg, &len) != ESP_OK) cfg[0] = '\0';
        nvs_close(h);
    }

    // Stored as "label=id\n" lines that were validated before saving.
    char *save = NULL;
    for (char *line = strtok_r(cfg, "\n", &save); line && s_target_count < TRACKER_MAX_TARGETS;
         line = strtok_r(NULL, "\n", &save)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        target_t *t = &s_targets[s_target_count];
        memset(t, 0, sizeof(*t));
        sanitize_label(line, s_target_count, t->label);
        if (parse_target_id(eq + 1, t)) {
            s_target_count++;
        } else {
            ESP_LOGW(TAG, "Skipping invalid stored target '%s'", line);
        }
    }
}

esp_err_t tracker_init(void)
{
    load_targets();
    for (int i = 0; i < s_target_count; ++i) {
        target_t *t = &s_targets[i];
        char id[40], name[48];
        snprintf(id, sizeof(id), "track_%s_rssi", t->label);
        snprintf(name, sizeof(name), "Tracked %s RSSI", t->label);
        t->entity_idx = c5_ha_add_sensor(id, name, "signal_strength", "dBm", 0, "mdi:account-search");
        ESP_LOGI(TAG, "Tracking '%s' via %s", t->label, t->id_str);
    }
    build_panel();
    return ESP_OK;
}

const char *tracker_html_panel(void)
{
    return s_panel;
}

static void url_decode(const char *src, size_t len, char *dst, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < len && o < cap - 1; ++i) {
        if (src[i] == '+') {
            dst[o++] = ' ';
        } else if (src[i] == '%' && i + 2 < len && hex_nibble(src[i + 1]) >= 0 && hex_nibble(src[i + 2]) >= 0) {
            dst[o++] = (char)((hex_nibble(src[i + 1]) << 4) | hex_nibble(src[i + 2]));
            i += 2;
        } else {
            dst[o++] = src[i];
        }
    }
    dst[o] = '\0';
}

static bool form_field(const char *body, const char *key, char *out, size_t cap)
{
    const size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *v = p + klen + 1;
            const char *end = strchr(v, '&');
            url_decode(v, end ? (size_t)(end - v) : strlen(v), out, cap);
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    out[0] = '\0';
    return false;
}

static void restart_cb(void *arg)
{
    (void)arg;
    esp_restart();
}

esp_err_t tracker_handle_post(const char *body, char *resp, size_t resp_cap)
{
    char cfg[400] = {0};
    size_t used = 0;
    int saved = 0;
    for (int i = 0; i < TRACKER_MAX_TARGETS; ++i) {
        char key[8], raw_label[40], raw_id[64];
        snprintf(key, sizeof(key), "l%d", i);
        form_field(body, key, raw_label, sizeof(raw_label));
        snprintf(key, sizeof(key), "i%d", i);
        form_field(body, key, raw_id, sizeof(raw_id));
        if (raw_id[0] == '\0') continue;

        target_t probe = {0};
        if (!parse_target_id(raw_id, &probe)) {
            snprintf(resp, resp_cap, "Row %d: unrecognized ID '%.40s'. Use a MAC, iBeacon UUID or 32-hex IRK.",
                     i + 1, raw_id);
            return ESP_FAIL;
        }
        if (probe.kind == TGT_IRK) {
            esp_aes_free(&probe.aes[0]);
            esp_aes_free(&probe.aes[1]);
        }
        char label[TRACKER_LABEL_LEN];
        sanitize_label(raw_label, i, label);
        int w = snprintf(cfg + used, sizeof(cfg) - used, "%s=%s\n", label, probe.id_str);
        if (w < 0 || (size_t)w >= sizeof(cfg) - used) break;
        used += (size_t)w;
        saved++;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, NVS_KEY, cfg);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        snprintf(resp, resp_cap, "Failed to save: %s", esp_err_to_name(err));
        return err;
    }

    snprintf(resp, resp_cap, "Saved %d tracked device(s). Restarting node...", saved);
    if (!s_restart_timer) {
        const esp_timer_create_args_t args = {.callback = restart_cb, .name = "t3_restart"};
        esp_timer_create(&args, &s_restart_timer);
    }
    if (s_restart_timer) esp_timer_start_once(s_restart_timer, 800 * 1000);
    return ESP_OK;
}
