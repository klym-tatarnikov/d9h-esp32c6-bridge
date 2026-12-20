// Wi-Fi: STA with saved credentials. Without credentials, or when STA has not connected
// for 2 minutes, the setup AP "D9H-Setup-XXXX" (192.168.4.1, captive portal) is turned on
// alongside STA. The AP is turned off again 60 s after STA has an IP and no client is on it.
#include "wifi_mgr.h"

#include <stdio.h>
#include <string.h>

#include "dns_server.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "settings.h"

static const char *TAG = "wifi";

#define AP_FALLBACK_MS (120 * 1000)
#define AP_LINGER_MS (60 * 1000)

static esp_netif_t *s_sta, *s_ap;
static volatile bool s_connected, s_ap_on;
static volatile int64_t s_last_connected_us, s_got_ip_us;
static char s_ap_ssid[33];
static volatile bool s_scanning;
static wifi_config_t s_ap_cfg;          // applied whenever the AP interface is turned on
static volatile int s_last_reason;      // last STA disconnect reason (wifi_err_reason_t)

static void set_mode(bool ap)
{
    if (ap == s_ap_on) return;
    s_ap_on = ap;
    ESP_LOGI(TAG, "setup AP %s", ap ? "ON (192.168.4.1)" : "off");
    esp_wifi_set_mode(ap ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (ap) {
        esp_wifi_set_config(WIFI_IF_AP, &s_ap_cfg);   // only valid while the AP interface exists
        esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
        dns_server_start();
    }
}

static void sta_connect(void)
{
    if (!g_cfg.wifi_ssid[0] || s_scanning) return;
    esp_wifi_connect();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        sta_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        if (e->reason != s_last_reason || s_connected)
            ESP_LOGW(TAG, "STA disconnected from '%.32s', reason %d%s", (const char *)e->ssid, e->reason,
                     e->reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || e->reason == WIFI_REASON_HANDSHAKE_TIMEOUT ||
                             e->reason == WIFI_REASON_AUTH_FAIL || e->reason == WIFI_REASON_MIC_FAILURE
                         ? " (wrong password?)"
                     : e->reason == WIFI_REASON_NO_AP_FOUND ? " (network not found)"
                                                             : "");
        s_last_reason = e->reason;
        if (s_connected) s_last_connected_us = esp_timer_get_time();
        s_connected = false;
        // Reconnect from the supervisor task (throttled), not here.
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "got IP " IPSTR, IP2STR(&e->ip_info.ip));
        s_connected = true;
        s_last_reason = 0;
        s_got_ip_us = esp_timer_get_time();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = data;
        ESP_LOGI(TAG, "setup AP: client " MACSTR " joined (aid %d)", MAC2STR(e->mac), e->aid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = data;
        ESP_LOGI(TAG, "setup AP: client " MACSTR " left (reason %d)", MAC2STR(e->mac), e->reason);
    } else if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED) {
        ip_event_ap_staipassigned_t *e = data;
        ESP_LOGI(TAG, "setup AP: client got " IPSTR, IP2STR(&e->ip));
    }
}

static void supervisor(void *arg)
{
    int64_t last_try = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t now = esp_timer_get_time();
        if (!g_cfg.wifi_ssid[0]) {
            set_mode(true);
            continue;
        }
        if (s_connected) {
            s_last_connected_us = now;
            if (s_ap_on && now - s_got_ip_us > AP_LINGER_MS * 1000LL) {
                wifi_sta_list_t l = {0};
                if (esp_wifi_ap_get_sta_list(&l) != ESP_OK || l.num == 0) set_mode(false);
            }
            continue;
        }
        if (now - s_last_connected_us > AP_FALLBACK_MS * 1000LL) set_mode(true);
        // Retry every 5 s; every 15 s while the AP serves a client (STA scans disturb it).
        int64_t gap = s_ap_on ? 15000000LL : 5000000LL;
        if (now - last_try > gap) {
            last_try = now;
            sta_connect();
        }
    }
}

