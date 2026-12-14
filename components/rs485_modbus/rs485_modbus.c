/*
 * rs485_modbus.c
 *
 * RS485 + Modbus RTU slave для ESP32-P4-86-Panel-ETH-2RO
 *
 * Основа: OldProject/modbus_control.c + OldProject/rs485_control.c
 * Изменения при объединении:
 *  - RTS-пин по умолчанию отключён (UART_PIN_NO_CHANGE): GPIO16 на этой
 *    плате занят линией SDIO D2 к ESP32-C6 (WiFi/ESP-Hosted). Направление
 *    у трансивера платы автоматическое (см. wiki Waveshare).
 *    Если у вашего железа направление всё же нужно дёргать ногой -
 *    переопределите RS485_RTS_PIN в Kconfig (GPIO отличные от 14-17!).
 *  - Добавлена статистика (requests/writes/last event) для тестовой
 *    страницы ui_Screen4.
 *  - rs485_power_enable() (LDO VO4) перенесён сюда из rs485_control.c.
 */

#include "rs485_modbus.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_ldo_regulator.h"
#include "mbcontroller.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include <string.h>
#include <stdlib.h>
#include "sdkconfig.h"

static const char *TAG = "MODBUS";

// ===== ПАРАМЕТРЫ RS485 =====
#define RS485_UART_NUM          (1)     // UART1 (UART0 - консоль)
#define RS485_TXD_PIN           (47)    // по wiki: RS485 TXD
#define RS485_RXD_PIN           (48)    // по wiki: RS485 RXD
#define RS485_BAUD_RATE         (9600)
#define RS485_SLAVE_UID         (1)

// Направление у трансивера автоматическое. GPIO16 трогать НЕЛЬЗЯ (SDIO D2 -> C6).
#ifdef CONFIG_RS485_RTS_PIN
#define RS485_RTS_PIN           (CONFIG_RS485_RTS_PIN)
#else
#define RS485_RTS_PIN           (UART_PIN_NO_CHANGE)
#endif

// ===== СОСТОЯНИЕ =====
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
static bool modbus_running = false;

// ===== СТАТИСТИКА =====
static modbus_stats_t s_stats = {
    .requests = 0,
    .writes = 0,
    .last_offset = -1,
    .last_value = 0,
    .last_event_s = 0,
};

// ============================================================
// ===== ПИТАНИЕ RS485 (LDO VO4 = 3.3V для GPIO47/48) =====
// ============================================================
esp_err_t rs485_power_enable(void)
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

// ============================================================
// ===== ВНУТРЕННИЕ =====
// ============================================================
static uint16_t reg_value_by_offset(uint16_t offset)
{
    switch (offset) {
        case 0: return holding_reg_params.screen2.arc_value;
        case 1: return holding_reg_params.screen2.heat_state;
        case 2: return holding_reg_params.screen3.arc_value;
        case 3: return holding_reg_params.screen3.heat_state;
        default: return 0;
    }
}

static const char *reg_name_by_offset(uint16_t offset)
{
    switch (offset) {
        case 0: return "Screen2 ARC (R1)";
        case 1: return "Screen2 HEAT (R2)";
        case 2: return "Screen3 ARC (R3)";
        case 3: return "Screen3 HEAT (R4)";
        default: return "?";
    }
}

