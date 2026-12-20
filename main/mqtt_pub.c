// MQTT: state JSON every interval + Home Assistant discovery (also read by Domoticz's
// "MQTT Auto Discovery Client Gateway").
//   <prefix>/<name>/state   {"pm25":12,...}   invalid values are null
//   <prefix>/<name>/status  online / offline (LWT)
//   <disc>/sensor/<uid>/<key>/config  retained discovery per entity
#include "mqtt_pub.h"

#include <stdio.h>
#include <string.h>

#include "d9h_link.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "settings.h"
#include "wifi_mgr.h"

static const char *TAG = "mqtt";

static esp_mqtt_client_handle_t s_client;
static volatile bool s_connected, s_disc_pending, s_pub_now;
static uint32_t s_published, s_last_pub_ms;
static char s_base[96], s_uid[20], s_uri[96];
static TaskHandle_t s_task;
static SemaphoreHandle_t s_mx;   // guards s_client against restart from the web task

typedef struct {
    const char *key, *name, *unit, *dev_class, *icon;
    int precision;      // -1 = default
    bool diagnostic;
    bool measurement;   // state_class measurement
} entity_t;

static const entity_t ENTITIES[] = {
    {"pm1", "PM1.0", "µg/m³", "pm1", NULL, 0, false, true},
    {"pm25", "PM2.5", "µg/m³", "pm25", NULL, 0, false, true},
    {"pm10", "PM10", "µg/m³", "pm10", NULL, 0, false, true},
    {"co2", "CO2", "ppm", "carbon_dioxide", NULL, 0, false, true},
    {"hcho", "Formaldehyde", "µg/m³", NULL, "mdi:molecule", 0, false, true},   // integer: Domoticz
    {"tvoc", "TVOC", "µg/m³", "volatile_organic_compounds", NULL, 0, false, true},
    {"temperature", "Temperature", "°C", "temperature", NULL, 1, false, true},
    {"humidity", "Humidity", "%", "humidity", NULL, 1, false, true},
    {"battery", "Battery", "%", "battery", NULL, 0, false, true},
    {"aqi_cn", "AQI (China)", NULL, "aqi", NULL, 0, false, true},
    {"aqi_us", "AQI (US)", NULL, "aqi", NULL, 0, false, true},
    {"n0_3", "Particles >0.3 µm", "p/0.1L", NULL, "mdi:blur", 0, false, true},
    {"n0_5", "Particles >0.5 µm", "p/0.1L", NULL, "mdi:blur", 0, false, true},
    {"n1_0", "Particles >1.0 µm", "p/0.1L", NULL, "mdi:blur", 0, false, true},
    {"n2_5", "Particles >2.5 µm", "p/0.1L", NULL, "mdi:blur", 0, false, true},
    {"n5_0", "Particles >5.0 µm", "p/0.1L", NULL, "mdi:blur", 0, false, true},
    {"n10", "Particles >10 µm", "p/0.1L", NULL, "mdi:blur", 0, false, true},
    {"rssi", "Wi-Fi signal", "dBm", "signal_strength", NULL, 0, true, true},
    {"uptime", "Uptime", "s", "duration", NULL, 0, true, false},
    {"ip", "IP address", NULL, NULL, "mdi:ip-network", -1, true, false},
};

static void topic(char *buf, size_t len, const char *leaf) { snprintf(buf, len, "%s/%s", s_base, leaf); }

static void add_num(cJSON *o, const char *k, const d9h_values_t *v, int field, double scale, int decimals)
{
    if (!v->valid[field]) {
        cJSON_AddNullToObject(o, k);
        return;
    }
    double x = v->v[field] * scale, p = 1;
    for (int i = 0; i < decimals; i++) p *= 10;
    cJSON_AddNumberToObject(o, k, (double)(long long)(x * p + (x >= 0 ? 0.5 : -0.5)) / p);
}

