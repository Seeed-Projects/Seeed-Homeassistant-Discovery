idf_component_register(
    SRCS "main.c" "tracker.c"
    INCLUDE_DIRS "."
    REQUIRES c5_ha_idf bt esp_timer nvs_flash mbedtls
)
