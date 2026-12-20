#include "ota.h"

#include "d9h_link.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_mgr.h"

static const char *TAG = "ota";

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

esp_err_t ota_upload_handler(httpd_req_t *req)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no OTA partition");
    if (req->content_len < sizeof(esp_image_header_t) || req->content_len > part->size)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad image size");

    esp_ota_handle_t h;
    esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    ESP_LOGI(TAG, "receiving %u bytes into %s", (unsigned)req->content_len, part->label);

    static char buf[2048];
    size_t left = req->content_len;
    bool first = true;
    while (left > 0) {
        int n = httpd_req_recv(req, buf, left < sizeof buf ? left : sizeof buf);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            esp_ota_abort(h);
            return ESP_FAIL;
        }
        if (first && (unsigned char)buf[0] != ESP_IMAGE_HEADER_MAGIC) {
            esp_ota_abort(h);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "not an ESP app image");
        }
        first = false;
        if ((err = esp_ota_write(h, buf, n)) != ESP_OK) {
            esp_ota_abort(h);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
        }
        left -= n;
    }
    if ((err = esp_ota_end(h)) != ESP_OK)   // also validates the image (checksum, chip)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, esp_err_to_name(err));
    if ((err = esp_ota_set_boot_partition(part)) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    ESP_LOGI(TAG, "update written, rebooting");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"ok\":true,\"reboot\":true}");
    xTaskCreate(reboot_task, "reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static void validator(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        bool up = wifi_mgr_sta_connected() || wifi_mgr_ap_active();
        bool link = d9h_link_age_ms() != UINT32_MAX;
        if ((up && link) || esp_timer_get_time() > 60 * 1000000LL) break;
    }
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "new firmware marked valid");
    vTaskDelete(NULL);
}

void ota_start_validator(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "first boot of a new firmware: waiting to confirm it");
        xTaskCreate(validator, "ota_valid", 2560, NULL, 3, NULL);
    }
}
