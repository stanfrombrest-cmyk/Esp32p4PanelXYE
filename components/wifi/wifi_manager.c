#include "wifi_manager.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include <string.h>

static const char *TAG = "WIFI_MANAGER";

// ============================================================
// =====  CALLBACKS  =====
// ============================================================
typedef void (*wifi_connected_cb_t)(const char *ip, const char *ssid, int rssi);
typedef void (*wifi_disconnected_cb_t)(void);
typedef void (*wifi_auth_failed_cb_t)(void);

static wifi_connected_cb_t    s_connected_cb    = NULL;
static wifi_disconnected_cb_t s_disconnected_cb = NULL;
static wifi_auth_failed_cb_t  s_auth_failed_cb  = NULL;

// ============================================================
// =====  INTERNAL STATE  =====
// ============================================================
static bool s_initialized = false;
static bool s_connecting  = false;
static bool s_manual_stop = false;

static char s_saved_ssid[32]     = {0};
static char s_saved_password[64] = {0};
static int  s_retry_count        = 0;

#define MAX_RETRY_ATTEMPTS   3
#define RETRY_INTERVAL_MS    5000

static TimerHandle_t s_retry_timer = NULL;

// ============================================================
// =====  NVS HELPERS  =====
// ============================================================
static void nvs_save_credentials(const char *ssid, const char *password)
{
    nvs_handle_t handle;
    if (nvs_open("wifi", NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "Cannot open NVS for credentials");
        return;
    }
    nvs_set_str(handle, "ssid", ssid ? ssid : "");
    nvs_set_str(handle, "password", password ? password : "");
    nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(TAG, "Credentials saved to NVS");
}

static bool nvs_load_credentials(char *ssid, size_t ssid_len,
                                 char *password, size_t pass_len)
{
    nvs_handle_t handle;
    if (nvs_open("wifi", NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t len = ssid_len;
    if (nvs_get_str(handle, "ssid", ssid, &len) != ESP_OK) {
        nvs_close(handle);
        return false;
    }
    len = pass_len;
    if (nvs_get_str(handle, "password", password, &len) != ESP_OK) {
        nvs_close(handle);
        return false;
    }
    nvs_close(handle);
    return true;
}

static void nvs_clear_credentials(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("wifi", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot open NVS for clearing: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_erase_all(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_erase_all failed: %s", esp_err_to_name(err));
    }

    err = nvs_commit(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_commit failed: %s", esp_err_to_name(err));
    }

    nvs_close(handle);

    nvs_handle_t read_handle;
    if (nvs_open("wifi", NVS_READONLY, &read_handle) == ESP_OK) {
        char dummy[8];
        size_t len = sizeof(dummy);
        if (nvs_get_str(read_handle, "ssid", dummy, &len) == ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGI(TAG, "Credentials verified cleared from NVS");
        } else {
            ESP_LOGW(TAG, "Credentials still exist after clear!");
        }
        nvs_close(read_handle);
    }
}

// ============================================================
// =====  RETRY TIMER  =====
// ============================================================
static void retry_timer_cb(TimerHandle_t xTimer)
{
    ESP_LOGI(TAG, "Retry timer fired, attempt %d/%d",
             s_retry_count + 1, MAX_RETRY_ATTEMPTS);

    if (s_retry_count >= MAX_RETRY_ATTEMPTS) {
        ESP_LOGE(TAG, "Max retry attempts reached, giving up");
        s_retry_count = 0;
        if (s_disconnected_cb) s_disconnected_cb();
        return;
    }

    s_retry_count++;
    wifi_manager_connect(s_saved_ssid, s_saved_password);
}

// ============================================================
// =====  WIFI EVENT HANDLER  =====
// ============================================================
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "STA started");
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        ESP_LOGI(TAG, "Station connected");
        s_connecting = false;
        s_retry_count = 0;

        if (s_retry_timer != NULL && xTimerIsTimerActive(s_retry_timer)) {
            xTimerStop(s_retry_timer, 0);
        }
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *disconn = (wifi_event_sta_disconnected_t *)event_data;
        ESP_LOGW(TAG, "Disconnected, reason=%d", disconn->reason);

        s_connecting = false;

        if (s_retry_timer != NULL && xTimerIsTimerActive(s_retry_timer)) {
            xTimerStop(s_retry_timer, 0);
        }

        if (s_manual_stop) {
            ESP_LOGW(TAG, "Manual disconnect, no retry");
            if (s_disconnected_cb) s_disconnected_cb();
            return;
        }

        if (disconn->reason == WIFI_REASON_AUTH_EXPIRE ||
            disconn->reason == WIFI_REASON_AUTH_FAIL ||
            disconn->reason == WIFI_REASON_NO_AP_FOUND) {
            ESP_LOGE(TAG, "Auth failed!");
            if (s_auth_failed_cb) s_auth_failed_cb();
            if (s_disconnected_cb) s_disconnected_cb();
            return;
        }

        // Планируем переподключение
        if (s_saved_ssid[0] != '\0' && s_retry_count < MAX_RETRY_ATTEMPTS) {
            ESP_LOGI(TAG, "Retrying in %d ms (attempt %d/%d will be made)...",
                     RETRY_INTERVAL_MS, s_retry_count + 1, MAX_RETRY_ATTEMPTS);

            if (s_retry_timer == NULL) {
                s_retry_timer = xTimerCreate("wifi_retry", pdMS_TO_TICKS(RETRY_INTERVAL_MS),
                                             pdFALSE, NULL, retry_timer_cb);
            }
            if (s_retry_timer != NULL) {
                xTimerReset(s_retry_timer, 0);
            }
        }
        else {
            if (s_disconnected_cb) s_disconnected_cb();
        }
    }
}

