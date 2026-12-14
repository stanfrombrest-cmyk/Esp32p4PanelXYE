#include "ble_handler.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"

#include <string.h>

static const char *TAG = "BLE_HANDLER";

// ===== NVS =====
#define NVS_NAMESPACE "ble"
#define NVS_KEY_ADDR   "addr"
#define NVS_KEY_NAME   "name"

// ===== СОСТОЯНИЕ =====
static bool is_scanning = false;
static bool is_connected = false;
static bool is_connecting = false;
static uint16_t conn_handle = 0;
static char connected_addr[18] = {0};
static char connected_name[32] = {0};

// ===== GATT =====
static uint16_t gatt_temp_handle = 0;
static uint16_t gatt_humid_handle = 0;
static uint16_t gatt_battery_handle = 0;
static bool gatt_discovery_done = false;
static bool gatt_discovery_started = false;

// ===== ТАЙМЕР =====
static TimerHandle_t s_read_timer = NULL;

// ===== ТЕКУЩИЕ ДАННЫЕ =====
static ble_sensor_data_t current_sensor_data = {
    .temperature = 0.0f,
    .humidity = 0.0f,
    .battery = 0,
    .has_data = false
};

// ===== СПИСОК УСТРОЙСТВ =====
#define MAX_DEVICES 20
typedef struct {
    char name[32];
    char addr[18];
    int rssi;
    ble_sensor_data_t sensor_data;
    bool has_sensor_data;
} ble_device_t;

static ble_device_t s_devices[MAX_DEVICES];
static int s_device_count = 0;
static int s_selected_index = -1;

// ===== КОЛБЭКИ =====
static ble_scan_callback_t s_scan_cb = NULL;
static ble_connection_callback_t s_connection_cb = NULL;
static ble_status_callback_t s_status_cb = NULL;
static ble_sensor_data_callback_t s_sensor_data_cb = NULL;

// ============================================================
// ===== ПРОТОТИПЫ =====
// ============================================================
static void add_device(const char *name, const char *addr, int rssi);
static void clear_device_list(void);
static void read_sensor_data(void);
static void ble_read_timer_cb(TimerHandle_t xTimer);

// ============================================================
// ===== GATT CALLBACKS =====
// ============================================================
static int ble_gatt_read_cb(uint16_t conn_handle,
                             const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr,
                             void *arg)
{
    if (error->status != 0) {
        ESP_LOGE(TAG, "GATT read error: %d", error->status);
        return 0;
    }
    
    if (attr == NULL || attr->om == NULL) {
        ESP_LOGE(TAG, "GATT read attr is NULL");
        return 0;
    }
    
    bool data_updated = false;
    
    if (attr->handle == gatt_temp_handle && attr->om->om_len >= 2) {
        uint16_t temp_raw = attr->om->om_data[0] | (attr->om->om_data[1] << 8);
        current_sensor_data.temperature = temp_raw * 0.01f;
        current_sensor_data.has_data = true;
        data_updated = true;
        ESP_LOGI(TAG, "Temperature: %.1f C", current_sensor_data.temperature);
    }
    
	if (attr->handle == gatt_humid_handle && attr->om->om_len >= 2) {
	    uint16_t hum_raw = attr->om->om_data[0] | (attr->om->om_data[1] << 8);
	    current_sensor_data.humidity = hum_raw * 0.01f;   // стандартная шкала: 4700 -> 47.0
	    current_sensor_data.has_data = true;
	    data_updated = true;
	    ESP_LOGI(TAG, "Humidity: %.1f%% (raw 0x%04X)", current_sensor_data.humidity, hum_raw);
	}
    
    if (attr->handle == gatt_battery_handle && attr->om->om_len >= 1) {
        current_sensor_data.battery = attr->om->om_data[0];
        current_sensor_data.has_data = true;
        data_updated = true;
        ESP_LOGI(TAG, "Battery: %d%%", current_sensor_data.battery);
    }
    
    if (data_updated) {
        strncpy(current_sensor_data.name, connected_name, sizeof(current_sensor_data.name) - 1);
        strncpy(current_sensor_data.addr, connected_addr, sizeof(current_sensor_data.addr) - 1);
        
        if (s_sensor_data_cb) {
            s_sensor_data_cb(&current_sensor_data);
        }
    }
    
    return 0;
}

