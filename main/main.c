#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"

// UI
#include "ui.h"
#include "ui_handler.h"

// LVGL
#include "lvgl.h"
#include "esp_lvgl_port.h"

// BSP
#include "bsp/esp32_p4_wifi6_touch_lcd_4b.h"

// WiFi
#include "wifi_manager.h"

// BLE
#include "ble_handler.h"

// MQTT
#include "mqtt_handler.h"

// Ethernet
#include "ethernet.h"

// RS485 Modbus
#include "rs485_modbus.h"

static const char *TAG = "MAIN";

// ============================================================
// ===== СОБЫТИЯ СЕТИ ДЛЯ ОТДЕЛЬНОЙ ЗАДАЧИ =====
// ============================================================
typedef enum {
    NET_EVENT_ETH_UP = 1,
    NET_EVENT_ETH_DOWN,
    NET_EVENT_WIFI_UP,
} net_event_t;

static QueueHandle_t s_net_queue = NULL;

static bool s_ethernet_active = false;
static bool s_wifi_fallback   = false;

// ============================================================
// ===== ПРОТОТИПЫ =====
// ============================================================
static void on_ethernet_connected(const char *ip, const char *mac);
static void on_ethernet_disconnected(void);
static void on_wifi_connected(const char *ip, const char *ssid, int rssi);
static void network_task(void *arg);
static void try_wifi_reconnect(void);
static void mqtt_reconnect_from_nvs(void);
static void on_modbus_registers_changed(holding_reg_params_t *params);

// ============================================================
// ===== КОЛБЭКИ BLE (как было) =====
// ============================================================
static void on_scan_result(const char *name, const char *addr, int rssi) {
    ESP_LOGI(TAG, "Scan: %s (%s) RSSI=%d", name, addr, rssi);
    if (lvgl_port_lock(pdMS_TO_TICKS(200))) {
        ui_add_ble_device(name, addr, rssi);
        lvgl_port_unlock();
    }
}

static void on_connection_change(bool connected, const char *addr, const char *name) {
    ESP_LOGI(TAG, "Connection: %s %s (%s)",
             connected ? "OK" : "DISCONNECT",
             name ? name : "",
             addr ? addr : "");
    if (lvgl_port_lock(pdMS_TO_TICKS(200))) {
        if (connected) {
            ui_update_ble_status(name ? name : "CONNECTED", true);
            if (addr != NULL && name != NULL) {
                esp_err_t save_err = ble_save_selected_device(addr, name);
                if (save_err == ESP_OK) {
                    ESP_LOGI(TAG, "BLE device saved to NVS: %s (%s)", name, addr);
                } else {
                    ESP_LOGW(TAG, "Failed to save BLE device to NVS: %s",
                             esp_err_to_name(save_err));
                }
            }
        } else {
            ui_update_ble_status("DISCONNECTED", false);
        }
        lvgl_port_unlock();
    }
}

static void on_status_change(const char *status, bool is_error) {
    ESP_LOGI(TAG, "Status: [%s] %s", is_error ? "ERROR" : "OK", status);
    if (lvgl_port_lock(pdMS_TO_TICKS(200))) {
        ui_update_ble_status_text(status, is_error);
        lvgl_port_unlock();
    }
}

static void on_sensor_data(ble_sensor_data_t *data) {
    ESP_LOGI(TAG, "Sensor: T=%.1f H=%.1f B=%d%%",
             data->temperature, data->humidity, data->battery);
    if (lvgl_port_lock(pdMS_TO_TICKS(200))) {
        ui_update_temperature(data->temperature, data->humidity);
        lvgl_port_unlock();
    }
}


// ============================================================
// ===== КОЛБЭК MODBUS (из задачи modbus_evt) =====
// ============================================================
static void on_modbus_registers_changed(holding_reg_params_t *params)
{
    ESP_LOGI(TAG, "Modbus regs: R1=%u R2=%u R3=%u R4=%u",
             params->screen2.arc_value, params->screen2.heat_state,
             params->screen3.arc_value, params->screen3.heat_state);
    ui_rs485_refresh();
}