// ============================================================
// =====  IP EVENT HANDLER (с автосохранением в NVS)  =====
// ============================================================
static void ip_event_handler(void *arg, esp_event_base_t event_base,
                             int32_t event_id, void *event_data)
{
    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        char ip_str[32] = {0};
        esp_ip4addr_ntoa(&event->ip_info.ip, ip_str, sizeof(ip_str));

        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            ESP_LOGI(TAG, "================");
            ESP_LOGI(TAG, "Connected! IP=%s | SSID=%s | RSSI=%d dBm",
                     ip_str, (char *)ap_info.ssid, ap_info.rssi);
            ESP_LOGI(TAG, "================");

            // ===== СОХРАНЯЕМ КРЕДЫ В NVS =====
            if (s_saved_ssid[0] != '\0') {
                nvs_save_credentials(s_saved_ssid, s_saved_password);
            }

            if (s_connected_cb) {
                s_connected_cb(ip_str, (char *)ap_info.ssid, ap_info.rssi);
            }
        }
    }
}

// ============================================================
// =====  PUBLIC API  =====
// ============================================================
esp_err_t wifi_manager_init(void)
{
    if (s_initialized) {
        ESP_LOGW(TAG, "Already initialized");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing WiFi subsystem...");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    // Если BLE уже создал event loop / netif — не падаем
    ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_event_loop_create_default failed: %s", esp_err_to_name(ret));
        return ret;
    }

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               &ip_event_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    // ===== ОТКЛЮЧАЕМ POWER SAVE =====
    // Это критично для стабильного MQTT: при включённом power save
    // устройство не успевает отвечать на PINGREQ, брокер рвёт соединение.
    esp_err_t ps_err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (ps_err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_ps(WIFI_PS_NONE) failed: %s",
                 esp_err_to_name(ps_err));
    } else {
        ESP_LOGI(TAG, "WiFi power save disabled");
    }

    s_initialized = true;
    ESP_LOGI(TAG, "WiFi initialized");
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    if (s_connecting) {
        ESP_LOGW(TAG, "Already connecting, ignoring duplicate call");
        return ESP_OK;
    }

    if (ssid == NULL || strlen(ssid) == 0) {
        ESP_LOGW(TAG, "Empty SSID");
        return ESP_ERR_INVALID_ARG;
    }

    s_connecting = true;
    s_manual_stop = false;
    s_retry_count = 0;

    strncpy(s_saved_ssid, ssid, sizeof(s_saved_ssid) - 1);
    s_saved_ssid[sizeof(s_saved_ssid) - 1] = '\0';

    if (password != NULL) {
        strncpy(s_saved_password, password, sizeof(s_saved_password) - 1);
        s_saved_password[sizeof(s_saved_password) - 1] = '\0';
    } else {
        s_saved_password[0] = '\0';
    }

    esp_err_t err_start = esp_wifi_start();
    if (err_start != ESP_OK && err_start != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_wifi_start() failed: %s", esp_err_to_name(err_start));
        s_connecting = false;
        return err_start;
    }
    // Если стартовали заново — ещё раз отключаем power save
    if (err_start == ESP_OK) {
        esp_wifi_set_ps(WIFI_PS_NONE);
    }

    wifi_config_t wifi_config = {0};
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    if (password != NULL && password[0] != '\0') {
        strncpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);
    } else {
        wifi_config.sta.password[0] = '\0';
    }

    ESP_LOGI(TAG, "Connecting to SSID=%s", ssid);

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set_config failed: %s", esp_err_to_name(err));
        s_connecting = false;
        return err;
    }

    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_connect() failed: %s", esp_err_to_name(err));
        s_connecting = false;
    }
    return err;
}

esp_err_t wifi_manager_disconnect(void)
{
    s_manual_stop = true;
    s_connecting = false;

    if (s_retry_timer != NULL && xTimerIsTimerActive(s_retry_timer)) {
        xTimerStop(s_retry_timer, 0);
    }

    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "esp_wifi_disconnect() failed: %s", esp_err_to_name(err));
    }

    // ===== ПОЛНОСТЬЮ ОСТАНАВЛИВАЕМ WIFI =====
    // Это критично: при переключении на Ethernet нужно полностью освободить
    // радио и RPC-канал, иначе при возврате esp_wifi_start() не сработает.
    esp_err_t stop_err = esp_wifi_stop();
    if (stop_err != ESP_OK && stop_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "esp_wifi_stop() failed: %s", esp_err_to_name(stop_err));
    }

    return err;
}

bool wifi_manager_load_credentials(char *ssid, size_t ssid_len,
                                   char *password, size_t pass_len)
{
    return nvs_load_credentials(ssid, ssid_len, password, pass_len);
}

void wifi_manager_clear_credentials(void)
{
    nvs_clear_credentials();
}

void wifi_manager_save_credentials(const char *ssid, const char *password)
{
    nvs_save_credentials(ssid, password);
}

// ============================================================
// ===== ДОПОЛНИТЕЛЬНО: СБРОС РУЧНОГО ОТКЛЮЧЕНИЯ =====
// ============================================================
void wifi_manager_reset_manual_stop(void)
{
    s_manual_stop = false;
    ESP_LOGI(TAG, "Manual stop flag cleared");
}

void wifi_manager_set_connected_callback(void (*cb)(const char *ip, const char *ssid, int rssi))
{
    s_connected_cb = cb;
}

void wifi_manager_set_disconnected_callback(void (*cb)(void))
{
    s_disconnected_cb = cb;
}

void wifi_manager_set_auth_failed_callback(void (*cb)(void))
{
    s_auth_failed_cb = cb;
}