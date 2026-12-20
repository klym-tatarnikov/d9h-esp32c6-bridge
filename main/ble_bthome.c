// BTHome v2 advertising (non-connectable, scannable; name in the scan response).
// Plain: one packet with battery, temp, hum, PM2.5, PM10, CO2, TVOC, HCHO (23 of 23 bytes,
// no packet id). HCHO goes as a count (0x5A) in ug/m3: BTHome has no HCHO object.
// Encrypted (bind key set): two rotating packets, ENV (battery+temp+hum, 8 bytes) and AIR
// (PM2.5, PM10, CO2, TVOC, HCHO, 15 bytes), because encryption costs 8 bytes. No PM1.
#include "ble_bthome.h"

#include <stdio.h>
#include <string.h>

#include "bthome.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "mbedtls/ccm.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "settings.h"

static const char *TAG = "bthome";

static SemaphoreHandle_t s_mx;
static d9h_values_t s_vals;
static bool s_have_vals, s_ready, s_running, s_encrypt;
static uint8_t s_own_addr_type, s_addr[6];   // s_addr little-endian as NimBLE gives it
static uint8_t s_key[16];
static uint32_t s_counter, s_counter_saved, s_packets;
static uint8_t s_adv[2][31];
static size_t s_adv_len[2];
static int s_npk, s_cur;
static esp_timer_handle_t s_rot_timer;

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_key(void)
{
    if (strlen(g_cfg.ble_key) != 32) return false;
    for (int i = 0; i < 16; i++) {
        int h = hexval(g_cfg.ble_key[2 * i]), l = hexval(g_cfg.ble_key[2 * i + 1]);
        if (h < 0 || l < 0) return false;
        s_key[i] = (uint8_t)(h << 4 | l);
    }
    return true;
}

// The counter must keep increasing across reboots (receivers may reject replays):
// reserve blocks of 1000 in NVS.
static uint32_t next_counter(void)
{
    if (s_counter >= s_counter_saved) {
        s_counter_saved = s_counter + 1000;
        nvs_handle_t h;
        if (nvs_open("ble", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_u32(h, "ctr", s_counter_saved);
            nvs_commit(h);
            nvs_close(h);
        }
    }
    return s_counter++;
}

static size_t build_encrypted(const uint8_t *obj, size_t n, uint8_t *out)
{
    uint32_t ctr = next_counter();
    uint8_t nonce[13];
    for (int i = 0; i < 6; i++) nonce[i] = s_addr[5 - i];   // MAC, most significant byte first
    nonce[6] = BTHOME_UUID_LO;
    nonce[7] = BTHOME_UUID_HI;
    nonce[8] = BTHOME_INFO_ENCRYPTED;
    memcpy(nonce + 9, &ctr, 4);                             // little-endian
    uint8_t body[BTHOME_MAX_OBJECTS], tag[4];
    mbedtls_ccm_context ccm;
    mbedtls_ccm_init(&ccm);
    mbedtls_ccm_setkey(&ccm, MBEDTLS_CIPHER_ID_AES, s_key, 128);
    int rc = mbedtls_ccm_encrypt_and_tag(&ccm, n, nonce, sizeof nonce, NULL, 0, obj, body, tag, 4);
    mbedtls_ccm_free(&ccm);
    if (rc) return 0;
    memcpy(body + n, &ctr, 4);
    memcpy(body + n + 4, tag, 4);
    return bthome_adv(BTHOME_INFO_ENCRYPTED, body, n + 8, out, 31);
}

static void rebuild(void)
{
    uint8_t obj[BTHOME_MAX_OBJECTS];
    if (!s_encrypt) {
        size_t n = bthome_objects(&s_vals, BTHOME_GROUP_ALL, obj, sizeof obj);
        s_adv_len[0] = bthome_adv(BTHOME_INFO_PLAIN, obj, n, s_adv[0], 31);
        s_npk = 1;
    } else {
        size_t n = bthome_objects(&s_vals, BTHOME_GROUP_ENV, obj, BTHOME_MAX_OBJECTS_ENC);
        s_adv_len[0] = build_encrypted(obj, n, s_adv[0]);
        n = bthome_objects(&s_vals, BTHOME_GROUP_AIR, obj, BTHOME_MAX_OBJECTS_ENC);
        s_adv_len[1] = build_encrypted(obj, n, s_adv[1]);
        s_npk = 2;
    }
    if (s_cur >= s_npk) s_cur = 0;
}

static void start_adv(int idx)
{
    if (!s_ready || !s_adv_len[idx]) return;
    ble_gap_adv_stop();
    if (ble_gap_adv_set_data(s_adv[idx], s_adv_len[idx]) != 0) return;
    uint8_t rsp[31];
    size_t nl = strnlen(g_cfg.name, 29);
    rsp[0] = (uint8_t)(nl + 1);
    rsp[1] = 0x09;   // complete local name
    memcpy(rsp + 2, g_cfg.name, nl);
    ble_gap_adv_rsp_set_data(rsp, (int)nl + 2);
    struct ble_gap_adv_params p = {
        .conn_mode = BLE_GAP_CONN_MODE_NON,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
        .itvl_min = (uint16_t)(g_cfg.ble_interval_ms * 1000 / 625),
        .itvl_max = (uint16_t)(g_cfg.ble_interval_ms * 1000 / 625 + 16),
    };
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &p, NULL, NULL);
    s_running = rc == 0;
    if (rc) ESP_LOGW(TAG, "adv start rc=%d", rc);
    else s_packets++;
}

