idf_component_register(
    SRCS "app_main.c"
         "display.c"
         "display_probe.c"
         "sd_card.c"
         "library.c"
         "player.c"
         "usb_mode.c"
    INCLUDE_DIRS "."
    REQUIRES esp_efc_codec esp_timer esp_driver_gpio esp_driver_spi esp_driver_ledc
             esp_lcd sdmmc esp_driver_sdspi fatfs vfs esp_tinyusb heap
)
