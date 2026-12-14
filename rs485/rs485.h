/*
 * rs485.h - RS485 and Modbus RTU Slave component
 * ESP32-P4 with Waveshare panel
 * UART: UART_NUM_1, TX=47, RX=48, Baud=9600
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Modbus holding registers structure
 * Address 1: ARC value (150-360)
 * Address 2: HEAT state (0/1)
 */
typedef struct {
    uint16_t arc_value;      // Регистр 1: значение арки (150-360)
    uint16_t heat_state;     // Регистр 2: состояние нагревателя (0/1)
} modbus_registers_t;

/**
 * @brief Initialize RS485 power and Modbus RTU slave
 * @return ESP_OK on success
 */
esp_err_t rs485_init(void);

/**
 * @brief Deinitialize RS485 and Modbus
 * @return ESP_OK on success
 */
esp_err_t rs485_deinit(void);

/**
 * @brief Update ARC value (register 1)
 * @param value ARC value (150-360)
 */
void rs485_update_arc(uint16_t value);

/**
 * @brief Update HEAT state (register 2)
 * @param state 0 = OFF, 1 = ON
 */
void rs485_update_heat(uint8_t state);

/**
 * @brief Get pointer to Modbus registers
 * @return Pointer to registers structure
 */
modbus_registers_t* rs485_get_registers(void);

/**
 * @brief Check if RS485 is initialized
 * @return true if initialized
 */
bool rs485_is_initialized(void);

/**
 * @brief Set callback for register changes
 * @param cb Callback function
 */
typedef void (*rs485_registers_cb_t)(modbus_registers_t *regs);
void rs485_set_registers_callback(rs485_registers_cb_t cb);

#ifdef __cplusplus
}
#endif