void wifi_mgr_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, g_cfg.name);

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, on_event, NULL);

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ap_ssid, sizeof s_ap_ssid, "D9H-Setup-%02X%02X", mac[4], mac[5]);
    strlcpy((char *)s_ap_cfg.ap.ssid, s_ap_ssid, sizeof s_ap_cfg.ap.ssid);
    s_ap_cfg.ap.ssid_len = strlen(s_ap_ssid);
    s_ap_cfg.ap.channel = 1;
    s_ap_cfg.ap.max_connection = 2;
    s_ap_cfg.ap.authmode = WIFI_AUTH_OPEN;   // setup only; the web UI asks for an admin password

    wifi_config_t sta = {0};
    strlcpy((char *)sta.sta.ssid, g_cfg.wifi_ssid, sizeof sta.sta.ssid);
    strlcpy((char *)sta.sta.password, g_cfg.wifi_pass, sizeof sta.sta.password);
    sta.sta.threshold.authmode = g_cfg.wifi_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;

    bool need_ap = !g_cfg.wifi_ssid[0];
    s_ap_on = need_ap;
    ESP_ERROR_CHECK(esp_wifi_set_mode(need_ap ? WIFI_MODE_APSTA : WIFI_MODE_STA));
    if (need_ap) ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &s_ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    // 20 MHz only: 40 MHz on 2.4 GHz trips up clients and the BLE/Zigbee coexistence.
    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
    if (need_ap) esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_max_tx_power(g_cfg.wifi_tx_dbm * 4);
    ESP_LOGI(TAG, "TX power limit %d dBm", g_cfg.wifi_tx_dbm);
    if (need_ap) {
        ESP_LOGI(TAG, "no Wi-Fi configured: setup AP %s at http://192.168.4.1/", s_ap_ssid);
        dns_server_start();
    }
    s_last_connected_us = esp_timer_get_time();

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(g_cfg.name);
        mdns_instance_name_set(g_cfg.name);
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
    xTaskCreate(supervisor, "wifi_sup", 3072, NULL, 3, NULL);
}

void wifi_mgr_apply(void)
{
    wifi_config_t sta = {0};
    strlcpy((char *)sta.sta.ssid, g_cfg.wifi_ssid, sizeof sta.sta.ssid);
    strlcpy((char *)sta.sta.password, g_cfg.wifi_pass, sizeof sta.sta.password);
    sta.sta.threshold.authmode = g_cfg.wifi_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &sta);
    esp_wifi_set_max_tx_power(g_cfg.wifi_tx_dbm * 4);
    s_last_connected_us = esp_timer_get_time();
    sta_connect();
}

bool wifi_mgr_sta_connected(void) { return s_connected; }
bool wifi_mgr_ap_active(void) { return s_ap_on; }
int wifi_mgr_last_reason(void) { return s_last_reason; }
const char *wifi_mgr_ap_ssid(void) { return s_ap_ssid; }

void wifi_mgr_ip_str(char *buf, size_t len)
{
    buf[0] = 0;
    esp_netif_ip_info_t ip;
    if (s_connected && esp_netif_get_ip_info(s_sta, &ip) == ESP_OK) snprintf(buf, len, IPSTR, IP2STR(&ip.ip));
}

int wifi_mgr_rssi(void)
{
    wifi_ap_record_t r;
    return (s_connected && esp_wifi_sta_get_ap_info(&r) == ESP_OK) ? r.rssi : 0;
}

int wifi_mgr_scan(wifi_ap_record_t *recs, int max)
{
    s_scanning = true;
    wifi_scan_config_t sc = {.show_hidden = false};
    int n = 0;
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t cnt = (uint16_t)max;
        if (esp_wifi_scan_get_ap_records(&cnt, recs) == ESP_OK) n = cnt;
    }
    s_scanning = false;
    return n;
}
