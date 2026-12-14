# Анализ проекта: найденные ошибки и предложения по улучшению

Дата: 2026-12-14. Проект: ESP32-P4-86-Panel-ETH-2RO, ESP-IDF 6.0, LVGL 9.3.

## 1. Критичные (дедлок, безопасность)

### 1.1. Дедлок при MQTT disconnect/connect из UI
`mqtt_switch_event_cb()` и `mqtt_connect_btn_event_cb()` (components/ui_handler/ui_handler.c)
выполняются в задаче esp_lvgl_port, пока та держит `lvgl_port_lock`. Внутри вызывается
`mqtt_disconnect_from_ui()` / `mqtt_connect_with_params()` → `esp_mqtt_client_stop()`
и `esp_mqtt_client_destroy()`, которые ждут остановки MQTT-задачи. Но MQTT-задача при
остановке шлёт `MQTT_EVENT_DISCONNECTED` → `connection_callback(false)` →
`on_mqtt_connection()` (main.c) → `ui_update_mqtt_status()` → `lvgl_port_lock(0)`.
Получается цикл: LVGL-задача ждёт MQTT-задачу, MQTT-задача ждёт LVGL lock → взаимная
блокировка.

Рекомендация:
- в `on_mqtt_connection()` обновлять UI через `lv_async_call()` (не блокируя);
- либо не вызывать stop/destroy из LVGL-колбэков — отправлять команду сетевой задаче
  (уже есть `s_net_queue` в main.c).

### 1.2. Реальные WiFi-креды в дефолтах Kconfig
В `components/wifi/Kconfig.projbuild` стояли дефолты `Xiaomi_EEDD` / `xiaomiax6000`
(похоже на реальные SSID/пароль). Репозиторий публичный → утечка.
Заменены на `myssid` / `mypassword`. Значения нигде не используются в коде
(wifi_manager читает SSID/пароль из NVS), так что замена ничего не ломает.
Пароль при этом лучше сменить на роутере, раз он попал в чат/архив.

## 2. Логические ошибки

### 2.1. Бесконечные WiFi-ретраи
`wifi_manager_connect()` сбрасывает `s_retry_count = 0`, но таймер ретрая
`retry_timer_cb()` увеличивает его и зовёт connect → счётчик никогда не дойдёт до
`MAX_RETRY_ATTEMPTS`, ретраи идут бесконечно каждые 5 с.
Фикс: не сбрасывать счётчик в connect (или передавать attempt в connect).

### 2.2. `ui_update_heater_state()`: текст всегда "HEATING"
В обеих ветках (on/off) ставится один и тот же текст `HEATING`, меняется только цвет
(ui_handler.c, ветка else должна ставить, например, "IDLE"/"OFF").

### 2.3. BLE: тип адреса не сохраняется
`ble_connect()` всегда подключается с `BLE_ADDR_PUBLIC`. Для устройств со static random
адресом (LYWSD03MMC и большинство современных сенсоров) подключение может фейлиться.
Нужно при скане сохранять `event->disc.addr.type` вместе с адресом и использовать его
в `ble_gap_connect()`.

### 2.4. NVS BLE-устройства перезаписывается при каждом подключении
`on_connection_change()` (main.c) сохраняет устройство в NVS при любом успешном
connect, включая автоподключение — сохранённый выбор затирается автоматически
подключённым. Логично сохранять только при выборе пользователем.

### 2.5. Двойная логика WiFi-ретраев
`try_wifi_reconnect()` (main.c, 5 попыток) и retry-таймер wifi_manager (ещё 3 попытки)
работают одновременно — при fallback после падения Ethernet попытки дублируются.

## 3. Конфигурация сборки

### 3.1. Дублирование Kconfig-символов
`ESP_WIFI_SSID` / `ESP_WIFI_PASSWORD` объявлены и в `main/Kconfig.projbuild`, и в
`components/wifi/Kconfig.projbuild` — Kconfig выдаёт предупреждение о повторном
определении. Оба символа нигде не читаются — можно удалить оба файла целиком.

### 3.2. Оптимизация
`CONFIG_COMPILER_OPTIMIZATION_DEBUG=y` (-Og). Для релиза — `-O2`
(CONFIG_COMPILER_OPTIMIZATION_PERF).

### 3.3. Таблица разделов
factory 8MB + storage 7MB ≈ 15.5MB из 32MB flash; 16MB не используется, OTA-слотов нет.
На будущее (новое GUI с ассетами): либо otadata + ota_0/ota_1 (A/B-обновления),
либо расширить storage под assets. Также нет партиции coredump — полезно добавить
`coredump, data, coredump, ...` для отладки дедлоков/крашей.

