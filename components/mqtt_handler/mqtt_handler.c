/*
 * mqtt_handler.c
 *
 * MQTT Handler for ESP32-P4
 * Implementation
 *
 * Изменения:
 * - Убраны кнопки/switch discovery
 * - Убран термостат и его discovery
 * - Добавлено надёжное автопереподключение
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "mqtt_client.h"
#include "cJSON.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "mqtt_handler.h"

static const char *TAG = "MQTT";

// ===== NVS =====
#define NVS_NAMESPACE "mqtt"
#define NVS_KEY_BROKER "broker"
#define NVS_KEY_USER   "user"
#define NVS_KEY_PASS   "pass"
#define NVS_KEY_CLIENT "client_id"

// ===== СТАТУС =====
static esp_mqtt_client_handle_t mqtt_client = NULL;
static bool mqtt_connected = false;
static bool mqtt_connecting = false;
static bool mqtt_started = false;
static bool mqtt_tasks_started = false;

// ===== ТЕКУЩИЕ НАСТРОЙКИ =====
char current_broker[128] = {0};
char current_username[64] = {0};
char current_password[64] = {0};
char current_client_id[32] = {0};
char current_topic_prefix[64] = {0};

// ===== CALLBACK ДЛЯ ОБНОВЛЕНИЯ UI =====
static mqtt_connection_callback_t connection_callback = NULL;

// ============================================================
// ===== NVS ФУНКЦИИ =====
// ============================================================

esp_err_t mqtt_save_credentials(const char *broker, const char *username, const char *password, const char *client_id)
{
    if (broker == NULL || username == NULL || password == NULL || client_id == NULL) {
        ESP_LOGE(TAG, "❌ MQTT credentials are NULL");
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "💾 Saving MQTT credentials to NVS...");

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to open NVS: %d", err);
        return err;
    }

    err = nvs_set_str(nvs_handle, NVS_KEY_BROKER, broker);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to save broker: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    err = nvs_set_str(nvs_handle, NVS_KEY_USER, username);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to save username: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    err = nvs_set_str(nvs_handle, NVS_KEY_PASS, password);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to save password: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    err = nvs_set_str(nvs_handle, NVS_KEY_CLIENT, client_id);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to save client_id: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    err = nvs_commit(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to commit NVS: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    nvs_close(nvs_handle);

    ESP_LOGI(TAG, "✅ MQTT credentials saved successfully");
    ESP_LOGI(TAG, "   Broker: %s", broker);
    ESP_LOGI(TAG, "   Username: %s", username);
    ESP_LOGI(TAG, "   Client ID: %s", client_id);

    return ESP_OK;
}

esp_err_t mqtt_load_credentials(char *broker, size_t broker_len, char *username, size_t user_len, char *password, size_t pass_len, char *client_id, size_t id_len)
{
    if (broker == NULL || username == NULL || password == NULL || client_id == NULL) {
        ESP_LOGE(TAG, "❌ MQTT buffers are NULL");
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "📂 Loading MQTT credentials from NVS...");

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "⚠️ NVS namespace not found");
        } else {
            ESP_LOGE(TAG, "❌ Failed to open NVS: %d", err);
        }
        return err;
    }

    size_t size = broker_len;
    err = nvs_get_str(nvs_handle, NVS_KEY_BROKER, broker, &size);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "❌ Failed to load broker: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    size = user_len;
    err = nvs_get_str(nvs_handle, NVS_KEY_USER, username, &size);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "❌ Failed to load username: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    size = pass_len;
    err = nvs_get_str(nvs_handle, NVS_KEY_PASS, password, &size);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "❌ Failed to load password: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    size = id_len;
    err = nvs_get_str(nvs_handle, NVS_KEY_CLIENT, client_id, &size);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "❌ Failed to load client_id: %d", err);
        nvs_close(nvs_handle);
        return err;
    }

    nvs_close(nvs_handle);

    ESP_LOGI(TAG, "✅ MQTT credentials loaded");
    return ESP_OK;
}

esp_err_t mqtt_clear_credentials(void)
{
    ESP_LOGI(TAG, "🗑️ Clearing MQTT credentials from NVS...");

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ Failed to open NVS: %d", err);
        return err;
    }

    nvs_erase_key(nvs_handle, NVS_KEY_BROKER);
    nvs_erase_key(nvs_handle, NVS_KEY_USER);
    nvs_erase_key(nvs_handle, NVS_KEY_PASS);
    nvs_erase_key(nvs_handle, NVS_KEY_CLIENT);
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);

    ESP_LOGI(TAG, "✅ MQTT credentials cleared");
    return ESP_OK;
}

bool mqtt_has_credentials(void)
{
    char broker[128] = {0};
    char username[64] = {0};
    char password[64] = {0};
    char client_id[32] = {0};

    esp_err_t ret = mqtt_load_credentials(broker, sizeof(broker),
                                           username, sizeof(username),
                                           password, sizeof(password),
                                           client_id, sizeof(client_id));
    return (ret == ESP_OK && strlen(broker) > 0 && strlen(client_id) > 0);
}

const char* mqtt_get_topic_prefix(void)
{
    return current_topic_prefix;
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ =====
// ============================================================

static void update_topic_prefix(void)
{
    if (strlen(current_client_id) > 0) {
        snprintf(current_topic_prefix, sizeof(current_topic_prefix), "panel%s", current_client_id);
    } else {
        current_topic_prefix[0] = '\0';
    }
}

// ============================================================
// ===== ОБРАБОТЧИК СОБЫТИЙ MQTT =====
// ============================================================

static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;
    esp_mqtt_client_handle_t client = event->client;

    switch ((esp_mqtt_event_id_t)event_id) {
        case MQTT_EVENT_CONNECTED:
            mqtt_connected = true;
            mqtt_connecting = false;
            mqtt_started = true;
            ESP_LOGI(TAG, "========================================");
            ESP_LOGI(TAG, "✅ MQTT Connected to broker");
            ESP_LOGI(TAG, "  Broker: %s", current_broker);
            ESP_LOGI(TAG, "  User: %s", current_username);
            ESP_LOGI(TAG, "  Client ID: %s", current_client_id);
            ESP_LOGI(TAG, "  Topic prefix: %s", current_topic_prefix);
            ESP_LOGI(TAG, "========================================");

            // Публикуем online-статус
            char status_topic[128];
            snprintf(status_topic, sizeof(status_topic), "%s/status", current_topic_prefix);
            esp_mqtt_client_publish(client, status_topic, "online", 0, 1, 1);

            if (connection_callback != NULL) {
                connection_callback(true);
            }
            break;

        case MQTT_EVENT_DISCONNECTED:
            mqtt_connected = false;
            mqtt_connecting = false;
            ESP_LOGW(TAG, "⚠️ MQTT Disconnected from broker");

            if (connection_callback != NULL) {
                connection_callback(false);
            }
            break;

        case MQTT_EVENT_SUBSCRIBED:
            ESP_LOGI(TAG, "MQTT Subscribed, msg_id=%d", event->msg_id);
            break;

        case MQTT_EVENT_UNSUBSCRIBED:
            ESP_LOGI(TAG, "MQTT Unsubscribed, msg_id=%d", event->msg_id);
            break;

        case MQTT_EVENT_PUBLISHED:
            ESP_LOGI(TAG, "MQTT Published, msg_id=%d", event->msg_id);
            break;

        case MQTT_EVENT_DATA:
            ESP_LOGI(TAG, "MQTT Data received: topic=%.*s data=%.*s",
                     event->topic_len, event->topic,
                     event->data_len, event->data);
            break;

        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "❌ MQTT Error occurred");
            mqtt_connecting = false;
            break;

        default:
            ESP_LOGD(TAG, "MQTT event id: %d", event_id);
            break;
    }
}

// ============================================================
// ===== ПУБЛИЧНЫЕ ФУНКЦИИ =====
// ============================================================

void mqtt_connect_with_params(const char *broker, const char *username, const char *password, const char *client_id)
{
    if (broker == NULL || strlen(broker) == 0) {
        ESP_LOGE(TAG, "❌ Broker is empty!");
        return;
    }

    if (client_id == NULL || strlen(client_id) == 0) {
        ESP_LOGE(TAG, "❌ Client ID is empty!");
        return;
    }

    if (mqtt_connecting) {
        ESP_LOGW(TAG, "Already connecting...");
        return;
    }

    strncpy(current_broker, broker, sizeof(current_broker) - 1);
    current_broker[sizeof(current_broker) - 1] = '\0';

    const char *user = (username && strlen(username) > 0) ? username : NULL;
    const char *pass = (user && password && strlen(password) > 0) ? password : NULL;

    strncpy(current_username, user ? user : "", sizeof(current_username) - 1);
    current_username[sizeof(current_username) - 1] = '\0';

    strncpy(current_password, pass ? pass : "", sizeof(current_password) - 1);
    current_password[sizeof(current_password) - 1] = '\0';

    strncpy(current_client_id, client_id, sizeof(current_client_id) - 1);
    current_client_id[sizeof(current_client_id) - 1] = '\0';

    update_topic_prefix();

    mqtt_save_credentials(broker, user ? user : "", pass ? pass : "", client_id);

    if (mqtt_client != NULL) {
        esp_mqtt_client_stop(mqtt_client);
        esp_mqtt_client_destroy(mqtt_client);
        mqtt_client = NULL;
    }

    mqtt_connected = false;
    mqtt_connecting = true;
    mqtt_started = true;

    static char broker_uri[256];
    snprintf(broker_uri, sizeof(broker_uri), "mqtt://%s:%d", broker, CONFIG_MQTT_BROKER_PORT);

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "📡 Connecting to MQTT broker");
    ESP_LOGI(TAG, "  Broker: %s", broker_uri);
    ESP_LOGI(TAG, "  Username: %s", user ? user : "(none)");
    ESP_LOGI(TAG, "  Client ID: %s", client_id);
    ESP_LOGI(TAG, "  Topic prefix: %s", current_topic_prefix);
    ESP_LOGI(TAG, "========================================");

    esp_mqtt_client_config_t mqtt_cfg = {
        .broker = {
            .address = {
                .uri = broker_uri,
            },
        },
        .credentials = {
            .username = user,
            .client_id = client_id,
            .authentication = {
                .password = pass,
            },
        },
        .session = {
            .keepalive = CONFIG_MQTT_KEEPALIVE,
            .disable_clean_session = false,
        },
        .network = {
            .timeout_ms = 10000,
            .reconnect_timeout_ms = 5000,
            .disable_auto_reconnect = false,
        },
    };

    mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    if (!mqtt_client) {
        ESP_LOGE(TAG, "Failed to initialize MQTT client");
        mqtt_connecting = false;
        return;
    }

    esp_mqtt_client_register_event(mqtt_client, ESP_EVENT_ANY_ID,
                                   mqtt_event_handler, NULL);

    esp_err_t err = esp_mqtt_client_start(mqtt_client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start MQTT client: %s", esp_err_to_name(err));
        esp_mqtt_client_destroy(mqtt_client);
        mqtt_client = NULL;
        mqtt_connecting = false;
        return;
    }

    ESP_LOGI(TAG, "✅ MQTT client started successfully");
}

void mqtt_connect_from_ui(const char *ip, const char *login, const char *password, const char *id)
{
    if (ip == NULL || strlen(ip) == 0) {
        ESP_LOGE(TAG, "❌ IP is empty!");
        if (connection_callback != NULL) {
            connection_callback(false);
        }
        return;
    }

    if (id == NULL || strlen(id) == 0) {
        ESP_LOGE(TAG, "❌ ID is empty!");
        if (connection_callback != NULL) {
            connection_callback(false);
        }
        return;
    }

    ESP_LOGI(TAG, "MQTT Connect from UI: IP=%s, ID=%s", ip, id);
    mqtt_connect_with_params(ip, login, password, id);
}

void mqtt_disconnect_from_ui(void)
{
    ESP_LOGI(TAG, "MQTT Disconnect from UI");
    mqtt_stop();
    mqtt_started = false;
    mqtt_connecting = false;
    mqtt_connected = false;
    if (connection_callback != NULL) {
        connection_callback(false);
    }
}

void mqtt_set_started(bool started)
{
    mqtt_started = started;
    ESP_LOGI(TAG, "MQTT started flag: %s", started ? "true" : "false");
}

bool mqtt_is_started(void)
{
    return mqtt_started;
}


void mqtt_init(void)
{
    memset(current_broker, 0, sizeof(current_broker));
    memset(current_username, 0, sizeof(current_username));
    memset(current_password, 0, sizeof(current_password));
    memset(current_client_id, 0, sizeof(current_client_id));
    memset(current_topic_prefix, 0, sizeof(current_topic_prefix));

    esp_err_t ret = mqtt_load_credentials(current_broker, sizeof(current_broker),
                                           current_username, sizeof(current_username),
                                           current_password, sizeof(current_password),
                                           current_client_id, sizeof(current_client_id));

    if (ret == ESP_OK && strlen(current_broker) > 0 && strlen(current_client_id) > 0) {
        update_topic_prefix();
        ESP_LOGI(TAG, "📂 Found saved MQTT credentials, connecting automatically...");
        mqtt_connect_with_params(current_broker,
                                 current_username,
                                 current_password,
                                 current_client_id);
    } else {
        ESP_LOGI(TAG, "ℹ️ No saved MQTT credentials, waiting for user input");
        mqtt_started = false;
    }
}

void mqtt_publish(const char *topic, const char *message, int qos, int retain)
{
    if (!mqtt_client || !mqtt_connected) {
        ESP_LOGW(TAG, "MQTT not connected, cannot publish");
        return;
    }

    int msg_id = esp_mqtt_client_publish(mqtt_client, topic, message, 0, qos, retain);
    if (msg_id < 0) {
        ESP_LOGE(TAG, "Failed to publish to %s", topic);
    } else {
        ESP_LOGD(TAG, "Published to %s: %s (qos=%d, retain=%d, id=%d)",
                 topic, message, qos, retain, msg_id);
    }
}

void mqtt_publish_wifi_info(const char *ip, const char *ssid, int rssi)
{
    if (!mqtt_connected || strlen(current_topic_prefix) == 0) {
        ESP_LOGW(TAG, "MQTT not connected, cannot publish WiFi info");
        return;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        ESP_LOGE(TAG, "Failed to create JSON object");
        return;
    }

    cJSON_AddStringToObject(root, "ip", ip ? ip : "");
    cJSON_AddStringToObject(root, "ssid", ssid ? ssid : "");
    cJSON_AddNumberToObject(root, "rssi", rssi);
    cJSON_AddNumberToObject(root, "uptime", (double)(esp_timer_get_time() / 1000000));

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON_AddStringToObject(root, "mac", mac_str);

    char *json_str = cJSON_Print(root);
    if (json_str) {
        char topic[128];
        snprintf(topic, sizeof(topic), "%s/status", current_topic_prefix);
        mqtt_publish(topic, json_str, 1, 1);
        free(json_str);
    }
    cJSON_Delete(root);
}

bool mqtt_is_connected(void)
{
    return mqtt_connected;
}

void mqtt_reconnect(void)
{
    if (!mqtt_started) {
        ESP_LOGW(TAG, "MQTT not started, cannot reconnect");
        return;
    }

    if (mqtt_client) {
        ESP_LOGI(TAG, "MQTT manual reconnect requested...");
        esp_err_t err = esp_mqtt_client_reconnect(mqtt_client);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Failed to trigger reconnect: %s", esp_err_to_name(err));
        }
    } else {
        ESP_LOGW(TAG, "MQTT client not initialized, cannot reconnect");
    }
}

void mqtt_stop(void)
{
    if (mqtt_client) {
        esp_mqtt_client_stop(mqtt_client);
        esp_mqtt_client_destroy(mqtt_client);
        mqtt_client = NULL;
        mqtt_connected = false;
        mqtt_connecting = false;
        ESP_LOGI(TAG, "MQTT stopped");
    }
}

void mqtt_register_connection_callback(mqtt_connection_callback_t callback)
{
    connection_callback = callback;
    ESP_LOGI(TAG, "Connection callback registered");
}

// ============================================================
// ===== ЗАДАЧА ПЕРИОДИЧЕСКОЙ ПУБЛИКАЦИИ =====
// ============================================================

static void mqtt_publish_task(void *pvParameters)
{
    TickType_t last_wake_time = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(20000);

    ESP_LOGI(TAG, "MQTT publish task started (period: 20s)");

    while (1) {
        vTaskDelayUntil(&last_wake_time, period);

        if (mqtt_connected && mqtt_client && strlen(current_topic_prefix) > 0) {
            char topic[128];
            snprintf(topic, sizeof(topic), "%s/status", current_topic_prefix);
            mqtt_publish(topic, "online", 1, 1);
        }
    }
    vTaskDelete(NULL);
}

// ============================================================
// ===== ЗАДАЧА АВТОПЕРЕПОДКЛЮЧЕНИЯ =====
// ============================================================
// Если MQTT был запущен, но потерял соединение — принудительно
// дёргаем esp_mqtt_client_reconnect каждые 5 секунд.
// Это страховка поверх встроенного auto-reconnect клиента.
static void mqtt_reconnect_task(void *pvParameters)
{
    ESP_LOGI(TAG, "MQTT reconnect task started");

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));

        if (mqtt_started && !mqtt_connected && !mqtt_connecting && mqtt_client != NULL) {
            ESP_LOGW(TAG, "MQTT is down, attempting reconnect...");
            esp_err_t err = esp_mqtt_client_reconnect(mqtt_client);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Reconnect trigger failed: %s", esp_err_to_name(err));
            }
        }
    }
    vTaskDelete(NULL);
}

void mqtt_start_publish_task(void)
{
    if (mqtt_tasks_started) {
        return;
    }

    xTaskCreate(mqtt_publish_task, "mqtt_publish", 4096, NULL, 5, NULL);
    xTaskCreate(mqtt_reconnect_task, "mqtt_reconnect", 4096, NULL, 4, NULL);
    mqtt_tasks_started = true;

    ESP_LOGI(TAG, "MQTT tasks created");
}