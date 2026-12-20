// Web UI + JSON API. All routes need HTTP Basic auth (user "admin", password from
// settings) once an admin password is set; before that the device is in setup mode.
//   GET  /                 single-page UI (status, Wi-Fi, MQTT, radios, system, OTA)
//   GET  /screen.js, /screen_data.js   D9-H screen renderer + stock assets (tools/screen_assets.py)
//   GET  /api/status       everything (status.c)
//   GET  /api/config       settings without secrets
//   POST /api/config       JSON with any subset of settings keys
//   GET  /api/scan         Wi-Fi scan
//   POST /api/ota          raw firmware .bin
//   POST /api/reboot, /api/zigbee/leave, /api/factory_reset
#include "web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble_bthome.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "mqtt_pub.h"
#include "ntp.h"
#include "ota.h"
#include "settings.h"
#include "status.h"
#include "wifi_mgr.h"
#include "zigbee_ep.h"

static const char *TAG = "web";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char screen_js_start[] asm("_binary_screen_js_start");
extern const char screen_data_js_start[] asm("_binary_screen_data_js_start");

static bool authorized(httpd_req_t *req)
{
    if (!g_cfg.admin_pass[0]) return true;   // setup mode
    char hdr[160];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) == ESP_OK && !strncmp(hdr, "Basic ", 6)) {
        unsigned char dec[128];
        size_t n = 0;
        if (mbedtls_base64_decode(dec, sizeof dec - 1, &n, (const unsigned char *)hdr + 6, strlen(hdr + 6)) == 0) {
            dec[n] = 0;
            char *colon = strchr((char *)dec, ':');
            if (colon && !strcmp(colon + 1, g_cfg.admin_pass)) return true;
        }
    }
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"D9-H bridge\"");
    httpd_resp_sendstr(req, "login required (user admin)");
    return false;
}

#define AUTH_OR_RETURN(req) do { if (!authorized(req)) return ESP_OK; } while (0)

static esp_err_t send_json(httpd_req_t *req, cJSON *o)
{
    char *js = cJSON_PrintUnformatted(o);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t r = httpd_resp_sendstr(req, js ? js : "{}");
    cJSON_free(js);
    cJSON_Delete(o);
    return r;
}

static cJSON *read_json(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > 4096) return NULL;
    char *buf = malloc(req->content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            free(buf);
            return NULL;
        }
        got += n;
    }
    buf[got] = 0;
    cJSON *o = cJSON_Parse(buf);
    free(buf);
    return o;
}

static esp_err_t h_index(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, index_html_start);
}

