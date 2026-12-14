/*
 * ethernet.h - Public API for Ethernet component
 * ESP32-P4-86-Panel-ETH-2RO
 * PHY: IP101, GPIO: MDC=31, MDIO=52, ADDR=1
 */

#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Callback for Ethernet connected event
 * @param ip IP address string
 * @param mac MAC address string
 */
typedef void (*ethernet_connected_cb_t)(const char *ip, const char *mac);

/**
 * @brief Callback for Ethernet disconnected event
 */
typedef void (*ethernet_disconnected_cb_t)(void);

/**
 * @brief Initialize Ethernet
 * @return ESP_OK on success
 */
esp_err_t ethernet_init(void);

/**
 * @brief Start Ethernet
 * @return ESP_OK on success
 */
esp_err_t ethernet_start(void);

/**
 * @brief Stop Ethernet
 * @return ESP_OK on success
 */
esp_err_t ethernet_stop(void);

/**
 * @brief Check if Ethernet is connected
 * @return true if connected
 */
bool ethernet_is_connected(void);

/**
 * @brief Get Ethernet IP address
 * @return IP address string or NULL
 */
const char* ethernet_get_ip(void);

/**
 * @brief Get Ethernet MAC address
 * @return MAC address string or NULL
 */
const char* ethernet_get_mac(void);

/**
 * @brief Set connected callback
 */
void ethernet_set_connected_cb(ethernet_connected_cb_t cb);

/**
 * @brief Set disconnected callback
 */
void ethernet_set_disconnected_cb(ethernet_disconnected_cb_t cb);

#ifdef __cplusplus
}
#endif