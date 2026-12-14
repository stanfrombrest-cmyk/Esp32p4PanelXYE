idf_component_register(
    SRCS "rs485_modbus.c"
    INCLUDE_DIRS "include"
    REQUIRES
        driver
        esp_hw_support
        esp_timer
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format)
