// Wall-clock time from NTP (shown on the web UI's copy of the D9-H screen).
#pragma once
#include <stdbool.h>
#include <time.h>

void ntp_start(void);      // uses g_cfg.ntp_server; safe to call before Wi-Fi is up
void ntp_restart(void);    // after the server setting changed
bool ntp_synced(void);
time_t ntp_last_sync(void);  // 0 = never
