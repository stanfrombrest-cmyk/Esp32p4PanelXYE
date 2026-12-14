idf_component_register(
    SRCS 
        mqtt_handler.c

    INCLUDE_DIRS 
        "include"
        "."

    REQUIRES
        mqtt
        cjson
        esp_timer
        esp_wifi
        nvs_flash
        log
        freertos
        esp_event
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format -Wno-format-extra-args)