static int ble_gatt_disc_chrs_cb(uint16_t conn_handle,
                                  const struct ble_gatt_error *error,
                                  const struct ble_gatt_chr *chr,
                                  void *arg)
{
    if (error->status != 0) {
        ESP_LOGE(TAG, "Characteristic discovery error: %d", error->status);
        if (gatt_temp_handle != 0 || gatt_humid_handle != 0) {
            gatt_discovery_done = true;
            read_sensor_data();
        }
        return 0;
    }
    
    if (chr == NULL) {
        ESP_LOGI(TAG, "Characteristic discovery complete");
        gatt_discovery_done = true;
        read_sensor_data();
        return 0;
    }
    
    ESP_LOGI(TAG, "  Char: def=0x%04x, uuid=0x%04x, val=0x%04x",
             chr->def_handle, chr->uuid.u16.value, chr->val_handle);
    
    if (chr->uuid.u.type == BLE_UUID_TYPE_16) {
        uint16_t uuid = chr->uuid.u16.value;
        
        if (uuid == UUID_CHAR_TEMP) {
            gatt_temp_handle = chr->val_handle;
            int rc = ble_gattc_read(conn_handle, gatt_temp_handle, ble_gatt_read_cb, NULL);
            if (rc != 0) ESP_LOGE(TAG, "Failed to read temp: %d", rc);
        } else if (uuid == UUID_CHAR_HUMID) {
            gatt_humid_handle = chr->val_handle;
            int rc = ble_gattc_read(conn_handle, gatt_humid_handle, ble_gatt_read_cb, NULL);
            if (rc != 0) ESP_LOGE(TAG, "Failed to read humid: %d", rc);
        } else if (uuid == UUID_CHAR_BATTERY) {
            gatt_battery_handle = chr->val_handle;
            int rc = ble_gattc_read(conn_handle, gatt_battery_handle, ble_gatt_read_cb, NULL);
            if (rc != 0) ESP_LOGE(TAG, "Failed to read battery: %d", rc);
        }
    }
    
    return 0;
}

static int ble_gatt_disc_svcs_cb(uint16_t conn_handle,
                                  const struct ble_gatt_error *error,
                                  const struct ble_gatt_svc *service,
                                  void *arg)
{
    if (error->status != 0) {
        ESP_LOGE(TAG, "Service discovery error: %d", error->status);
        return 0;
    }
    
    if (service == NULL) {
        ESP_LOGI(TAG, "Service discovery complete");
        return 0;
    }
    
    ESP_LOGI(TAG, "  Service: start=0x%04x, uuid=0x%04x", service->start_handle, service->uuid.u16.value);
    
    if (service->uuid.u.type == BLE_UUID_TYPE_16 &&
        service->uuid.u16.value == UUID_SERVICE_LYWSD) {
        ESP_LOGI(TAG, "  Found LYWSD service!");
        
        gatt_temp_handle = 0;
        gatt_humid_handle = 0;
        gatt_battery_handle = 0;
        gatt_discovery_done = false;
        
        int rc = ble_gattc_disc_all_chrs(conn_handle, service->start_handle, service->end_handle,
                                          ble_gatt_disc_chrs_cb, NULL);
        if (rc != 0) ESP_LOGE(TAG, "Failed to discover chrs: %d", rc);
    }
    
    return 0;
}

// ============================================================
// ===== ЧТЕНИЕ ДАННЫХ =====
// ============================================================
static void read_sensor_data(void)
{
    if (!is_connected || conn_handle == 0) {
        ESP_LOGW(TAG, "Not connected, cannot read data");
        return;
    }
    
    if (gatt_temp_handle == 0 && gatt_humid_handle == 0) {
        ESP_LOGW(TAG, "No handles found, cannot read");
        return;
    }
    
    if (gatt_temp_handle != 0) {
        int rc = ble_gattc_read(conn_handle, gatt_temp_handle, ble_gatt_read_cb, NULL);
        if (rc != 0) ESP_LOGE(TAG, "Failed to read temp: %d", rc);
    }
    
    if (gatt_humid_handle != 0) {
        int rc = ble_gattc_read(conn_handle, gatt_humid_handle, ble_gatt_read_cb, NULL);
        if (rc != 0) ESP_LOGE(TAG, "Failed to read humid: %d", rc);
    }
}

