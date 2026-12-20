#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_wifi_types.h"

void wifi_mgr_start(void);
void wifi_mgr_apply(void);            // reconnect with the credentials now in g_cfg
bool wifi_mgr_sta_connected(void);
bool wifi_mgr_ap_active(void);
int wifi_mgr_last_reason(void);   // last STA disconnect reason, 0 when connected
void wifi_mgr_ip_str(char *buf, size_t len);   // STA IP or ""
int wifi_mgr_rssi(void);                        // 0 if not connected
const char *wifi_mgr_ap_ssid(void);
// Scan (blocking, ~2-4 s). Returns number of records written.
int wifi_mgr_scan(wifi_ap_record_t *recs, int max);
