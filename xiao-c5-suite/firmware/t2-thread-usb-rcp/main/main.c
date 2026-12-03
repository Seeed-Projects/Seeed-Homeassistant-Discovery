#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_openthread.h"
#include "esp_openthread_types.h"
#include "esp_vfs_eventfd.h"
#include "nvs_flash.h"

#define XIAO_C5_LED_GPIO GPIO_NUM_27

static void status_led_init(void)
{
    const gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << XIAO_C5_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    // Active-low onboard yellow status indicator: steady ON signals Spinel USB readiness.
    gpio_set_level(XIAO_C5_LED_GPIO, 0);
}

void app_main(void)
{
    status_led_init();

    const esp_vfs_eventfd_config_t eventfd_config = {
        .max_fds = 2,
    };

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&eventfd_config));

    static esp_openthread_config_t config = {
        .netif_config = {0},
        .platform_config = {
            .radio_config = {
                .radio_mode = RADIO_MODE_NATIVE,
            },
            .host_config = {
                .host_connection_mode = HOST_CONNECTION_MODE_RCP_USB,
                .host_usb_config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT(),
            },
            .port_config = {
                .storage_partition_name = "nvs",
                .netif_queue_size = 10,
                .task_queue_size = 10,
            },
        },
    };

    ESP_ERROR_CHECK(esp_openthread_start(&config));
}
