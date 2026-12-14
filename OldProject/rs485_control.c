#include "rs485_control.h"
#include "esp_log.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_ldo_regulator.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "RS485";

// Параметры RS485
#define RS485_TXD_PIN           (47)
#define RS485_RXD_PIN           (48)
#define RS485_RTS_PIN           (16)  // Пин управления направлением
#define RS485_BAUD_RATE         (9600)

// Включение питания LDO VO4 для GPIO 47 и 48
esp_err_t rs485_power_enable(void)
{
    ESP_LOGI(TAG, "Enabling RS485 power...");
    
    static esp_ldo_channel_handle_t vo4_chan = NULL;
    esp_ldo_channel_config_t ldo_cfg = {
        .chan_id = 4,
        .voltage_mv = 3300,
    };

    esp_err_t ret = esp_ldo_acquire_channel(&ldo_cfg, &vo4_chan);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to acquire LDO VO4: %s", esp_err_to_name(ret));
        return ret;
    }
    
    ESP_LOGI(TAG, "LDO VO4 set to 3300mV for RS485");
    return ESP_OK;
}