### 3.4. Имя проекта
`CMakeLists.txt`: `project(app-template)` → стоит переименовать в реальное имя
(например, `Esp32p4PanelXYE`).

## 4. Мёртвый код / файлы

- `components/mqtt_handler/mqtt_discovery.c`, `mqtt_discovery_thermostat.c`,
  `include/mqtt_discovery.h` — не включены в CMakeLists, не компилируются (функционал
  Home Assistant discovery удалён из кода). Удалить или восстановить.
- `components/mqtt_handler/Kconfig.projbuild` — опции MQTT_HANDLER_* нигде не
  используются.
- `components/ui/images/ui_img_auto2_png.c`, `ui_img_ecco2_png.c`, `ui_img_heat2_png.c` —
  не в CMakeLists и не объявлены в ui.h (заготовки под новое GUI). Либо убрать из репо,
  либо добавить в сборку, когда будут использоваться.
- `components/wifi/component.mk`, `components/mqtt_handler/component.mk` — legacy GNU
  Make files, в ESP-IDF 6 не нужны.
- `mqtt_publish_wifi_info()` — объявлена и реализована, но нигде не вызывается
  (похоже, публикация статуса в MQTT не подключена: сейчас публикуется только "online").
- Дублирующиеся typedef-ы колбэков wifi (`wifi_connected_cb_t` и т.п.) объявлены заново
  в wifi_manager.c вместо wifi_manager.h.

## 5. Прочее

### 5.1. Двойной вызов lv_timer_handler
`bsp_display_start()` уже запускает задачу esp_lvgl_port, которая сама вызывает
`lv_timer_handler()`. Цикл в `app_main()` с повторным вызовом — лишняя нагрузка.
Достаточно `vTaskDelete(NULL)` (или пустой цикл с vTaskDelay), UI-лочить через
`bsp_display_lock()/bsp_display_unlock()`.

### 5.2. `.clangd` с захардкоженным путём
`CompilationDatabase: C:\Users\test\workspace\2\source2408\build` — на других машинах
clangd не заработает. Заменить на относительный `build` (или убрать строку).

### 5.3. Ethernet PHY reset
`ethernet_start()` дёргает GPIO51 вручную, а в `phy_cfg.reset_gpio_num = -1`.
Корректнее: `phy_cfg.reset_gpio_num = 51` — драйвер IP101 сам выполнит reset
с нужными таймингами.

### 5.4. Эмодзи в логах
В ESP_LOGI/LOGW много эмодзи (✅⚠️ и т.п.) — в serial-консоли отображается мусором.
Для чтения логов через idf.py monitor лучше убрать.

### 5.5. CRLF-окончания
Часть файлов (Kconfig.projbuild и др.) — с Windows CRLF. Для репо лучше LF + .gitattributes
(`* text=auto`).

### 5.6. README
Был шаблонный ("ESP-IDF template app") — заменён на реальное описание проекта.

## 6. Что не реализовано (план на будущее)

- Реле 1/2: GPIO32 / GPIO46 — готовы к использованию, в коде не задействованы
- RS485: GPIO47 (TXD) / GPIO48 (RXD), авто-направление — в коде нет
- MQTT-подписка на командные топики (управление реле из HA), Home Assistant discovery
- Питание MicroSD (GPIO45) / SPIFFS storage — партиция есть, ФС не монтируется
- Аудио (ES8311/ES7210, PA GPIO53) — есть в BSP, не используется

## 7. Соответствие железу (по wiki Waveshare)

Используемые пины совпадают со схемой:
- Ethernet: MDC=31, MDIO=52, RST=51 (IP101), PHY addr 1 — ОК
- Дисплей: через BSP waveshare/esp32_p4_wifi6_touch_lcd_4b v2.0.0 (RESET=27, BL=33/26) — ОК
- Тач GT911: через BSP (SDA=7, SCL=8, RST=23) — ОК
- ESP32-C6: ESP-Hosted 2.12.11 по SDIO (slot 1, 4-bit, 40MHz) — ОК

## 8. Обновление 2026-12-14: объединение с OldProject (RS485 Modbus)

- Создан компонент `components/rs485_modbus` — объединение
  OldProject/modbus_control.c + rs485_control.c: LDO VO4 (питание RS485 3.3V),
  Modbus RTU slave (UART1, 9600 8N1, UID=1, holding-регистры 1-4), та же структура
  `holding_reg_params_t` и тот же API, что в OldProject (совместимо).
