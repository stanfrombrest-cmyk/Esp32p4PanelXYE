#include "ui_handler.h"
#include "ui.h"
#include "wifi_manager.h"
#include "ble_handler.h"
#include "mqtt_handler.h"
#include "rs485_modbus.h"
#include "esp_log.h"
#include "lvgl.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "UI_HANDLER";

// ============================================================
// ===== ВСПОМОГАТЕЛЬНАЯ: УПРАВЛЕНИЕ КНОПКОЙ CONNECT (WiFi) =====
// ============================================================
static void set_connect_btn_enabled(bool enabled)
{
    if (ui_wificonnect != NULL) {
        if (enabled) {
            lv_obj_clear_state(ui_wificonnect, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(ui_wificonnect, LV_STATE_DISABLED);
        }
    }
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНАЯ: УПРАВЛЕНИЕ КНОПКОЙ CONNECT (MQTT) =====
// ============================================================
static void set_mqtt_connect_btn_enabled(bool enabled)
{
    if (ui_mqttconnect != NULL) {
        if (enabled) {
            lv_obj_clear_state(ui_mqttconnect, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(ui_mqttconnect, LV_STATE_DISABLED);
        }
    }
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНАЯ: ЦВЕТ WiFi-ПАНЕЛИ =====
// ============================================================
static void set_wifi_panel_color(bool connected)
{
    if (ui_wifi_panel != NULL) {
        lv_obj_set_style_bg_color(ui_wifi_panel,
            lv_color_hex(connected ? 0x33AD4A : 0xC5C5C5), 0);
    }
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНАЯ: ЦВЕТ BLE-ПАНЕЛИ =====
// ============================================================
static void set_ble_panel_color(bool connected)
{
    if (ui_ble_panel != NULL) {
        lv_obj_set_style_bg_color(ui_ble_panel,
            lv_color_hex(connected ? 0x33AD4A : 0xC5C5C5), 0);
    }
}

// ============================================================
// ===== ВСПОМОГАТЕЛЬНАЯ: ЦВЕТ MQTT-ПАНЕЛИ =====
// ============================================================
static void set_mqtt_panel_color(bool connected)
{
    if (ui_mqttpanel != NULL) {
        lv_obj_set_style_bg_color(ui_mqttpanel,
            lv_color_hex(connected ? 0x33AD4A : 0xC5C5C5), 0);
    }
}

// Защита от рекурсии при программном переключении ui_mqttswitch
static bool mqtt_ui_sync = false;

// ============================================================
// ===== ОБРАБОТЧИК ФОКУСА TEXTAREA (клавиатура) =====
// ============================================================
static void textarea_focus_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target(e);
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_FOCUSED) {
        if (lv_obj_has_state(ta, LV_STATE_DISABLED)) {
            return;
        }
        lv_keyboard_set_textarea(ui_Keyboard2, ta);
        lv_obj_remove_flag(ui_Keyboard2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(ui_Keyboard2);
    }
    else if (code == LV_EVENT_DEFOCUSED) {
        lv_obj_add_flag(ui_Keyboard2, LV_OBJ_FLAG_HIDDEN);
    }
}

// ============================================================
// ===== ОБРАБОТЧИКИ UI-СОБЫТИЙ WIFI =====
// ============================================================
static void wifi_switch_event_cb(lv_event_t *e)
{
    bool on = lv_obj_has_state(ui_wifiswitch, LV_STATE_CHECKED);

    if (on) {
        ui_update_wifi_started(true);
    } else {
        wifi_manager_disconnect();
        if (ui_wifilogin != NULL) lv_obj_clear_state(ui_wifilogin, LV_STATE_FOCUSED);
        if (ui_wifipassword != NULL) lv_obj_clear_state(ui_wifipassword, LV_STATE_FOCUSED);
        ui_update_wifi_started(false);
        ui_update_wifi_disconnected();
        set_wifi_panel_color(false);
    }
}

static void wifi_connect_btn_event_cb(lv_event_t *e)
{
    const char *ssid = lv_textarea_get_text(ui_wifilogin);
    const char *pass = lv_textarea_get_text(ui_wifipassword);

    if (ssid == NULL || strlen(ssid) == 0) {
        lv_label_set_text(ui_Label9, "ENTER SSID");
        return;
    }

    lv_obj_add_state(ui_wifiswitch, LV_STATE_CHECKED);
    ui_update_wifi_started(true);
    ui_update_wifi_connecting();
    wifi_manager_connect(ssid, pass ? pass : "");
}

static void wifi_disconnect_btn_event_cb(lv_event_t *e)
{
    wifi_manager_disconnect();
    wifi_manager_clear_credentials();
    ui_update_wifi_started(false);
    ui_load_saved_credentials("", "");
    set_wifi_panel_color(false);
    set_connect_btn_enabled(true);

    if (ui_wifiswitch != NULL) {
        lv_obj_remove_state(ui_wifiswitch, LV_STATE_CHECKED);
    }
}

// ============================================================
// ===== ОБРАБОТЧИКИ КНОПОК BLE =====
// ============================================================
void ui_ble_scan_button_clicked(lv_event_t *e)
{
    ESP_LOGI(TAG, "BLE scan button clicked!");

    set_ble_panel_color(false);
    ui_clear_ble_list();
    ble_start_scan();
    ui_update_ble_status_text("Scanning...", false);
}

void ui_ble_connect_button_clicked(lv_event_t *e)
{
    ESP_LOGI(TAG, "BLE connect button clicked!");

    if (ble_is_scanning()) ble_stop_scan();
    if (ble_is_connected()) ble_disconnect();

    set_ble_panel_color(false);

    if (ui_Roller1 == NULL) {
        ESP_LOGW(TAG, "ui_Roller1 is NULL!");
        return;
    }

    uint32_t selected = lv_roller_get_selected(ui_Roller1);
    const char *option = lv_roller_get_options(ui_Roller1);

    for (uint32_t i = 0; i < selected; i++) {
        option = strchr(option, '\n');
        if (option == NULL) {
            option = "";
            break;
        }
        option++;
    }

    if (option == NULL || strlen(option) == 0) {
        ESP_LOGW(TAG, "No device selected in Roller1");
        ui_update_ble_status_text("No device selected", true);
        return;
    }

    ESP_LOGI(TAG, "Selected option: '%s'", option);

    char *open_paren = strchr(option, '(');
    char *close_paren = strchr(option, ')');

    if (open_paren == NULL || close_paren == NULL || close_paren <= open_paren) {
        ESP_LOGW(TAG, "Cannot parse address from option");
        ui_update_ble_status_text("Invalid device entry", true);
        return;
    }

    char addr[18] = {0};
    int len = close_paren - open_paren - 1;
    if (len > 17) len = 17;
    strncpy(addr, open_paren + 1, len);
    addr[len] = '\0';

    char name[32] = {0};
    len = open_paren - option;
    if (len > 31) len = 31;
    strncpy(name, option, len);
    name[len] = '\0';

    char *trim_end = name + strlen(name) - 1;
    while (trim_end > name && *trim_end == ' ') {
        *trim_end = '\0';
        trim_end--;
    }

    ESP_LOGI(TAG, "Connecting to: %s (%s)", name, addr);
    ble_connect(addr, name);
    ui_update_ble_status_text("Connecting...", false);
}

// ============================================================
// ===== ОБРАБОТЧИКИ MQTT =====
// ============================================================
static void mqtt_switch_event_cb(lv_event_t *e)
{
    if (mqtt_ui_sync) return;

    bool on = lv_obj_has_state(ui_mqttswitch, LV_STATE_CHECKED);
    mqtt_set_started(on);

    if (on) {
        // Только активируем поля, подключение по кнопке CONNECT
        ui_update_mqtt_started(true);
    } else {
        // Выключаем: разрываем соединение, но данные NVS оставляем
        mqtt_disconnect_from_ui();
        if (ui_mqttip != NULL)    lv_obj_clear_state(ui_mqttip, LV_STATE_FOCUSED);
        if (ui_mqttlogin != NULL) lv_obj_clear_state(ui_mqttlogin, LV_STATE_FOCUSED);
        if (ui_mqttpass != NULL)  lv_obj_clear_state(ui_mqttpass, LV_STATE_FOCUSED);
        if (ui_mqttid != NULL)    lv_obj_clear_state(ui_mqttid, LV_STATE_FOCUSED);
        ui_update_mqtt_started(false);
        ui_update_mqtt_status(false, NULL);
    }
}

static void mqtt_connect_btn_event_cb(lv_event_t *e)
{
    const char *ip = ui_mqttip ? lv_textarea_get_text(ui_mqttip) : "";
    const char *login = ui_mqttlogin ? lv_textarea_get_text(ui_mqttlogin) : "";
    const char *pass = ui_mqttpass ? lv_textarea_get_text(ui_mqttpass) : "";
    const char *id = ui_mqttid ? lv_textarea_get_text(ui_mqttid) : "";

    if (strlen(ip) == 0 || strlen(id) == 0) {
        lv_label_set_text(ui_Label10, "ENTER IP/ID");
        return;
    }

    // Активируем переключатель, как у WiFi
    mqtt_ui_sync = true;
    lv_obj_add_state(ui_mqttswitch, LV_STATE_CHECKED);
    mqtt_ui_sync = false;

    ui_update_mqtt_started(true);
    ui_update_mqtt_connecting();
    mqtt_connect_from_ui(ip, login, pass, id);
}

static void mqtt_disconnect_btn_event_cb(lv_event_t *e)
{
    mqtt_disconnect_from_ui();
    mqtt_clear_credentials();          // удаляем сохранённые учётные данные

    mqtt_ui_sync = true;
    lv_obj_remove_state(ui_mqttswitch, LV_STATE_CHECKED);
    mqtt_ui_sync = false;

    ui_update_mqtt_started(false);     // очищает поля и ставит плейсхолдеры
    ui_update_mqtt_status(false, NULL);
}

// ============================================================
// ===== РЕГИСТРАЦИЯ КНОПОК =====
// ============================================================
static void ui_register_ble_buttons(void)
{
    if (ui_blescanble != NULL) {
        lv_obj_add_event_cb(ui_blescanble, ui_ble_scan_button_clicked,
                            LV_EVENT_CLICKED, NULL);
        ESP_LOGI(TAG, "Registered 'blescanble' button");
    } else {
        ESP_LOGW(TAG, "ui_blescanble not found!");
    }

    if (ui_bleconnect != NULL) {
        lv_obj_add_event_cb(ui_bleconnect, ui_ble_connect_button_clicked,
                            LV_EVENT_CLICKED, NULL);
        ESP_LOGI(TAG, "Registered 'bleconnect' button");
    } else {
        ESP_LOGW(TAG, "ui_bleconnect not found!");
    }
}

static void ui_register_mqtt_controls(void)
{
    if (ui_mqttswitch != NULL) {
        lv_obj_add_event_cb(ui_mqttswitch, mqtt_switch_event_cb,
                            LV_EVENT_VALUE_CHANGED, NULL);
        ESP_LOGI(TAG, "Registered 'mqttswitch'");
    } else {
        ESP_LOGW(TAG, "ui_mqttswitch not found!");
    }

    if (ui_mqttconnect != NULL) {
        lv_obj_add_event_cb(ui_mqttconnect, mqtt_connect_btn_event_cb,
                            LV_EVENT_CLICKED, NULL);
        ESP_LOGI(TAG, "Registered 'mqttconnect' button");
    } else {
        ESP_LOGW(TAG, "ui_mqttconnect not found!");
    }

    if (ui_mqttdisconnect != NULL) {
        lv_obj_add_event_cb(ui_mqttdisconnect, mqtt_disconnect_btn_event_cb,
                            LV_EVENT_CLICKED, NULL);
        ESP_LOGI(TAG, "Registered 'mqttdisconnect' button");
    } else {
        ESP_LOGW(TAG, "ui_mqttdisconnect not found!");
    }
}

// ============================================================
// ===== ИНИЦИАЛИЗАЦИЯ =====
// ============================================================
void ui_handler_init(void)
{
    TickType_t start = xTaskGetTickCount();
    ESP_LOGI(TAG, "ui_handler_init() START...");

    lv_disp_t *disp = lv_disp_get_default();
    if (disp == NULL) {
        ESP_LOGE(TAG, "LVGL display not initialized!");
    } else {
        ESP_LOGI(TAG, "LVGL display ready");
    }

    if (ui_wifiswitch != NULL) {
        lv_obj_add_event_cb(ui_wifiswitch, wifi_switch_event_cb,
                            LV_EVENT_VALUE_CHANGED, NULL);
    }
    if (ui_wificonnect != NULL) {
        lv_obj_add_event_cb(ui_wificonnect, wifi_connect_btn_event_cb,
                            LV_EVENT_CLICKED, NULL);
    }
    if (ui_wifidisconnect != NULL) {
        lv_obj_add_event_cb(ui_wifidisconnect, wifi_disconnect_btn_event_cb,
                            LV_EVENT_CLICKED, NULL);
    }

    // ===== Шрифт на кнопке CONNECT =====
    if (ui_wificonnect != NULL) {
        lv_obj_set_style_text_font(ui_wificonnect, &lv_font_montserrat_14, 0);
        uint32_t child_cnt = lv_obj_get_child_count(ui_wificonnect);
        for (uint32_t i = 0; i < child_cnt; i++) {
            lv_obj_t *child = lv_obj_get_child(ui_wificonnect, i);
            if (child != NULL) {
                lv_obj_set_style_text_font(child, &lv_font_montserrat_14, 0);
            }
        }
    }

    // ===== Клавиатура для textarea =====
    lv_obj_t *textareas[] = {
        ui_wifilogin,
        ui_wifipassword,
        ui_mqttlogin,
        ui_mqttpass,
        ui_mqttip,
        ui_mqttid,
    };
    for (int i = 0; i < sizeof(textareas)/sizeof(textareas[0]); i++) {
        if (textareas[i] != NULL) {
            lv_obj_add_event_cb(textareas[i], textarea_focus_cb,
                                LV_EVENT_FOCUSED, NULL);
            lv_obj_add_event_cb(textareas[i], textarea_focus_cb,
                                LV_EVENT_DEFOCUSED, NULL);
        }
    }

    // ===== Стиль disabled для WiFi CONNECT =====
    if (ui_wificonnect != NULL) {
        lv_obj_set_style_bg_color(ui_wificonnect, lv_color_hex(0x999999), LV_STATE_DISABLED);
        lv_obj_set_style_opa(ui_wificonnect, LV_OPA_50, LV_STATE_DISABLED);
    }

    // ===== Стиль disabled для MQTT CONNECT =====
    if (ui_mqttconnect != NULL) {
        lv_obj_set_style_bg_color(ui_mqttconnect, lv_color_hex(0x999999), LV_STATE_DISABLED);
        lv_obj_set_style_opa(ui_mqttconnect, LV_OPA_50, LV_STATE_DISABLED);
    }

    // ===== Кнопки BLE =====
    ui_register_ble_buttons();

    // ===== Стартовые цвета панелей =====
    set_ble_panel_color(false);
    set_mqtt_panel_color(false);

    // ===== MQTT-управление =====
    ui_register_mqtt_controls();

    // ===== Начальное состояние MQTT: поля неактивны, переключатель выключен =====
    ui_update_mqtt_started(false);

    TickType_t elapsed = xTaskGetTickCount() - start;
    ESP_LOGI(TAG, "ui_handler_init() FINISHED in %d ms",
             (int)(elapsed * 1000 / configTICK_RATE_HZ));
}

// ============================================================
// ===== WIFI UI =====
// ============================================================
void ui_update_wifi_status(const char *ip, const char *ssid, int rssi)
{
    ESP_LOGI(TAG, "WiFi: IP=%s, SSID=%s, RSSI=%d dBm",
             ip ? ip : "NULL", ssid ? ssid : "NULL", rssi);

    lvgl_port_lock(0);

    if (ui_wifiip != NULL) {
        lv_obj_remove_flag(ui_wifiip, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(ui_wifiip, ip ? ip : "");
        lv_textarea_set_placeholder_text(ui_wifiip, "");
    }

    if (ui_Label9 != NULL) {
        lv_label_set_text(ui_Label9, "CONNECTED");
    }

    if (ui_wifiswitch != NULL) {
        lv_obj_add_state(ui_wifiswitch, LV_STATE_CHECKED);
    }

    set_wifi_panel_color(true);
    set_connect_btn_enabled(false);

    lvgl_port_unlock();
}

void ui_update_wifi_connecting(void)
{
    ESP_LOGI(TAG, "WiFi: CONNECTING...");

    lvgl_port_lock(0);

    if (ui_Label9 != NULL) {
        lv_label_set_text(ui_Label9, "CONNECTING...");
    }

    if (ui_wifiip != NULL) {
        lv_obj_add_flag(ui_wifiip, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(ui_wifiip, "");
        lv_textarea_set_placeholder_text(ui_wifiip, "Connecting...");
    }

    set_wifi_panel_color(false);
    set_connect_btn_enabled(false);

    lvgl_port_unlock();
}

void ui_update_wifi_disconnected(void)
{
    ESP_LOGI(TAG, "WiFi: DISCONNECTED");

    lvgl_port_lock(0);

    if (ui_Label9 != NULL) {
        lv_label_set_text(ui_Label9, "DISCONNECTED");
    }

    if (ui_wifiip != NULL) {
        lv_obj_add_flag(ui_wifiip, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(ui_wifiip, "");
        lv_textarea_set_placeholder_text(ui_wifiip, "Disconnected");
    }

    set_wifi_panel_color(false);
    set_connect_btn_enabled(true);

    lvgl_port_unlock();
}

void ui_update_wifi_auth_failed(void)
{
    ESP_LOGI(TAG, "WiFi: AUTH FAILED!");

    lvgl_port_lock(0);

    if (ui_Label9 != NULL) {
        lv_label_set_text(ui_Label9, "AUTH FAILED");
    }

    if (ui_wifiip != NULL) {
        lv_obj_add_flag(ui_wifiip, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(ui_wifiip, "");
        lv_textarea_set_placeholder_text(ui_wifiip, "Wrong password!");
    }

    set_wifi_panel_color(false);
    set_connect_btn_enabled(true);

    lvgl_port_unlock();
}

void ui_update_wifi_started(bool started)
{
    ESP_LOGI(TAG, "WiFi: %s", started ? "STARTED" : "STOPPED");

    lvgl_port_lock(0);

    if (started) {
        if (ui_wifilogin != NULL) {
            lv_obj_clear_state(ui_wifilogin, LV_STATE_DISABLED);
            lv_obj_clear_state(ui_wifilogin, LV_STATE_FOCUSED);
            lv_obj_set_style_bg_color(ui_wifilogin, lv_color_hex(0xFFFFFF), 0);
        }
        if (ui_wifipassword != NULL) {
            lv_obj_clear_state(ui_wifipassword, LV_STATE_DISABLED);
            lv_obj_clear_state(ui_wifipassword, LV_STATE_FOCUSED);
            lv_obj_set_style_bg_color(ui_wifipassword, lv_color_hex(0xFFFFFF), 0);
        }
        set_connect_btn_enabled(true);
    } else {
        if (ui_wifilogin != NULL) {
            lv_obj_add_state(ui_wifilogin, LV_STATE_DISABLED);
            lv_obj_remove_state(ui_wifilogin, LV_STATE_FOCUSED);
            lv_obj_set_style_bg_color(ui_wifilogin, lv_color_hex(0x999999), 0);
        }
        if (ui_wifipassword != NULL) {
            lv_obj_add_state(ui_wifipassword, LV_STATE_DISABLED);
            lv_obj_remove_state(ui_wifipassword, LV_STATE_FOCUSED);
            lv_obj_set_style_bg_color(ui_wifipassword, lv_color_hex(0x999999), 0);
        }
        set_connect_btn_enabled(true);
        if (ui_wifilogin != NULL) {
            lv_textarea_set_text(ui_wifilogin, "");
            lv_textarea_set_placeholder_text(ui_wifilogin, "Enter SSID...");
        }
        if (ui_wifipassword != NULL) {
            lv_textarea_set_text(ui_wifipassword, "");
            lv_textarea_set_placeholder_text(ui_wifipassword, "Enter password...");
        }
        if (ui_wifiip != NULL) {
            lv_textarea_set_text(ui_wifiip, "");
            lv_textarea_set_placeholder_text(ui_wifiip, "IP address");
        }
    }

    lvgl_port_unlock();
}

void ui_load_saved_credentials(const char *ssid, const char *password)
{
    ESP_LOGI(TAG, "Loading saved credentials: SSID=%s", ssid ? ssid : "NULL");

    lvgl_port_lock(0);

    if (ui_wifilogin != NULL && ssid != NULL) {
        lv_textarea_set_text(ui_wifilogin, ssid);
    }
    if (ui_wifipassword != NULL && password != NULL) {
        lv_textarea_set_text(ui_wifipassword, password);
    }

    lvgl_port_unlock();
}

// ============================================================
// ===== BLE UI (БЕЗ ВНУТРЕННИХ БЛОКИРОВОК: lock берётся снаружи) =====
// ============================================================
void ui_add_ble_device(const char *name, const char *addr, int rssi)
{
    ESP_LOGI(TAG, "BLE Device: %s (%s) RSSI: %d",
             name ? name : "Unknown", addr ? addr : "NULL", rssi);

    if (ui_Roller1 == NULL) {
        ESP_LOGW(TAG, "ui_Roller1 is NULL");
        return;
    }

    char option[64];
    snprintf(option, sizeof(option), "%s (%s) %d dBm",
             name ? name : "Unknown", addr ? addr : "NULL", rssi);

    const char *current_options = lv_roller_get_options(ui_Roller1);
    char new_options[2048];

    if (current_options == NULL || strlen(current_options) == 0 ||
        strcmp(current_options, "Scanning...") == 0 ||
        strcmp(current_options, "No devices found") == 0) {
        snprintf(new_options, sizeof(new_options), "%s", option);
    } else {
        snprintf(new_options, sizeof(new_options), "%s\n%s", current_options, option);
    }

    lv_roller_set_options(ui_Roller1, new_options, LV_ROLLER_MODE_NORMAL);
}

void ui_update_ble_status(const char *status, bool connected)
{
    ESP_LOGI(TAG, "BLE Status: %s (connected: %s)",
             status ? status : "NULL", connected ? "YES" : "NO");

    if (ui_TextArea1 == NULL) return;

    lv_obj_clear_state(ui_TextArea1, LV_STATE_DISABLED);
    lv_textarea_set_text(ui_TextArea1, status ? status : "");

    if (connected) {
        lv_obj_set_style_text_color(ui_TextArea1, lv_color_hex(0x00FF00), 0);
        lv_obj_set_style_bg_color(ui_TextArea1, lv_color_hex(0x003300), 0);
        set_ble_panel_color(true);
    } else {
        lv_obj_set_style_text_color(ui_TextArea1, lv_color_hex(0xFF0000), 0);
        lv_obj_set_style_bg_color(ui_TextArea1, lv_color_hex(0x330000), 0);
        set_ble_panel_color(false);
    }
}

void ui_update_ble_status_text(const char *status, bool is_error)
{
    ESP_LOGI(TAG, "BLE Text: %s (error: %s)",
             status ? status : "NULL", is_error ? "YES" : "NO");

    if (ui_TextArea1 == NULL) return;

    lv_obj_clear_state(ui_TextArea1, LV_STATE_DISABLED);
    lv_textarea_set_text(ui_TextArea1, status ? status : "");

    if (is_error) {
        lv_obj_set_style_text_color(ui_TextArea1, lv_color_hex(0xFF0000), 0);
        lv_obj_set_style_bg_color(ui_TextArea1, lv_color_hex(0x330000), 0);
    } else {
        lv_obj_set_style_text_color(ui_TextArea1, lv_color_hex(0x00FF00), 0);
        lv_obj_set_style_bg_color(ui_TextArea1, lv_color_hex(0x003300), 0);
    }
}

void ui_clear_ble_list(void)
{
    ESP_LOGI(TAG, "BLE List cleared");

    if (ui_Roller1 == NULL) return;

    lv_roller_set_options(ui_Roller1, "Scanning...", LV_ROLLER_MODE_NORMAL);
}

// ============================================================
// ===== MQTT UI =====
// ============================================================
void ui_load_mqtt_credentials_into_ui(void)
{
    ESP_LOGI(TAG, "Loading MQTT credentials into UI");

    char broker[128] = {0};
    char user[64] = {0};
    char pass[64] = {0};
    char id[32] = {0};

    esp_err_t err = mqtt_load_credentials(broker, sizeof(broker),
                                          user, sizeof(user),
                                          pass, sizeof(pass),
                                          id, sizeof(id));

    lvgl_port_lock(0);

    if (err == ESP_OK) {
        if (ui_mqttip != NULL) lv_textarea_set_text(ui_mqttip, broker);
        if (ui_mqttlogin != NULL) lv_textarea_set_text(ui_mqttlogin, user);
        if (ui_mqttpass != NULL) lv_textarea_set_text(ui_mqttpass, pass);
        if (ui_mqttid != NULL) lv_textarea_set_text(ui_mqttid, id);
    } else {
        if (ui_mqttip != NULL) {
            lv_textarea_set_text(ui_mqttip, "");
            lv_textarea_set_placeholder_text(ui_mqttip, "Broker IP");
        }
        if (ui_mqttlogin != NULL) {
            lv_textarea_set_text(ui_mqttlogin, "");
            lv_textarea_set_placeholder_text(ui_mqttlogin, "Login");
        }
        if (ui_mqttpass != NULL) {
            lv_textarea_set_text(ui_mqttpass, "");
            lv_textarea_set_placeholder_text(ui_mqttpass, "Password");
        }
        if (ui_mqttid != NULL) {
            lv_textarea_set_text(ui_mqttid, "");
            lv_textarea_set_placeholder_text(ui_mqttid, "Client ID");
        }
    }

    lvgl_port_unlock();
}

void ui_update_mqtt_connecting(void)
{
    ESP_LOGI(TAG, "MQTT: CONNECTING...");

    lvgl_port_lock(0);

    if (ui_Label10 != NULL) {
        lv_label_set_text(ui_Label10, "CONNECTING...");
    }

    if (ui_mqttconnect != NULL) {
        lv_obj_set_style_bg_color(ui_mqttconnect, lv_color_hex(0xFF9800), 0);
    }

    set_mqtt_panel_color(false);

    lvgl_port_unlock();
}

void ui_update_mqtt_status(bool connected, const char *broker)
{
    ESP_LOGI(TAG, "MQTT: %s (broker: %s)",
             connected ? "CONNECTED" : "DISCONNECTED",
             broker ? broker : "NULL");

    lvgl_port_lock(0);

    if (ui_Label10 != NULL) {
        if (connected) {
            lv_label_set_text(ui_Label10, "CONNECTED");
            if (ui_mqttconnect != NULL) {
                lv_obj_set_style_bg_color(ui_mqttconnect, lv_color_hex(0x4CAF50), 0);
            }
        } else {
            lv_label_set_text(ui_Label10, "DISCONNECTED");
            if (ui_mqttconnect != NULL) {
                lv_obj_set_style_bg_color(ui_mqttconnect, lv_color_hex(0xF44336), 0);
            }
        }
    }

    // ===== АВТОМАТИЧЕСКОЕ ВКЛЮЧЕНИЕ ТУМБЛЕРА =====
    if (ui_mqttswitch != NULL) {
        mqtt_ui_sync = true;
        if (connected) {
            lv_obj_add_state(ui_mqttswitch, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(ui_mqttswitch, LV_STATE_CHECKED);
        }
        mqtt_ui_sync = false;
    }

    set_mqtt_panel_color(connected);

    lvgl_port_unlock();
}

void ui_update_mqtt_started(bool started)
{
    ESP_LOGI(TAG, "MQTT: %s", started ? "STARTED" : "STOPPED");

    lvgl_port_lock(0);

    lv_obj_t *mqtt_fields[] = {
        ui_mqttip,
        ui_mqttlogin,
        ui_mqttpass,
        ui_mqttid,
    };

    for (int i = 0; i < sizeof(mqtt_fields)/sizeof(mqtt_fields[0]); i++) {
        lv_obj_t *field = mqtt_fields[i];
        if (field == NULL) continue;

        if (started) {
            lv_obj_clear_state(field, LV_STATE_DISABLED);
            lv_obj_set_style_bg_color(field, lv_color_hex(0xFFFFFF), 0);
        } else {
            lv_obj_add_state(field, LV_STATE_DISABLED);
            lv_obj_remove_state(field, LV_STATE_FOCUSED);
            lv_obj_set_style_bg_color(field, lv_color_hex(0x999999), 0);
            lv_textarea_set_text(field, "");
        }
    }

    if (!started) {
        if (ui_mqttip != NULL)    lv_textarea_set_placeholder_text(ui_mqttip, "Broker IP");
        if (ui_mqttlogin != NULL) lv_textarea_set_placeholder_text(ui_mqttlogin, "Login");
        if (ui_mqttpass != NULL)  lv_textarea_set_placeholder_text(ui_mqttpass, "Password");
        if (ui_mqttid != NULL)    lv_textarea_set_placeholder_text(ui_mqttid, "Client ID");
    }

    set_mqtt_connect_btn_enabled(true);

    lvgl_port_unlock();
}

// ============================================================
// ===== THERMOSTAT UI =====
// ============================================================
void ui_update_heater_state(bool on)
{
    ESP_LOGI(TAG, "Heater: %s", on ? "ON" : "OFF");

    lvgl_port_lock(0);

    if (ui_fire != NULL) {
        if (on) {
            lv_obj_clear_flag(ui_fire, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui_fire, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (ui_Label8 != NULL) {
        if (on) {
            lv_label_set_text(ui_Label8, "HEATING");
            lv_obj_set_style_text_color(ui_Label8, lv_color_hex(0xFF0000), 0);
        } else {
            lv_label_set_text(ui_Label8, "HEATING");
            lv_obj_set_style_text_color(ui_Label8, lv_color_hex(0xFFFFFF), 0);
        }
    }

    lvgl_port_unlock();
}

// ============================================================
// ===== RS485 / BLE DATA UI =====
// ============================================================
void ui_update_temperature(float temp, float humidity)
{
    ESP_LOGI(TAG, "Temp: %.1f C, Hum: %.1f%%", temp, humidity);

    // Температура
    if (ui_tempble != NULL) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%.1f°C", temp);
        lv_label_set_text(ui_tempble, buf);
    }

    // Влажность
    if (ui_humble != NULL) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%.1f%%", humidity);
        lv_label_set_text(ui_humble, buf);
    }
}


// ============================================================
// ===== ETHERNET UI =====
// ============================================================

void ui_update_ethernet_status(const char *ip, const char *mac)
{
    ESP_LOGI(TAG, "Ethernet UI: IP=%s, MAC=%s",
             ip ? ip : "NULL", mac ? mac : "NULL");

    lvgl_port_lock(0);

    if (ip != NULL && strlen(ip) > 0) {
        if (ui_Label9 != NULL) {
            lv_label_set_text(ui_Label9, "ETHERNET");
        }
        if (ui_wifiip != NULL) {
            lv_obj_remove_flag(ui_wifiip, LV_OBJ_FLAG_HIDDEN);
            lv_textarea_set_text(ui_wifiip, ip);
            lv_textarea_set_placeholder_text(ui_wifiip, "");
        }
        set_wifi_panel_color(true);
    } else {
        if (ui_Label9 != NULL) {
            lv_label_set_text(ui_Label9, "DISCONNECTED");
        }
        if (ui_wifiip != NULL) {
            lv_textarea_set_text(ui_wifiip, "");
            lv_textarea_set_placeholder_text(ui_wifiip, "Ethernet disconnected");
        }
        set_wifi_panel_color(false);
    }

    lvgl_port_unlock();
}
// ============================================================
// ===== RS485 MODBUS TEST PAGE (Screen4) =====
// ============================================================

// Обновление всех виджетов тестовой страницы из состояния Modbus.
// Вызывается из: колбэка Modbus (задача modbus_evt), события
// SCREEN_LOADED и кнопки тестовой записи. Лочит LVGL сама.
void ui_rs485_refresh(void)
{
    lvgl_port_lock(0);

    if (ui_Screen4 != NULL) {
        holding_reg_params_t *regs = modbus_get_registers();
        modbus_stats_t stats;
        modbus_get_stats(&stats);
        char buf[64];

        if (regs != NULL) {
            snprintf(buf, sizeof(buf), "R1 ARC2 = %.1f C",
                     regs->screen2.arc_value / 10.0);
            lv_label_set_text(ui_rs485_r1, buf);

            snprintf(buf, sizeof(buf), "R2 HEAT2 = %u",
                     (unsigned)regs->screen2.heat_state);
            lv_label_set_text(ui_rs485_r2, buf);

            snprintf(buf, sizeof(buf), "R3 ARC3 = %.1f C",
                     regs->screen3.arc_value / 10.0);
            lv_label_set_text(ui_rs485_r3, buf);

            snprintf(buf, sizeof(buf), "R4 HEAT3 = %u",
                     (unsigned)regs->screen3.heat_state);
            lv_label_set_text(ui_rs485_r4, buf);
        }

        snprintf(buf, sizeof(buf), "REQ: %u   WR: %u   CRC-ERR: %u",
                 (unsigned)stats.requests, (unsigned)stats.writes,
                 (unsigned)stats.crc_errors);
        lv_label_set_text(ui_rs485_stats, buf);

        if (stats.last_offset >= 0) {
            snprintf(buf, sizeof(buf), "LAST: R%d = %u @ %u s",
                     (int)stats.last_offset + 1,
                     (unsigned)stats.last_value,
                     (unsigned)stats.last_event_s);
        } else {
            snprintf(buf, sizeof(buf), "LAST: -");
        }
        lv_label_set_text(ui_rs485_last, buf);
    }

    lvgl_port_unlock();
}

// Событие открытия тестовой страницы - обновляем значения
void rs485_screen_loaded_cb(lv_event_t *e)
{
    (void)e;
    ui_rs485_refresh();
}

// Статус Modbus-подсистемы (вызывается из app_main)
void ui_update_rs485_status(bool running, const char *err)
{
    lvgl_port_lock(0);

    if (ui_rs485_status != NULL) {
        if (running) {
            lv_label_set_text(ui_rs485_status, "MODBUS: RUNNING");
            lv_obj_set_style_text_color(ui_rs485_status,
                                        lv_color_hex(0x33AD4A), 0);
        } else {
            lv_label_set_text(ui_rs485_status,
                              (err != NULL) ? err : "MODBUS: STOPPED");
            lv_obj_set_style_text_color(ui_rs485_status,
                                        lv_color_hex(0xF44336), 0);
        }
    }

    lvgl_port_unlock();
}

// Тестовая запись в R1 со страницы Screen4: +1.0 C, диапазон 150..360
void ui_rs485_test_write(void)
{
    holding_reg_params_t *regs = modbus_get_registers();
    if (regs != NULL) {
        uint16_t v = regs->screen2.arc_value;
        v = (v >= 360) ? 150 : (uint16_t)(v + 10);
        modbus_update_screen2_arc(v);
        ESP_LOGI(TAG, "RS485 test write: R1 -> %u (%.1f C)", v, v / 10.0);
    }
    ui_rs485_refresh();
}
