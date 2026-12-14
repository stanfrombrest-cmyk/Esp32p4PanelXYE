/*
 * mqtt_discovery_thermostat.c
 *
 * Home Assistant MQTT Discovery for Thermostat
 * ESP32-P4
 */

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "cJSON.h"
#include "mqtt_handler.h"

static const char *TAG = "MQTT_THERMOSTAT";

// ===== ОТПРАВКА DISCOVERY ДЛЯ ТЕРМОСТАТА =====
void mqtt_send_discovery_thermostat(void)
{
    const char *prefix = mqtt_get_topic_prefix();
    if (prefix == NULL || strlen(prefix) == 0) {
        ESP_LOGE(TAG, "Topic prefix is empty!");
        return;
    }
    
    char discovery_topic[256];
    char state_topic[128];
    char command_topic[128];
    char current_temp_topic[128];
    char current_hum_topic[128];
    char mode_topic[128];
    char mode_command_topic[128];
    
    // Формируем топики
    snprintf(state_topic, sizeof(state_topic), "%s/thermostat/state", prefix);
    snprintf(command_topic, sizeof(command_topic), "%s/thermostat/cmd", prefix);
    snprintf(current_temp_topic, sizeof(current_temp_topic), "%s/thermostat/temperature", prefix);
    snprintf(current_hum_topic, sizeof(current_hum_topic), "%s/thermostat/humidity", prefix);
    snprintf(mode_topic, sizeof(mode_topic), "%s/thermostat/mode", prefix);
    snprintf(mode_command_topic, sizeof(mode_command_topic), "%s/thermostat/mode/cmd", prefix);
    
    snprintf(discovery_topic, sizeof(discovery_topic),
             "homeassistant/climate/%s_thermostat/config", prefix);
    
    // ===== ФОРМИРУЕМ ИМЯ =====
    char device_name[64];
    snprintf(device_name, sizeof(device_name), "Panel %s Thermostat", prefix);
    
    char unique_id[64];
    snprintf(unique_id, sizeof(unique_id), "%s_thermostat", prefix);
    
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Sending Thermostat Discovery to HA");
    ESP_LOGI(TAG, "  Discovery topic: %s", discovery_topic);
    ESP_LOGI(TAG, "  Topic prefix: %s", prefix);
    ESP_LOGI(TAG, "  Device name: %s", device_name);
    ESP_LOGI(TAG, "========================================");
    
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        ESP_LOGE(TAG, "Failed to create JSON object");
        return;
    }
    
    // ===== ОСНОВНЫЕ ПАРАМЕТРЫ С ДИНАМИЧЕСКИМ ИМЕНЕМ =====
    cJSON_AddStringToObject(root, "name", device_name);
    cJSON_AddStringToObject(root, "unique_id", unique_id);
    cJSON_AddStringToObject(root, "state_topic", state_topic);
    cJSON_AddStringToObject(root, "command_topic", command_topic);
    cJSON_AddStringToObject(root, "current_temperature_topic", current_temp_topic);
    cJSON_AddStringToObject(root, "current_humidity_topic", current_hum_topic);
    cJSON_AddStringToObject(root, "mode_state_topic", mode_topic);
    cJSON_AddStringToObject(root, "mode_command_topic", mode_command_topic);
    
    // Режимы
    cJSON *modes = cJSON_CreateArray();
    cJSON_AddItemToArray(modes, cJSON_CreateString("off"));
    cJSON_AddItemToArray(modes, cJSON_CreateString("heat"));
    cJSON_AddItemToArray(modes, cJSON_CreateString("cool"));
    cJSON_AddItemToArray(modes, cJSON_CreateString("auto"));
    cJSON_AddItemToObject(root, "modes", modes);
    
    // Температура
    cJSON_AddNumberToObject(root, "min_temp", 15);
    cJSON_AddNumberToObject(root, "max_temp", 35);
    cJSON_AddNumberToObject(root, "temp_step", 0.5);
    
    // ===== УСТРОЙСТВО С ДИНАМИЧЕСКИМ ИДЕНТИФИКАТОРОМ =====
    cJSON *device = cJSON_CreateObject();
    cJSON_AddStringToObject(device, "identifiers", prefix);
    
    char device_name_full[64];
    snprintf(device_name_full, sizeof(device_name_full), "ESP32-P4 Panel %s", prefix);
    cJSON_AddStringToObject(device, "name", device_name_full);
    
    cJSON_AddStringToObject(device, "model", "ESP32-P4-WiFi6");
    cJSON_AddStringToObject(device, "manufacturer", "Espressif");
    cJSON_AddStringToObject(device, "sw_version", "1.0.0");
    cJSON_AddItemToObject(root, "device", device);
    
    // Availability
    char status_topic[128];
    snprintf(status_topic, sizeof(status_topic), "%s/status", prefix);
    cJSON *availability = cJSON_CreateArray();
    cJSON *avail = cJSON_CreateObject();
    cJSON_AddStringToObject(avail, "topic", status_topic);
    cJSON_AddStringToObject(avail, "payload_available", "online");
    cJSON_AddStringToObject(avail, "payload_not_available", "offline");
    cJSON_AddItemToArray(availability, avail);
    cJSON_AddItemToObject(root, "availability", availability);
    
    // Конвертируем в строку и публикуем
    char *json_str = cJSON_Print(root);
    if (json_str) {
        mqtt_publish(discovery_topic, json_str, 1, 1);
        ESP_LOGI(TAG, "✅ Thermostat discovery published!");
        ESP_LOGI(TAG, "  Name: %s", device_name);
        ESP_LOGI(TAG, "  Topic: %s", prefix);
        free(json_str);
    } else {
        ESP_LOGE(TAG, "Failed to print JSON");
    }
    
    cJSON_Delete(root);
}

