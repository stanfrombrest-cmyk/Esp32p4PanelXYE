/*
 * mqtt_discovery.c
 *
 * Home Assistant MQTT Discovery for ESP32-P4
 * Currently disabled - ready for future use
 */

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "cJSON.h"
#include "sdkconfig.h"

#include "mqtt_handler.h"
#include "mqtt_discovery.h"   // <-- РАСКОММЕНТИРОВАТЬ

static const char *TAG = "MQTT_DISCOVERY";

// ===== КОНФИГУРАЦИЯ КНОПОК (заглушка) =====
// Временно закомментировано, т.к. не используется
/*
static const ha_button_config_t button_configs[BUTTON_COUNT] = {
    {
        .name = "Switch 1",
        .unique_id = "switch_1",
        .device_class = "switch",
        .entity_category = "config"
    },
    {
        .name = "Switch 2",
        .unique_id = "switch_2",
        .device_class = "switch",
        .entity_category = "config"
    },
    {
        .name = "Switch 3",
        .unique_id = "switch_3",
        .device_class = "switch",
        .entity_category = "config"
    }
};
*/

// ===== ОТПРАВКА DISCOVERY ДЛЯ ОДНОЙ КНОПКИ (заглушка) =====

void mqtt_send_discovery_for_button(int button_id, const ha_button_config_t *config)
{
    // Функция отключена - будет реализована позже
    ESP_LOGW(TAG, "Discovery is currently disabled (button %d)", button_id);
    
    // Просто логируем, что могли бы отправить
    if (config) {
        ESP_LOGI(TAG, "Would send discovery for: %s (ID: %s)", 
                 config->name, config->unique_id);
    }
}

// ===== ОТПРАВКА DISCOVERY ДЛЯ ВСЕХ УСТРОЙСТВ (заглушка) =====

void mqtt_send_discovery_for_device(void)
{
    // Функция отключена - будет реализована позже
    ESP_LOGW(TAG, "Device discovery is currently disabled");
    ESP_LOGI(TAG, "Would send discovery for %d switches", BUTTON_COUNT);
}