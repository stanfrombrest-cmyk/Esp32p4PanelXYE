/*
 * rs485_modbus.c
 *
 * RS485 + Modbus RTU slave для ESP32-P4-86-Panel-ETH-2RO.
 * РЕАЛИЗАЦИЯ НА ЧИСТОМ UART - БЕЗ esp-modbus / freemodbus.
 *
 * ПОЧЕМУ БЕЗ esp-modbus: версия espressif/esp-modbus 2.1.3 при старте
 * на этой панели падала в mbc_serial_slave_controller_create():
 *   "mb notify queue creation error" (xQueueCreate возвращал NULL,
 *   ESP_ERR_INVALID_STATE), при этом в логе видны и другие сбои
 *   выделения ВНУТРЕННЕЙ RAM ("H_SDIO_DRV: RX buffer alloc failed").
 * Лёгкий собственный slave не создаёт тяжёлых очередей и задач,
 * занимает ~200 строк и решает задачу "просто запустить".
 * (Если позже понадобится полный стек esp-modbus - см. ANALYSIS.md.)
 *
 * Железо (wiki Waveshare):
 *   RS485 TXD = GPIO47, RXD = GPIO48 (питаются от LDO VO4, 3.3V)
 *   Направление у трансивера (THVD1406) автоматическое - RTS НЕ НУЖЕН.
 *   ВАЖНО: НЕ используйте GPIO16 как RTS! На этой плате GPIO16 - линия
 *   SDIO D2 к ESP32-C6 (WiFi через ESP-Hosted).
 *
 * Поддержка протокола (Modbus RTU, CRC16 poly 0xA001):
 *   FC 0x03 - чтение holding-регистров
 *   FC 0x06 - запись одного регистра
 *   FC 0x10 - запись нескольких регистров
 *   broadcast (адрес 0) - записи применяются, ответ не отправляется
 *   исключения: 0x01 (illegal function), 0x02 (illegal data address),
 *               0x03 (illegal data value)
 *
 * Карта holding-регистров (адреса 1-4, совместима с OldProject):
 *   1 = screen2.arc_value  (уставка Screen2, 150..360 => 15.0..36.0 °C)
 *   2 = screen2.heat_state (0/1)
 *   3 = screen3.arc_value  (уставка Screen3)
 *   4 = screen3.heat_state (0/1)
 */

#include "rs485_modbus.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_ldo_regulator.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "MODBUS";

// ===== ПАРАМЕТРЫ RS485 =====
#define RS485_UART_NUM          (UART_NUM_1)   // UART1 (UART0 - консоль)
#define RS485_TXD_PIN           (47)           // по wiki: RS485 TXD
#define RS485_RXD_PIN           (48)           // по wiki: RS485 RXD
#define RS485_BAUD_RATE         (9600)
#define RS485_SLAVE_UID         (1)

#define MB_RX_BUFFER_SIZE       (1024)         // кольцевой буфер UART RX
#define MB_FRAME_BUF_SIZE       (256)          // буфер принимаемого кадра
#define MB_REG_COUNT            (4)            // holding-регистров в карте
#define MB_MAX_REGS             (32)           // максимум за один запрос FC03/FC16

// Указатель на 4 регистра подряд: screen2.arc, screen2.heat,
// screen3.arc, screen3.heat (адреса 1..4)
#define MB_REGS                 ((uint16_t *)&holding_reg_params)

// ===== СОСТОЯНИЕ =====
static holding_reg_params_t holding_reg_params = {
    .screen2 = {
        .arc_value = 220,    // 22.0°C по умолчанию
        .heat_state = 0      // Выключено
    },
    .screen3 = {
        .arc_value = 220,    // 22.0°C по умолчанию
        .heat_state = 0      // Выключено
    }
};

static modbus_change_callback_t change_callback = NULL;
static volatile bool modbus_running = false;

// ===== СТАТИСТИКА (для тестовой страницы ui_Screen4) =====
static modbus_stats_t s_stats = {
    .requests = 0,
    .writes = 0,
    .crc_errors = 0,
    .last_offset = -1,
    .last_value = 0,
    .last_event_s = 0,
};