static void publish_state(void)
{
    d9h_snapshot_t s;
    d9h_link_get(&s);
    if (!s.have_data) return;
    const d9h_values_t *v = &s.values;
    cJSON *o = cJSON_CreateObject();
    add_num(o, "pm1", v, D9H_PM1, 1, 0);
    add_num(o, "pm25", v, D9H_PM25, 1, 0);
    add_num(o, "pm10", v, D9H_PM10, 1, 0);
    add_num(o, "co2", v, D9H_CO2, 1, 0);
    add_num(o, "hcho", v, D9H_HCHO, 1000, 0);   // ug/m3 integer (Domoticz air quality shows integers only)
    add_num(o, "tvoc", v, D9H_TVOC, 1000, 0);   // ug/m3 (HA volatile_organic_compounds)
    add_num(o, "temperature", v, D9H_TEMP, 1, 1);
    add_num(o, "humidity", v, D9H_RH, 1, 1);
    add_num(o, "battery", v, D9H_BATTERY, 1, 0);
    add_num(o, "aqi_cn", v, D9H_AQI_CN, 1, 0);
    add_num(o, "aqi_us", v, D9H_AQI_US, 1, 0);
    add_num(o, "n0_3", v, D9H_N0_3, 1, 0);
    add_num(o, "n0_5", v, D9H_N0_5, 1, 0);
    add_num(o, "n1_0", v, D9H_N1_0, 1, 0);
    add_num(o, "n2_5", v, D9H_N2_5, 1, 0);
    add_num(o, "n5_0", v, D9H_N5_0, 1, 0);
    add_num(o, "n10", v, D9H_N10, 1, 0);
    cJSON_AddNumberToObject(o, "rssi", wifi_mgr_rssi());
    cJSON_AddNumberToObject(o, "uptime", (double)(esp_timer_get_time() / 1000000));
    char ip[16];
    wifi_mgr_ip_str(ip, sizeof ip);
    cJSON_AddStringToObject(o, "ip", ip);
    char *js = cJSON_PrintUnformatted(o);
    char t[128];
    topic(t, sizeof t, "state");
    if (esp_mqtt_client_publish(s_client, t, js, 0, 0, 0) >= 0) {
        s_published++;
        s_last_pub_ms = (uint32_t)(esp_timer_get_time() / 1000);
    }
    cJSON_free(js);
    cJSON_Delete(o);
}

static void publish_discovery(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    char ip[16], url[40], st[128], av[128], t[160];
    wifi_mgr_ip_str(ip, sizeof ip);
    snprintf(url, sizeof url, "http://%s/", ip);
    topic(st, sizeof st, "state");
    topic(av, sizeof av, "status");
    for (size_t i = 0; i < sizeof ENTITIES / sizeof ENTITIES[0]; i++) {
        const entity_t *e = &ENTITIES[i];
        cJSON *o = cJSON_CreateObject();
        char uid[48], tpl[64];
        snprintf(uid, sizeof uid, "%s_%s", s_uid, e->key);
        snprintf(tpl, sizeof tpl, "{{ value_json.%s }}", e->key);
        cJSON_AddStringToObject(o, "name", e->name);
        cJSON_AddStringToObject(o, "unique_id", uid);
        cJSON_AddStringToObject(o, "state_topic", st);
        cJSON_AddStringToObject(o, "value_template", tpl);
        cJSON_AddStringToObject(o, "availability_topic", av);
        if (e->unit) cJSON_AddStringToObject(o, "unit_of_measurement", e->unit);
        if (e->dev_class) cJSON_AddStringToObject(o, "device_class", e->dev_class);
        if (e->icon) cJSON_AddStringToObject(o, "icon", e->icon);
        if (e->measurement) cJSON_AddStringToObject(o, "state_class", "measurement");
        if (e->precision >= 0) cJSON_AddNumberToObject(o, "suggested_display_precision", e->precision);
        if (e->diagnostic) cJSON_AddStringToObject(o, "entity_category", "diagnostic");
        cJSON *d = cJSON_AddObjectToObject(o, "device");
        cJSON *ids = cJSON_AddArrayToObject(d, "identifiers");
        cJSON_AddItemToArray(ids, cJSON_CreateString(s_uid));
        cJSON_AddStringToObject(d, "name", g_cfg.name);
        cJSON_AddStringToObject(d, "manufacturer", "DIY");
        cJSON_AddStringToObject(d, "model", "D9-H air monitor + ESP32-C6 bridge");
        cJSON_AddStringToObject(d, "sw_version", app->version);
        if (ip[0]) cJSON_AddStringToObject(d, "configuration_url", url);
        char *js = cJSON_PrintUnformatted(o);
        snprintf(t, sizeof t, "%s/sensor/%s/%s/config", g_cfg.mqtt_disc, s_uid, e->key);
        esp_mqtt_client_publish(s_client, t, js, 0, 1, 1);
        cJSON_free(js);
        cJSON_Delete(o);
    }
    ESP_LOGI(TAG, "discovery published (%u entities)", (unsigned)(sizeof ENTITIES / sizeof ENTITIES[0]));
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    char t[128];
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "connected to %s", s_uri);
        s_connected = true;
        topic(t, sizeof t, "status");
        esp_mqtt_client_publish(s_client, t, "online", 0, 1, 1);
        if (g_cfg.mqtt_discovery) {
            snprintf(t, sizeof t, "%s/status", g_cfg.mqtt_disc);
            esp_mqtt_client_subscribe(s_client, t, 0);
            s_disc_pending = true;
        }
        s_pub_now = true;
        if (s_task) xTaskNotifyGive(s_task);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        break;
    case MQTT_EVENT_DATA:
        snprintf(t, sizeof t, "%s/status", g_cfg.mqtt_disc);
        if (e->topic_len == (int)strlen(t) && !memcmp(e->topic, t, e->topic_len) && e->data_len == 6 &&
            !memcmp(e->data, "online", 6)) {
            s_disc_pending = true;   // HA restarted: send discovery again
            if (s_task) xTaskNotifyGive(s_task);
        }
        break;
    default:
        break;
    }
}

