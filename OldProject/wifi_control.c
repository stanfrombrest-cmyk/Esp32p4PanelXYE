#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "lwip/err.h"
#include "lwip/sys.h"

// ===== ПОДКЛЮЧАЕМ ESP-HOSTED =====
#include "esp_hosted.h"

#include "wifi_control.h"

// ========== КОНСТАНТЫ ==========
static const char *TAG = "WIFI_CONTROL";

// ===== ВАШИ ДАННЫЕ =====
#define WIFI_SSID      "Xiaomi_EEDD"
#define WIFI_PASS      "xiaomiax6000"
#define WIFI_MAX_RETRY 10

#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WPA2_PSK

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

// ========== ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ ==========
static EventGroupHandle_t s_wifi_event_group;
static int s_retry_num = 0;
static wifi_info_t s_wifi_info = {0};
static bool s_wifi_connected = false;

// ========== ОБРАБОТЧИКИ СОБЫТИЙ ==========
static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "WiFi STA started, connecting to SSID: %s", WIFI_SSID);
        esp_wifi_connect();
    } 
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t* event = (wifi_event_sta_disconnected_t*) event_data;
        ESP_LOGW(TAG, "Disconnected from AP, reason: %d", event->reason);
        
        s_wifi_connected = false;
        s_wifi_info.connected = 0;
        s_wifi_info.got_ip = 0;
        memset(s_wifi_info.ip, 0, sizeof(s_wifi_info.ip));
        
        if (s_retry_num < WIFI_MAX_RETRY) {
            s_retry_num++;
            ESP_LOGI(TAG, "Retry attempt %d of %d", s_retry_num, WIFI_MAX_RETRY);
            vTaskDelay(2000 / portTICK_PERIOD_MS);
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
            ESP_LOGE(TAG, "Wi-Fi connection failed after %d attempts", WIFI_MAX_RETRY);
        }
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        const esp_netif_ip_info_t *ip_info = &event->ip_info;
        
        s_wifi_connected = true;
        s_wifi_info.connected = 1;
        s_wifi_info.got_ip = 1;
        
        esp_ip4addr_ntoa(&ip_info->ip, s_wifi_info.ip, sizeof(s_wifi_info.ip));
        
        ESP_LOGI(TAG, "Wi-Fi got IP: %s", s_wifi_info.ip);
        ESP_LOGI(TAG, "~~~~~~~~~~~");
        ESP_LOGI(TAG, "IP:" IPSTR, IP2STR(&ip_info->ip));
        ESP_LOGI(TAG, "MASK:" IPSTR, IP2STR(&ip_info->netmask));
        ESP_LOGI(TAG, "GW:" IPSTR, IP2STR(&ip_info->gw));
        ESP_LOGI(TAG, "~~~~~~~~~~~");
        
        s_retry_num = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        
        uint8_t mac[6];
        esp_wifi_get_mac(WIFI_IF_STA, mac);
        snprintf(s_wifi_info.mac, sizeof(s_wifi_info.mac),
                 "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            strncpy(s_wifi_info.ssid, (char*)ap_info.ssid, sizeof(s_wifi_info.ssid) - 1);
            s_wifi_info.ssid[sizeof(s_wifi_info.ssid) - 1] = '\0';
            ESP_LOGI(TAG, "Connected to SSID: %s", s_wifi_info.ssid);
        }
    }
}

// ========== ПУБЛИЧНЫЕ ФУНКЦИИ ==========

esp_err_t wifi_init_sta(void)
{
    ESP_LOGI(TAG, "Initializing Wi-Fi Remote via ESP32-C6...");
    
    // ===== host_init() НЕ НУЖЕН - ESP-Hosted инициализируется автоматически =====
    // host_init();  // ← УДАЛИТЬ ЭТУ СТРОКУ!
    
    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == NULL) {
        ESP_LOGE(TAG, "Failed to create event group");
        return ESP_ERR_NO_MEM;
    }
    
    ESP_LOGI(TAG, "Initializing network interfaces...");
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    
    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &wifi_event_handler,
                                                        NULL,
                                                        &instance_got_ip));
    
    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
            .threshold.authmode = ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD,
        },
    };
    
    ESP_LOGI(TAG, "Setting WiFi mode to STA...");
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    
    ESP_LOGI(TAG, "Setting WiFi config with SSID: %s (WPA2 only)", WIFI_SSID);
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    
    ESP_LOGI(TAG, "Starting WiFi...");
    ESP_ERROR_CHECK(esp_wifi_start());
    
    ESP_LOGI(TAG, "Wi-Fi started, waiting for connection...");
    
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE,
                                           pdFALSE,
                                           pdMS_TO_TICKS(30000));
    
    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "✅ Connected to Wi-Fi successfully!");
        return ESP_OK;
    } else if (bits & WIFI_FAIL_BIT) {
        ESP_LOGE(TAG, "❌ Failed to connect to Wi-Fi");
        return ESP_FAIL;
    } else {
        ESP_LOGE(TAG, "Wi-Fi connection timeout");
        return ESP_ERR_TIMEOUT;
    }
}

wifi_info_t* wifi_get_info(void)
{
    return &s_wifi_info;
}

bool wifi_is_connected(void)
{
    return s_wifi_connected;
}

esp_err_t wifi_disconnect(void)
{
    ESP_LOGI(TAG, "Disconnecting Wi-Fi...");
    s_wifi_connected = false;
    s_wifi_info.connected = 0;
    s_wifi_info.got_ip = 0;
    memset(s_wifi_info.ip, 0, sizeof(s_wifi_info.ip));
    
    esp_err_t ret = esp_wifi_disconnect();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi disconnected");
    } else {
        ESP_LOGE(TAG, "Failed to disconnect Wi-Fi: %s", esp_err_to_name(ret));
    }
    return ret;
}

int wifi_get_rssi(void)
{
    if (!s_wifi_connected) {
        return -100;
    }
    
    wifi_ap_record_t ap_info;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        return ap_info.rssi;
    }
    return -100;
}