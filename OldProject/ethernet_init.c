#include "ethernet_init.h"
#include "esp_log.h"
#include "esp_eth.h"
#include "esp_mac.h"
#include "esp_check.h"
#include "esp_eth_phy_ip101.h"     // <-- ДОБАВЛЕНО! Это самое важное
#include <stdlib.h>

static const char *TAG = "eth_init";

esp_err_t example_eth_init(esp_eth_handle_t *eth_handles[], uint8_t *eth_port_cnt)
{
    esp_err_t ret = ESP_OK;
    esp_eth_handle_t *handles = NULL;
    uint8_t cnt = 0;

    // Специальная конфигурация для ESP32 (обязательна!)
    eth_esp32_emac_config_t esp32_emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    
    // Обычная MAC конфигурация
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    
    // Настройка PHY (IP101 для вашей платы Waveshare)
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = 0;      // Обычно 0 для Waveshare
    phy_config.reset_gpio_num = -1; // Нет пина сброса

    // Создаем PHY драйвер (IP101)
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);
    if (!phy) {
        ESP_LOGE(TAG, "PHY creation failed");
        return ESP_FAIL;
    }
    
    // Создаем MAC драйвер
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&esp32_emac_config, &mac_config);
    if (!mac) {
        ESP_LOGE(TAG, "MAC creation failed");
        return ESP_FAIL;
    }

    // Создаем Ethernet handle
    esp_eth_handle_t eth_handle = NULL;
    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    
    ret = esp_eth_driver_install(&eth_config, &eth_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Ethernet driver install failed");
        goto err;
    }

    cnt++;
    handles = calloc(cnt, sizeof(esp_eth_handle_t));
    if (!handles) {
        ret = ESP_ERR_NO_MEM;
        ESP_LOGE(TAG, "No memory");
        goto err;
    }
    handles[cnt - 1] = eth_handle;

    *eth_handles = handles;
    *eth_port_cnt = cnt;
    return ESP_OK;

err:
    if (handles) free(handles);
    if (mac) free(mac);
    if (phy) free(phy);
    return ret;
}

esp_err_t example_eth_deinit(esp_eth_handle_t eth_handles[], uint8_t eth_port_cnt)
{
    esp_err_t ret = ESP_OK;

    for (int i = 0; i < eth_port_cnt; i++) {
        ret = esp_eth_driver_uninstall(eth_handles[i]);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Ethernet driver uninstall failed");
        }
    }
    free(eth_handles);
    return ret;
}