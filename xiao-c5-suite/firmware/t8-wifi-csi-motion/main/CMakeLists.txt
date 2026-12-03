idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES c5_ha_idf esp_wifi esp_netif lwip esp_timer nvs_flash
)
