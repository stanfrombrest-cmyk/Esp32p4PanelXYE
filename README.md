# ESP32-P4-86-Panel — панель управления (XYE)

Проект для панели **Waveshare ESP32-P4-86-Panel-ETH-2RO** (та же основная плата, что и
ESP32-P4-WIFI6-Touch-LCD-4B, SKU 31570): экран 4" 720x720 IPS MIPI-DSI, тач GT911,
Ethernet IP101, WiFi 6 через ESP32-C6 (ESP-Hosted), BLE (NimBLE), аудио ES8311/ES7210.
Сборка на **ESP-IDF 6.0** (ESP IDE).

 Wiki панели: https://www.waveshare.com/wiki/ESP32-P4-86-Panel-ETH-2RO

## Возможности

- WiFi-подключение с сохранением учётных данных в NVS, автопереподключение
- Ethernet (RMII, PHY IP101: MDC=GPIO31, MDIO=GPIO52, RST=GPIO51, ADDR=1) — основной канал
- Автоматическое переключение Ethernet → WiFi fallback и обратно (задача `network_task`)
- BLE-сканер и подключение к термогигрометрам Xiaomi (LYWSD03MMC: сервис 0x181A,
  температура 0x2A6E, влажность 0x2A6F, батарея 0x2A19), автоподключение к сохранённому
  устройству
- MQTT: подключение из UI, сохранение кредов в NVS, LWT-статус, автопереподключение,
  периодическая публикация статуса раз в 20 с
- RS485 Modbus RTU slave (esp-modbus 2.x): UART1 9600 8N1, Slave ID 1, holding-регистры
  1-4 (уставки/нагреватели Screen2 и Screen3), питание через LDO VO4, тестовая
  страница Screen4 со статистикой запросов/записей
- UI: SquareLine Studio (LVGL 9.3): Screen1 — главное меню, Screen2 — настройки
  WiFi/BLE/MQTT, Screen3 — термостат/данные, Screen4 — тест RS485 Modbus

## Структура

```
main/                  — app_main, сетевая задача переключения Ethernet/WiFi
components/
  ui/                  — сгенерированный SquareLine UI (экраны, шрифты, картинки)
  ui_handler/          — связка UI <-> wifi/ble/mqtt/ethernet (колбэки, экраны)
  wifi/                — wifi_manager: STA, NVS-креды, ретраи
  ethernet/            — Ethernet: IP101, события link up/down, got IP
  ble_handler/         — NimBLE central: скан, GATT-клиент, чтение датчиков
  mqtt_handler/        — esp-mqtt клиент, NVS-креды, задачи публикации/реконнекта
  rs485_modbus/        — RS485 (LDO VO4) + Modbus RTU slave (регистры 1-4, статистика)
```

## Сборка (ESP-IDF 6.0)

```bash
idf.py set-target esp32p4
idf.py build flash monitor
```

Целевая платформа esp32p4, flash 32MB, кастомная таблица разделов `partitions.csv`
(factory 8MB + spiffs storage 7MB), PSRAM HEX 200MHz.

## Известные ограничения (см. ANALYSIS.md)

- MQTT: потенциальный дедлок при disconnect из UI (UI-колбэк держит LVGL lock, а
  esp_mqtt_client_destroy ждёт остановки MQTT-задачи, которая лочит LVGL)
- WiFi: счётчик ретраев сбрасывается в connect → бесконечные попытки
- BLE: подключение всегда с BLE_ADDR_PUBLIC — для устройств со static random адресом
  нужно сохранять тип адреса из скана
- Реле (GPIO32/GPIO46) пока не задействованы
- ВНИМАНИЕ: GPIO16 занят линией SDIO D2 к ESP32-C6 — не использовать как RTS/GPIO!

## Лицензия

Public Domain / CC0 (шаблон ESP-IDF).
