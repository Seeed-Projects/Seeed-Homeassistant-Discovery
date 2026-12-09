#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "driver/usb_serial_jtag.h"
#include "esp_coexist.h"
#include "esp_heap_caps.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_timer.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "openthread/dataset.h"
#include "openthread/ip6.h"
#include "openthread/link.h"
#include "openthread/thread.h"
#include "openthread/thread_ftd.h"

#define TAG "t7_thread_rep"
#define OFFLINE_OT_START_US (15LL * 1000000LL)

static int s_idx_role = -1;
static int s_idx_netname = -1;
static int s_idx_rloc = -1;
static int s_idx_ch = -1;

static SemaphoreHandle_t s_ot_init_mux = NULL;
static volatile bool s_ot_started = false;
static otInstance *s_ot = NULL;

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static const char *role_str(otDeviceRole role)
{
    switch (role) {
        case OT_DEVICE_ROLE_LEADER:   return "leader";
        case OT_DEVICE_ROLE_ROUTER:   return "router";
        case OT_DEVICE_ROLE_CHILD:    return "child";
        case OT_DEVICE_ROLE_DETACHED: return "detached";
        default:                      return "disabled";
    }
}

static otInstance *ensure_openthread_started(void)
{
    if (s_ot_started) {
        return s_ot;
    }
    xSemaphoreTake(s_ot_init_mux, portMAX_DELAY);
    if (!s_ot_started) {
        esp_openthread_config_t ot_cfg = {
            .netif_config = ESP_NETIF_DEFAULT_OPENTHREAD(),
            .platform_config = {
                .radio_config = {
                    .radio_mode = RADIO_MODE_NATIVE,
                },
                .host_config = {
                    .host_connection_mode = HOST_CONNECTION_MODE_NONE,
                },
                .port_config = {
                    .storage_partition_name = "nvs",
                    .netif_queue_size = 10,
                    .task_queue_size = 10,
                },
            },
        };
        ESP_ERROR_CHECK(esp_openthread_start(&ot_cfg));
        s_ot = esp_openthread_get_instance();
        esp_openthread_lock_acquire(portMAX_DELAY);
        esp_ieee802154_set_txpower(20);
        otThreadSetRouterEligible(s_ot, true);
        otOperationalDatasetTlvs saved;
        if (otDatasetGetActiveTlvs(s_ot, &saved) == OT_ERROR_NONE) {
            otIp6SetEnabled(s_ot, true);
            otThreadSetEnabled(s_ot, true);
            ESP_LOGI(TAG, "Loaded saved Thread Active Dataset (%u bytes); joining at +20 dBm", saved.mLength);
        } else {
            ESP_LOGI(TAG, "Waiting for HA one-click join or USB 'TLV:<hex>'");
        }
        esp_openthread_lock_release();
        esp_coex_wifi_i154_enable();
        s_ot_started = true;
    }
    xSemaphoreGive(s_ot_init_mux);
    return s_ot;
}

static bool parse_and_apply_tlv(const char *hex, const char **err_code)
{
    while (*hex && isspace((unsigned char)*hex)) ++hex;

    otOperationalDatasetTlvs tlvs = {0};
    size_t out = 0;
    int pending_hi = -1;
    for (const char *p = hex; *p; ++p) {
        if (isspace((unsigned char)*p)) {
            continue;
        }
        int nib = hex_nibble(*p);
        if (nib < 0) {
            if (err_code) *err_code = "TLV_INVALID_HEX\n";
            return false;
        }
        if (pending_hi < 0) {
            pending_hi = nib;
        } else {
            if (out >= sizeof(tlvs.mTlvs)) {
                if (err_code) *err_code = "TLV_INVALID_HEX\n";
                return false;
            }
            tlvs.mTlvs[out++] = (uint8_t)((pending_hi << 4) | nib);
            pending_hi = -1;
        }
    }
    if (pending_hi >= 0) {
        if (err_code) *err_code = "TLV_INVALID_HEX\n";
        return false;
    }
    if (out < 10) {
        if (err_code) *err_code = "TLV_TOO_SHORT\n";
        return false;
    }
    tlvs.mLength = (uint8_t)out;

    otInstance *ot = ensure_openthread_started();
    esp_openthread_lock_acquire(portMAX_DELAY);
    otThreadSetEnabled(ot, false);
    otError err = otDatasetSetActiveTlvs(ot, &tlvs);
    if (err == OT_ERROR_NONE) {
        otIp6SetEnabled(ot, true);
        otThreadSetEnabled(ot, true);
    }
    esp_openthread_lock_release();

    if (err != OT_ERROR_NONE) {
        if (err_code) *err_code = "TLV_SET_ERROR\n";
        return false;
    }
    return true;
}

static void on_usb_line(const char *line, void *ctx)
{
    (void)ctx;
    if (strncmp(line, "TLV:", 4) != 0) {
        return;
    }
    const char *err_code = "TLV_SET_ERROR\n";
    if (parse_and_apply_tlv(line + 4, &err_code)) {
        const char *ok = "TLV_APPLIED_OK\n";
        usb_serial_jtag_write_bytes(ok, strlen(ok), pdMS_TO_TICKS(100));
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(150));
        ESP_LOGI(TAG, "USB TLV applied; joining Thread mesh live");
    } else {
        usb_serial_jtag_write_bytes(err_code, strlen(err_code), pdMS_TO_TICKS(50));
    }
}

