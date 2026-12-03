#include <stdbool.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_zigbee_core.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ha/esp_zigbee_ha_standard.h"
#include "nvs_flash.h"

#define TAG "c5_zb_repeater"
#define XIAO_LED_GPIO GPIO_NUM_27
#define XIAO_BOOT_GPIO GPIO_NUM_28
#define REPEATER_ENDPOINT 10
#define ALL_ZIGBEE_CHANNELS_MASK 0x07FFF800U

// ZCL Pascal-style length-prefixed strings for Zigbee2MQTT / ZHA automatic model recognition.
#define ZCL_MANUFACTURER_NAME "\x0B""SeeedStudio"
#define ZCL_MODEL_IDENTIFIER  "\x13""XIAO-C5-ZB-Repeater"

static volatile bool s_joined = false;
static volatile bool s_led_on = true;

static void set_led_hw(bool on)
{
    // XIAO ESP32-C5 onboard yellow LED on GPIO27 is active-low.
    gpio_set_level(XIAO_LED_GPIO, on ? 0 : 1);
}

static void io_init(void)
{
    const gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << XIAO_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&led_cfg);
    set_led_hw(false);

    const gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << XIAO_BOOT_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_cfg);
}

static void bdb_start_commissioning_cb(uint8_t mode_mask)
{
    esp_zb_bdb_start_top_level_commissioning(mode_mask);
}

void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal_struct)
{
    uint32_t *p_sg_p = signal_struct->p_app_signal;
    esp_err_t err_status = signal_struct->esp_err_status;
    esp_zb_app_signal_type_t sig_type = *p_sg_p;

    switch (sig_type) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
        esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION);
        break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
        if (err_status == ESP_OK) {
            if (esp_zb_bdb_is_factory_new()) {
                s_joined = false;
                ESP_LOGI(TAG, "Factory-new router: scanning all Zigbee channels for open Permit Join");
                esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_STEERING);
            } else {
                s_joined = true;
                set_led_hw(s_led_on);
                ESP_LOGI(TAG, "Resumed Zigbee router on channel %u (short=0x%04hx)",
                         esp_zb_get_current_channel(), esp_zb_get_short_address());
            }
        } else {
            esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_commissioning_cb,
                                   ESP_ZB_BDB_MODE_INITIALIZATION, 1000);
        }
        break;
    case ESP_ZB_BDB_SIGNAL_STEERING:
        if (err_status == ESP_OK) {
            s_joined = true;
            set_led_hw(s_led_on);
            ESP_LOGI(TAG, "Joined Zigbee mesh as Router on channel %u (PAN=0x%04hx, short=0x%04hx)",
                     esp_zb_get_current_channel(), esp_zb_get_pan_id(), esp_zb_get_short_address());
        } else {
            s_joined = false;
            esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_commissioning_cb,
                                   ESP_ZB_BDB_MODE_NETWORK_STEERING, 1500);
        }
        break;
    case ESP_ZB_ZDO_SIGNAL_LEAVE:
        s_joined = false;
        esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_commissioning_cb,
                               ESP_ZB_BDB_MODE_NETWORK_STEERING, 1000);
        break;
    default:
        break;
    }
}

static esp_err_t zb_action_handler(esp_zb_core_action_callback_id_t callback_id, const void *message)
{
    if (callback_id == ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID && message != NULL) {
        const esp_zb_zcl_set_attr_value_message_t *m = (const esp_zb_zcl_set_attr_value_message_t *)message;
        if (m->info.status == ESP_ZB_ZCL_STATUS_SUCCESS &&
            m->info.dst_endpoint == REPEATER_ENDPOINT &&
            m->info.cluster == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF &&
            m->attribute.id == ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID &&
            m->attribute.data.value != NULL) {
            s_led_on = *(const bool *)m->attribute.data.value;
            if (s_joined) {
                set_led_hw(s_led_on);
            }
        }
    }
    return ESP_OK;
}

static void ui_button_led_task(void *arg)
{
    bool blink = false;
    unsigned hold_ticks = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (!s_joined) {
            blink = !blink;
            set_led_hw(blink);
        }
        if (gpio_get_level(XIAO_BOOT_GPIO) == 0) {
            if (++hold_ticks >= 20) {
                hold_ticks = 0;
                ESP_LOGW(TAG, "BOOT held 5s: leaving Zigbee network and restarting steering");
                esp_zb_lock_acquire(portMAX_DELAY);
                esp_zb_bdb_reset_via_local_action();
                esp_zb_lock_release();
            }
        } else {
            hold_ticks = 0;
        }
    }
}

static void esp_zb_task(void *pvParameters)
{
    esp_zb_cfg_t zb_nwk_cfg = {
        .esp_zb_role = ESP_ZB_DEVICE_TYPE_ROUTER,
        .install_code_policy = false,
        .nwk_cfg.zczr_cfg = {
            .max_children = 32,
        },
    };
    esp_zb_init(&zb_nwk_cfg);
    esp_zb_set_tx_power(20);

    esp_zb_on_off_light_cfg_t light_cfg = ESP_ZB_DEFAULT_ON_OFF_LIGHT_CONFIG();
    esp_zb_ep_list_t *ep_list = esp_zb_on_off_light_ep_create(REPEATER_ENDPOINT, &light_cfg);

    esp_zb_cluster_list_t *cluster_list = esp_zb_ep_list_get_ep(ep_list, REPEATER_ENDPOINT);
    esp_zb_attribute_list_t *basic_cluster =
        esp_zb_cluster_list_get_cluster(cluster_list, ESP_ZB_ZCL_CLUSTER_ID_BASIC, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    uint8_t power_source = 0x01;  // Mains (single phase) so coordinators route mesh traffic through this node.
    esp_zb_basic_cluster_add_attr(basic_cluster, ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, ZCL_MANUFACTURER_NAME);
    esp_zb_basic_cluster_add_attr(basic_cluster, ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, ZCL_MODEL_IDENTIFIER);
    esp_zb_cluster_update_attr(basic_cluster, ESP_ZB_ZCL_ATTR_BASIC_POWER_SOURCE_ID, &power_source);

    esp_zb_device_register(ep_list);
    esp_zb_core_action_handler_register(zb_action_handler);
    esp_zb_set_primary_network_channel_set(ALL_ZIGBEE_CHANNELS_MASK);
    esp_zb_set_secondary_network_channel_set(ALL_ZIGBEE_CHANNELS_MASK);
    ESP_ERROR_CHECK(esp_zb_start(false));
    esp_zb_stack_main_loop();
}

void app_main(void)
{
    io_init();
    esp_zb_platform_config_t config = {
        .radio_config = {
            .radio_mode = ZB_RADIO_MODE_NATIVE,
        },
        .host_config = {
            .host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE,
        },
    };
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_ERROR_CHECK(esp_zb_platform_config(&config));
    xTaskCreate(ui_button_led_task, "zb_ui", 2560, NULL, 2, NULL);
    xTaskCreate(esp_zb_task, "zb_main", 6144, NULL, 5, NULL);
}
