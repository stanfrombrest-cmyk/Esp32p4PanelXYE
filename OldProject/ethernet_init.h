#pragma once

#include "esp_eth.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t example_eth_init(esp_eth_handle_t *eth_handles[], uint8_t *eth_port_cnt);
esp_err_t example_eth_deinit(esp_eth_handle_t eth_handles[], uint8_t eth_port_cnt);

#ifdef __cplusplus
}
#endif