static void decode_form_value(const char *src, char *dst, size_t cap)
{
    size_t out = 0;
    for (size_t i = 0; src[i] && src[i] != '&' && out + 1 < cap; ++i) {
        if (src[i] == '+') {
            dst[out++] = ' ';
        } else if (src[i] == '%' &&
                   isxdigit((unsigned char)src[i + 1]) &&
                   isxdigit((unsigned char)src[i + 2])) {
            char hex[3] = {src[i + 1], src[i + 2], '\0'};
            dst[out++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            dst[out++] = src[i];
        }
    }
    dst[out] = '\0';
}

static esp_err_t on_http_post(const char *uri, const char *body, char *resp, size_t cap, void *ctx)
{
    (void)uri;
    (void)ctx;
    const char *p = strstr(body, "tlv=");
    char decoded[600];
    decode_form_value(p ? (p + 4) : body, decoded, sizeof(decoded));
    const char *err_code = "Invalid TLV";
    if (parse_and_apply_tlv(decoded, &err_code)) {
        snprintf(resp, cap, "Applied Active Thread Dataset TLV. Joining mesh...");
        return ESP_OK;
    }
    snprintf(resp, cap, "Invalid TLV hex string");
    return ESP_FAIL;
}

void app_main(void)
{
    esp_coex_wifi_i154_enable();
    s_ot_init_mux = xSemaphoreCreateMutex();
    configASSERT(s_ot_init_mux != NULL);

    const esp_vfs_eventfd_config_t evfd = {.max_fds = 4};
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&evfd));

    static const char kTlvForm[] =
        "<div class='card'><h2>Join Existing HA Thread Network (TLV)</h2>"
        "<form method='POST' action='/action'>"
        "<input name='tlv' placeholder='Paste Active Dataset TLV hex (0e080000...)' required>"
        "<button type='submit'>Apply Thread Dataset TLV</button></form></div>";

    const c5_ha_config_t cfg = {
        .role_slug = "thread-rep",
        .friendly_name = "XIAO C5 Thread Mesh Repeater",
        .model = "XIAO ESP32-C5",
        .version = "1.1.0",
        .sta_5g_only = true,
        .sta_modem_sleep = true,
        .skip_wifi = false,
        .on_usb_line = on_usb_line,
        .on_http_post = on_http_post,
        .extra_html_panel = kTlvForm,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));
    ESP_LOGI(TAG, "Started v%s (free internal heap: %u bytes)",
             cfg.version, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    s_idx_role    = c5_ha_add_text_sensor("thread_role", "Thread Role", "mdi:lan");
    s_idx_netname = c5_ha_add_text_sensor("thread_network", "Thread Network Name", "mdi:hubspot");
    s_idx_rloc    = c5_ha_add_text_sensor("thread_rloc16", "Thread RLOC16", "mdi:identifier");
    s_idx_ch      = c5_ha_add_sensor("thread_channel", "Thread Channel", NULL, "", 0, "mdi:radio-tower");

    const int64_t boot_us = esp_timer_get_time();
    otDeviceRole prev_role = (otDeviceRole)(-1);

    for (;;) {
        if (!s_ot_started &&
            (c5_ha_is_wifi_connected() || (esp_timer_get_time() - boot_us) >= OFFLINE_OT_START_US)) {
            ensure_openthread_started();
        }

        if (s_ot_started && s_ot) {
            otOperationalDatasetTlvs ds_check;
            esp_openthread_lock_acquire(portMAX_DELAY);
            bool has_ds = (otDatasetGetActiveTlvs(s_ot, &ds_check) == OT_ERROR_NONE);
            otDeviceRole role = otThreadGetDeviceRole(s_ot);
            uint8_t ch = otLinkGetChannel(s_ot);
            uint16_t rloc = otThreadGetRloc16(s_ot);
            const char *nn = otThreadGetNetworkName(s_ot);
            char nn_s[24];
            snprintf(nn_s, sizeof(nn_s), "%s", (has_ds && nn && nn[0]) ? nn : "Unconfigured");
            esp_openthread_lock_release();

            if (role != prev_role) {
                prev_role = role;
                ESP_LOGI(TAG, "Thread role -> %s (CH %u, RLOC16 0x%04X)", role_str(role), ch, rloc);
            }

            char rloc_s[12];
            snprintf(rloc_s, sizeof(rloc_s), "0x%04X", rloc);
            c5_ha_set_sensor_text(s_idx_role, has_ds ? role_str(role) : "unconfigured", NULL);
            c5_ha_set_sensor_text(s_idx_netname, nn_s, NULL);
            c5_ha_set_sensor_text(s_idx_rloc, rloc_s, NULL);
            c5_ha_set_sensor_float(s_idx_ch, (float)ch);

            bool attached = (role == OT_DEVICE_ROLE_CHILD ||
                             role == OT_DEVICE_ROLE_ROUTER ||
                             role == OT_DEVICE_ROLE_LEADER);
            c5_ha_set_led_override(attached ? 1 : 2);
        } else {
            c5_ha_set_sensor_text(s_idx_role, "waiting_wifi", NULL);
            c5_ha_set_sensor_text(s_idx_netname, "Unconfigured", NULL);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
