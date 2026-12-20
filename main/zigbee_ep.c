// Zigbee End Device (an end device is required for Wi-Fi coexistence on one radio).
//
// EP1 (HA profile, temperature sensor device):
//   Basic, Identify, Power Config (battery %), Temperature 0x0402, Humidity 0x0405,
//   CO2 0x040D (fraction), PM2.5 0x042A (ug/m3),
//   manufacturer-specific cluster 0xFC2B: attr 0x0000 formaldehyde, uint16 ug/m3 (0xFFFF = invalid)
// EP2..EP11, EP13: Analog Input 0x000C (PresentValue float, Description, EngineeringUnits):
//   AQI CN, AQI US, N0.3, N0.5, N1.0, N2.5, N5.0, N10 (no units),
//   PM1, PM10 (ug/m3), TVOC (EP13, ug/m3). There is no EP12 (it carried HCHO in mg/m3).
// ZBOSS has no handlers for the ZCL 0x042B..0x042E concentration clusters and asserts
// when their attributes are set, so HCHO / PM1 / PM10 / TVOC use other clusters instead.
#include "zigbee_ep.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_zigbee_core.h"
#include "zcl/esp_zigbee_zcl_power_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

static const char *TAG = "zigbee";

#define EP_MAIN 1
#define CL_D9H 0xFC2B          // manufacturer-specific range: ZBOSS treats it as a custom cluster
#define ATTR_D9H_HCHO 0x0000

// BACnet engineering units (ZCL Analog Input 0x0075)
#define UNITS_NONE 95
#define UNITS_UG_M3 219

typedef struct {
    uint8_t ep;
    int field;
    const char *desc;   // ZCL character string: length byte first
    uint16_t units;
    float scale;        // D9-H value * scale = PresentValue
} analog_t;

// Never renumber: the Z2M converter and the ZHA quirk key on these endpoint numbers.
// EP12 (formaldehyde in mg/m3) was removed: HCHO is attribute 0x0000 of cluster 0xFC2B on EP1.
static const analog_t ANALOG[] = {
    {2, D9H_AQI_CN, "\x0b" "AQI (China)", UNITS_NONE, 1},
    {3, D9H_AQI_US, "\x08" "AQI (US)", UNITS_NONE, 1},
    {4, D9H_N0_3, "\x13" "Particles >0.3um/dL", UNITS_NONE, 1},
    {5, D9H_N0_5, "\x13" "Particles >0.5um/dL", UNITS_NONE, 1},
    {6, D9H_N1_0, "\x13" "Particles >1.0um/dL", UNITS_NONE, 1},
    {7, D9H_N2_5, "\x13" "Particles >2.5um/dL", UNITS_NONE, 1},
    {8, D9H_N5_0, "\x13" "Particles >5.0um/dL", UNITS_NONE, 1},
    {9, D9H_N10, "\x12" "Particles >10um/dL", UNITS_NONE, 1},
    {10, D9H_PM1, "\x03" "PM1", UNITS_UG_M3, 1},
    {11, D9H_PM10, "\x04" "PM10", UNITS_UG_M3, 1},
    {13, D9H_TVOC, "\x04" "TVOC", UNITS_UG_M3, 1000},   // mg/m3 -> ug/m3
};
#define N_ANALOG (sizeof ANALOG / sizeof ANALOG[0])

static volatile bool s_started, s_joined;
static uint32_t s_steer_delay_ms = 10000;
static volatile uint32_t s_updates;

static void bdb_start(uint8_t mode)
{
    ESP_RETURN_VOID_ON_FALSE(esp_zb_bdb_start_top_level_commissioning(mode) == ESP_OK, TAG, "commissioning failed");
}

