#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include "esp_err.h"
#include <stddef.h>
#include <stdbool.h>

esp_err_t wifi_manager_init(void);
esp_err_t wifi_manager_connect(const char *ssid, const char *password);
esp_err_t wifi_manager_disconnect(void);

bool wifi_manager_load_credentials(char *ssid, size_t ssid_len,
                                   char *password, size_t pass_len);
void wifi_manager_clear_credentials(void);
void wifi_manager_save_credentials(const char *ssid, const char *password);

void wifi_manager_set_connected_callback(void (*cb)(const char *ip, const char *ssid, int rssi));
void wifi_manager_set_disconnected_callback(void (*cb)(void));
void wifi_manager_set_auth_failed_callback(void (*cb)(void));
void wifi_manager_reset_manual_stop(void);

#endif // WIFI_MANAGER_H