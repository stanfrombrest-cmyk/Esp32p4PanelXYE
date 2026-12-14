#ifndef BLE_HANDLER_H
#define BLE_HANDLER_H

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// ===== СТРУКТУРА ДАННЫХ ДАТЧИКА =====
typedef struct {
    char name[32];
    char addr[18];
    int rssi;
    float temperature;
    float humidity;
    int battery;
    bool has_data;
} ble_sensor_data_t;

// ===== UUID ДЛЯ LYWSD03MMC =====
#define UUID_SERVICE_LYWSD    0x181A  // Environmental Sensing
#define UUID_CHAR_TEMP        0x2A6E  // Temperature
#define UUID_CHAR_HUMID       0x2A6F  // Humidity
#define UUID_CHAR_BATTERY     0x2A19  // Battery Level

// ===== ИНИЦИАЛИЗАЦИЯ =====
esp_err_t ble_handler_init(void);

// ===== СКАНИРОВАНИЕ =====
void ble_start_scan(void);
void ble_stop_scan(void);
bool ble_is_scanning(void);

// ===== ПОДКЛЮЧЕНИЕ =====
void ble_connect(const char *addr, const char *name);
void ble_disconnect(void);
bool ble_is_connected(void);
void ble_connect_selected(const char *addr_str, const char *name);

// ===== УПРАВЛЕНИЕ СПИСКОМ =====
void ble_select_next(void);
void ble_select_prev(void);
const char* ble_get_selected_device(void);
int ble_get_device_count(void);
int ble_get_selected_index(void);

// ===== NVS =====
esp_err_t ble_save_selected_device(const char *addr, const char *name);
esp_err_t ble_load_selected_device(char *addr, size_t addr_len, char *name, size_t name_len);
esp_err_t ble_clear_selected_device(void);

// ===== АВТОПОДКЛЮЧЕНИЕ =====
void ble_auto_connect(void);
void ble_auto_connect_start(void);

// ===== КОЛБЭКИ =====
typedef void (*ble_scan_callback_t)(const char *name, const char *addr, int rssi);
typedef void (*ble_connection_callback_t)(bool connected, const char *addr, const char *name);
typedef void (*ble_status_callback_t)(const char *status, bool is_error);
typedef void (*ble_sensor_data_callback_t)(ble_sensor_data_t *data);

void ble_set_scan_callback(ble_scan_callback_t cb);
void ble_set_connection_callback(ble_connection_callback_t cb);
void ble_set_status_callback(ble_status_callback_t cb);
void ble_set_sensor_data_callback(ble_sensor_data_callback_t cb);

// ===== ПОЛУЧИТЬ ТЕКУЩИЕ ДАННЫЕ С ДАТЧИКА =====
bool ble_get_sensor_data(ble_sensor_data_t *data);

#ifdef __cplusplus
}
#endif

#endif // BLE_HANDLER_H