// ============================================================
// ===== ПИТАНИЕ RS485 (LDO VO4 = 3.3V для GPIO47/48) =====
// ============================================================
esp_err_t rs485_power_enable(void)
{
    ESP_LOGI(TAG, "Enabling RS485 power (LDO VO4)...");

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

// ============================================================
// ===== CRC16 MODBUS (poly 0xA001, init 0xFFFF) =====
// ============================================================
static uint16_t mb_crc16(const uint8_t *buf, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)buf[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1) {
                crc = (uint16_t)((crc >> 1) ^ 0xA001);
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

// ============================================================
// ===== ОТПРАВКА =====
// ============================================================
// Отправка кадра с добавлением CRC В КОНЕЦ буфера.
// ВНИМАНИЕ: буфер frame должен быть размером минимум len + 2 байта!
static void mb_send(uint8_t *frame, size_t len)
{
    uint16_t crc = mb_crc16(frame, len);
    frame[len]     = (uint8_t)(crc & 0xFF);      // CRC lo первым
    frame[len + 1] = (uint8_t)(crc >> 8);
    uart_write_bytes(RS485_UART_NUM, frame, len + 2);
}

static void mb_send_exception(uint8_t func, uint8_t code)
{
    uint8_t r[5] = { RS485_SLAVE_UID, (uint8_t)(func | 0x80), code }; // 3 + 2 байта под CRC
    mb_send(r, 3);
}

// Запись регистра: статистика + колбэк (обновление UI)
static void mb_reg_written(uint16_t idx, uint16_t value, bool broadcast)
{
    MB_REGS[idx] = value;
    s_stats.writes++;
    s_stats.last_offset = (int32_t)idx;
    s_stats.last_value  = value;
    s_stats.last_event_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);

    if (!broadcast && change_callback) {
        change_callback(&holding_reg_params);
    }
}

// ============================================================
// ===== ОБРАБОТКА ПРИНЯТОГО КАДРА =====
// ============================================================
static void mb_process_frame(const uint8_t *rx, size_t len)
{
    if (len < 4) {
        return; // мусор на линии (мин. кадр: addr+func+crc)
    }

    bool broadcast = (rx[0] == 0);
    if (!broadcast && rx[0] != RS485_SLAVE_UID) {
        return; // чужой адрес - молча игнорируем
    }

    uint16_t crc_calc = mb_crc16(rx, len - 2);
    uint16_t crc_recv = (uint16_t)rx[len - 2] | ((uint16_t)rx[len - 1] << 8);
    if (crc_calc != crc_recv) {
        s_stats.crc_errors++;
        ESP_LOGW(TAG, "CRC error, len=%u (проверь линию/скорость)",
                 (unsigned)len);
        return;
    }

    uint8_t func = rx[1];
    s_stats.requests++;
    s_stats.last_event_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);

    // ===== FC03: Read Holding Registers =====
    if (func == 0x03) {
        if (len != 8) {
            return;
        }
        uint16_t start = ((uint16_t)rx[2] << 8) | rx[3];
        uint16_t qty   = ((uint16_t)rx[4] << 8) | rx[5];
        if (qty < 1 || qty > MB_MAX_REGS ||
            start < 1 || (start + qty - 1) > MB_REG_COUNT) {
            if (!broadcast) {
                mb_send_exception(func, 0x02);
            }
            return;
        }
        if (broadcast) {
            return; // чтение по broadcast не имеет смысла
        }
        uint8_t resp[7 + 2 * MB_MAX_REGS]; // 5 заголовок + данные + 2 CRC
        size_t i = 0;
        resp[i++] = RS485_SLAVE_UID;
        resp[i++] = 0x03;
        resp[i++] = (uint8_t)(qty * 2);
        for (uint16_t k = 0; k < qty; k++) {
            uint16_t v = MB_REGS[start - 1 + k];
            resp[i++] = (uint8_t)(v >> 8);
            resp[i++] = (uint8_t)(v & 0xFF);
        }
        mb_send(resp, i);
        ESP_LOGI(TAG, "FC03 read: start=%u qty=%u", start, qty);
    }
    // ===== FC06: Write Single Register =====
    else if (func == 0x06) {
        if (len != 8) {
            return;
        }
        uint16_t addr  = ((uint16_t)rx[2] << 8) | rx[3];
        uint16_t value = ((uint16_t)rx[4] << 8) | rx[5];
        if (addr < 1 || addr > MB_REG_COUNT) {
            if (!broadcast) {
                mb_send_exception(func, 0x02);
            }
            return;
        }
        mb_reg_written(addr - 1, value, broadcast);
        if (!broadcast) {
            uint8_t resp[8];     // эхо запроса 6 байт + 2 байта CRC
            memcpy(resp, rx, 6); // ответ на FC06 = эхо запроса
            mb_send(resp, 6);
        }
        ESP_LOGI(TAG, "FC06 write R%u = %u", addr, value);
    }
    // ===== FC16 (0x10): Write Multiple Registers =====
    else if (func == 0x10) {
        if (len < 9) {
            return;
        }
        uint16_t start = ((uint16_t)rx[2] << 8) | rx[3];
        uint16_t qty   = ((uint16_t)rx[4] << 8) | rx[5];
        uint16_t bcnt  = rx[6];
        if (len != (size_t)(9 + qty * 2) || qty < 1 || qty > MB_MAX_REGS ||
            start < 1 || (start + qty - 1) > MB_REG_COUNT || bcnt != qty * 2) {
            if (!broadcast) {
                mb_send_exception(func,
                                  (start < 1 || (start + qty - 1) > MB_REG_COUNT)
                                      ? 0x02 : 0x03);
            }
            return;
        }
        for (uint16_t k = 0; k < qty; k++) {
            uint16_t v = ((uint16_t)rx[7 + 2 * k] << 8) | rx[8 + 2 * k];
            mb_reg_written(start - 1 + k, v, broadcast);
        }
        if (!broadcast) {
            uint8_t resp[8];     // 6 байт ответа + 2 байта CRC
            resp[0] = RS485_SLAVE_UID;
            resp[1] = 0x10;
            resp[2] = rx[2];
            resp[3] = rx[3];
            resp[4] = rx[4];
            resp[5] = rx[5];
            mb_send(resp, 6);
        }
        ESP_LOGI(TAG, "FC16 write: start=%u qty=%u", start, qty);
    }
    // ===== Неизвестная функция =====
    else {
        if (!broadcast) {
            mb_send_exception(func, 0x01);
        }
        ESP_LOGW(TAG, "Unsupported function 0x%02X", func);
    }
}

