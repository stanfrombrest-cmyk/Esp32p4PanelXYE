/*
 * ethernet.c - Ethernet component implementation
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "driver/gpio.h"
#include "ethernet.h"
#include "esp_eth_phy_ip101.h"

static const char *TAG = "ETHERNET";

// ===== СТАТУС =====
static struct {
    bool connected;
    bool got_ip;
    char ip[16];
    char mac[18];
    esp_eth_handle_t handle;
    esp_netif_t *netif;
    esp_eth_netif_glue_handle_t glue;
} s_eth = {0};

// ===== CALLBACK =====
static ethernet_connected_cb_t s_connected_cb = NULL;
static ethernet_disconnected_cb_t s_disconnected_cb = NULL;

// ===== ОБРАБОТЧИКИ СОБЫТИЙ =====

static void eth_event_handler(void *arg, esp_event_base_t event_base,
                              int32_t event_id, void *event_data)
{
    uint8_t mac_addr[6] = {0};
    esp_eth_handle_t eth_handle = *(esp_eth_handle_t *)event_data;

    switch (event_id) {
        case ETHERNET_EVENT_CONNECTED:
            esp_eth_ioctl(eth_handle, ETH_CMD_G_MAC_ADDR, mac_addr);
            snprintf(s_eth.mac, sizeof(s_eth.mac), "%02x:%02x:%02x:%02x:%02x:%02x",
                     mac_addr[0], mac_addr[1], mac_addr[2],
                     mac_addr[3], mac_addr[4], mac_addr[5]);
            ESP_LOGI(TAG, "✅ Link Up | MAC: %s", s_eth.mac);
            s_eth.connected = true;
            break;

        case ETHERNET_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "⚠️ Link Down");
            s_eth.connected = false;
            s_eth.got_ip = false;
            memset(s_eth.ip, 0, sizeof(s_eth.ip));
            if (s_disconnected_cb) s_disconnected_cb();
            break;

        case ETHERNET_EVENT_START:
            ESP_LOGI(TAG, "✅ Started");
            break;

        case ETHERNET_EVENT_STOP:
            ESP_LOGI(TAG, "⏹️ Stopped");
            s_eth.connected = false;
            s_eth.got_ip = false;
            break;

        default:
            break;
    }
}

static void got_ip_event_handler(void *arg, esp_event_base_t event_base,
                                 int32_t event_id, void *event_data)
{
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
    const esp_netif_ip_info_t *ip_info = &event->ip_info;

    esp_ip4addr_ntoa(&ip_info->ip, s_eth.ip, sizeof(s_eth.ip));
    s_eth.got_ip = true;

    ESP_LOGI(TAG, "✅ Got IP: " IPSTR, IP2STR(&ip_info->ip));
    ESP_LOGI(TAG, "   Mask: " IPSTR, IP2STR(&ip_info->netmask));
    ESP_LOGI(TAG, "   Gateway: " IPSTR, IP2STR(&ip_info->gw));

    if (s_connected_cb) {
        s_connected_cb(s_eth.ip, s_eth.mac);
    }
}

// ===== ПУБЛИЧНЫЕ ФУНКЦИИ =====

esp_err_t ethernet_init(void)
{
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Initializing Ethernet");
    ESP_LOGI(TAG, "  MDC: GPIO31, MDIO: GPIO52, PHY_ADDR: 1");
    ESP_LOGI(TAG, "========================================");

    // Создаём netif
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_eth.netif = esp_netif_new(&netif_cfg);
    if (!s_eth.netif) {
        ESP_LOGE(TAG, "Failed to create netif");
        return ESP_FAIL;
    }

    // Настраиваем MAC
    eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_cfg.smi_gpio.mdc_num = 31;
    emac_cfg.smi_gpio.mdio_num = 52;

    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();

    // Настраиваем PHY
    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.phy_addr = 1;
    phy_cfg.reset_gpio_num = -1;

    // Создаём PHY
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_cfg);
    if (!phy) {
        ESP_LOGE(TAG, "PHY creation failed");
        esp_netif_destroy(s_eth.netif);
        s_eth.netif = NULL;
        return ESP_FAIL;
    }

    // Создаём MAC
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_cfg);
    if (!mac) {
        ESP_LOGE(TAG, "MAC creation failed");
        phy->del(phy);
        esp_netif_destroy(s_eth.netif);
        s_eth.netif = NULL;
        return ESP_FAIL;
    }

    // Устанавливаем драйвер
    esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_err_t ret = esp_eth_driver_install(&eth_cfg, &s_eth.handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Driver install failed");
        mac->del(mac);
        phy->del(phy);
        esp_netif_destroy(s_eth.netif);
        s_eth.netif = NULL;
        return ret;
    }

    // Создаём glue
    s_eth.glue = esp_eth_new_netif_glue(s_eth.handle);
    if (!s_eth.glue) {
        ESP_LOGE(TAG, "Failed to create netif glue");
        esp_eth_driver_uninstall(s_eth.handle);
        esp_netif_destroy(s_eth.netif);
        s_eth.netif = NULL;
        return ESP_FAIL;
    }

    // Прикрепляем к стеку
    ret = esp_netif_attach(s_eth.netif, s_eth.glue);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to attach netif");
        esp_eth_del_netif_glue(s_eth.glue);
        esp_eth_driver_uninstall(s_eth.handle);
        esp_netif_destroy(s_eth.netif);
        s_eth.netif = NULL;
        return ret;
    }

    // Регистрируем обработчики
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
                                                eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP,
                                                got_ip_event_handler, NULL));

    ESP_LOGI(TAG, "✅ Ethernet initialized");
    return ESP_OK;
}

esp_err_t ethernet_start(void)
{
    if (!s_eth.handle) {
        ESP_LOGE(TAG, "Ethernet not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Starting Ethernet...");

    // Включаем питание PHY
    gpio_set_direction(51, GPIO_MODE_OUTPUT);
    gpio_set_level(51, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    esp_err_t ret = esp_eth_start(s_eth.handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "✅ Ethernet started (PHY_ADDR=1, power_pin=51)");
    return ESP_OK;
}

esp_err_t ethernet_stop(void)
{
    if (!s_eth.handle) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = esp_eth_stop(s_eth.handle);
    s_eth.connected = false;
    s_eth.got_ip = false;
    return ret;
}

bool ethernet_is_connected(void)
{
    return s_eth.connected && s_eth.got_ip;
}

const char* ethernet_get_ip(void)
{
    return (s_eth.got_ip && strlen(s_eth.ip) > 0) ? s_eth.ip : NULL;
}

const char* ethernet_get_mac(void)
{
    return (strlen(s_eth.mac) > 0) ? s_eth.mac : NULL;
}

void ethernet_set_connected_cb(ethernet_connected_cb_t cb)
{
    s_connected_cb = cb;
}

void ethernet_set_disconnected_cb(ethernet_disconnected_cb_t cb)
{
    s_disconnected_cb = cb;
}