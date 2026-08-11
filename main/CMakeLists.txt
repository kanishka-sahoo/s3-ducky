idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES board ducky mode_manager script_storage usb_device
    PRIV_REQUIRES esp_app_format
)