// ============================================================
// ===== КОЛБЭК MQTT =====
// ============================================================
static void on_mqtt_connection(bool connected) {
    ESP_LOGI(TAG, "MQTT: %s", connected ? "CONNECTED" : "DISCONNECTED");
    ui_update_mqtt_status(connected, NULL);
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ =====
// ============================================================
static void mqtt_reconnect_from_nvs(void)
{
    char broker[128] = {0};
    char user[64]     = {0};
    char pass[64]     = {0};
    char client_id[32] = {0};

    if (mqtt_load_credentials(broker, sizeof(broker),
                              user, sizeof(user),
                              pass, sizeof(pass),
                              client_id, sizeof(client_id)) == ESP_OK &&
        strlen(broker) > 0 && strlen(client_id) > 0) {
        ESP_LOGI(TAG, "Reconnecting MQTT...");
        mqtt_connect_with_params(broker, user, pass, client_id);
    } else {
        ESP_LOGW(TAG, "No MQTT credentials saved, skipping MQTT reconnect");
    }
}

static void try_wifi_reconnect(void)
{
    char ssid[32] = {0};
    char pass[64] = {0};

    if (!wifi_manager_load_credentials(ssid, sizeof(ssid),
                                       pass, sizeof(pass))) {
        ESP_LOGW(TAG, "No WiFi credentials, cannot auto-reconnect");
        return;
    }

    // Даём Ethernet полностью освободить стек
    vTaskDelay(pdMS_TO_TICKS(500));

    for (int attempt = 1; attempt <= 5; attempt++) {
        ESP_LOGI(TAG, "WiFi reconnect attempt %d/5", attempt);
        esp_err_t err = wifi_manager_connect(ssid, pass);

        if (err == ESP_OK) {
            ESP_LOGI(TAG, "WiFi connect started successfully");
            return;
        }

        if (err == ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "WiFi already started, waiting for connection...");
            return;
        }

        ESP_LOGW(TAG, "WiFi reconnect attempt %d failed: %s",
                 attempt, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

// ============================================================
// ===== ОТДЕЛЬНАЯ ЗАДАЧА ДЛЯ ПЕРЕКЛЮЧЕНИЯ СЕТИ =====
// ============================================================
static void network_task(void *arg)
{
    net_event_t evt;

    while (1) {
        if (xQueueReceive(s_net_queue, &evt, portMAX_DELAY) == pdPASS) {
            switch (evt) {
                case NET_EVENT_ETH_UP:
                    // Ethernet стал основным — отключаем WiFi
                    ESP_LOGI(TAG, "Network task: switching to Ethernet");
                    wifi_manager_disconnect();
                    mqtt_reconnect_from_nvs();
                    break;

                case NET_EVENT_ETH_DOWN:
                    // Ethernet пропал — включаем WiFi
                    ESP_LOGI(TAG, "Network task: switching to WiFi fallback");
                    try_wifi_reconnect();
                    break;

                case NET_EVENT_WIFI_UP:
                    // WiFi поднялся после fallback — переподключаем MQTT
                    ESP_LOGI(TAG, "Network task: WiFi is up, reconnecting MQTT");
                    mqtt_reconnect_from_nvs();
                    break;

                default:
                    break;
            }
        }
    }
}

// ============================================================
// ===== КОЛБЭКИ ETHERNET (только отправка событий) =====
// ============================================================
static void on_ethernet_connected(const char *ip, const char *mac)
{
    ESP_LOGI(TAG, "Ethernet Connected: IP=%s MAC=%s", ip, mac);

    s_ethernet_active = true;
    s_wifi_fallback   = false;

    // UI обновляем прямо здесь (без блокировки сети)
    ui_update_ethernet_status(ip, mac);

    net_event_t evt = NET_EVENT_ETH_UP;
    xQueueSend(s_net_queue, &evt, 0);
}

static void on_ethernet_disconnected(void)
{
    ESP_LOGW(TAG, "Ethernet Disconnected");

    s_ethernet_active = false;
    s_wifi_fallback   = true;

    ui_update_ethernet_status(NULL, NULL);

    net_event_t evt = NET_EVENT_ETH_DOWN;
    xQueueSend(s_net_queue, &evt, 0);
}

// ============================================================
// ===== КОЛБЭК WIFI (обёртка для MQTT fallback) =====
// ============================================================
static void on_wifi_connected(const char *ip, const char *ssid, int rssi)
{
    ESP_LOGI(TAG, "WiFi Connected: IP=%s SSID=%s RSSI=%d", ip, ssid, rssi);

    ui_update_wifi_status(ip, ssid, rssi);

    // Если это fallback после отключения Ethernet — сообщаем сетевой задаче
    if (s_wifi_fallback && !s_ethernet_active) {
        net_event_t evt = NET_EVENT_WIFI_UP;
        xQueueSend(s_net_queue, &evt, 0);
    }
}

// ============================================================
// ===== ОТЛОЖЕННАЯ ИНИЦИАЛИЗАЦИЯ MQTT UI =====
// ============================================================
static void init_ui_state_cb(void *arg)
{
    ui_update_mqtt_started(false);
    ui_update_mqtt_status(false, NULL);
}

// ============================================================
// ===== app_main =====
// ============================================================
void app_main(void)
{
    ESP_LOGI(TAG, "Starting project...");

    // ===== 0. NVS =====
    esp_err_t nvs_ret = nvs_flash_init();
    if (nvs_ret == ESP_ERR_NVS_NO_FREE_PAGES || nvs_ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_ret);

    // ===== 1. Дисплей =====
    bsp_display_start();
    bsp_display_backlight_on();

    // ===== 2. UI =====
    ui_init();
    ui_handler_init();

    lv_async_call(init_ui_state_cb, NULL);

    // ===== 3. WiFi =====
    wifi_manager_init();

    // Обработчики WiFi
    wifi_manager_set_connected_callback(on_wifi_connected);
    wifi_manager_set_disconnected_callback(ui_update_wifi_disconnected);
    wifi_manager_set_auth_failed_callback(ui_update_wifi_auth_failed);

    // Автоподключение WiFi из NVS
    char saved_ssid[32] = {0};
    char saved_pass[64] = {0};
    if (wifi_manager_load_credentials(saved_ssid, sizeof(saved_ssid),
                                      saved_pass, sizeof(saved_pass))) {
        ESP_LOGI(TAG, "Found saved WiFi: %s", saved_ssid);
        ui_load_saved_credentials(saved_ssid, saved_pass);
        wifi_manager_connect(saved_ssid, saved_pass);
    } else {
        ESP_LOGW(TAG, "No saved WiFi credentials");
    }

    // ===== 4. Сетевая задача для переключения Ethernet/WiFi =====
    s_net_queue = xQueueCreate(4, sizeof(net_event_t));
    xTaskCreate(network_task, "network_task", 8192, NULL, 5, NULL);

    // ===== 5. Ethernet =====
    ethernet_init();
    ethernet_set_connected_cb(on_ethernet_connected);
    ethernet_set_disconnected_cb(on_ethernet_disconnected);
    ethernet_start();

    // ===== 6. BLE =====
    ble_set_scan_callback(on_scan_result);
    ble_set_connection_callback(on_connection_change);
    ble_set_status_callback(on_status_change);
    ble_set_sensor_data_callback(on_sensor_data);

    esp_err_t ble_ret = ble_handler_init();
    if (ble_ret != ESP_OK) {
        ESP_LOGE(TAG, "BLE init failed: %s", esp_err_to_name(ble_ret));
    } else {
        ESP_LOGI(TAG, "BLE initialized!");
        ble_auto_connect_start();
    }

    // ===== 7. MQTT =====
    mqtt_register_connection_callback(on_mqtt_connection);
    mqtt_init();
    mqtt_start_publish_task();

    ui_load_mqtt_credentials_into_ui();

    // ===== 7a. RS485 / Modbus RTU slave =====
    // Питание RS485 (LDO VO4 3.3V для GPIO47/48) - обязательно ДО modbus_init
    esp_err_t ldo_ret = rs485_power_enable();
    if (ldo_ret != ESP_OK) {
        ESP_LOGE(TAG, "RS485 power (LDO VO4) failed: %s", esp_err_to_name(ldo_ret));
        ui_update_rs485_status(false, "LDO VO4 FAIL");
    } else {
        esp_err_t mb_ret = modbus_init();
        if (mb_ret == ESP_OK) {
            modbus_register_callback(on_modbus_registers_changed);
            ui_update_rs485_status(true, NULL);
            ESP_LOGI(TAG, "RS485 Modbus slave started (ID=1, 9600 8N1, regs 1-4)");
        } else {
            ESP_LOGE(TAG, "Modbus init failed: %s", esp_err_to_name(mb_ret));
            ui_update_rs485_status(false, "MODBUS INIT FAIL");
        }
    }

    // ===== 8. Главный цикл =====
    while (1) {
        if (lvgl_port_lock(pdMS_TO_TICKS(10))) {
            lv_timer_handler();
            lvgl_port_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}