// ===== ПУБЛИКАЦИЯ ДАННЫХ ТЕРМОСТАТА =====
void mqtt_publish_thermostat_data(float temperature, float humidity, const char *mode)
{
    if (!mqtt_is_connected()) {
        ESP_LOGW(TAG, "MQTT not connected, cannot publish thermostat data");
        return;
    }
    
    const char *prefix = mqtt_get_topic_prefix();
    if (prefix == NULL || strlen(prefix) == 0) {
        ESP_LOGE(TAG, "Topic prefix is empty!");
        return;
    }
    
    // Публикуем температуру
    char temp_topic[128];
    snprintf(temp_topic, sizeof(temp_topic), "%s/thermostat/temperature", prefix);
    char temp_str[16];
    snprintf(temp_str, sizeof(temp_str), "%.1f", temperature);
    mqtt_publish(temp_topic, temp_str, 1, 1);
    
    // Публикуем влажность
    char hum_topic[128];
    snprintf(hum_topic, sizeof(hum_topic), "%s/thermostat/humidity", prefix);
    char hum_str[16];
    snprintf(hum_str, sizeof(hum_str), "%.1f", humidity);
    mqtt_publish(hum_topic, hum_str, 1, 1);
    
    // Публикуем состояние
    char state_topic[128];
    snprintf(state_topic, sizeof(state_topic), "%s/thermostat/state", prefix);
    cJSON *state = cJSON_CreateObject();
    cJSON_AddNumberToObject(state, "temperature", temperature);
    cJSON_AddNumberToObject(state, "humidity", humidity);
    cJSON_AddStringToObject(state, "mode", mode ? mode : "off");
    
    char *json_str = cJSON_Print(state);
    if (json_str) {
        mqtt_publish(state_topic, json_str, 1, 1);
        free(json_str);
    }
    cJSON_Delete(state);
    
    ESP_LOGI(TAG, "📤 Thermostat [%s]: %.1f°C, %.1f%%, mode: %s", 
             prefix, temperature, humidity, mode ? mode : "off");
}