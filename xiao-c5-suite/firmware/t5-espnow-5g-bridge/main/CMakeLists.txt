idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES c5_ha_idf c5_espnow_proto esp_wifi esp_timer nvs_flash
)