// Screen renderer and its stock-firmware assets (static: cached by the browser).
static esp_err_t h_js(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    httpd_resp_set_type(req, "text/javascript; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
    return httpd_resp_sendstr(req, (const char *)req->user_ctx);
}

static esp_err_t h_status(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    return send_json(req, status_json());
}

static esp_err_t h_config_get(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", g_cfg.name);
    cJSON_AddBoolToObject(o, "admin_pass_set", g_cfg.admin_pass[0] != 0);
    cJSON_AddStringToObject(o, "wifi_ssid", g_cfg.wifi_ssid);
    cJSON_AddBoolToObject(o, "wifi_pass_set", g_cfg.wifi_pass[0] != 0);
    cJSON_AddNumberToObject(o, "wifi_tx_dbm", g_cfg.wifi_tx_dbm);
    cJSON_AddNumberToObject(o, "poll_s", g_cfg.poll_s);
    cJSON_AddStringToObject(o, "ntp_server", g_cfg.ntp_server);
    cJSON_AddStringToObject(o, "mqtt_host", g_cfg.mqtt_host);
    cJSON_AddNumberToObject(o, "mqtt_port", g_cfg.mqtt_port);
    cJSON_AddStringToObject(o, "mqtt_user", g_cfg.mqtt_user);
    cJSON_AddBoolToObject(o, "mqtt_pass_set", g_cfg.mqtt_pass[0] != 0);
    cJSON_AddStringToObject(o, "mqtt_prefix", g_cfg.mqtt_prefix);
    cJSON_AddStringToObject(o, "mqtt_disc", g_cfg.mqtt_disc);
    cJSON_AddBoolToObject(o, "mqtt_discovery", g_cfg.mqtt_discovery);
    cJSON_AddNumberToObject(o, "mqtt_interval_s", g_cfg.mqtt_interval_s);
    cJSON_AddBoolToObject(o, "ble_enabled", g_cfg.ble_enabled);
    cJSON_AddNumberToObject(o, "ble_interval_ms", g_cfg.ble_interval_ms);
    cJSON_AddBoolToObject(o, "ble_key_set", g_cfg.ble_key[0] != 0);
    cJSON_AddBoolToObject(o, "zb_enabled", g_cfg.zb_enabled);
    return send_json(req, o);
}

// Copy a string field if present; returns true if the value changed.
static bool take_str(cJSON *o, const char *k, char *dst, size_t cap)
{
    cJSON *it = cJSON_GetObjectItem(o, k);
    if (!cJSON_IsString(it)) return false;
    if (!strncmp(dst, it->valuestring, cap - 1) && strlen(it->valuestring) < cap) return false;
    strlcpy(dst, it->valuestring, cap);
    return true;
}

static bool take_num(cJSON *o, const char *k, int lo, int hi, int *out)
{
    cJSON *it = cJSON_GetObjectItem(o, k);
    if (!cJSON_IsNumber(it)) return false;
    int v = it->valueint;
    *out = v < lo ? lo : v > hi ? hi : v;
    return true;
}

static bool take_bool(cJSON *o, const char *k, bool *dst)
{
    cJSON *it = cJSON_GetObjectItem(o, k);
    if (!cJSON_IsBool(it) || cJSON_IsTrue(it) == *dst) return false;
    *dst = cJSON_IsTrue(it);
    return true;
}

static bool valid_key(const char *k)
{
    if (!k[0]) return true;
    if (strlen(k) != 32) return false;
    for (const char *p = k; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) return false;
    return true;
}

static esp_err_t h_config_post(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    cJSON *o = read_json(req);
    if (!o) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON body expected");

    cJSON *key = cJSON_GetObjectItem(o, "ble_key");
    if (cJSON_IsString(key) && !valid_key(key->valuestring)) {
        cJSON_Delete(o);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ble_key must be empty or 32 hex characters");
    }
    cJSON *nm = cJSON_GetObjectItem(o, "name");
    if (cJSON_IsString(nm) && !nm->valuestring[0]) {
        cJSON_Delete(o);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "name must not be empty");
    }

    bool wifi = false, mqtt = false, ble = false, ntp = false, reboot = false;
    int n;
    if (take_str(o, "name", g_cfg.name, sizeof g_cfg.name)) mqtt = reboot = true;
    take_str(o, "admin_pass", g_cfg.admin_pass, sizeof g_cfg.admin_pass);
    if (take_str(o, "wifi_ssid", g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid)) {
        wifi = true;
        if (!cJSON_GetObjectItem(o, "wifi_pass")) g_cfg.wifi_pass[0] = 0;   // new network, no password sent
    }
    if (take_str(o, "wifi_pass", g_cfg.wifi_pass, sizeof g_cfg.wifi_pass)) wifi = true;
    if (take_num(o, "wifi_tx_dbm", 2, 20, &n) && n != g_cfg.wifi_tx_dbm) { g_cfg.wifi_tx_dbm = n; wifi = true; }
    if (take_num(o, "poll_s", 2, 3600, &n)) g_cfg.poll_s = n;
    ntp |= take_str(o, "ntp_server", g_cfg.ntp_server, sizeof g_cfg.ntp_server);
    mqtt |= take_str(o, "mqtt_host", g_cfg.mqtt_host, sizeof g_cfg.mqtt_host);
    if (take_num(o, "mqtt_port", 1, 65535, &n) && n != g_cfg.mqtt_port) { g_cfg.mqtt_port = n; mqtt = true; }
    mqtt |= take_str(o, "mqtt_user", g_cfg.mqtt_user, sizeof g_cfg.mqtt_user);
    mqtt |= take_str(o, "mqtt_pass", g_cfg.mqtt_pass, sizeof g_cfg.mqtt_pass);
    mqtt |= take_str(o, "mqtt_prefix", g_cfg.mqtt_prefix, sizeof g_cfg.mqtt_prefix);
    mqtt |= take_str(o, "mqtt_disc", g_cfg.mqtt_disc, sizeof g_cfg.mqtt_disc);
    mqtt |= take_bool(o, "mqtt_discovery", &g_cfg.mqtt_discovery);
    if (take_num(o, "mqtt_interval_s", 5, 86400, &n)) g_cfg.mqtt_interval_s = n;
    reboot |= take_bool(o, "ble_enabled", &g_cfg.ble_enabled);
    if (take_num(o, "ble_interval_ms", 100, 10000, &n) && n != g_cfg.ble_interval_ms) { g_cfg.ble_interval_ms = n; ble = true; }
    ble |= take_str(o, "ble_key", g_cfg.ble_key, sizeof g_cfg.ble_key);
    reboot |= take_bool(o, "zb_enabled", &g_cfg.zb_enabled);
    cJSON_Delete(o);

    esp_err_t err = settings_save();
    if (wifi) wifi_mgr_apply();
    if (mqtt) mqtt_pub_restart();
    if (ble) ble_bthome_reconfigure();
    if (ntp) ntp_restart();

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", err == ESP_OK);
    cJSON_AddBoolToObject(r, "reboot_needed", reboot);
    return send_json(req, r);
}

