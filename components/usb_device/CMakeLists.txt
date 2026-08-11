idf_component_register(
    SRCS "usb_device.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_tinyusb esp_hw_support
)

idf_build_get_property(project_version PROJECT_VER)
target_compile_definitions(${COMPONENT_LIB} PRIVATE PROJECT_VER="${project_version}")
