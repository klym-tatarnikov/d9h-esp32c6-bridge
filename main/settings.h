#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char name[32];          // device name: hostname, MQTT client id, BLE name, HA device name
    char admin_pass[64];    // web UI / OTA password (user "admin"); empty = setup mode
    char wifi_ssid[33];
    char wifi_pass[65];
    int8_t wifi_tx_dbm;     // max Wi-Fi TX power, 2..20 dBm
    uint16_t poll_s;        // D9-H poll interval, seconds (>= 2)
    char ntp_server[64];    // NTP server for the web UI clock; empty = off

    char mqtt_host[64];     // empty = MQTT off
    uint16_t mqtt_port;
    char mqtt_user[64];
    char mqtt_pass[64];
    char mqtt_prefix[48];   // base topic: <prefix>/<name>/...
    char mqtt_disc[48];     // discovery prefix (homeassistant)
    bool mqtt_discovery;
    uint16_t mqtt_interval_s;

    bool ble_enabled;
    uint16_t ble_interval_ms;
    char ble_key[33];       // BTHome bind key, 32 hex chars; empty = plain advertising

    bool zb_enabled;
} settings_t;

extern settings_t g_cfg;

void settings_load(void);      // defaults + NVS
esp_err_t settings_save(void);
void settings_factory_reset(void);  // erase NVS + Zigbee storage, then restart