static void ble_read_timer_cb(TimerHandle_t xTimer)
{
    if (!is_connected) return;
    read_sensor_data();
}

// ============================================================
// ===== ОБРАБОТЧИКИ СОБЫТИЙ =====
// ============================================================
static int ble_gap_event_handler_connect(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT: {
            is_connecting = false;
            
            if (event->connect.status == 0) {
                conn_handle = event->connect.conn_handle;
                is_connected = true;
                gatt_discovery_done = false;
                gatt_discovery_started = false;
                
                ble_stop_scan();
                
                int rc = ble_gattc_disc_all_svcs(conn_handle, ble_gatt_disc_svcs_cb, NULL);
                if (rc != 0) {
                    ESP_LOGE(TAG, "Failed to discover services: %d", rc);
                    if (s_status_cb) s_status_cb("GATT discovery failed", true);
                } else {
                    gatt_discovery_started = true;
                    if (s_status_cb) s_status_cb("Discovering services...", false);
                }
                
                if (s_read_timer == NULL) {
                    s_read_timer = xTimerCreate("ble_read", pdMS_TO_TICKS(10000), pdTRUE, NULL, ble_read_timer_cb);
                }
                if (s_read_timer != NULL) xTimerStart(s_read_timer, 0);
                
                if (s_status_cb) s_status_cb("BLE Connected", false);
                if (s_connection_cb) s_connection_cb(true, connected_addr, connected_name);
            } else {
                is_connected = false;
                conn_handle = 0;
                if (s_read_timer != NULL) xTimerStop(s_read_timer, 0);
                if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
                if (s_connection_cb) s_connection_cb(false, NULL, NULL);
            }
            break;
        }
        case BLE_GAP_EVENT_DISCONNECT: {
            is_connected = false;
            is_connecting = false;
            conn_handle = 0;
            gatt_discovery_done = false;
            gatt_discovery_started = false;
            memset(connected_addr, 0, sizeof(connected_addr));
            memset(connected_name, 0, sizeof(connected_name));
            
            if (s_read_timer != NULL) xTimerStop(s_read_timer, 0);
            
            if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
            if (s_connection_cb) s_connection_cb(false, NULL, NULL);
            break;
        }
        default:
            break;
    }
    return 0;
}

static int ble_gap_event_handler_scan(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
        case BLE_GAP_EVENT_DISC: {
            if (!is_scanning) break;
            
            char addr_str[18];
            char name[32] = "";
            bool has_name = false;
            
            snprintf(addr_str, sizeof(addr_str), "%02x:%02x:%02x:%02x:%02x:%02x",
                     event->disc.addr.val[0], event->disc.addr.val[1],
                     event->disc.addr.val[2], event->disc.addr.val[3],
                     event->disc.addr.val[4], event->disc.addr.val[5]);
            
            const uint8_t *data = event->disc.data;
            uint8_t data_len = event->disc.length_data;
            int offset = 0;
            
            while (offset < data_len) {
                uint8_t field_len = data[offset];
                if (field_len == 0) break;
                
                uint8_t field_type = data[offset + 1];
                if ((field_type == 0x09 || field_type == 0x08) && field_len > 1) {
                    uint8_t name_len = field_len - 1;
                    if (name_len > 31) name_len = 31;
                    memcpy(name, &data[offset + 2], name_len);
                    name[name_len] = '\0';
                    has_name = true;
                    break;
                }
                offset += field_len + 1;
            }
            
            // ===== ПРОПУСКАЕМ УСТРОЙСТВА БЕЗ ИМЕНИ =====
            if (!has_name || strlen(name) == 0) {
                break;
            }
            
            add_device(name, addr_str, event->disc.rssi);
            if (s_scan_cb) s_scan_cb(name, addr_str, event->disc.rssi);
            
            break;
        }
        default:
            break;
    }
    return 0;
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНЫЕ =====
// ============================================================
static void add_device(const char *name, const char *addr, int rssi)
{
    for (int i = 0; i < s_device_count; i++) {
        if (strcmp(s_devices[i].addr, addr) == 0) {
            s_devices[i].rssi = rssi;
            return;
        }
    }
    
    if (s_device_count >= MAX_DEVICES) {
        ESP_LOGW(TAG, "Device list full");
        return;
    }
    
    strncpy(s_devices[s_device_count].name, name, sizeof(s_devices[s_device_count].name) - 1);
    strncpy(s_devices[s_device_count].addr, addr, sizeof(s_devices[s_device_count].addr) - 1);
    s_devices[s_device_count].rssi = rssi;
    s_devices[s_device_count].has_sensor_data = false;
    s_device_count++;
}

