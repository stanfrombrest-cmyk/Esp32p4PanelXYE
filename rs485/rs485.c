/*
 * rs485.c - RS485 and Modbus RTU Slave implementation
 */

#include "rs485.h"
#include "esp_log.h"
#include "esp_check.h"
#include "driver/uart.h"
#include "esp_ldo_regulator.h"
#include "mbcontroller.h"
#include <string.h>

static const char *TAG = "RS485";

// ===== ПАРАМЕТРЫ =====
#define RS485_UART_NUM          UART_NUM_1
#define RS485_TXD_PIN           47
#define RS485_RXD_PIN           48
#define RS485_BAUD_RATE         9600
#define MODBUS_SLAVE_ADDR       1

// ===== СОСТОЯНИЕ =====
static bool s_initialized = false;
static void *s_mbc_handle = NULL;
static modbus_registers_t s_registers = {
    .arc_value = 220,   // 22.0°C
    .heat_state = 0
};
static rs485_registers_cb_t s_callback = NULL;

// ===== ВКЛЮЧЕНИЕ ПИТАНИЯ RS485 (LDO VO4) =====
static esp_err_t rs485_power_enable(void)
{
    ESP_LOGI(TAG, "Enabling RS485 power (LDO VO4)...");
    
    static esp_ldo_channel_handle_t vo4_chan = NULL;
    esp_ldo_channel_config_t ldo_cfg = {
        .chan_id = 4,
        .voltage_mv = 3300,
    };

    esp_err_t ret = esp_ldo_acquire_channel(&ldo_cfg, &vo4_chan);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to acquire LDO VO4: %s", esp_err_to_name(ret));
        return ret;
    }
    
    ESP_LOGI(TAG, "LDO VO4 set to 3300mV for RS485");
    return ESP_OK;
}

// ===== ПУБЛИЧНЫЕ ФУНКЦИИ =====

esp_err_t rs485_init(void)
{
    if (s_initialized) {
        ESP_LOGW(TAG, "RS485 already initialized");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Initializing RS485 & Modbus RTU Slave");
    ESP_LOGI(TAG, "  UART: %d, TX: %d, RX: %d, Baud: %d",
             RS485_UART_NUM, RS485_TXD_PIN, RS485_RXD_PIN, RS485_BAUD_RATE);
    ESP_LOGI(TAG, "  Slave address: %d", MODBUS_SLAVE_ADDR);
    ESP_LOGI(TAG, "========================================");

    // 1. Включение питания
    ESP_ERROR_CHECK(rs485_power_enable());

    // 2. Настройка пинов UART
    ESP_ERROR_CHECK(uart_set_pin(RS485_UART_NUM, RS485_TXD_PIN, RS485_RXD_PIN,
                                  UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    // 3. Конфигурация Modbus slave
    mb_communication_info_t comm_config = {
        .ser_opts.port = RS485_UART_NUM,
        .ser_opts.mode = MB_RTU,
        .ser_opts.baudrate = RS485_BAUD_RATE,
        .ser_opts.parity = MB_PARITY_NONE,
        .ser_opts.uid = MODBUS_SLAVE_ADDR,
        .ser_opts.data_bits = UART_DATA_8_BITS,
        .ser_opts.stop_bits = UART_STOP_BITS_1,
        .ser_opts.response_tout_ms = 1000
    };

    // 4. Создание Modbus slave контроллера
    esp_err_t ret = mbc_slave_create_serial(&comm_config, &s_mbc_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create Modbus slave: %s", esp_err_to_name(ret));
        return ret;
    }

    // 5. Регистрация области памяти как Modbus регистров
    mb_register_area_descriptor_t reg_area = {
        .type = MB_PARAM_HOLDING,
        .start_offset = 1,
        .address = (void *)&s_registers,
        .size = sizeof(modbus_registers_t),
        .access = MB_ACCESS_RW
    };
    
    ret = mbc_slave_set_descriptor(s_mbc_handle, reg_area);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set register descriptor: %s", esp_err_to_name(ret));
        return ret;
    }

    // 6. Установка режима RS485 (half-duplex)
    ESP_ERROR_CHECK(uart_set_mode(RS485_UART_NUM, UART_MODE_RS485_HALF_DUPLEX));

    // 7. Запуск Modbus slave
    ret = mbc_slave_start(s_mbc_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Modbus slave: %s", esp_err_to_name(ret));
        return ret;
    }

    s_initialized = true;

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "✅ Modbus RTU Slave initialized");
    ESP_LOGI(TAG, "  Register 1 (ARC) = %d (%.1f°C)",
             s_registers.arc_value, s_registers.arc_value / 10.0);
    ESP_LOGI(TAG, "  Register 2 (HEAT) = %d", s_registers.heat_state);
    ESP_LOGI(TAG, "========================================");
    
    return ESP_OK;
}

esp_err_t rs485_deinit(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_mbc_handle) {
        mbc_slave_stop(s_mbc_handle);
        // В разных версиях IDF используется разное имя
        #ifdef MB_SLAVE_DELETE
        mbc_slave_delete(s_mbc_handle);
        #else
        mbc_slave_destroy(s_mbc_handle);
        #endif
        s_mbc_handle = NULL;
    }

    uart_driver_delete(RS485_UART_NUM);
    s_initialized = false;
    
    ESP_LOGI(TAG, "RS485 deinitialized");
    return ESP_OK;
}

void rs485_update_arc(uint16_t value)
{
    if (value < 150 || value > 360) {
        ESP_LOGW(TAG, "ARC value out of range: %d (150-360)", value);
        return;
    }
    
    if (s_registers.arc_value != value) {
        s_registers.arc_value = value;
        ESP_LOGI(TAG, "ARC updated: %d (%.1f°C)", value, value / 10.0);
        if (s_callback) s_callback(&s_registers);
    }
}

void rs485_update_heat(uint8_t state)
{
    uint16_t new_state = state ? 1 : 0;
    if (s_registers.heat_state != new_state) {
        s_registers.heat_state = new_state;
        ESP_LOGI(TAG, "HEAT updated: %s", new_state ? "ON" : "OFF");
        if (s_callback) s_callback(&s_registers);
    }
}

modbus_registers_t* rs485_get_registers(void)
{
    return &s_registers;
}

bool rs485_is_initialized(void)
{
    return s_initialized;
}

void rs485_set_registers_callback(rs485_registers_cb_t cb)
{
    s_callback = cb;
    ESP_LOGI(TAG, "Registers callback set");
}