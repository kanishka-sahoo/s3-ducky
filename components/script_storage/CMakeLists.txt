idf_component_register(
    SRCS "script_storage.c"
    INCLUDE_DIRS "include"
    REQUIRES fatfs wear_levelling spi_flash esp_tinyusb
)
