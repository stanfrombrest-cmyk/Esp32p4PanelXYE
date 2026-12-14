idf_component_register(
    SRCS 
        "main.c"
        "wifi_control.c"
        "rs485_control.c"
        "modbus_control.c"
        "ethernet_init.c"
        "ui.c"
        "ui_helpers.c"
        "fonts/ui_font_OPPO120.c"
        "fonts/ui_font_OPPO150.c"
        "fonts/ui_font_OPPO46.c"
        "screens/ui_Screen1.c"
        "screens/ui_Screen2.c"
        "screens/ui_Screen3.c"
        "components/ui_comp_hook.c"
    INCLUDE_DIRS 
        "."
        "screens"
        "fonts"
        "components"
        # ===== ESP-HOSTED ПУТИ =====
        "../managed_components/espressif__esp_hosted"
        "../managed_components/espressif__esp_hosted/host"
        "../managed_components/espressif__esp_hosted/host/api/include"
        "../managed_components/espressif__esp_hosted/host/api"
    REQUIRES 
        waveshare__esp32_p4_wifi6_touch_lcd_4b
        lvgl
        driver
        nvs_flash
        esp_eth
        esp_netif
        esp_event
        mqtt
        cjson
        esp_hw_support
        espressif__esp-modbus
        # ===== WiFi КОМПОНЕНТЫ =====
        esp_wifi
        esp_hosted
        esp_wifi_remote
        wifi_remote_over_eppp
        esp_serial_slave_link
        eppp_link
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format)