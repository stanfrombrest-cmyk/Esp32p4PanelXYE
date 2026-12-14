idf_component_register(
    SRCS 
        main.c

    INCLUDE_DIRS 
        "."

    REQUIRES
        ui
        wifi
        
        ble_handler
        ui_handler
        
        ethernet
        rs485_modbus
        mqtt_handler
        bt
        waveshare__esp32_p4_wifi6_touch_lcd_4b
        nvs_flash
        lvgl
        esp_lvgl_port
        esp_wifi
        esp_hosted
        #esp_hosted_bt
        esp_wifi_remote
        wifi_remote_over_eppp
        esp_serial_slave_link
        eppp_link
        esp_netif
        esp_event
        lwip
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format)