#include "modbus_control.h"
#include "esp_log.h"
#include "mbcontroller.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "MODBUS";

// === ДВЕ НЕЗАВИСИМЫХ СТРУКТУРЫ ===
static holding_reg_params_t holding_reg_params = {
    .screen2 = {
        .arc_value = 220,    // 22.0°C по умолчанию
        .heat_state = 0      // Выключено
    },
    .screen3 = {
        .arc_value = 220,    // 22.0°C по умолчанию
        .heat_state = 0      // Выключено
    }
};

static void *mbc_slave_handle = NULL;
static modbus_change_callback_t change_callback = NULL;

// === ЗАДАЧА ДЛЯ ОБРАБОТКИ СОБЫТИЙ MODBUS ===
static void modbus_event_task(void *pvParameters)
{
    mb_param_info_t reg_info;
    
    while (1) {
        if (mbc_slave_get_param_info(mbc_slave_handle, &reg_info, portMAX_DELAY) == ESP_OK) {
            if (reg_info.type & MB_EVENT_HOLDING_REG_WR) {
                ESP_LOGI(TAG, "Modbus write event detected!");
                ESP_LOGI(TAG, "  Offset: %d, Size: %d", reg_info.mb_offset, reg_info.size);
                
                // === ОТСЛЕЖИВАЕМ ИЗМЕНЕНИЯ ===
                // Регистр 1 (offset 0) → Screen2 ARC
                if (reg_info.mb_offset == 0) {
                    ESP_LOGI(TAG, "  Screen2 ARC changed to: %d (%.1f°C)", 
                             holding_reg_params.screen2.arc_value,
                             holding_reg_params.screen2.arc_value / 10.0);
                    if (change_callback) {
                        change_callback(&holding_reg_params);
                    }
                }
                // Регистр 2 (offset 1) → Screen2 HEAT
                else if (reg_info.mb_offset == 1) {
                    ESP_LOGI(TAG, "  Screen2 HEAT changed to: %d", 
                             holding_reg_params.screen2.heat_state);
                    if (change_callback) {
                        change_callback(&holding_reg_params);
                    }
                }
                // Регистр 3 (offset 2) → Screen3 ARC
                else if (reg_info.mb_offset == 2) {
                    ESP_LOGI(TAG, "  Screen3 ARC changed to: %d (%.1f°C)", 
                             holding_reg_params.screen3.arc_value,
                             holding_reg_params.screen3.arc_value / 10.0);
                    if (change_callback) {
                        change_callback(&holding_reg_params);
                    }
                }
                // Регистр 4 (offset 3) → Screen3 HEAT
                else if (reg_info.mb_offset == 3) {
                    ESP_LOGI(TAG, "  Screen3 HEAT changed to: %d", 
                             holding_reg_params.screen3.heat_state);
                    if (change_callback) {
                        change_callback(&holding_reg_params);
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// === ИНИЦИАЛИЗАЦИЯ MODBUS ===
esp_err_t modbus_init(void)
{
    ESP_LOGI(TAG, "Initializing Modbus RTU slave...");

    gpio_set_direction(16, GPIO_MODE_OUTPUT);
    gpio_set_level(16, 0);

    uart_config_t uart_config = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 122,
    };
    ESP_ERROR_CHECK(uart_param_config(1, &uart_config));

    ESP_ERROR_CHECK(uart_set_pin(1, 47, 48, 16, UART_PIN_NO_CHANGE));

    mb_communication_info_t comm_config = {
        .ser_opts.port = 1,
        .ser_opts.mode = MB_RTU,
        .ser_opts.baudrate = 9600,
        .ser_opts.parity = MB_PARITY_NONE,
        .ser_opts.uid = 1,
        .ser_opts.data_bits = UART_DATA_8_BITS,
        .ser_opts.stop_bits = UART_STOP_BITS_1,
        .ser_opts.response_tout_ms = 1000,
    };

    esp_err_t ret = mbc_slave_create_serial(&comm_config, &mbc_slave_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create Modbus slave: %s", esp_err_to_name(ret));
        return ret;
    }

    // === РЕГИСТРИРУЕМ 4 РЕГИСТРА ===
    mb_register_area_descriptor_t reg_area = {0};
    reg_area.type = MB_PARAM_HOLDING;
    reg_area.start_offset = 1;          // Начинаем с адреса 1
    reg_area.address = (void *)&holding_reg_params;
    reg_area.size = sizeof(holding_reg_params_t);
    reg_area.access = MB_ACCESS_RW;
    
    ret = mbc_slave_set_descriptor(mbc_slave_handle, reg_area);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set register descriptor: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_ERROR_CHECK(uart_set_mode(1, UART_MODE_RS485_HALF_DUPLEX));

    ret = mbc_slave_start(mbc_slave_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Modbus slave: %s", esp_err_to_name(ret));
        return ret;
    }

    xTaskCreate(modbus_event_task, "modbus_evt", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Modbus RTU Slave initialized");
    ESP_LOGI(TAG, "Slave address: 1");
    ESP_LOGI(TAG, "Register 1 (Screen2 ARC) = %d (%.1f°C)", 
             holding_reg_params.screen2.arc_value,
             holding_reg_params.screen2.arc_value / 10.0);
    ESP_LOGI(TAG, "Register 2 (Screen2 HEAT) = %d", 
             holding_reg_params.screen2.heat_state);
    ESP_LOGI(TAG, "Register 3 (Screen3 ARC) = %d (%.1f°C)", 
             holding_reg_params.screen3.arc_value,
             holding_reg_params.screen3.arc_value / 10.0);
    ESP_LOGI(TAG, "Register 4 (Screen3 HEAT) = %d", 
             holding_reg_params.screen3.heat_state);
    ESP_LOGI(TAG, "========================================");
    
    return ESP_OK;
}

// === РЕГИСТРАЦИЯ CALLBACK ===
void modbus_register_callback(modbus_change_callback_t callback)
{
    change_callback = callback;
}

// === ПОЛУЧЕНИЕ УКАЗАТЕЛЯ НА РЕГИСТРЫ ===
holding_reg_params_t* modbus_get_registers(void)
{
    return &holding_reg_params;
}

// === ОБНОВЛЕНИЕ ИЗ UI (SCREEN 2) ===
void modbus_update_screen2_arc(uint16_t value)
{
    if (value >= 150 && value <= 360) {
        holding_reg_params.screen2.arc_value = value;
        ESP_LOGI(TAG, "Screen2 ARC updated to %d (%.1f°C)", value, value / 10.0);
    }
}

void modbus_update_screen2_heat(uint8_t state)
{
    uint16_t new_state = (state ? 1 : 0);
    if (holding_reg_params.screen2.heat_state != new_state) {
        holding_reg_params.screen2.heat_state = new_state;
        ESP_LOGI(TAG, "Screen2 HEAT updated to %d", new_state);
    }
}

// === ОБНОВЛЕНИЕ ИЗ UI (SCREEN 3) ===
void modbus_update_screen3_arc(uint16_t value)
{
    if (value >= 150 && value <= 360) {
        holding_reg_params.screen3.arc_value = value;
        ESP_LOGI(TAG, "Screen3 ARC updated to %d (%.1f°C)", value, value / 10.0);
    }
}

void modbus_update_screen3_heat(uint8_t state)
{
    uint16_t new_state = (state ? 1 : 0);
    if (holding_reg_params.screen3.heat_state != new_state) {
        holding_reg_params.screen3.heat_state = new_state;
        ESP_LOGI(TAG, "Screen3 HEAT updated to %d", new_state);
    }
}