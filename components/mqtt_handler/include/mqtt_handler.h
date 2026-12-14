/*
 * mqtt_handler.h
 *
 * MQTT Handler for ESP32-P4
 * Public API for MQTT management
 */

#ifndef MQTT_HANDLER_H
#define MQTT_HANDLER_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

// ===== КОНФИГУРАЦИЯ =====
#ifndef CONFIG_MQTT_BROKER_PORT
#define CONFIG_MQTT_BROKER_PORT 1883
#endif

#ifndef CONFIG_MQTT_KEEPALIVE
#define CONFIG_MQTT_KEEPALIVE 60
#endif

// ===== ТИПЫ CALLBACK =====
typedef void (*mqtt_connection_callback_t)(bool connected);

// ===== NVS ФУНКЦИИ =====
esp_err_t mqtt_save_credentials(const char *broker, const char *username, const char *password, const char *client_id);
esp_err_t mqtt_load_credentials(char *broker, size_t broker_len, char *username, size_t user_len, char *password, size_t pass_len, char *client_id, size_t id_len);
esp_err_t mqtt_clear_credentials(void);

// ===== ОСНОВНЫЕ ФУНКЦИИ =====
void mqtt_init(void);
void mqtt_publish(const char *topic, const char *message, int qos, int retain);
void mqtt_publish_wifi_info(const char *ip, const char *ssid, int rssi);
bool mqtt_is_connected(void);
void mqtt_start_publish_task(void);
void mqtt_stop(void);
void mqtt_reconnect(void);
void mqtt_connect_with_params(const char *broker, const char *username, const char *password, const char *client_id);

// ===== ФУНКЦИИ ДЛЯ РЕГИСТРАЦИИ CALLBACK =====
void mqtt_register_connection_callback(mqtt_connection_callback_t callback);

// ===== ФУНКЦИИ ДЛЯ UI =====
void mqtt_connect_from_ui(const char *ip, const char *login, const char *password, const char *id);
void mqtt_disconnect_from_ui(void);
bool mqtt_has_credentials(void);
void mqtt_set_started(bool started);
bool mqtt_is_started(void);
const char* mqtt_get_topic_prefix(void);

#ifdef __cplusplus
}
#endif

#endif // MQTT_HANDLER_H