#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "esp_coexist.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_border_router.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "openthread/dataset.h"
#include "openthread/dataset_ftd.h"
#include "openthread/ip6.h"
#include "openthread/thread.h"

#define TAG "t4_otbr_5g"

static int s_idx_role = -1;
static int s_idx_ch = -1;
static int s_idx_rloc = -1;
static int s_idx_netname = -1;

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool apply_thread_tlv_hex(const char *hex)
{
    while (*hex && isspace((unsigned char)*hex)) ++hex;
    otOperationalDatasetTlvs tlvs = {0};
    size_t out = 0;
    for (size_t i = 0; hex[i] && hex[i + 1]; ) {
        if (isspace((unsigned char)hex[i])) { ++i; continue; }
        int hi = hex_nibble(hex[i]);
        int lo = hex_nibble(hex[i + 1]);
        if (hi < 0 || lo < 0 || out >= sizeof(tlvs.mTlvs)) {
            return false;
        }
        tlvs.mTlvs[out++] = (uint8_t)((hi << 4) | lo);
        i += 2;
    }
    if (out < 10) {
        return false;
    }
    tlvs.mLength = (uint8_t)out;

    otInstance *ot = esp_openthread_get_instance();
    if (!ot) {
        return false;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otThreadSetEnabled(ot, false);
    otError err = otDatasetSetActiveTlvs(ot, &tlvs);
    if (err == OT_ERROR_NONE) {
        otIp6SetEnabled(ot, true);
        otThreadSetEnabled(ot, true);
    }
    esp_openthread_lock_release();
    return err == OT_ERROR_NONE;
}

static void on_usb_line(const char *line, void *ctx)
{
    (void)ctx;
    if (strncmp(line, "TLV:", 4) == 0) {
        bool ok = apply_thread_tlv_hex(line + 4);
        ESP_LOGI(TAG, "USB TLV apply -> %s", ok ? "OK" : "INVALID");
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
    char decoded[512];
    decode_form_value(p ? (p + 4) : body, decoded, sizeof(decoded));
    if (apply_thread_tlv_hex(decoded)) {
        snprintf(resp, cap, "Applied Active Thread Dataset TLV. Joining mesh...");
        return ESP_OK;
    }
    snprintf(resp, cap, "Invalid TLV hex string");
    return ESP_FAIL;
}

static const char *role_str(otDeviceRole r)
{
    switch (r) {
        case OT_DEVICE_ROLE_LEADER:   return "leader";
        case OT_DEVICE_ROLE_ROUTER:   return "router";
        case OT_DEVICE_ROLE_CHILD:    return "child";
        case OT_DEVICE_ROLE_DETACHED: return "detached";
        default:                      return "disabled";
    }
}

void app_main(void)
{
    esp_coex_wifi_i154_enable();
    const esp_vfs_eventfd_config_t evfd = {.max_fds = 5};
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&evfd));

    static const char kTlvForm[] =
        "<div class='card'><h2>Join Existing HA Thread Network (TLV)</h2>"
        "<form method='POST' action='/action'>"
        "<input name='tlv' placeholder='Paste Active Dataset TLV hex (0e080000...)' required>"
        "<button type='submit'>Apply Thread Dataset TLV</button></form></div>";

    const c5_ha_config_t cfg = {
        .role_slug = "otbr",
        .friendly_name = "XIAO C5 5G Thread Border Router",
        .model = "XIAO ESP32-C5",
        .version = "1.0.2",
        .sta_5g_only = true,
        .sta_modem_sleep = true,
        .enable_ipv6 = true,
        .on_usb_line = on_usb_line,
        .on_http_post = on_http_post,
        .extra_html_panel = kTlvForm,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));

    s_idx_role    = c5_ha_add_text_sensor("thread_role", "Thread Role", "mdi:lan");
    s_idx_netname = c5_ha_add_text_sensor("thread_network", "Thread Network Name", "mdi:hubspot");
    s_idx_rloc    = c5_ha_add_text_sensor("thread_rloc16", "Thread RLOC16", "mdi:identifier");
    s_idx_ch      = c5_ha_add_sensor("thread_channel", "Thread Channel", NULL, "", 0, "mdi:radio-tower");

    bool ot_started = false;
    bool br_started = false;
    otInstance *ot = NULL;
    for (;;) {
        if (!ot_started && c5_ha_is_wifi_connected()) {
            esp_openthread_set_backbone_netif(c5_ha_get_sta_netif());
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
            ot = esp_openthread_get_instance();
            esp_openthread_lock_acquire(portMAX_DELAY);
            esp_ieee802154_set_txpower(20);
            otOperationalDataset ds;
            if (otDatasetGetActive(ot, &ds) != OT_ERROR_NONE) {
                if (otDatasetCreateNewNetwork(ot, &ds) == OT_ERROR_NONE) {
                    ds.mChannel = 25;
                    ds.mComponents.mIsChannelPresent = true;
                    snprintf(ds.mNetworkName.m8, sizeof(ds.mNetworkName.m8), "XIAO-C5-Thread");
                    ds.mComponents.mIsNetworkNamePresent = true;
                    otDatasetSetActive(ot, &ds);
                }
            }
            otIp6SetEnabled(ot, true);
            otThreadSetEnabled(ot, true);
            if (esp_openthread_border_router_init() == ESP_OK) {
                br_started = true;
                ESP_LOGI(TAG, "5 GHz OpenThread Border Router active");
            }
            esp_openthread_lock_release();
            esp_coex_wifi_i154_enable();
            ot_started = true;
        }

        if (ot_started && ot) {
            if (!br_started && c5_ha_is_wifi_connected()) {
                esp_openthread_lock_acquire(portMAX_DELAY);
                if (esp_openthread_border_router_init() == ESP_OK) {
                    br_started = true;
                    ESP_LOGI(TAG, "5 GHz OpenThread Border Router active");
                }
                esp_openthread_lock_release();
            }
            esp_openthread_lock_acquire(portMAX_DELAY);
            otDeviceRole role = otThreadGetDeviceRole(ot);
            uint8_t ch = otLinkGetChannel(ot);
            uint16_t rloc = otThreadGetRloc16(ot);
            const char *nn = otThreadGetNetworkName(ot);
            char rloc_s[12];
            snprintf(rloc_s, sizeof(rloc_s), "0x%04X", rloc);
            char nn_s[24];
            snprintf(nn_s, sizeof(nn_s), "%s", nn ? nn : "XIAO-C5-Thread");
            esp_openthread_lock_release();

            c5_ha_set_sensor_text(s_idx_role, role_str(role), NULL);
            c5_ha_set_sensor_text(s_idx_netname, nn_s, NULL);
            c5_ha_set_sensor_text(s_idx_rloc, rloc_s, NULL);
            c5_ha_set_sensor_float(s_idx_ch, (float)ch);
        } else {
            c5_ha_set_sensor_text(s_idx_role, "waiting_wifi", NULL);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
