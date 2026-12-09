#include <stdint.h>
#include <string.h>
#include "c5_espnow_proto.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#define TAG "c5_5g_btn"
#define BUTTON_GPIO GPIO_NUM_28
#define LED_GPIO    GPIO_NUM_27

#define NVS_NS        "espnow_btn"
#define PROBE_WAIT_MS 120
#define SEND_WAIT_MS  100

#define EV_PROBE_ACK BIT0
#define EV_SEND_OK   BIT1
#define EV_SEND_FAIL BIT2

// Non-DFS channels first: they are the most common router defaults and allow transmit
// without radar detection.
static const uint8_t kChannels[] = {
    36, 40, 44, 48, 149, 153, 157, 161, 165,
    52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
};
static const uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static EventGroupHandle_t s_ev;
static uint8_t s_bridge_mac[6];
static uint8_t s_bridge_channel = 0;
static uint8_t s_ack_mac[6];
static uint16_t s_seq = 0;

static void recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len < (int)sizeof(c5_espnow_frame_t) || memcmp(data, C5_ESPNOW_MAGIC, 4) != 0) {
        return;
    }
    const c5_espnow_frame_t *f = (const c5_espnow_frame_t *)data;
    if (f->version == C5_ESPNOW_VERSION && f->type == C5_ESPNOW_TYPE_PROBE_ACK) {
        memcpy(s_ack_mac, info->src_addr, 6);
        xEventGroupSetBits(s_ev, EV_PROBE_ACK);
    }
}

static void send_cb(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    (void)tx_info;
    xEventGroupSetBits(s_ev, status == ESP_NOW_SEND_SUCCESS ? EV_SEND_OK : EV_SEND_FAIL);
}

static void set_peer(const uint8_t mac[6], uint8_t channel)
{
    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = channel;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    esp_err_t perr = esp_now_is_peer_exist(mac) ? esp_now_mod_peer(&peer) : esp_now_add_peer(&peer);
    if (perr != ESP_OK) {
        ESP_LOGW(TAG, "Peer config failed on CH%u: %s", channel, esp_err_to_name(perr));
        return;
    }
    esp_now_rate_config_t rate_cfg = {
        .phymode = WIFI_PHY_MODE_11A,
        .rate = WIFI_PHY_RATE_6M,
        .ersu = false,
        .dcm = false,
    };
    esp_err_t rerr = esp_now_set_peer_rate_config(mac, &rate_cfg);
    if (rerr != ESP_OK) {
        rate_cfg.phymode = WIFI_PHY_MODE_11G;
        esp_err_t fallback = esp_now_set_peer_rate_config(mac, &rate_cfg);
        if (fallback != ESP_OK) {
            ESP_LOGW(TAG, "Set 5G peer rate failed (11a=%s, 11g=%s)",
                     esp_err_to_name(rerr), esp_err_to_name(fallback));
        }
    }
}

static void save_bridge(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "mac", s_bridge_mac, 6);
        nvs_set_u8(h, "ch", s_bridge_channel);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_bridge(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = 6;
        if (nvs_get_blob(h, "mac", s_bridge_mac, &len) != ESP_OK || nvs_get_u8(h, "ch", &s_bridge_channel) != ESP_OK) {
            s_bridge_channel = 0;
        }
        nvs_close(h);
    }
}

static bool unicast(const c5_espnow_frame_t *f)
{
    xEventGroupClearBits(s_ev, EV_SEND_OK | EV_SEND_FAIL);
    if (esp_now_send(s_bridge_mac, (const uint8_t *)f, sizeof(*f)) != ESP_OK) {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_ev, EV_SEND_OK | EV_SEND_FAIL, pdTRUE, pdFALSE,
                                           pdMS_TO_TICKS(SEND_WAIT_MS));
    return (bits & EV_SEND_OK) != 0;
}

