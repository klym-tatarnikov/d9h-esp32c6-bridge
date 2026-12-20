#include "dns_server.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "dns";
static bool s_started;

static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (sock < 0 || bind(sock, (struct sockaddr *)&a, sizeof a) < 0) {
        ESP_LOGE(TAG, "bind failed");
        if (sock >= 0) close(sock);
        s_started = false;
        vTaskDelete(NULL);
        return;
    }
    uint8_t buf[512];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        int n = recvfrom(sock, buf, sizeof buf - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 12) continue;
        // Only plain standard queries with one question.
        if ((buf[2] & 0x80) || ((buf[2] >> 3) & 0x0F) != 0 || buf[4] != 0 || buf[5] != 1) continue;
        // Walk the question name.
        int p = 12;
        while (p < n && buf[p] != 0) p += buf[p] + 1;
        p += 1 + 4;  // terminator + QTYPE + QCLASS
        if (p > n) continue;
        uint16_t qtype = (uint16_t)(buf[p - 4] << 8 | buf[p - 3]);
        buf[2] = 0x81;                // response, recursion desired copied
        buf[3] = 0x80;                // recursion available, no error
        buf[6] = 0; buf[7] = (qtype == 1) ? 1 : 0;  // answers only for A records
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        n = p;
        if (qtype == 1) {
            const uint8_t ans[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1};
            memcpy(buf + n, ans, sizeof ans);
            n += sizeof ans;
        }
        sendto(sock, buf, n, 0, (struct sockaddr *)&from, fl);
    }
}

void dns_server_start(void)
{
    if (s_started) return;
    s_started = true;
    xTaskCreate(dns_task, "dns", 3072, NULL, 2, NULL);
}