static esp_err_t h_scan(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    static wifi_ap_record_t recs[20];
    int n = wifi_mgr_scan(recs, 20);
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "ssid", (const char *)recs[i].ssid);
        cJSON_AddNumberToObject(it, "rssi", recs[i].rssi);
        cJSON_AddNumberToObject(it, "channel", recs[i].primary);
        cJSON_AddBoolToObject(it, "secure", recs[i].authmode != WIFI_AUTH_OPEN);
        cJSON_AddItemToArray(a, it);
    }
    return send_json(req, a);
}

static void delayed(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1000));
    int what = (int)(intptr_t)arg;
    if (what == 1) esp_restart();
    if (what == 2) zigbee_leave();
    if (what == 3) settings_factory_reset();
    vTaskDelete(NULL);
}

static esp_err_t h_action(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    int what = (int)(intptr_t)req->user_ctx;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"ok\":true}");
    xTaskCreate(delayed, "action", 3072, (void *)(intptr_t)what, 5, NULL);
    return ESP_OK;
}

static esp_err_t h_ota(httpd_req_t *req)
{
    AUTH_OR_RETURN(req);
    return ota_upload_handler(req);
}

// Captive portal: while the setup AP is on, send every unknown URL to the UI.
static esp_err_t h_404(httpd_req_t *req, httpd_err_code_t err)
{
    if (wifi_mgr_ap_active()) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
        return httpd_resp_send(req, NULL, 0);
    }
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
}

void web_start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.max_uri_handlers = 12;
    c.stack_size = 8192;
    c.lru_purge_enable = true;
    c.recv_wait_timeout = 15;
    httpd_handle_t srv;
    if (httpd_start(&srv, &c) != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed");
        return;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = h_index},
        {.uri = "/screen.js", .method = HTTP_GET, .handler = h_js, .user_ctx = (void *)screen_js_start},
        {.uri = "/screen_data.js", .method = HTTP_GET, .handler = h_js, .user_ctx = (void *)screen_data_js_start},
        {.uri = "/api/status", .method = HTTP_GET, .handler = h_status},
        {.uri = "/api/config", .method = HTTP_GET, .handler = h_config_get},
        {.uri = "/api/config", .method = HTTP_POST, .handler = h_config_post},
        {.uri = "/api/scan", .method = HTTP_GET, .handler = h_scan},
        {.uri = "/api/ota", .method = HTTP_POST, .handler = h_ota},
        {.uri = "/api/reboot", .method = HTTP_POST, .handler = h_action, .user_ctx = (void *)1},
        {.uri = "/api/zigbee/leave", .method = HTTP_POST, .handler = h_action, .user_ctx = (void *)2},
        {.uri = "/api/factory_reset", .method = HTTP_POST, .handler = h_action, .user_ctx = (void *)3},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) httpd_register_uri_handler(srv, &uris[i]);
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, h_404);
    ESP_LOGI(TAG, "web UI started");
}