static void clear_device_list(void)
{
    s_device_count = 0;
    s_selected_index = -1;
    memset(s_devices, 0, sizeof(s_devices));
}

static void ble_host_task(void *param)
{
    nimble_port_run();
}

// ============================================================
// ===== NVS =====
// ============================================================
esp_err_t ble_save_selected_device(const char *addr, const char *name)
{
    if (addr == NULL || name == NULL) return ESP_ERR_INVALID_ARG;
    
    char clean_addr[18] = {0};
    int idx = 0;
    for (int i = 0; i < strlen(addr) && idx < 17; i++) {
        if (addr[i] != ' ' && addr[i] != '\n' && addr[i] != '\r') {
            clean_addr[idx++] = addr[i];
        }
    }
    clean_addr[idx] = '\0';
    
    if (strlen(clean_addr) != 17) return ESP_ERR_INVALID_ARG;
    
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) return err;
    
    nvs_set_str(nvs_handle, NVS_KEY_ADDR, clean_addr);
    nvs_set_str(nvs_handle, NVS_KEY_NAME, name);
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
    
    return ESP_OK;
}

esp_err_t ble_load_selected_device(char *addr, size_t addr_len, char *name, size_t name_len)
{
    if (addr == NULL || name == NULL) return ESP_ERR_INVALID_ARG;
    
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) return err;
    
    size_t size = addr_len;
    err = nvs_get_str(nvs_handle, NVS_KEY_ADDR, addr, &size);
    if (err != ESP_OK) {
        nvs_close(nvs_handle);
        return err;
    }
    
    size = name_len;
    err = nvs_get_str(nvs_handle, NVS_KEY_NAME, name, &size);
    nvs_close(nvs_handle);
    
    return err;
}

esp_err_t ble_clear_selected_device(void)
{
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) return err;
    
    nvs_erase_key(nvs_handle, NVS_KEY_ADDR);
    nvs_erase_key(nvs_handle, NVS_KEY_NAME);
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
    
    return ESP_OK;
}

// ============================================================
// ===== ПУБЛИЧНЫЕ ФУНКЦИИ =====
// ============================================================
esp_err_t ble_handler_init(void)
{
    int rc = nimble_port_init();
    if (rc != 0) {
        ESP_LOGE(TAG, "nimble_port_init failed: %d", rc);
        return ESP_FAIL;
    }
    
    ble_svc_gap_init();
    ble_svc_gap_device_name_set("ESP32-P4-BLE");
    
    nimble_port_freertos_init(ble_host_task);
    
    s_read_timer = xTimerCreate("ble_read", pdMS_TO_TICKS(10000), pdTRUE, NULL, ble_read_timer_cb);
    if (s_read_timer == NULL) ESP_LOGW(TAG, "Failed to create read timer");
    
    return ESP_OK;
}

void ble_start_scan(void)
{
    if (is_scanning) return;
    if (is_connected) {
        if (s_status_cb) s_status_cb("Already connected", false);
        return;
    }
    
    clear_device_list();
    is_scanning = true;
    
    if (s_status_cb) s_status_cb("Scanning...", false);
    
    struct ble_gap_disc_params disc_params = {
        .itvl = 0,
        .window = 0,
        .filter_policy = 0,
        .passive = 0,
        .limited = 0,
    };
    
    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, 5000, &disc_params, ble_gap_event_handler_scan, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to start scan: %d", rc);
        is_scanning = false;
        if (s_status_cb) s_status_cb("Scan failed", true);
    }
}

void ble_stop_scan(void)
{
    if (is_scanning) {
        ble_gap_disc_cancel();
        is_scanning = false;
    }
}

bool ble_is_scanning(void)
{
    return is_scanning;
}

