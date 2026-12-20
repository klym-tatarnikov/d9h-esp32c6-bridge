#include "status.h"

#include <stdio.h>
#include <string.h>

#include "ble_bthome.h"
#include "d9h_link.h"
#include "driver/temperature_sensor.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mqtt_pub.h"
#include "ntp.h"
#include "settings.h"
#include "wifi_mgr.h"
#include "zigbee_ep.h"

static temperature_sensor_handle_t s_tsens;

void status_init(void)
{
    temperature_sensor_config_t c = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&c, &s_tsens) == ESP_OK) temperature_sensor_enable(s_tsens);
    else s_tsens = NULL;
}

static const char *reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_EXT: return "external";
    default: return "other";
    }
}

static void add_val(cJSON *o, const char *k, const d9h_values_t *v, int f, double scale)
{
    if (v->valid[f]) cJSON_AddNumberToObject(o, k, v->v[f] * scale);
    else cJSON_AddNullToObject(o, k);
}

cJSON *status_json(void)
{
    cJSON *root = cJSON_CreateObject();

    d9h_snapshot_t s;
    d9h_link_get(&s);
    cJSON *d = cJSON_AddObjectToObject(root, "d9h");
    for (int i = 0; i < D9H_NFIELDS; i++) add_val(d, d9h_field_key[i], &s.values, i, 1);
    cJSON_AddBoolToObject(d, "hcho_over_range", s.values.over_range[D9H_HCHO]);
    cJSON_AddBoolToObject(d, "tvoc_over_range", s.values.over_range[D9H_TVOC]);
    cJSON_AddStringToObject(d, "tp_format", tp_fmt_name(s.values.fmt));
    cJSON_AddNumberToObject(d, "polls_ok", s.ok);
    cJSON_AddNumberToObject(d, "polls_failed", s.fail);
    uint32_t age = d9h_link_age_ms();
    if (age == UINT32_MAX) cJSON_AddNullToObject(d, "age_s");
    else cJSON_AddNumberToObject(d, "age_s", age / 1000.0);
    cJSON_AddStringToObject(d, "last_tpj", s.raw);
    cJSON_AddStringToObject(d, "last_tp2", s.raw2);

    cJSON *e = cJSON_AddObjectToObject(root, "esp");
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    const esp_app_desc_t *app = esp_app_get_description();
    char buf[64];
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON_AddStringToObject(e, "chip", "ESP32-C6");
    cJSON_AddNumberToObject(e, "revision", ci.revision / 100.0);
    cJSON_AddStringToObject(e, "mac", buf);
    cJSON_AddStringToObject(e, "name", g_cfg.name);
    cJSON_AddStringToObject(e, "firmware", app->version);
    snprintf(buf, sizeof buf, "%s %s", app->date, app->time);
    cJSON_AddStringToObject(e, "build", buf);
    cJSON_AddStringToObject(e, "idf", esp_get_idf_version());
    cJSON_AddNumberToObject(e, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddStringToObject(e, "reset_reason", reset_reason());
    cJSON_AddNumberToObject(e, "heap_free", esp_get_free_heap_size());
    cJSON_AddNumberToObject(e, "heap_min", esp_get_minimum_free_heap_size());
    cJSON_AddNumberToObject(e, "heap_largest_block", heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
    float tc;
    if (s_tsens && temperature_sensor_get_celsius(s_tsens, &tc) == ESP_OK) cJSON_AddNumberToObject(e, "chip_temp_c", tc);
    const esp_partition_t *run = esp_ota_get_running_partition();
    cJSON_AddStringToObject(e, "ota_partition", run ? run->label : "?");
    esp_ota_img_states_t st;
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK)
        cJSON_AddStringToObject(e, "ota_state", st == ESP_OTA_IMG_PENDING_VERIFY ? "pending verify" :
                                                st == ESP_OTA_IMG_VALID ? "valid" : "other");

    // Wall clock (NTP): epoch for the screen view, null until the first sync.
    time_t now = time(NULL);
    if (ntp_synced()) {
        struct tm t;
        gmtime_r(&now, &t);
        strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S UTC", &t);
        cJSON_AddStringToObject(e, "time", buf);
        cJSON_AddNumberToObject(root, "epoch", (double)now);
    } else {
        cJSON_AddStringToObject(e, "time", g_cfg.ntp_server[0] ? "not synced yet" : "NTP off");
        cJSON_AddNullToObject(root, "epoch");
    }

    cJSON *w = cJSON_AddObjectToObject(root, "wifi");
    char ip[16];
    wifi_mgr_ip_str(ip, sizeof ip);
    cJSON_AddBoolToObject(w, "connected", wifi_mgr_sta_connected());
    cJSON_AddStringToObject(w, "ssid", g_cfg.wifi_ssid);
    cJSON_AddStringToObject(w, "ip", ip);
    cJSON_AddNumberToObject(w, "rssi", wifi_mgr_rssi());
    wifi_ap_record_t r;
    if (wifi_mgr_sta_connected() && esp_wifi_sta_get_ap_info(&r) == ESP_OK) {
        cJSON_AddNumberToObject(w, "channel", r.primary);
        snprintf(buf, sizeof buf, "%02x:%02x:%02x:%02x:%02x:%02x", r.bssid[0], r.bssid[1], r.bssid[2], r.bssid[3],
                 r.bssid[4], r.bssid[5]);
        cJSON_AddStringToObject(w, "bssid", buf);
    }
    cJSON_AddNumberToObject(w, "tx_power_dbm", g_cfg.wifi_tx_dbm);
    cJSON_AddBoolToObject(w, "setup_ap", wifi_mgr_ap_active());
    cJSON_AddNumberToObject(w, "last_disconnect_reason", wifi_mgr_last_reason());
    cJSON_AddStringToObject(w, "setup_ap_ssid", wifi_mgr_ap_ssid());

    mqtt_pub_status(cJSON_AddObjectToObject(root, "mqtt"));
    ble_bthome_status(cJSON_AddObjectToObject(root, "ble"));
    zigbee_status(cJSON_AddObjectToObject(root, "zigbee"));
    return root;
}
