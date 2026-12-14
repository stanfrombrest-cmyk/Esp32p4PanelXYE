#ifndef UI_HANDLER_H
#define UI_HANDLER_H

#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// ===== WIFI UI =====
void ui_update_wifi_started(bool started);
void ui_update_wifi_status(const char *ip, const char *ssid, int rssi);
void ui_update_wifi_connecting(void);
void ui_update_wifi_disconnected(void);
void ui_update_wifi_auth_failed(void);
void ui_load_saved_credentials(const char *ssid, const char *password);

// ===== BLE UI =====
void ui_add_ble_device(const char *name, const char *addr, int rssi);
void ui_update_ble_status(const char *status, bool connected);
void ui_update_ble_status_text(const char *status, bool is_error);
void ui_clear_ble_list(void);

// ===== BLE КНОПКИ =====
void ui_ble_scan_button_clicked(lv_event_t *e);
void ui_ble_connect_button_clicked(lv_event_t *e);

// ===== MQTT UI =====
void ui_update_mqtt_status(bool connected, const char *broker);
void ui_update_mqtt_connecting(void);
void ui_update_mqtt_started(bool started);
void ui_load_mqtt_credentials_into_ui(void);

// ===== RS485 / BLE DATA UI =====
void ui_update_temperature(float temp, float humidity);
void ui_update_heater_state(bool on);

// ===== RS485 MODBUS UI =====
void ui_update_rs485_status(bool running, const char *err);
void ui_rs485_refresh(void);

// ===== ETHERNET UI =====
void ui_update_ethernet_status(const char *ip, const char *mac);

// ===== INIT =====
void ui_handler_init(void);

#ifdef __cplusplus
}
#endif

#endif // UI_HANDLER_H