idf_component_register(
    SRCS
        ethernet.c
    INCLUDE_DIRS
        "include"
    REQUIRES
        esp_eth
        esp_netif
        esp_event
        esp_driver_gpio
        driver
        ip101
    PRIV_REQUIRES
        esp_eth
        ip101
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format)