// Rotates the two encrypted packets; in plain mode just re-applies the current one.
static void rot_cb(void *arg)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_have_vals) {
        s_cur = (s_cur + 1) % (s_npk ? s_npk : 1);
        if (s_npk > 1) start_adv(s_cur);
    }
    xSemaphoreGive(s_mx);
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    ble_hs_id_copy_addr(s_own_addr_type, s_addr, NULL);
    ESP_LOGI(TAG, "BLE ready, addr %02X:%02X:%02X:%02X:%02X:%02X, %s", s_addr[5], s_addr[4], s_addr[3], s_addr[2],
             s_addr[1], s_addr[0], s_encrypt ? "encrypted" : "plain");
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_ready = true;
    if (s_have_vals) {
        rebuild();
        start_adv(s_cur);
    }
    xSemaphoreGive(s_mx);
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_bthome_start(void)
{
    if (!g_cfg.ble_enabled) return;
    s_mx = xSemaphoreCreateMutex();
    s_encrypt = parse_key();
    nvs_handle_t h;
    if (nvs_open("ble", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "ctr", &s_counter);
        nvs_close(h);
    }
    s_counter_saved = s_counter;
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "nimble init failed");
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);
    esp_timer_create_args_t ta = {.callback = rot_cb, .name = "bthome_rot"};
    esp_timer_create(&ta, &s_rot_timer);
    uint64_t period = (uint64_t)g_cfg.ble_interval_ms * 2000;
    esp_timer_start_periodic(s_rot_timer, period < 1000000 ? 1000000 : period);
}

void ble_bthome_update(const d9h_values_t *v)
{
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool changed = !s_have_vals || memcmp(&s_vals, v, sizeof *v) != 0;
    s_vals = *v;
    s_have_vals = true;
    if (changed && s_ready) {
        rebuild();
        start_adv(s_cur);
    }
    xSemaphoreGive(s_mx);
}

void ble_bthome_reconfigure(void)
{
    if (!s_mx) return;   // BLE was off at boot; enabling it needs a reboot
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_encrypt = parse_key();
    if (s_have_vals && s_ready) {
        rebuild();
        start_adv(s_cur);
    }
    xSemaphoreGive(s_mx);
    if (s_rot_timer) {
        esp_timer_stop(s_rot_timer);
        uint64_t period = (uint64_t)g_cfg.ble_interval_ms * 2000;
        esp_timer_start_periodic(s_rot_timer, period < 1000000 ? 1000000 : period);
    }
}

void ble_bthome_status(cJSON *o)
{
    char mac[18];
    snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", s_addr[5], s_addr[4], s_addr[3], s_addr[2], s_addr[1],
             s_addr[0]);
    cJSON_AddBoolToObject(o, "enabled", g_cfg.ble_enabled);
    cJSON_AddBoolToObject(o, "advertising", s_running);
    cJSON_AddBoolToObject(o, "encrypted", s_encrypt);
    cJSON_AddStringToObject(o, "address", s_ready ? mac : "");
    cJSON_AddNumberToObject(o, "packets_per_cycle", s_npk);
    cJSON_AddNumberToObject(o, "adv_starts", s_packets);
    cJSON_AddNumberToObject(o, "adv_len", s_adv_len[0]);
}