// ============================================================
// ===== ЗАДАЧА ОБРАБОТКИ СОБЫТИЙ MODBUS =====
// ============================================================
static void modbus_event_task(void *pvParameters)
{
    mb_param_info_t reg_info;

    while (1) {
        if (mbc_slave_get_param_info(mbc_slave_handle, &reg_info, portMAX_DELAY) == ESP_OK) {

            s_stats.requests++;
            s_stats.last_event_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);

            // === ЗАПИСЬ РЕГИСТРА МАСТЕРОМ ===
            if (reg_info.type & MB_EVENT_HOLDING_REG_WR) {
                s_stats.writes++;
                s_stats.last_offset = (int32_t)reg_info.mb_offset;
                s_stats.last_value = reg_value_by_offset(reg_info.mb_offset);

                ESP_LOGI(TAG, "Modbus write: %s = %u (offset %d, size %d)",
                         reg_name_by_offset(reg_info.mb_offset),
                         s_stats.last_value,
                         reg_info.mb_offset, reg_info.size);

                if (change_callback) {
                    change_callback(&holding_reg_params);
                }
            }
            // === ЧТЕНИЕ МАСТЕРОМ ===
            else if (reg_info.type & MB_EVENT_HOLDING_REG_RD) {
                ESP_LOGD(TAG, "Modbus read: offset %d, size %d",
                         reg_info.mb_offset, reg_info.size);
                if (change_callback) {
                    change_callback(&holding_reg_params);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ============================================================
// ===== ИНИЦИАЛИЗАЦИЯ MODBUS RTU SLAVE =====
// ============================================================
esp_err_t modbus_init(void)
{
    ESP_LOGI(TAG, "Initializing Modbus RTU slave...");
    ESP_LOGI(TAG, "  UART%d, TXD=%d, RXD=%d, RTS=%d, baud=%d, UID=%d",
             RS485_UART_NUM, RS485_TXD_PIN, RS485_RXD_PIN,
             RS485_RTS_PIN, RS485_BAUD_RATE, RS485_SLAVE_UID);

    // ===== UART1 =====
    uart_config_t uart_config = {
        .baud_rate = RS485_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 122,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_param_config(RS485_UART_NUM, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(RS485_UART_NUM, RS485_TXD_PIN, RS485_RXD_PIN,
                                 RS485_RTS_PIN, UART_PIN_NO_CHANGE));

    // ===== MODBUS RTU SLAVE =====
    mb_communication_info_t comm_config = {
        .ser_opts.port = RS485_UART_NUM,
        .ser_opts.mode = MB_RTU,
        .ser_opts.baudrate = RS485_BAUD_RATE,
        .ser_opts.parity = MB_PARITY_NONE,
        .ser_opts.uid = RS485_SLAVE_UID,
        .ser_opts.data_bits = UART_DATA_8_BITS,
        .ser_opts.stop_bits = UART_STOP_BITS_1,
        .ser_opts.response_tout_ms = 1000,
    };

    esp_err_t ret = mbc_slave_create_serial(&comm_config, &mbc_slave_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create Modbus slave: %s", esp_err_to_name(ret));
        return ret;
    }

    // ===== РЕГИСТРИРУЕМ 4 HOLDING-РЕГИСТРА (адреса 1-4) =====
    mb_register_area_descriptor_t reg_area = {0};
    reg_area.type = MB_PARAM_HOLDING;
    reg_area.start_offset = 1;          // Адресация с 1
    reg_area.address = (void *)&holding_reg_params;
    reg_area.size = sizeof(holding_reg_params_t);
    reg_area.access = MB_ACCESS_RW;

    ret = mbc_slave_set_descriptor(mbc_slave_handle, reg_area);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set register descriptor: %s", esp_err_to_name(ret));
        return ret;
    }

    // ===== ПОЛУДУПЛЕКСНЫЙ РЕЖИМ RS485 =====
    ESP_ERROR_CHECK(uart_set_mode(RS485_UART_NUM, UART_MODE_RS485_HALF_DUPLEX));

    ret = mbc_slave_start(mbc_slave_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Modbus slave: %s", esp_err_to_name(ret));
        return ret;
    }

    modbus_running = true;

    xTaskCreate(modbus_event_task, "modbus_evt", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Modbus RTU Slave initialized");
    ESP_LOGI(TAG, "Slave address: %d", RS485_SLAVE_UID);
    ESP_LOGI(TAG, "Register 1 (Screen2 ARC)  = %d (%.1f C)",
             holding_reg_params.screen2.arc_value,
             holding_reg_params.screen2.arc_value / 10.0);
    ESP_LOGI(TAG, "Register 2 (Screen2 HEAT) = %d", holding_reg_params.screen2.heat_state);
    ESP_LOGI(TAG, "Register 3 (Screen3 ARC)  = %d (%.1f C)",
             holding_reg_params.screen3.arc_value,
             holding_reg_params.screen3.arc_value / 10.0);
    ESP_LOGI(TAG, "Register 4 (Screen3 HEAT) = %d", holding_reg_params.screen3.heat_state);
    ESP_LOGI(TAG, "========================================");

    return ESP_OK;
}

// ============================================================
// ===== ПУБЛИЧНЫЕ ФУНКЦИИ =====
// ============================================================
bool modbus_is_running(void)
{
    return modbus_running;
}

void modbus_register_callback(modbus_change_callback_t callback)
{
    change_callback = callback;
}

holding_reg_params_t* modbus_get_registers(void)
{
    return &holding_reg_params;
}

void modbus_get_stats(modbus_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

// ===== ОБНОВЛЕНИЕ ИЗ UI (SCREEN 2) =====
void modbus_update_screen2_arc(uint16_t value)
{
    if (value >= 150 && value <= 360) {
        holding_reg_params.screen2.arc_value = value;
        ESP_LOGI(TAG, "Screen2 ARC updated to %d (%.1f C)", value, value / 10.0);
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

// ===== ОБНОВЛЕНИЕ ИЗ UI (SCREEN 3) =====
void modbus_update_screen3_arc(uint16_t value)
{
    if (value >= 150 && value <= 360) {
        holding_reg_params.screen3.arc_value = value;
        ESP_LOGI(TAG, "Screen3 ARC updated to %d (%.1f C)", value, value / 10.0);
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
