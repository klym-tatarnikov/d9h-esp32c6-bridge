#pragma once
#include "cJSON.h"
#include "tp_parse.h"

void zigbee_start(void);                    // only if g_cfg.zb_enabled
void zigbee_update(const d9h_values_t *v);  // d9h_link listener
void zigbee_leave(void);                    // leave network + factory-reset Zigbee, re-pair
void zigbee_status(cJSON *obj);
