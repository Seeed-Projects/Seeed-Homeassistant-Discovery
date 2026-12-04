idf_component_register(
    SRCS "c5_ha_idf.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_wifi
        esp_coex
        esp_netif
        esp_event
        esp_http_server
        esp_timer
        nvs_flash
        esp_driver_gpio
        esp_driver_usb_serial_jtag
        vfs
)