void esp_zb_app_signal_handler(esp_zb_app_signal_t *sig)
{
    uint32_t *p = sig->p_app_signal;
    esp_err_t st = sig->esp_err_status;
    esp_zb_app_signal_type_t type = *p;
    switch (type) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
        bdb_start(ESP_ZB_BDB_MODE_INITIALIZATION);
        break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
        if (st == ESP_OK) {
            if (esp_zb_bdb_is_factory_new()) {
                ESP_LOGI(TAG, "factory new: start network steering (permit join on your coordinator)");
                bdb_start(ESP_ZB_BDB_MODE_NETWORK_STEERING);
            } else {
                s_joined = true;
                ESP_LOGI(TAG, "rejoined network, PAN 0x%04x ch %d", esp_zb_get_pan_id(), esp_zb_get_current_channel());
            }
        } else {
            ESP_LOGW(TAG, "stack init failed (%s), retrying", esp_err_to_name(st));
            esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start, ESP_ZB_BDB_MODE_INITIALIZATION, 5000);
        }
        break;
    case ESP_ZB_BDB_SIGNAL_STEERING:
        if (st == ESP_OK) {
            s_joined = true;
            s_steer_delay_ms = 10000;
            ESP_LOGI(TAG, "joined PAN 0x%04x channel %d short 0x%04x", esp_zb_get_pan_id(),
                     esp_zb_get_current_channel(), esp_zb_get_short_address());
        } else {
            // Each steering pass scans all 16 channels and takes the shared radio from Wi-Fi,
            // so back off: 10 s, 20 s, ... up to 5 min between passes.
            ESP_LOGI(TAG, "no network to join, next try in %lu s", (unsigned long)(s_steer_delay_ms / 1000));
            esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start, ESP_ZB_BDB_MODE_NETWORK_STEERING, s_steer_delay_ms);
            if (s_steer_delay_ms < 300000) s_steer_delay_ms *= 2;
        }
        break;
    case ESP_ZB_ZDO_SIGNAL_LEAVE:
        s_joined = false;
        ESP_LOGW(TAG, "left the network");
        break;
    default:
        ESP_LOGD(TAG, "signal %s (0x%x) status %s", esp_zb_zdo_signal_to_string(type), type, esp_err_to_name(st));
        break;
    }
}

