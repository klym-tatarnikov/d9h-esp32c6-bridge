#pragma once
#include "cJSON.h"

// Full status for /api/status: D9-H values, ESP internals, Wi-Fi, MQTT, BLE, Zigbee.
cJSON *status_json(void);
void status_init(void);   // internal temperature sensor
