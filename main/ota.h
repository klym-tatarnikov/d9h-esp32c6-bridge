#pragma once
#include "esp_http_server.h"

// POST /api/ota with the raw app .bin as body. Reboots into it on success.
esp_err_t ota_upload_handler(httpd_req_t *req);
// If this app is a fresh OTA (pending verify), mark it valid once Wi-Fi/web are up and
// the D9-H link answered, or after 60 s of uptime. A crash before that rolls back.
void ota_start_validator(void);
