// D9-H air monitor <-> ESP32-C6 radio bridge.
// Polls the D9-H stock firmware over its TP UART and publishes the values over
// Wi-Fi (web UI, MQTT + HA/Domoticz discovery, OTA), BLE (BTHome v2) and Zigbee.
#include "ble_bthome.h"
#include "d9h_link.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_pub.h"
#include "ntp.h"
#include "nvs_flash.h"
#include "ota.h"
#include "sdkconfig.h"
#include "settings.h"
#include "status.h"
#include "web.h"
#include "wifi_mgr.h"
#include "zigbee_ep.h"

static const char *TAG = "main";

static void board_init(void)
{
#if CONFIG_D9H_BOARD_XIAO
    // XIAO ESP32C6 RF switch: GPIO3 low powers it, GPIO14 selects the antenna.
    gpio_config_t io = {.pin_bit_mask = (1ULL << 3) | (1ULL << 14), .mode = GPIO_MODE_OUTPUT};
    gpio_config(&io);
    gpio_set_level(3, 0);
#if CONFIG_D9H_XIAO_EXT_ANTENNA
    gpio_set_level(14, 1);
#else
    gpio_set_level(14, 0);
#endif
#endif
}

// Hold the BOOT button for 10 s: erase all settings and Zigbee pairing.
static void button_task(void *arg)
{
    gpio_config_t io = {.pin_bit_mask = 1ULL << CONFIG_D9H_FACTORY_RESET_GPIO, .mode = GPIO_MODE_INPUT,
                        .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&io);
    int held = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        held = gpio_get_level(CONFIG_D9H_FACTORY_RESET_GPIO) == 0 ? held + 1 : 0;
        if (held == 30) ESP_LOGW(TAG, "keep holding the button for a factory reset...");
        if (held >= 100) settings_factory_reset();
    }
}

// BLE and Zigbee share the 2.4 GHz radio with Wi-Fi. During first setup the SoftAP gets
// the radio to itself; the other two start once the setup AP has turned off. Zigbee's
// channel scan also makes the Wi-Fi join time out, so it waits for an IP (60 s at most).
static void radios_task(void *arg)
{
    if (wifi_mgr_ap_active()) {
        ESP_LOGI(TAG, "setup AP on: BLE and Zigbee start after Wi-Fi setup");
        while (wifi_mgr_ap_active()) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ble_bthome_start();
    for (int i = 0; i < 60 && !wifi_mgr_sta_connected(); i++) vTaskDelay(pdMS_TO_TICKS(1000));
    zigbee_start();
    vTaskDelete(NULL);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    esp_log_level_set("NimBLE", ESP_LOG_WARN);   // it logs every advertising restart
    settings_load();
    board_init();
    status_init();

    d9h_link_add_listener(ble_bthome_update);
    d9h_link_add_listener(zigbee_update);
    d9h_link_start();

    wifi_mgr_start();
    ntp_start();
    web_start();
    mqtt_pub_start();
    xTaskCreate(radios_task, "radios", 4096, NULL, 4, NULL);
    ota_start_validator();
    xTaskCreate(button_task, "button", 2560, NULL, 2, NULL);
    ESP_LOGI(TAG, "%s up (BLE %s, Zigbee %s)", g_cfg.name, g_cfg.ble_enabled ? "on" : "off",
             g_cfg.zb_enabled ? "on" : "off");
}