static esp_zb_cluster_list_t *main_clusters(void)
{
    esp_zb_cluster_list_t *cl = esp_zb_zcl_cluster_list_create();

    esp_zb_basic_cluster_cfg_t basic_cfg = {.zcl_version = 3, .power_source = 0x03 /* battery */};
    esp_zb_attribute_list_t *basic = esp_zb_basic_cluster_create(&basic_cfg);
    esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, "\x03" "DIY");
    esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, "\x06" "D9H-C6");
    esp_zb_cluster_list_add_basic_cluster(cl, basic, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    esp_zb_identify_cluster_cfg_t id_cfg = {.identify_time = 0};
    esp_zb_cluster_list_add_identify_cluster(cl, esp_zb_identify_cluster_create(&id_cfg), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    esp_zb_power_config_cluster_cfg_t pw_cfg = {0};
    esp_zb_attribute_list_t *pw = esp_zb_power_config_cluster_create(&pw_cfg);
    uint8_t batt = 0xFF;
    esp_zb_power_config_cluster_add_attr(pw, ESP_ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID, &batt);
    esp_zb_cluster_list_add_power_config_cluster(cl, pw, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    esp_zb_temperature_meas_cluster_cfg_t t_cfg = {.measured_value = (int16_t)0x8000, .min_value = -4000, .max_value = 8500};
    esp_zb_cluster_list_add_temperature_meas_cluster(cl, esp_zb_temperature_meas_cluster_create(&t_cfg),
                                                     ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_humidity_meas_cluster_cfg_t h_cfg = {.measured_value = 0xFFFF, .min_value = 0, .max_value = 10000};
    esp_zb_cluster_list_add_humidity_meas_cluster(cl, esp_zb_humidity_meas_cluster_create(&h_cfg),
                                                  ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    esp_zb_carbon_dioxide_measurement_cluster_cfg_t co2_cfg = {
        .measured_value = NAN, .min_measured_value = 0, .max_measured_value = 10000e-6f};
    esp_zb_cluster_list_add_carbon_dioxide_measurement_cluster(
        cl, esp_zb_carbon_dioxide_measurement_cluster_create(&co2_cfg), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_pm2_5_measurement_cluster_cfg_t pm_cfg = {.measured_value = NAN, .min_measured_value = 0, .max_measured_value = 1000};
    esp_zb_cluster_list_add_pm2_5_measurement_cluster(cl, esp_zb_pm2_5_measurement_cluster_create(&pm_cfg),
                                                      ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    esp_zb_attribute_list_t *d9h = esp_zb_zcl_attr_list_create(CL_D9H);
    uint16_t hcho_init = 0xFFFF;
    esp_zb_custom_cluster_add_custom_attr(d9h, ATTR_D9H_HCHO, ESP_ZB_ZCL_ATTR_TYPE_U16,
                                          ESP_ZB_ZCL_ATTR_ACCESS_READ_ONLY | ESP_ZB_ZCL_ATTR_ACCESS_REPORTING, &hcho_init);
    esp_zb_cluster_list_add_custom_cluster(cl, d9h, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    return cl;
}

static esp_zb_cluster_list_t *analog_clusters(const analog_t *an)
{
    esp_zb_cluster_list_t *cl = esp_zb_zcl_cluster_list_create();
    esp_zb_basic_cluster_cfg_t basic_cfg = {.zcl_version = 3, .power_source = 0x03};
    esp_zb_cluster_list_add_basic_cluster(cl, esp_zb_basic_cluster_create(&basic_cfg), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_analog_input_cluster_cfg_t ai_cfg = {.out_of_service = false, .present_value = 0, .status_flags = 0};
    esp_zb_attribute_list_t *ai = esp_zb_analog_input_cluster_create(&ai_cfg);
    esp_zb_analog_input_cluster_add_attr(ai, ESP_ZB_ZCL_ATTR_ANALOG_INPUT_DESCRIPTION_ID, (void *)an->desc);
    uint16_t units = an->units;
    esp_zb_analog_input_cluster_add_attr(ai, ESP_ZB_ZCL_ATTR_ANALOG_INPUT_ENGINEERING_UNITS_ID, &units);
    esp_zb_cluster_list_add_analog_input_cluster(cl, ai, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    return cl;
}

static void zb_task(void *arg)
{
    esp_zb_cfg_t cfg = {
        .esp_zb_role = ESP_ZB_DEVICE_TYPE_ED,
        .install_code_policy = false,
        .nwk_cfg.zed_cfg = {.ed_timeout = ESP_ZB_ED_AGING_TIMEOUT_64MIN, .keep_alive = 3000},
    };
    // The coordinator binds 6 clusters on EP1 plus 11 Analog Input endpoints: more than the
    // default 16 binding entries (Z2M configure fails with TABLE_FULL).
    esp_zb_aps_src_binding_table_size_set(32);
    esp_zb_aps_dst_binding_table_size_set(32);
    esp_zb_init(&cfg);

    esp_zb_ep_list_t *eps = esp_zb_ep_list_create();
    esp_zb_endpoint_config_t ep = {
        .endpoint = EP_MAIN, .app_profile_id = ESP_ZB_AF_HA_PROFILE_ID,
        .app_device_id = ESP_ZB_HA_TEMPERATURE_SENSOR_DEVICE_ID, .app_device_version = 0};
    esp_zb_ep_list_add_ep(eps, main_clusters(), ep);
    for (size_t i = 0; i < N_ANALOG; i++) {
        esp_zb_endpoint_config_t aep = {
            .endpoint = ANALOG[i].ep, .app_profile_id = ESP_ZB_AF_HA_PROFILE_ID,
            .app_device_id = ESP_ZB_HA_SIMPLE_SENSOR_DEVICE_ID, .app_device_version = 0};
        esp_zb_ep_list_add_ep(eps, analog_clusters(&ANALOG[i]), aep);
    }
    esp_zb_device_register(eps);
    esp_zb_set_primary_network_channel_set(ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK);
    ESP_ERROR_CHECK(esp_zb_start(false));
    s_started = true;
    esp_zb_stack_main_loop();
}

void zigbee_start(void)
{
    if (!g_cfg.zb_enabled) return;
    esp_zb_platform_config_t pc = {
        .radio_config = {.radio_mode = ZB_RADIO_MODE_NATIVE},
        .host_config = {.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE},
    };
    ESP_ERROR_CHECK(esp_zb_platform_config(&pc));
    xTaskCreate(zb_task, "zigbee", 6144, NULL, 5, NULL);
}

static void set_attr(uint8_t ep, uint16_t cl, uint16_t attr, void *val)
{
    esp_zb_zcl_set_attribute_val(ep, cl, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE, attr, val, false);
}

static float frac_or_nan(const d9h_values_t *v, int f, float scale)
{
    return v->valid[f] ? v->v[f] * scale : NAN;
}

void zigbee_update(const d9h_values_t *v)
{
    if (!s_started) return;
    int16_t t = v->valid[D9H_TEMP] ? (int16_t)lroundf(v->v[D9H_TEMP] * 100) : (int16_t)0x8000;
    uint16_t h = v->valid[D9H_RH] ? (uint16_t)lroundf(v->v[D9H_RH] * 100) : 0xFFFF;
    uint8_t b = v->valid[D9H_BATTERY] ? (uint8_t)lroundf(fminf(fmaxf(v->v[D9H_BATTERY], 0), 100) * 2) : 0xFF;
    float co2 = frac_or_nan(v, D9H_CO2, 1e-6f);
    float pm25 = frac_or_nan(v, D9H_PM25, 1);
    uint16_t hcho = v->valid[D9H_HCHO] ? (uint16_t)lroundf(fminf(fmaxf(v->v[D9H_HCHO] * 1000, 0), 65534)) : 0xFFFF;

    if (!esp_zb_lock_acquire(pdMS_TO_TICKS(500))) return;
    set_attr(EP_MAIN, ESP_ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT, ESP_ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID, &t);
    set_attr(EP_MAIN, ESP_ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT, ESP_ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID, &h);
    set_attr(EP_MAIN, ESP_ZB_ZCL_CLUSTER_ID_POWER_CONFIG, ESP_ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID, &b);
    set_attr(EP_MAIN, ESP_ZB_ZCL_CLUSTER_ID_CARBON_DIOXIDE_MEASUREMENT, ESP_ZB_ZCL_ATTR_CARBON_DIOXIDE_MEASUREMENT_MEASURED_VALUE_ID, &co2);
    set_attr(EP_MAIN, ESP_ZB_ZCL_CLUSTER_ID_PM2_5_MEASUREMENT, ESP_ZB_ZCL_ATTR_PM2_5_MEASUREMENT_MEASURED_VALUE_ID, &pm25);
    set_attr(EP_MAIN, CL_D9H, ATTR_D9H_HCHO, &hcho);
    for (size_t i = 0; i < N_ANALOG; i++) {
        float x = v->valid[ANALOG[i].field] ? v->v[ANALOG[i].field] * ANALOG[i].scale : NAN;
        set_attr(ANALOG[i].ep, ESP_ZB_ZCL_CLUSTER_ID_ANALOG_INPUT, ESP_ZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID, &x);
    }
    esp_zb_lock_release();
    s_updates++;
}

void zigbee_leave(void)
{
    if (!s_started) return;
    if (esp_zb_lock_acquire(pdMS_TO_TICKS(1000))) {
        esp_zb_factory_reset();   // leaves, clears zb_storage and reboots
        esp_zb_lock_release();
    }
}

void zigbee_status(cJSON *o)
{
    cJSON_AddBoolToObject(o, "enabled", g_cfg.zb_enabled);
    cJSON_AddBoolToObject(o, "started", s_started);
    cJSON_AddBoolToObject(o, "joined", s_joined);
    cJSON_AddNumberToObject(o, "updates", s_updates);
    if (s_joined && esp_zb_lock_acquire(pdMS_TO_TICKS(200))) {
        char buf[24];
        esp_zb_ieee_addr_t ext;
        esp_zb_get_extended_pan_id(ext);
        snprintf(buf, sizeof buf, "%02x%02x%02x%02x%02x%02x%02x%02x", ext[7], ext[6], ext[5], ext[4], ext[3], ext[2],
                 ext[1], ext[0]);
        cJSON_AddStringToObject(o, "ext_pan_id", buf);
        snprintf(buf, sizeof buf, "0x%04x", esp_zb_get_pan_id());
        cJSON_AddStringToObject(o, "pan_id", buf);
        snprintf(buf, sizeof buf, "0x%04x", esp_zb_get_short_address());
        cJSON_AddStringToObject(o, "short_addr", buf);
        cJSON_AddNumberToObject(o, "channel", esp_zb_get_current_channel());
        esp_zb_lock_release();
    }
}
