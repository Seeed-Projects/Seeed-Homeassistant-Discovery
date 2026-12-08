idf_component_register(
    SRC_DIRS "." "device_profiles"
    INCLUDE_DIRS "."
    REQUIRES c5_ha_idf esp_coex ieee802154 esp_timer nvs_flash
)
