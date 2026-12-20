#include "d9h_link.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "settings.h"

static const char *TAG = "d9h";

#define D9H_UART UART_NUM_1
#define REPLY_TIMEOUT_MS 300
#define MAX_LISTENERS 4

_Static_assert(CONFIG_D9H_UART_TX_GPIO != 16 && CONFIG_D9H_UART_TX_GPIO != 17,
               "GPIO16/17 are UART0 (ROM boot log); never wire them to the D9-H");
_Static_assert(CONFIG_D9H_UART_TX_GPIO != CONFIG_D9H_UART_RX_GPIO, "TX and RX must differ");

// The only two commands this firmware may send. Do not add TP0 (power off) or TP1 (reboot).
typedef enum { CMD_TPJ, CMD_TP2 } safe_cmd_t;
static const char *const SAFE_CMD[] = {"TPJ", "TP2"};

static SemaphoreHandle_t s_lock;
static d9h_snapshot_t s_snap;
static d9h_listener_t s_listeners[MAX_LISTENERS];
static int s_nlisteners;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// Send one whitelisted command and read one CRLF-terminated reply line.
static int ask(safe_cmd_t cmd, char *line, size_t cap)
{
    uart_flush_input(D9H_UART);
    uart_write_bytes(D9H_UART, SAFE_CMD[cmd], 3);
    size_t n = 0;
    int64_t deadline = esp_timer_get_time() + REPLY_TIMEOUT_MS * 1000LL;
    while (esp_timer_get_time() < deadline) {
        uint8_t c;
        if (uart_read_bytes(D9H_UART, &c, 1, pdMS_TO_TICKS(20)) != 1) continue;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (n + 1 < cap) line[n++] = (char)c;
    }
    line[n] = 0;
    return (int)n;
}

static void link_task(void *arg)
{
    char line[192], line2[32];
    // The D9-H powers us through PC13 at the same moment it boots; give its firmware time.
    vTaskDelay(pdMS_TO_TICKS(3000));
    for (;;) {
        TickType_t t0 = xTaskGetTickCount();
        d9h_values_t v;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        v = s_snap.values;
        xSemaphoreGive(s_lock);

        int n = ask(CMD_TPJ, line, sizeof line);   // wait for its reply first: one reply buffer
        bool ok = n > 0 && tp_parse_j(line, &v);
        line2[0] = 0;
        if (ok) {
            ask(CMD_TP2, line2, sizeof line2);
            if (!tp_parse_2(line2, &v)) v.valid[D9H_BATTERY] = false;
        }

        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (ok) {
            s_snap.values = v;
            s_snap.have_data = true;
            s_snap.ok++;
            s_snap.last_ok_ms = now_ms();
        } else {
            s_snap.fail++;
        }
        strlcpy(s_snap.raw, n > 0 ? line : "(no reply)", sizeof s_snap.raw);
        strlcpy(s_snap.raw2, line2, sizeof s_snap.raw2);
        xSemaphoreGive(s_lock);

        if (ok) {
            // Log the first good reply and every 1000th after it, so the link shows in the log.
            if (s_snap.ok % 1000 == 1) ESP_LOGI(TAG, "D9-H answers (%u ok): %s | %s", (unsigned)s_snap.ok, line, line2);
            for (int i = 0; i < s_nlisteners; i++) s_listeners[i](&v);
        } else if (s_snap.fail % 10 == 1) {
            ESP_LOGW(TAG, "bad/no TPJ reply (%u fails): '%s'", (unsigned)s_snap.fail, line);
        }
        vTaskDelayUntil(&t0, pdMS_TO_TICKS(g_cfg.poll_s * 1000));
    }
}

void d9h_link_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    uart_config_t uc = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(D9H_UART, 512, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(D9H_UART, &uc));
    ESP_ERROR_CHECK(uart_set_pin(D9H_UART, CONFIG_D9H_UART_TX_GPIO, CONFIG_D9H_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    gpio_set_pull_mode(CONFIG_D9H_UART_RX_GPIO, GPIO_PULLUP_ONLY);
    ESP_LOGI(TAG, "TP link on UART1 TX=GPIO%d RX=GPIO%d, poll every %u s", CONFIG_D9H_UART_TX_GPIO,
             CONFIG_D9H_UART_RX_GPIO, g_cfg.poll_s);
    xTaskCreate(link_task, "d9h_link", 4096, NULL, 5, NULL);
}

void d9h_link_get(d9h_snapshot_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_snap;
    xSemaphoreGive(s_lock);
}

uint32_t d9h_link_age_ms(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t age = s_snap.have_data ? now_ms() - s_snap.last_ok_ms : UINT32_MAX;
    xSemaphoreGive(s_lock);
    return age;
}

void d9h_link_add_listener(d9h_listener_t cb)
{
    if (s_nlisteners < MAX_LISTENERS) s_listeners[s_nlisteners++] = cb;
}