// ============================================================
// ===== ЗАДАЧА ПРИЁМА =====
// Разделитель кадров - тишина на линии. На 9600 8N1 межкадровый
// интервал T3.5 = 3.5 символа = 4 мс. При CONFIG_FREERTOS_HZ=100
// один тик = 10 мс > 4 мс, поэтому "линия молчала >= 1 тик" == кадр
// закончился. Кадр копится в буфер, затем обрабатывается целиком.
// ============================================================
static void modbus_rx_task(void *arg)
{
    uint8_t buf[MB_FRAME_BUF_SIZE];
    size_t len = 0;

    while (modbus_running) {
        // Ждём первый байт кадра (можем спать сколько угодно)
        int n = uart_read_bytes(RS485_UART_NUM, buf, 1, pdMS_TO_TICKS(200));
        if (n <= 0) {
            continue;
        }
        len = 1;

        // Добираем кадр до паузы
        for (;;) {
            n = uart_read_bytes(RS485_UART_NUM, buf + len,
                                sizeof(buf) - len, 0);
            if (n > 0) {
                len += (size_t)n;
                continue;
            }
            vTaskDelay(1); // 10 мс тишины = конец кадра
            n = uart_read_bytes(RS485_UART_NUM, buf + len,
                                sizeof(buf) - len, 0);
            if (n > 0) {
                len += (size_t)n;
                continue; // кадр ещё шёл
            }
            break;
        }

        if (len >= 4) {
            mb_process_frame(buf, len);
        }
        len = 0;
    }

    vTaskDelete(NULL);
}

