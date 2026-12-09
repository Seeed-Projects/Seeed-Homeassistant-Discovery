idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES c5_ha_idf rf_survey esp_driver_gpio esp_wifi esp_timer nvs_flash
)
