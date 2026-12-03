#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "driver/usb_serial_jtag.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_system.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "openthread/dataset.h"
#include "openthread/ip6.h"
#include "openthread/link.h"
#include "openthread/thread.h"
#include "openthread/thread_ftd.h"

#define TAG "t7_thread_rep"

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void on_usb_line(const char *line, void *ctx)
{
    (void)ctx;
    if (strncmp(line, "TLV:", 4) != 0) {
        return;
    }
    const char *hex = line + 4;
    while (*hex && isspace((unsigned char)*hex)) ++hex;

    otOperationalDatasetTlvs tlvs = {0};
    size_t out = 0;
    for (size_t i = 0; hex[i] && hex[i + 1]; ) {
        if (isspace((unsigned char)hex[i])) { ++i; continue; }
        int hi = hex_nibble(hex[i]);
        int lo = hex_nibble(hex[i + 1]);
        if (hi < 0 || lo < 0 || out >= sizeof(tlvs.mTlvs)) {
            const char *err = "TLV_INVALID_HEX\n";
            usb_serial_jtag_write_bytes(err, strlen(err), pdMS_TO_TICKS(50));
            return;
        }
        tlvs.mTlvs[out++] = (uint8_t)((hi << 4) | lo);
        i += 2;
    }
    if (out < 10) {
        const char *err = "TLV_TOO_SHORT\n";
        usb_serial_jtag_write_bytes(err, strlen(err), pdMS_TO_TICKS(50));
        return;
    }
    tlvs.mLength = (uint8_t)out;

    otInstance *ot = esp_openthread_get_instance();
    esp_openthread_lock_acquire(portMAX_DELAY);
    otThreadSetEnabled(ot, false);
    otError e = otDatasetSetActiveTlvs(ot, &tlvs);
    esp_openthread_lock_release();

    if (e == OT_ERROR_NONE) {
        const char *ok = "TLV_APPLIED_OK\n";
        usb_serial_jtag_write_bytes(ok, strlen(ok), pdMS_TO_TICKS(100));
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else {
        const char *fail = "TLV_SET_ERROR\n";
        usb_serial_jtag_write_bytes(fail, strlen(fail), pdMS_TO_TICKS(50));
    }
}

void app_main(void)
{
    const esp_vfs_eventfd_config_t evfd = {.max_fds = 4};
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&evfd));

    const c5_ha_config_t cfg = {
        .role_slug = "thread-rep",
        .friendly_name = "XIAO C5 Thread Mesh Repeater",
        .model = "XIAO ESP32-C5",
        .version = "1.0.0",
        .skip_wifi = true,
        .on_usb_line = on_usb_line,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));
    c5_ha_set_led_override(2); // Blink until attached to Thread mesh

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

    otInstance *ot = esp_openthread_get_instance();
    esp_openthread_lock_acquire(portMAX_DELAY);
    esp_ieee802154_set_txpower(20);
    otThreadSetRouterEligible(ot, true);
    otOperationalDatasetTlvs saved;
    if (otDatasetGetActiveTlvs(ot, &saved) == OT_ERROR_NONE) {
        otIp6SetEnabled(ot, true);
        otThreadSetEnabled(ot, true);
        ESP_LOGI(TAG, "Loaded saved Thread Active Dataset (%u bytes); joining at +20 dBm", saved.mLength);
    } else {
        ESP_LOGI(TAG, "Waiting for USB 'TLV:<hex>' Active Dataset provisioning");
    }
    esp_openthread_lock_release();

    for (;;) {
        esp_openthread_lock_acquire(portMAX_DELAY);
        otDeviceRole role = otThreadGetDeviceRole(ot);
        esp_openthread_lock_release();

        bool attached = (role == OT_DEVICE_ROLE_CHILD ||
                         role == OT_DEVICE_ROLE_ROUTER ||
                         role == OT_DEVICE_ROLE_LEADER);
        c5_ha_set_led_override(attached ? 1 : 2);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
