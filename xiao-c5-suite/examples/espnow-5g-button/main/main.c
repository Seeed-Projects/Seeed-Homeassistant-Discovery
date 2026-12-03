#include <stdint.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#define TAG "c5_5g_btn"
#define BUTTON_GPIO GPIO_NUM_28
#define LED_GPIO    GPIO_NUM_27
#define DEFAULT_5G_CHANNEL 149

typedef struct __attribute__((packed)) {
    char magic[4];
    uint8_t version;
    uint8_t action;
    uint16_t battery_mv;
    uint32_t seq;
} espnow_button_frame_t;

static const uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static uint32_t s_seq = 0;

static void send_action(uint8_t action)
{
    espnow_button_frame_t frame = {
        .magic = {'E', 'N', '5', 'G'},
        .version = 1,
        .action = action,
        .battery_mv = 4120,
        .seq = ++s_seq,
    };
    gpio_set_level(LED_GPIO, 0);
    esp_err_t err = esp_now_send(kBroadcastMac, (const uint8_t *)&frame, sizeof(frame));
    ESP_LOGI(TAG, "TX action=%u seq=%lu on 5G CH%u -> %s",
             action, (unsigned long)frame.seq, DEFAULT_5G_CHANNEL, esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(40));
    gpio_set_level(LED_GPIO, 1);
}

void app_main(void)
{
    const gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&led_cfg);
    gpio_set_level(LED_GPIO, 1);

    const gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_cfg);

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY));
    ESP_ERROR_CHECK(esp_wifi_set_channel(DEFAULT_5G_CHANNEL, WIFI_SECOND_CHAN_NONE));

    ESP_ERROR_CHECK(esp_now_init());
    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, kBroadcastMac, 6);
    peer.channel = DEFAULT_5G_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));

    ESP_LOGI(TAG, "5 GHz ESP-NOW button ready on CH%u; press BOOT (GPIO28) to trigger HA event",
             DEFAULT_5G_CHANNEL);

    for (;;) {
        if (gpio_get_level(BUTTON_GPIO) == 0) {
            uint32_t press_ms = 0;
            while (gpio_get_level(BUTTON_GPIO) == 0 && press_ms < 1500) {
                vTaskDelay(pdMS_TO_TICKS(20));
                press_ms += 20;
            }
            if (press_ms >= 800) {
                send_action(3);
                while (gpio_get_level(BUTTON_GPIO) == 0) {
                    vTaskDelay(pdMS_TO_TICKS(20));
                }
            } else {
                bool double_click = false;
                for (int w = 0; w < 12; ++w) {
                    vTaskDelay(pdMS_TO_TICKS(20));
                    if (gpio_get_level(BUTTON_GPIO) == 0) {
                        double_click = true;
                        while (gpio_get_level(BUTTON_GPIO) == 0) {
                            vTaskDelay(pdMS_TO_TICKS(20));
                        }
                        break;
                    }
                }
                send_action(double_click ? 2 : 1);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
