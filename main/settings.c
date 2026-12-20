#include "sdkconfig.h"
#include "settings.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "settings";
settings_t g_cfg;

typedef enum { T_STR, T_U16, T_I8, T_BOOL } kind_t;
typedef struct {
    const char *key;  // NVS keys are max 15 chars
    kind_t kind;
    size_t off, size;
} item_t;

#define S(k, f) { k, T_STR, offsetof(settings_t, f), sizeof(((settings_t *)0)->f) }
#define U16(k, f) { k, T_U16, offsetof(settings_t, f), 2 }
#define I8(k, f) { k, T_I8, offsetof(settings_t, f), 1 }
#define B(k, f) { k, T_BOOL, offsetof(settings_t, f), 1 }

static const item_t items[] = {
    S("name", name), S("admin_pass", admin_pass), S("wifi_ssid", wifi_ssid), S("wifi_pass", wifi_pass),
    I8("txpwr", wifi_tx_dbm), U16("poll_s", poll_s), S("ntp", ntp_server),
    S("mqtt_host", mqtt_host), U16("mqtt_port", mqtt_port), S("mqtt_user", mqtt_user), S("mqtt_pass", mqtt_pass),
    S("mqtt_prefix", mqtt_prefix), S("mqtt_disc", mqtt_disc), B("mqtt_discov", mqtt_discovery),
    U16("mqtt_int", mqtt_interval_s),
    B("ble_en", ble_enabled), U16("ble_int", ble_interval_ms), S("ble_key", ble_key),
    B("zb_en", zb_enabled),
};

static void defaults(void)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    memset(&g_cfg, 0, sizeof g_cfg);
    snprintf(g_cfg.name, sizeof g_cfg.name, "d9h-%02x%02x%02x", mac[3], mac[4], mac[5]);
    g_cfg.wifi_tx_dbm = 15;
    g_cfg.poll_s = 2;
    strcpy(g_cfg.ntp_server, "pool.ntp.org");
    g_cfg.mqtt_port = 1883;
    strcpy(g_cfg.mqtt_prefix, "d9h");
    strcpy(g_cfg.mqtt_disc, "homeassistant");
    g_cfg.mqtt_discovery = true;
    g_cfg.mqtt_interval_s = 30;
    g_cfg.ble_enabled = true;
    g_cfg.ble_interval_ms = 1000;
    g_cfg.zb_enabled = true;
}

static void sanitize(void)
{
    if (g_cfg.poll_s < 2) g_cfg.poll_s = 2;
    if (g_cfg.mqtt_interval_s < 5) g_cfg.mqtt_interval_s = 5;
    if (g_cfg.wifi_tx_dbm < 2) g_cfg.wifi_tx_dbm = 2;
    if (g_cfg.wifi_tx_dbm > 20) g_cfg.wifi_tx_dbm = 20;
    if (g_cfg.ble_interval_ms < 100) g_cfg.ble_interval_ms = 100;
    if (g_cfg.ble_interval_ms > 10000) g_cfg.ble_interval_ms = 10000;
    if (!g_cfg.mqtt_port) g_cfg.mqtt_port = 1883;
    if (!g_cfg.name[0]) defaults();
}

void settings_load(void)
{
    defaults();
    nvs_handle_t h;
    if (nvs_open("cfg", NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "no saved settings, using defaults (name %s)", g_cfg.name);
        return;
    }
    for (size_t i = 0; i < sizeof items / sizeof items[0]; i++) {
        uint8_t *p = (uint8_t *)&g_cfg + items[i].off;
        size_t len = items[i].size;
        switch (items[i].kind) {
        case T_STR: {
            char tmp[80];
            size_t tl = sizeof tmp;
            if (nvs_get_str(h, items[i].key, tmp, &tl) == ESP_OK && tl <= len) memcpy(p, tmp, tl);
            break;
        }
        case T_U16: nvs_get_u16(h, items[i].key, (uint16_t *)p); break;
        case T_I8: nvs_get_i8(h, items[i].key, (int8_t *)p); break;
        case T_BOOL: {
            uint8_t b;
            if (nvs_get_u8(h, items[i].key, &b) == ESP_OK) *(bool *)p = b != 0;
            break;
        }
        }
    }
    nvs_close(h);
    sanitize();
}

esp_err_t settings_save(void)
{
    sanitize();
    nvs_handle_t h;
    esp_err_t err = nvs_open("cfg", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    for (size_t i = 0; i < sizeof items / sizeof items[0] && err == ESP_OK; i++) {
        const uint8_t *p = (const uint8_t *)&g_cfg + items[i].off;
        switch (items[i].kind) {
        case T_STR: err = nvs_set_str(h, items[i].key, (const char *)p); break;
        case T_U16: err = nvs_set_u16(h, items[i].key, *(const uint16_t *)p); break;
        case T_I8: err = nvs_set_i8(h, items[i].key, *(const int8_t *)p); break;
        case T_BOOL: err = nvs_set_u8(h, items[i].key, *(const bool *)p ? 1 : 0); break;
        }
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
    return err;
}

void settings_factory_reset(void)
{
    ESP_LOGW(TAG, "factory reset: erasing NVS and Zigbee storage");
    nvs_flash_erase();
    const char *zb_parts[] = {"zb_storage"};
    for (size_t i = 0; i < 1; i++) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, zb_parts[i]);
        if (p) esp_partition_erase_range(p, 0, p->size);
    }
    esp_restart();
}
