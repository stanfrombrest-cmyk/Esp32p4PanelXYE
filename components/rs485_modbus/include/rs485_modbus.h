/*
 * rs485_modbus.h
 *
 * RS485 + Modbus RTU slave для ESP32-P4-86-Panel-ETH-2RO
 * (объединение modbus_control + rs485_control из OldProject)
 *
 * Железо (по wiki Waveshare):
 *   RS485 TXD = GPIO47, RXD = GPIO48 (питаются от LDO VO4, 3.3V!)
 *   Направление у трансивера - автоматическое (THVD1406DR)
 *
 * ВАЖНО: НЕ используйте GPIO16 как RTS! На этой плате GPIO16 - это
 * линия SDIO D2 к ESP32-C6 (WiFi через ESP-Hosted) - дёргая её,
 * вы ломаете WiFi.
 */

#ifndef RS485_MODBUS_H
#define RS485_MODBUS_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// ===== РЕГИСТРЫ HOLDING (как в OldProject, совместимо) =====
typedef struct {
    uint16_t arc_value;      // Регистр 1: уставка Screen2 (150-360 => 15.0-36.0 C)
    uint16_t heat_state;     // Регистр 2: нагреватель Screen2 (0/1)
} screen2_params_t;

typedef struct {
    uint16_t arc_value;      // Регистр 3: уставка Screen3 (150-360)
    uint16_t heat_state;     // Регистр 4: нагреватель Screen3 (0/1)
} screen3_params_t;

typedef struct {
    screen2_params_t screen2;
    screen3_params_t screen3;
} holding_reg_params_t;

// ===== СТАТИСТИКА ДЛЯ ТЕСТОВОЙ СТРАНИЦЫ =====
typedef struct {
    uint32_t requests;       // обслуженных запросов с верным CRC (чтения + записи)
    uint32_t writes;         // записи holding-регистров мастером
    uint32_t crc_errors;     // кадров с ошибкой CRC (шум на линии / скорость)
    int32_t  last_offset;    // смещение последнего записанного регистра (0-3, -1 = нет)
    uint32_t last_value;     // значение последнего записанного регистра
    uint32_t last_event_s;   // время последнего события, сек от старта
} modbus_stats_t;

// Тип callback функции
typedef void (*modbus_change_callback_t)(holding_reg_params_t *params);

// ===== ПИТАНИЕ =====
/**
 * @brief Включение питания RS485 (LDO VO4, 3300 mV)
 *        Обязательно вызвать ДО modbus_init()
 */
esp_err_t rs485_power_enable(void);

// ===== MODBUS RTU SLAVE =====
/**
 * @brief Инициализация Modbus RTU slave (UART1, 9600 8N1, UID=1, регистры 1-4)
 */
esp_err_t modbus_init(void);

/** @brief Запущен ли Modbus slave */
bool modbus_is_running(void);

/** @brief Регистрация callback на изменения регистров (из задачи Modbus) */
void modbus_register_callback(modbus_change_callback_t callback);

/** @brief Указатель на область holding-регистров */
holding_reg_params_t* modbus_get_registers(void);

/** @brief Копия статистики для отображения */
void modbus_get_stats(modbus_stats_t *out);

// ===== ОБНОВЛЕНИЕ РЕГИСТРОВ ИЗ UI =====
void modbus_update_screen2_arc(uint16_t value);
void modbus_update_screen2_heat(uint8_t state);
void modbus_update_screen3_arc(uint16_t value);
void modbus_update_screen3_heat(uint8_t state);

#ifdef __cplusplus
}
#endif

#endif // RS485_MODBUS_H
