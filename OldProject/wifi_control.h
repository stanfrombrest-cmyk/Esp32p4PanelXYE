#ifndef WIFI_CONTROL_H
#define WIFI_CONTROL_H

#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

// Структура для хранения информации о Wi-Fi
typedef struct {
    char ip[16];
    char mac[18];
    char ssid[33];
    uint8_t connected;
    uint8_t got_ip;
} wifi_info_t;

/**
 * @brief Инициализация Wi-Fi в режиме станции (через ESP32-C6)
 * @return ESP_OK при успехе, иначе код ошибки
 */
esp_err_t wifi_init_sta(void);

/**
 * @brief Получение информации о Wi-Fi подключении
 * @return Указатель на структуру с информацией
 */
wifi_info_t* wifi_get_info(void);

/**
 * @brief Проверка подключения Wi-Fi
 * @return true если подключен, false если нет
 */
bool wifi_is_connected(void);

/**
 * @brief Отключение Wi-Fi
 * @return ESP_OK при успехе
 */
esp_err_t wifi_disconnect(void);

/**
 * @brief Получение RSSI (уровень сигнала)
 * @return RSSI в dBm
 */
int wifi_get_rssi(void);

#ifdef __cplusplus
}
#endif

#endif // WIFI_CONTROL_H