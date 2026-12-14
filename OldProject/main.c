#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "ui.h"
#include "ethernet_init.h"
#include "mqtt_client.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_ldo_regulator.h"
#include "cJSON.h"
#include "modbus_control.h"
#include "esp_eth_phy_ip101.h"
#include "wifi_control.h"

// ========== ОБЪЯВЛЕНИЯ ФУНКЦИЙ ==========
void thermostat_update_temperature(float temp);
void thermostat_update_temperature2(float temp);
void mqtt_publish(const char *topic, const char *data);

// ========== ОБЪЯВЛЕНИЯ ИЗ UI ==========
extern lv_obj_t *ui_Screen1;
extern lv_obj_t *ui_Screen2;
extern lv_obj_t *ui_Screen3;
extern lv_obj_t *ui_temp1;
extern lv_obj_t *ui_hum1;
extern lv_obj_t *ui_temp2;
extern lv_obj_t *ui_hum2;
extern lv_obj_t *ui_Arc1;
extern lv_obj_t *ui_Label4;
extern lv_obj_t *ui_heat1;
extern lv_obj_t *ui_Arc2;
extern lv_obj_t *ui_Label5;
extern lv_obj_t *ui_heat2;
extern void ui_Screen1_screen_init(void);
extern void ui_Screen2_screen_init(void);
extern void ui_Screen3_screen_init(void);

// ========== ОБЩИЕ КОНСТАНТЫ ==========
static const char *TAG = "eth_example";
static const char *MQTT_TAG = "MQTT";
static const char *RS485_TAG = "RS485";

// ========== СТРУКТУРЫ ДАННЫХ ==========
static struct {
    uint8_t connected;
    uint8_t got_ip;
    char ip[16];
    char mac[18];
} s_eth_info = {0};

static esp_mqtt_client_handle_t mqtt_client = NULL;

// ========== ПАРАМЕТРЫ MQTT ==========
#define MQTT_BROKER_URI "mqtt://192.168.31.249:1883"
#define MQTT_USERNAME "stan"
#define MQTT_PASSWORD "stan"
#define MQTT_TOPIC_TEMPERATURE "SLSosnova/датчик температуры СБЕР"

// ========== ПАРАМЕТРЫ RS485 ==========
#define RS485_UART_NUM          UART_NUM_1
#define RS485_TXD_PIN           (47)
#define RS485_RXD_PIN           (48)
#define RS485_RTS_PIN           (UART_PIN_NO_CHANGE)
#define RS485_CTS_PIN           (UART_PIN_NO_CHANGE)
#define RS485_BAUD_RATE         (9600)

// ===== ГЛОБАЛЬНЫЙ CALLBACK ДЛЯ MODBUS =====
static void modbus_global_callback(holding_reg_params_t *params)
{
    ESP_LOGI("MODBUS_GLOBAL", "=== Update ===");
    ESP_LOGI("MODBUS_GLOBAL", "Screen2: ARC=%d (%.1f°C), HEAT=%d", 
             params->screen2.arc_value,
             params->screen2.arc_value / 10.0,
             params->screen2.heat_state);
    ESP_LOGI("MODBUS_GLOBAL", "Screen3: ARC=%d (%.1f°C), HEAT=%d", 
             params->screen3.arc_value,
             params->screen3.arc_value / 10.0,
             params->screen3.heat_state);
    
    bsp_display_lock(0);
    
    if (ui_Arc1) {
        lv_arc_set_value(ui_Arc1, params->screen2.arc_value);
    }
    if (ui_Label4) {
        char buf[16];
        lv_snprintf(buf, sizeof(buf), "%.1f", params->screen2.arc_value / 10.0);
        lv_label_set_text(ui_Label4, buf);
    }
    if (ui_heat1) {
        if (params->screen2.heat_state == 1) {
            lv_obj_set_style_bg_color(ui_heat1, lv_palette_main(LV_PALETTE_RED), 0);
            lv_obj_set_style_bg_opa(ui_heat1, LV_OPA_COVER, 0);
        } else {
            lv_obj_set_style_bg_color(ui_heat1, lv_palette_main(LV_PALETTE_BLUE), 0);
            lv_obj_set_style_bg_opa(ui_heat1, LV_OPA_COVER, 0);
        }
    }
    
    if (ui_Arc2) {
        lv_arc_set_value(ui_Arc2, params->screen3.arc_value);
    }
    if (ui_Label5) {
        char buf[16];
        lv_snprintf(buf, sizeof(buf), "%.1f", params->screen3.arc_value / 10.0);
        lv_label_set_text(ui_Label5, buf);
    }
    if (ui_heat2) {
        if (params->screen3.heat_state == 1) {
            lv_obj_set_style_bg_color(ui_heat2, lv_palette_main(LV_PALETTE_RED), 0);
            lv_obj_set_style_bg_opa(ui_heat2, LV_OPA_COVER, 0);
        } else {
            lv_obj_set_style_bg_color(ui_heat2, lv_palette_main(LV_PALETTE_BLUE), 0);
            lv_obj_set_style_bg_opa(ui_heat2, LV_OPA_COVER, 0);
        }
    }
    
    bsp_display_unlock();
}

