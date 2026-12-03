idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES openthread nvs_flash esp_event vfs esp_driver_gpio esp_driver_usb_serial_jtag
)