// ============================================================
// ===== ИНИЦИАЛИЗАЦИЯ =====
// ============================================================
esp_err_t modbus_init(void)
{
    if (modbus_running) {
        ESP_LOGW(TAG, "Modbus already running");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing Modbus RTU slave (raw UART, no esp-modbus)...");
    ESP_LOGI(TAG, "  UART%d, TXD=%d, RXD=%d, baud=%d, UID=%d",
             RS485_UART_NUM, RS485_TXD_PIN, RS485_RXD_PIN,
             RS485_BAUD_RATE, RS485_SLAVE_UID);

    // ===== UART1: 9600 8N1 =====
    uart_config_t uart_config = {
        .baud_rate  = RS485_BAUD_RATE,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t ret = uart_driver_install(RS485_UART_NUM,
                                        MB_RX_BUFFER_SIZE, 0, 0, NULL, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = uart_param_config(RS485_UART_NUM, &uart_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "uart_param_config failed: %s", esp_err_to_name(ret));
        uart_driver_delete(RS485_UART_NUM);
        return ret;
    }

    ret = uart_set_pin(RS485_UART_NUM, RS485_TXD_PIN, RS485_RXD_PIN,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "uart_set_pin failed: %s", esp_err_to_name(ret));
        uart_driver_delete(RS485_UART_NUM);
        return ret;
    }

    // RS485 half duplex: UART аппаратно игнорирует приём во время передачи.
    // RTS не нужен - направление у трансивера платы автоматическое.
    uart_set_mode(RS485_UART_NUM, UART_MODE_RS485_HALF_DUPLEX);

    modbus_running = true;
    if (xTaskCreate(modbus_rx_task, "modbus_rx", 4096, NULL, 5, NULL) != pdPASS) {
        modbus_running = false;
        uart_driver_delete(RS485_UART_NUM);
        ESP_LOGE(TAG, "Failed to create modbus_rx task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Modbus RTU Slave initialized (raw UART)");
    ESP_LOGI(TAG, "Slave address: %d", RS485_SLAVE_UID);
    ESP_LOGI(TAG, "FC03/FC06/FC16, 9600 8N1, holding regs 1-4");
    ESP_LOGI(TAG, "Register 1 (Screen2 ARC)  = %d (%.1f C)",
             holding_reg_params.screen2.arc_value,
             holding_reg_params.screen2.arc_value / 10.0);
    ESP_LOGI(TAG, "Register 2 (Screen2 HEAT) = %d",
             holding_reg_params.screen2.heat_state);
    ESP_LOGI(TAG, "Register 3 (Screen3 ARC)  = %d (%.1f C)",
             holding_reg_params.screen3.arc_value,
             holding_reg_params.screen3.arc_value / 10.0);
    ESP_LOGI(TAG, "Register 4 (Screen3 HEAT) = %d",
             holding_reg_params.screen3.heat_state);
    ESP_LOGI(TAG, "========================================");

    return ESP_OK;
}

// ============================================================
// ===== ПУБЛИЧНЫЕ ФУНКЦИИ =====
// ============================================================
bool modbus_is_running(void)
{
    return modbus_running;
}

void modbus_register_callback(modbus_change_callback_t callback)
{
    change_callback = callback;
}

holding_reg_params_t* modbus_get_registers(void)
{
    return &holding_reg_params;
}

void modbus_get_stats(modbus_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

// ===== ОБНОВЛЕНИЕ ИЗ UI (SCREEN 2) =====
void modbus_update_screen2_arc(uint16_t value)
{
    if (value >= 150 && value <= 360) {
        holding_reg_params.screen2.arc_value = value;
        ESP_LOGI(TAG, "Screen2 ARC updated to %d (%.1f C)", value, value / 10.0);
    }
}

void modbus_update_screen2_heat(uint8_t state)
{
    uint16_t new_state = (state ? 1 : 0);
    if (holding_reg_params.screen2.heat_state != new_state) {
        holding_reg_params.screen2.heat_state = new_state;
        ESP_LOGI(TAG, "Screen2 HEAT updated to %d", new_state);
    }
}

// ===== ОБНОВЛЕНИЕ ИЗ UI (SCREEN 3) =====
void modbus_update_screen3_arc(uint16_t value)
{
    if (value >= 150 && value <= 360) {
        holding_reg_params.screen3.arc_value = value;
        ESP_LOGI(TAG, "Screen3 ARC updated to %d (%.1f C)", value, value / 10.0);
    }
}

void modbus_update_screen3_heat(uint8_t state)
{
    uint16_t new_state = (state ? 1 : 0);
    if (holding_reg_params.screen3.heat_state != new_state) {
        holding_reg_params.screen3.heat_state = new_state;
        ESP_LOGI(TAG, "Screen3 HEAT updated to %d", new_state);
    }
}