// ========== MQTT HANDLERS ==========
static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;
    
    switch (event->event_id) {
        case MQTT_EVENT_CONNECTED:
            ESP_LOGI(MQTT_TAG, "Connected to MQTT broker at %s", MQTT_BROKER_URI);
            esp_mqtt_client_subscribe(mqtt_client, MQTT_TOPIC_TEMPERATURE, 0);
            ESP_LOGI(MQTT_TAG, "Subscribed to: %s", MQTT_TOPIC_TEMPERATURE);
            esp_mqtt_client_publish(mqtt_client, "/panel/status", "online", 0, 0, 1);
            break;
            
        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGI(MQTT_TAG, "Disconnected from MQTT broker");
            break;
            
        case MQTT_EVENT_DATA:
            ESP_LOGI(MQTT_TAG, "Received data from topic: %.*s", 
                     event->topic_len, event->topic);
            
            if (event->topic_len == strlen(MQTT_TOPIC_TEMPERATURE) &&
                strncmp(event->topic, MQTT_TOPIC_TEMPERATURE, event->topic_len) == 0) {
                
                cJSON *root = cJSON_ParseWithLength(event->data, event->data_len);
                if (root) {
                    cJSON *temp = cJSON_GetObjectItem(root, "temperature");
                    cJSON *hum = cJSON_GetObjectItem(root, "humidity");
                    
                    if (temp && hum) {
                        float temperature = temp->valuedouble;
                        float humidity = hum->valuedouble;
                        
                        ESP_LOGI(MQTT_TAG, "Parsed: temp=%.2f, hum=%.2f", temperature, humidity);
                        
                        bsp_display_lock(0);
                        
                        char temp_str[16];
                        char hum_str[16];
                        snprintf(temp_str, sizeof(temp_str), "%.1f°C", temperature);
                        snprintf(hum_str, sizeof(hum_str), "%.1f%%", humidity);

                        if (ui_temp1 && ui_hum1) {
                            lv_textarea_set_text(ui_temp1, temp_str);
                            lv_textarea_set_text(ui_hum1, hum_str);
                        }

                        if (ui_temp2 && ui_hum2) {
                            lv_textarea_set_text(ui_temp2, temp_str);
                            lv_textarea_set_text(ui_hum2, hum_str);
                        }

                        bsp_display_unlock();
                        
                        thermostat_update_temperature2(temperature);
                        thermostat_update_temperature(temperature);
                    }
                    cJSON_Delete(root);
                }
            }
            break;
            
        default:
            break;
    }
}

static void mqtt_app_start(void)
{
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = MQTT_BROKER_URI,
        .credentials.username = MQTT_USERNAME,
        .credentials.authentication.password = MQTT_PASSWORD,
        .network.disable_auto_reconnect = false,
        .session.last_will.topic = "/panel/status",
        .session.last_will.msg = "offline",
        .session.last_will.qos = 1,
        .session.last_will.retain = true,
        .task.stack_size = 8192,
        .task.priority = 5,
    };
    
    mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(mqtt_client);
}

void mqtt_publish(const char *topic, const char *data)
{
    if (mqtt_client) {
        int msg_id = esp_mqtt_client_publish(mqtt_client, topic, data, 0, 0, 0);
        ESP_LOGI(MQTT_TAG, "Published to %s, msg_id=%d", topic, msg_id);
    } else {
        ESP_LOGW(MQTT_TAG, "MQTT client not ready, cannot publish to %s", topic);
    }
}

