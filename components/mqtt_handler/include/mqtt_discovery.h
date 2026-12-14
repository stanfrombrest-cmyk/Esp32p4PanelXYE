/*
 * mqtt_discovery.h
 *
 * Home Assistant MQTT Discovery for ESP32-P4
 */

#ifndef MQTT_DISCOVERY_H
#define MQTT_DISCOVERY_H

#include "mqtt_handler.h"

#ifdef __cplusplus
extern "C" {
#endif

// Структура для конфигурации кнопки в HA
typedef struct {
    char name[32];
    char unique_id[32];
    char device_class[16];
    char entity_category[16];
} ha_button_config_t;

void mqtt_send_discovery_for_button(int button_id, const ha_button_config_t *config);
void mqtt_send_discovery_for_device(void);

// ===== ФУНКЦИИ ДЛЯ ТЕРМОСТАТА =====
void mqtt_send_discovery_thermostat(void);
void mqtt_publish_thermostat_data(float temperature, float humidity, const char *mode);

#ifdef __cplusplus
}
#endif

#endif // MQTT_DISCOVERY_H