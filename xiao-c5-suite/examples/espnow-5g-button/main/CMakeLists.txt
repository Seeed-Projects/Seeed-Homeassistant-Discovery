idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES c5_espnow_proto esp_wifi esp_netif esp_event nvs_flash esp_driver_gpio
)