void ble_connect(const char *addr_str, const char *name)
{
    if (is_connected) {
        ble_disconnect();
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    
    if (is_connecting) return;
    if (addr_str == NULL || strlen(addr_str) == 0) {
        if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
        return;
    }
    
    char clean_addr[18] = {0};
    int idx = 0;
    for (int i = 0; i < strlen(addr_str) && idx < 17; i++) {
        if (addr_str[i] != ' ' && addr_str[i] != '\n' && addr_str[i] != '\r') {
            clean_addr[idx++] = addr_str[i];
        }
    }
    clean_addr[idx] = '\0';
    
    if (strlen(clean_addr) != 17) {
        if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
        return;
    }
    
    is_connecting = true;
    if (s_status_cb) s_status_cb("Connecting...", false);
    
    if (name != NULL) strncpy(connected_name, name, sizeof(connected_name) - 1);
    strncpy(connected_addr, clean_addr, sizeof(connected_addr) - 1);
    
    ble_addr_t addr;
    addr.type = BLE_ADDR_PUBLIC;
    
    int rc = sscanf(clean_addr, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
                    &addr.val[0], &addr.val[1], &addr.val[2],
                    &addr.val[3], &addr.val[4], &addr.val[5]);
    if (rc != 6) {
        is_connecting = false;
        if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
        return;
    }
    
    rc = ble_gap_connect(BLE_ADDR_PUBLIC, &addr, 30000, NULL, ble_gap_event_handler_connect, NULL);
    if (rc != 0) {
        is_connecting = false;
        if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
    }
}

void ble_disconnect(void)
{
    if (is_connected && conn_handle != 0) {
        ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        if (s_status_cb) s_status_cb("Disconnecting...", false);
    }
}

bool ble_is_connected(void)
{
    return is_connected;
}

void ble_connect_selected(const char *addr_str, const char *name)
{
    ble_connect(addr_str, name);
}

void ble_select_next(void)
{
    if (s_device_count == 0) return;
    if (s_selected_index < s_device_count - 1) s_selected_index++;
    else s_selected_index = 0;
    
    if (s_scan_cb) {
        s_scan_cb(s_devices[s_selected_index].name, s_devices[s_selected_index].addr, s_devices[s_selected_index].rssi);
    }
}

void ble_select_prev(void)
{
    if (s_device_count == 0) return;
    if (s_selected_index > 0) s_selected_index--;
    else s_selected_index = s_device_count - 1;
    
    if (s_scan_cb) {
        s_scan_cb(s_devices[s_selected_index].name, s_devices[s_selected_index].addr, s_devices[s_selected_index].rssi);
    }
}

const char* ble_get_selected_device(void)
{
    if (s_selected_index < 0 || s_selected_index >= s_device_count) return NULL;
    return s_devices[s_selected_index].addr;
}

int ble_get_device_count(void) { return s_device_count; }
int ble_get_selected_index(void) { return s_selected_index; }

bool ble_get_sensor_data(ble_sensor_data_t *data)
{
    if (data == NULL) return false;
    if (!current_sensor_data.has_data) return false;
    *data = current_sensor_data;
    return true;
}

void ble_auto_connect(void)
{
    char saved_addr[18] = {0};
    char saved_name[32] = {0};
    
    esp_err_t ret = ble_load_selected_device(saved_addr, sizeof(saved_addr), saved_name, sizeof(saved_name));
    if (ret == ESP_OK && strlen(saved_addr) > 0) {
        add_device(saved_name, saved_addr, 0);
        ble_connect(saved_addr, saved_name);
    } else {
        if (s_status_cb) s_status_cb("NO BLE CONNECT", true);
    }
}

void ble_auto_connect_start(void)
{
    vTaskDelay(pdMS_TO_TICKS(2000));
    ble_auto_connect();
}

void ble_set_scan_callback(ble_scan_callback_t cb) { s_scan_cb = cb; }
void ble_set_connection_callback(ble_connection_callback_t cb) { s_connection_cb = cb; }
void ble_set_status_callback(ble_status_callback_t cb) { s_status_cb = cb; }
void ble_set_sensor_data_callback(ble_sensor_data_callback_t cb) { s_sensor_data_cb = cb; }