// Sweeps 5 GHz channels until the T5 bridge answers, then remembers it in NVS.
static bool discover_bridge(void)
{
    set_peer(kBroadcastMac, 0);
    for (size_t i = 0; i < sizeof(kChannels); ++i) {
        const uint8_t ch = kChannels[i];
        esp_err_t ch_err = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        if (ch_err != ESP_OK) {
            ESP_LOGW(TAG, "Skip CH%u: set_channel -> %s", ch, esp_err_to_name(ch_err));
            continue;
        }
        const c5_espnow_frame_t probe = {
            .magic = {'D', '4', 'E', 'N'},
            .version = C5_ESPNOW_VERSION,
            .type = C5_ESPNOW_TYPE_PROBE,
            .channel = ch,
        };
        for (int attempt = 0; attempt < 2; ++attempt) {
            xEventGroupClearBits(s_ev, EV_PROBE_ACK);
            esp_err_t tx_err = esp_now_send(kBroadcastMac, (const uint8_t *)&probe, sizeof(probe));
            if (tx_err != ESP_OK) {
                ESP_LOGW(TAG, "Probe TX failed on CH%u: %s", ch, esp_err_to_name(tx_err));
                break;
            }
            EventBits_t bits = xEventGroupWaitBits(s_ev, EV_PROBE_ACK, pdTRUE, pdFALSE,
                                                   pdMS_TO_TICKS(PROBE_WAIT_MS));
            if (bits & EV_PROBE_ACK) {
                memcpy(s_bridge_mac, s_ack_mac, 6);
                s_bridge_channel = ch;
                set_peer(s_bridge_mac, ch);
                save_bridge();
                ESP_LOGI(TAG, "Found T5 bridge %02X:%02X:%02X:%02X:%02X:%02X on 5G CH%u",
                         s_bridge_mac[0], s_bridge_mac[1], s_bridge_mac[2],
                         s_bridge_mac[3], s_bridge_mac[4], s_bridge_mac[5], ch);
                return true;
            }
        }
    }
    ESP_LOGW(TAG, "No T5 bridge answered on any 5 GHz channel");
    return false;
}

static void blink(int times, int ms)
{
    for (int i = 0; i < times; ++i) {
        gpio_set_level(LED_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(ms));
        gpio_set_level(LED_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

static void send_action(uint8_t action)
{
    const c5_espnow_frame_t frame = {
        .magic = {'D', '4', 'E', 'N'},
        .version = C5_ESPNOW_VERSION,
        .type = C5_ESPNOW_TYPE_EVENT,
        .action = action,
        .battery_mv = 0,
        .seq = ++s_seq,
    };
    gpio_set_level(LED_GPIO, 0);

    bool ok = false;
    if (s_bridge_channel != 0 && esp_wifi_set_channel(s_bridge_channel, WIFI_SECOND_CHAN_NONE) == ESP_OK) {
        set_peer(s_bridge_mac, s_bridge_channel);
        ok = unicast(&frame);
    }
    // The bridge follows the router's channel; re-discover when the remembered one stops answering.
    if (!ok && discover_bridge()) {
        ok = unicast(&frame);
    }

    ESP_LOGI(TAG, "TX action=%u seq=%u on 5G CH%u -> %s", action, frame.seq, s_bridge_channel, ok ? "ACK" : "no bridge");
    gpio_set_level(LED_GPIO, 1);
    if (!ok) {
        blink(3, 120);
    }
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
    s_ev = xEventGroupCreate();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_country_code("SG", true);
    esp_wifi_set_max_tx_power(80);
    ESP_ERROR_CHECK(esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY));

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));
    ESP_ERROR_CHECK(esp_now_register_send_cb(send_cb));

    load_bridge();
    if (s_bridge_channel == 0) {
        discover_bridge();
    }
    ESP_LOGI(TAG, "5 GHz ESP-NOW button ready (remembered CH%u); press BOOT to send", s_bridge_channel);

    // TODO(power): GPIO28 (BOOT) is not an LP GPIO on ESP32-C5, so deep-sleep wake needs a
    // button wired to GPIO0-6; this demo stays awake and polls the BOOT button.
    for (;;) {
        if (gpio_get_level(BUTTON_GPIO) == 0) {
            uint32_t press_ms = 0;
            while (gpio_get_level(BUTTON_GPIO) == 0 && press_ms < 1500) {
                vTaskDelay(pdMS_TO_TICKS(20));
                press_ms += 20;
            }
            if (press_ms >= 800) {
                send_action(C5_ESPNOW_ACTION_LONG);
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
                send_action(double_click ? C5_ESPNOW_ACTION_DOUBLE : C5_ESPNOW_ACTION_SINGLE);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
