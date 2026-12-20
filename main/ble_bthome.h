#pragma once
#include "cJSON.h"
#include "tp_parse.h"

void ble_bthome_start(void);                     // only if g_cfg.ble_enabled
void ble_bthome_update(const d9h_values_t *v);   // d9h_link listener
void ble_bthome_reconfigure(void);               // interval / key changed
void ble_bthome_status(cJSON *obj);
