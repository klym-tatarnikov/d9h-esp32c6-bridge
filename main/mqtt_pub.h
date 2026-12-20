#pragma once
#include <stdbool.h>
#include "cJSON.h"

void mqtt_pub_start(void);     // no-op while mqtt_host is empty
void mqtt_pub_restart(void);   // after the settings changed
void mqtt_pub_status(cJSON *obj);
