#include "ntp.h"

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "settings.h"

static const char *TAG = "ntp";
static bool s_running;
static volatile time_t s_last_sync;

static void on_sync(struct timeval *tv)
{
    bool first = !s_last_sync;
    s_last_sync = tv->tv_sec;
    if (first) {
        struct tm t;
        gmtime_r(&tv->tv_sec, &t);
        ESP_LOGI(TAG, "time set from %s: %04d-%02d-%02d %02d:%02d:%02d UTC", g_cfg.ntp_server, t.tm_year + 1900,
                 t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    }
}

void ntp_start(void)
{
    if (s_running || !g_cfg.ntp_server[0]) return;
    esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG(g_cfg.ntp_server);
    c.sync_cb = on_sync;
    if (esp_netif_sntp_init(&c) == ESP_OK) s_running = true;
    else ESP_LOGW(TAG, "SNTP start failed");
}

void ntp_restart(void)
{
    if (s_running) {
        esp_netif_sntp_deinit();
        s_running = false;
    }
    ntp_start();
}

bool ntp_synced(void)
{
    return s_last_sync != 0;
}

time_t ntp_last_sync(void)
{
    return s_last_sync;
}
