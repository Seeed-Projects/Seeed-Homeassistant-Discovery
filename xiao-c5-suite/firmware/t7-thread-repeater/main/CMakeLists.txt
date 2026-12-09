idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES c5_ha_idf openthread ieee802154 vfs esp_netif esp_wifi nvs_flash esp_driver_usb_serial_jtag
)