static esp_err_t bsp_enable_ldo_vo4(void)
{
    static esp_ldo_channel_handle_t vo4_chan = NULL;
    esp_ldo_channel_config_t ldo_cfg = {
        .chan_id = 4,
        .voltage_mv = 3300,
    };

    esp_err_t ret = esp_ldo_acquire_channel(&ldo_cfg, &vo4_chan);
    if (ret != ESP_OK) {
        ESP_LOGE(RS485_TAG, "Failed to acquire LDO VO4: %s", esp_err_to_name(ret));
        return ret;
    }
    
    ESP_LOGI(RS485_TAG, "LDO VO4 set to 3300mV for RS485");
    return ESP_OK;
}

// ========== ETHERNET HANDLERS ==========
static void eth_event_handler(void *arg, esp_event_base_t event_base,
                              int32_t event_id, void *event_data)
{
    uint8_t mac_addr[6] = {0};
    esp_eth_handle_t eth_handle = *(esp_eth_handle_t *)event_data;

    switch (event_id) {
    case ETHERNET_EVENT_CONNECTED:
        esp_eth_ioctl(eth_handle, ETH_CMD_G_MAC_ADDR, mac_addr);
        ESP_LOGI(TAG, "Ethernet Link Up");
        snprintf(s_eth_info.mac, sizeof(s_eth_info.mac),
                 "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac_addr[0], mac_addr[1], mac_addr[2], 
                 mac_addr[3], mac_addr[4], mac_addr[5]);
        s_eth_info.connected = 1;
        break;
        
    case ETHERNET_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "Ethernet Link Down");
        s_eth_info.connected = 0;
        s_eth_info.got_ip = 0;
        memset(s_eth_info.ip, 0, sizeof(s_eth_info.ip));
        break;
        
    case ETHERNET_EVENT_START:
        ESP_LOGI(TAG, "Ethernet Started");
        break;
        
    case ETHERNET_EVENT_STOP:
        ESP_LOGI(TAG, "Ethernet Stopped");
        s_eth_info.connected = 0;
        s_eth_info.got_ip = 0;
        break;
        
    default:
        break;
    }
}

static void got_ip_event_handler(void *arg, esp_event_base_t event_base,
                                 int32_t event_id, void *event_data)
{
    ip_event_got_ip_t *event = (ip_event_got_ip_t *) event_data;
    const esp_netif_ip_info_t *ip_info = &event->ip_info;

    esp_ip4addr_ntoa(&ip_info->ip, s_eth_info.ip, sizeof(s_eth_info.ip));
    s_eth_info.got_ip = 1;
    
    ESP_LOGI(TAG, "Ethernet Got IP Address");
    ESP_LOGI(TAG, "~~~~~~~~~~~");
    ESP_LOGI(TAG, "ETHIP:" IPSTR, IP2STR(&ip_info->ip));
    ESP_LOGI(TAG, "ETHMASK:" IPSTR, IP2STR(&ip_info->netmask));
    ESP_LOGI(TAG, "ETHGW:" IPSTR, IP2STR(&ip_info->gw));
    ESP_LOGI(TAG, "~~~~~~~~~~~");
    
    // Запускаем MQTT только если Wi-Fi не запущен
    if (!wifi_is_connected()) {
        mqtt_app_start();
    }
}