- **Найден серьёзный конфликт GPIO**: в OldProject GPIO16 использовался как RTS-пин
  RS485, но на этой плате GPIO16 — линия SDIO D2 к ESP32-C6 (WiFi через ESP-Hosted,
  см. CONFIG_ESP_HOSTED_SDIO_PIN_D2=16). Дёргая GPIO16, RS485-код ломает WiFi.
  В объединённом компоненте RTS по умолчанию отключён (UART_PIN_NO_CHANGE) —
  у трансивера платы автоматическое управление направлением (по wiki Waveshare).
- Добавлена тестовая страница Screen4 (RS485 MODBUS TEST): статус, значения
  регистров R1-R4, счётчики REQ/WR, последнее событие, кнопка тестовой записи
  "+1.0 C -> R1", кнопка BACK. Старые страницы (Screen1-3) сохранены, на главном
  меню добавлена кнопка RS485 (Button3).
- Обновлены main.c (инициализация RS485 + колбэк), idf_component.yml
  (espressif/esp-modbus ^2.1.3), ui_handler (обновление страницы).

## 9. Обновление 2026-12-14: RS485 не стартовал — диагностика и решение

### 9.1. Симптом
```
I (14268) MODBUS: Initializing Modbus RTU slave...
E (14288) mbc_serial.slave: mbc_serial_slave_controller_create(186): mb notify queue creation error.
E (14288) mbc_serial.slave: mbc_serial_slave_create(239): mbc create returns (0x101).
E (14298) MAIN: Modbus init failed: ESP_ERR_INVALID_STATE
W (16888) H_SDIO_DRV: RX buffer alloc failed (len=1024); dropping read
```
Номера строк 186/187 и 239/240 точно совпадают с исходником esp-modbus **v2.1.3**
(`modbus/mb_controller/serial/mbc_serial_slave.c`): NULL вернул
`xQueueCreate(CONFIG_FMB_CONTROLLER_NOTIFY_QUEUE_SIZE, sizeof(mb_param_info_t))`,
причём `xEventGroupCreate()` за 20 мс до этого прошёл успешно. В том же логе
ESP-Hosted позже не смог выделить даже 1 КБ внутреннего буфера — в системе
заканчивается **внутренняя RAM** (всего ~440 КБ heap_init, а её едят WiFi-remote,
LWIP, NimBLE, esp-hosted, LVGL, MQTT). Важный вклад вносил NimBLE:
`CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL=y` — все его пулы аллоцировались
из внутренней RAM.

### 9.2. Что сделано
1. **sdkconfig**: `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y` (и legacy-алианс
   `CONFIG_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`) — NimBLE теперь берёт память из
   PSRAM, освобождая десятки КБ внутренней RAM. Это лечит и варинги ESP-Hosted
   `RX buffer alloc failed`.
2. **esp-modbus убран из зависимостей** (`main/idf_component.yml`): управляемый
   стек v2.1.3 на P4 нестабилен, для задачи "просто запустить" он не нужен.
   Если позже понадобится полный стек (ASCII, TCP, master) — верните
   `espressif/esp-modbus` и протестируйте на свежей версии (после 2.1.3).
3. **components/rs485_modbus переписан на чистый UART** (без внешних стеков):
   uart_driver_install(UART1, rx 1024) + своя задача `modbus_rx_task`, CRC16
   (poly 0xA001), FC03/FC06/FC16, broadcast (адрес 0), исключения 0x01/0x02/0x03,
   разделитель кадров — пауза на линии >= 1 тик (10 мс > T3.5=4 мс на 9600).
   API и карта регистров прежние (`holding_reg_params_t`, `modbus_init()`,
   статистика) — main.c, ui_handler и Screen4 изменений не потребовали.
4. В статистику добавлен счётчик `crc_errors` (диагностика линии), он выводится
   на Screen4 (REQ/WR/CRC-ERR).
5. sdkconfig: записи `CONFIG_FMB_*` станут неактуальными и исчезнут при следующей
   регенерации — это нормально.

### 9.3. Прочие рекомендации по sdkconfig (пока не применены)
- `CONFIG_COMPILER_OPTIMIZATION_DEBUG` (-Og) → можно переключить на
  `CONFIG_COMPILER_OPTIMIZATION_PERF` (-O2): быстрее и меньше flash. Для активной
  отладки -Og удобнее, решать по ситуации.
- `CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=32` — при активном трафике можно снизить до 8-16
  (экономия внутренней RAM), или наоборот проверить на переполнение под нагрузкой.
- `CONFIG_ESP_WIFI_SSID/PASSWORD` (myssid/mypassword) — нигде не используются,
  можно вообще убрать секцию Example Configuration.

## 10. Обновление 2026-12-14: чистка репозитория
- Удалены мусорные файлы `1` и `OldProject/1` (1 байт, созданы случайно через
  web-интерфейс GitHub).

