#ifndef MODBUS_CONTROL_H
#define MODBUS_CONTROL_H

#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// === ДВЕ НЕЗАВИСИМЫХ СТРУКТУРЫ ===
typedef struct {
    uint16_t arc_value;      // Регистр 1: уставка Screen2 (150-360)
    uint16_t heat_state;     // Регистр 2: нагреватель Screen2 (0/1)
} screen2_params_t;

typedef struct {
    uint16_t arc_value;      // Регистр 3: уставка Screen3 (150-360)
    uint16_t heat_state;     // Регистр 4: нагреватель Screen3 (0/1)
} screen3_params_t;

// === ОДНА ОБЩАЯ СТРУКТУРА ===
typedef struct {
    screen2_params_t screen2;
    screen3_params_t screen3;
} holding_reg_params_t;

// Тип callback функции
typedef void (*modbus_change_callback_t)(holding_reg_params_t *params);

// Основные функции
esp_err_t modbus_init(void);
void modbus_register_callback(modbus_change_callback_t callback);
holding_reg_params_t* modbus_get_registers(void);

// Функции обновления (из UI)
void modbus_update_screen2_arc(uint16_t value);
void modbus_update_screen2_heat(uint8_t state);
void modbus_update_screen3_arc(uint16_t value);
void modbus_update_screen3_heat(uint8_t state);

#ifdef __cplusplus
}
#endif

#endif // MODBUS_CONTROL_H