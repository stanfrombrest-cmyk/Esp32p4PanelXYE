#ifndef RS485_CONTROL_H
#define RS485_CONTROL_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Включение питания RS485 (LDO VO4)
 * 
 * @return esp_err_t ESP_OK если успешно
 */
esp_err_t rs485_power_enable(void);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif // RS485_CONTROL_H