// ========== MAIN ==========
void app_main(void)
{
    ESP_LOGI(TAG, "Starting ESP32-P4 with Ethernet, MQTT, RS485 and Wi-Fi");
    
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    ESP_LOGI(TAG, "Initializing BSP...");
    
	bsp_display_cfg_t cfg = {
	    .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
	    .buffer_size = BSP_LCD_DRAW_BUFF_SIZE / 4,  // ← В 4 раза меньше!
	    .double_buffer = false,                      // ← Отключаем
	    .flags = {
	        .buff_dma = false,
	        .buff_spiram = true,
	        .sw_rotate = false,
	    }
	};
    
    bsp_display_start_with_config(&cfg);
    bsp_display_backlight_on();
    bsp_display_brightness_set(80);
    
    ESP_LOGI(TAG, "Display initialized");
    
    ESP_LOGI(TAG, "Initializing UI...");
    bsp_display_lock(0);
    ui_init();
    bsp_display_unlock();
    vTaskDelay(pdMS_TO_TICKS(500));
    
    ESP_LOGI(TAG, "Enabling RS485 power...");
    ESP_ERROR_CHECK(bsp_enable_ldo_vo4());
    
    ESP_LOGI(TAG, "Initializing Modbus...");
    ESP_ERROR_CHECK(modbus_init());
    
    modbus_register_callback(modbus_global_callback);
    
    // ============================================================
    // ===== ИНИЦИАЛИЗАЦИЯ СЕТИ (Wi-Fi ПРИОРИТЕТ) =====
    // ============================================================
    ESP_LOGI(TAG, "Initializing Network...");
    
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    
    bool wifi_connected = false;
    bool eth_connected = false;
    
    // ===== 1. ПЫТАЕМСЯ ПОДКЛЮЧИТЬСЯ ПО WI-FI =====
    ESP_LOGI(TAG, "Trying Wi-Fi first...");
    
    ret = wifi_init_sta();
    if (ret == ESP_OK) {
        wifi_connected = true;
        wifi_info_t *wifi_info = wifi_get_info();
        ESP_LOGI(TAG, "Wi-Fi connected with IP: %s", wifi_info->ip);
        mqtt_app_start();  // Запускаем MQTT через Wi-Fi
    } else {
        ESP_LOGW(TAG, "Wi-Fi connection failed!");
    }
    
    // ===== 2. ЕСЛИ WI-FI НЕ ЗАРАБОТАЛ — ПЫТАЕМСЯ ETHERNET =====
    if (!wifi_connected) {
        ESP_LOGW(TAG, "Wi-Fi not available, trying Ethernet...");
        
        esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_ETH();
        esp_netif_t *eth_netif = esp_netif_new(&netif_config);
        
        eth_esp32_emac_config_t esp32_emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
        eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
        
        eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
        phy_config.phy_addr = 1;
        phy_config.reset_gpio_num = -1;
        
        esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);
        if (phy) {
            esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&esp32_emac_config, &mac_config);
            if (mac) {
                esp_eth_handle_t eth_handle = NULL;
                esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
                
                gpio_set_direction(51, GPIO_MODE_OUTPUT);
                gpio_set_level(51, 1);
                vTaskDelay(pdMS_TO_TICKS(100));
                
                if (esp_eth_driver_install(&eth_config, &eth_handle) == ESP_OK) {
                    esp_eth_netif_glue_handle_t glue = esp_eth_new_netif_glue(eth_handle);
                    esp_netif_attach(eth_netif, glue);
                    
                    esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL);
                    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_event_handler, NULL);
                    
                    if (esp_eth_start(eth_handle) == ESP_OK) {
                        ESP_LOGI(TAG, "Ethernet started, waiting for IP...");
                        
                        // Ждём IP-адрес 5 секунд
                        int wait_cycles = 0;
                        while (!s_eth_info.got_ip && wait_cycles < 50) {
                            vTaskDelay(pdMS_TO_TICKS(100));
                            wait_cycles++;
                        }
                        
                        if (s_eth_info.got_ip) {
                            eth_connected = true;
                            ESP_LOGI(TAG, "Ethernet got IP: %s (fallback mode)", s_eth_info.ip);
                            mqtt_app_start();  // Запускаем MQTT через Ethernet
                        } else {
                            ESP_LOGW(TAG, "Ethernet did not get IP");
                            gpio_set_level(51, 0);
                            esp_eth_driver_uninstall(eth_handle);
                        }
                    }
                }
            }
        }
    }
    
    if (wifi_connected) {
        ESP_LOGI(TAG, "System ready via Wi-Fi (primary)");
    } else if (eth_connected) {
        ESP_LOGI(TAG, "System ready via Ethernet (fallback)");
    } else {
        ESP_LOGE(TAG, "No network connection available!");
    }
    
    // ===== ОСНОВНОЙ ЦИКЛ =====
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(30000));
        
        if (wifi_connected) {
            wifi_info_t *wifi_info = wifi_get_info();
            ESP_LOGI(TAG, "Wi-Fi connected with IP: %s", wifi_info->ip);
            
            char heartbeat[64];
            snprintf(heartbeat, sizeof(heartbeat), "{\"ip\":\"%s\",\"uptime\":%d}", 
                     wifi_info->ip, (int)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000));
            if (mqtt_client) {
                esp_mqtt_client_publish(mqtt_client, "/panel/heartbeat", heartbeat, 0, 0, 0);
            }
        } else if (s_eth_info.got_ip && strlen(s_eth_info.ip) > 0) {
            ESP_LOGI(TAG, "Ethernet connected with IP: %s", s_eth_info.ip);
            
            char heartbeat[64];
            snprintf(heartbeat, sizeof(heartbeat), "{\"ip\":\"%s\",\"uptime\":%d}", 
                     s_eth_info.ip, (int)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000));
            if (mqtt_client) {
                esp_mqtt_client_publish(mqtt_client, "/panel/heartbeat", heartbeat, 0, 0, 0);
            }
        }
    }
}