static void pub_task(void *arg)
{
    int64_t last = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (!s_client || !s_connected) {
            xSemaphoreGive(s_mx);
            continue;
        }
        if (s_disc_pending) {
            s_disc_pending = false;
            publish_discovery();
        }
        int64_t now = esp_timer_get_time();
        if (s_pub_now || now - last >= (int64_t)g_cfg.mqtt_interval_s * 1000000) {
            s_pub_now = false;
            last = now;
            publish_state();
        }
        xSemaphoreGive(s_mx);
    }
}

void mqtt_pub_start(void)
{
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    if (!s_task) xTaskCreate(pub_task, "mqtt_pub", 6144, NULL, 4, &s_task);
    if (!g_cfg.mqtt_host[0]) {
        ESP_LOGI(TAG, "MQTT not configured");
        return;
    }
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_uid, sizeof s_uid, "d9h_%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_base, sizeof s_base, "%s/%s", g_cfg.mqtt_prefix, g_cfg.name);
    snprintf(s_uri, sizeof s_uri, "mqtt://%s:%u", g_cfg.mqtt_host, g_cfg.mqtt_port);
    static char lwt[128];
    topic(lwt, sizeof lwt, "status");

    esp_mqtt_client_config_t c = {
        .broker.address.uri = s_uri,
        .credentials.client_id = g_cfg.name,
        .credentials.username = g_cfg.mqtt_user[0] ? g_cfg.mqtt_user : NULL,
        .credentials.authentication.password = g_cfg.mqtt_pass[0] ? g_cfg.mqtt_pass : NULL,
        .session.last_will = {.topic = lwt, .msg = "offline", .qos = 1, .retain = 1},
        .session.keepalive = 60,
        .network.reconnect_timeout_ms = 10000,
        .buffer.size = 1536,
    };
    s_client = esp_mqtt_client_init(&c);
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_mqtt_client_start(s_client);
}

void mqtt_pub_restart(void)
{
    if (s_mx) xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_client) {
        esp_mqtt_client_destroy(s_client);   // stops it too
        s_client = NULL;
        s_connected = false;
    }
    s_uri[0] = s_base[0] = 0;
    if (s_mx) xSemaphoreGive(s_mx);
    mqtt_pub_start();
}

void mqtt_pub_status(cJSON *o)
{
    cJSON_AddBoolToObject(o, "enabled", g_cfg.mqtt_host[0] != 0);
    cJSON_AddBoolToObject(o, "connected", s_connected);
    cJSON_AddStringToObject(o, "broker", s_uri);
    cJSON_AddStringToObject(o, "base_topic", s_base);
    cJSON_AddNumberToObject(o, "published", s_published);
    cJSON_AddNumberToObject(o, "last_publish_ago_s",
                            s_published ? (double)((uint32_t)(esp_timer_get_time() / 1000) - s_last_pub_ms) / 1000 : -1);
}
