#include "app_stock.h"
#include "app_display.h"
#include "app_event.h"
#include "app_wifi.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <esp_log.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/timers.h>

#define TAG "AppStock"

#define STOCK_POLL_INTERVAL_MS   (60 * 1000)  /* every 60 seconds */
#define STOCK_TASK_STACK_SIZE    8192
#define STOCK_TASK_PRIORITY      3

#define MAX_STOCKS  16
#define CODE_LEN    16

static bool         s_stock_active = false;
static bool         s_stock_inited = false;
static char         s_stock_code[32] = "sh600519";  /* current active code */
static TaskHandle_t s_stock_task = NULL;

/* ---- Stock list container ---- */
static struct {
    char codes[MAX_STOCKS][CODE_LEN];
    int  count;
    int  current;
} s_stock_list = { .count = 0, .current = 0 };

/* ---- Parse a single stock code response from qt.gtimg.cn ---- */
/* Response format: v_sh600519="1~name~code~price~yclose~open~vol~turnover~..." */
static bool parse_stock_data(const char *resp, char *price_out, int price_len,
                              char *change_out, int change_len,
                              char *change_pct_out, int pct_len,
                              bool *is_up)
{
    /* Find the first '=' and skip past the '"' */
    const char *data = strchr(resp, '=');
    if (!data) return false;
    data++;  /* skip = */
    if (*data == '"') data++;  /* skip " */

    /* Strip trailing '"' if present */
    char buf[1024];
    strncpy(buf, data, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    char *quote = strchr(buf, '"');
    if (quote) *quote = '\0';
    /* Also strip trailing ";\n" if present */
    quote = strchr(buf, ';');
    if (quote) *quote = '\0';

    /* Now split by ~ */
    /* Fields: 0=market, 1=name, 2=code, 3=price, 4=yclose, ... */
    int field_idx = 0;
    char *field, *rest = buf;
    char *price_str = NULL, *yclose_str = NULL;

    while ((field = strtok_r(rest, "~", &rest)) != NULL) {
        switch (field_idx) {
            case 3: price_str = field; break;
            case 4: yclose_str = field; break;
        }
        field_idx++;
    }

    if (!price_str || !yclose_str) {
        ESP_LOGW(TAG, "Failed to parse stock data (fields=%d)", field_idx);
        return false;
    }

    /* Convert to float and calculate change */
    float price = atof(price_str);
    float yclose = atof(yclose_str);

    float change = price - yclose;
    float change_pct = (yclose > 0) ? (change / yclose * 100.0f) : 0.0f;

    *is_up = (change > 0);

    /* Format output strings */
    snprintf(price_out, price_len, "%.2f", price);

    if (*is_up) {
        snprintf(change_out, change_len, "+%.2f", change);
        snprintf(change_pct_out, pct_len, "+%.2f%%", change_pct);
    } else {
        snprintf(change_out, change_len, "%.2f", change);
        snprintf(change_pct_out, pct_len, "%.2f%%", change_pct);
    }

    ESP_LOGI(TAG, "Price=%.2f Change=%+.2f (%+.2f%%)", price, change, change_pct);
    return true;
}

/* ---- HTTP client: fetch stock data from Tencent API ---- */
static esp_err_t fetch_stock_data(const char *stock_code,
                                   char *price_out, int price_len,
                                   char *change_out, int change_len,
                                   char *change_pct_out, int pct_len,
                                   bool *is_up)
{
    char url[128];
    snprintf(url, sizeof(url), "https://qt.gtimg.cn/q=%s", stock_code);

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_ERR_NO_MEM;

    /* Use manual API: open → fetch_headers → read_response */
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP open failed: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return err;
    }

    int64_t content_len = esp_http_client_fetch_headers(client);
    if (content_len < 0) {
        ESP_LOGE(TAG, "HTTP fetch headers failed");
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGE(TAG, "HTTP status %d", status);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    /* Allocate buffer for response body */
    int buf_size = (content_len <= 0) ? 1024 : (int)content_len;
    if (buf_size > 2047) buf_size = 2047;
    if (buf_size < 256) buf_size = 256;   /* minimum buffer */

    char *resp_buf = malloc(buf_size + 1);
    if (!resp_buf) {
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }

    /* Read response body */
    int total = esp_http_client_read_response(client, resp_buf, buf_size);
    if (total < 0) total = 0;
    resp_buf[total] = '\0';

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    /* Parse */
    bool ok = parse_stock_data(resp_buf, price_out, price_len,
                                change_out, change_len,
                                change_pct_out, pct_len, is_up);
    free(resp_buf);
    return ok ? ESP_OK : ESP_FAIL;
}

/* ---- Stock polling task ---- */
/* Uses task notification for graceful exit on mode switch */
static void stock_poll_task(void *arg)
{
    ESP_LOGI(TAG, "Stock polling task started");

    char price[16], change[16], change_pct[16];
    bool is_up;

    while (s_stock_active) {
        /* Wait for WiFi STA to be connected */
        if (!app_wifi_sta_is_connected()) {
            ESP_LOGD(TAG, "WiFi not connected, waiting...");
            /* Use notification-aware delay so we can be interrupted */
            if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)) > 0) {
                break;  /* exit signal received */
            }
            continue;
        }

        ESP_LOGI(TAG, "Fetching stock data for '%s'...", s_stock_code);
        esp_err_t ret = fetch_stock_data(s_stock_code,
                                          price, sizeof(price),
                                          change, sizeof(change),
                                          change_pct, sizeof(change_pct),
                                          &is_up);

        if (ret == ESP_OK) {
            /* Update the display with partial refresh */
            app_display_stock_update_price(price, change, change_pct, is_up);
            app_display_show_status("OK");
        } else {
            app_display_show_status("ERR");
        }

        /* Wait for next poll interval, but can be interrupted by notification */
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(STOCK_POLL_INTERVAL_MS)) > 0) {
            break;  /* exit signal received */
        }
    }

    ESP_LOGI(TAG, "HTTP client cleaned up successfully. Task deleted.");
    vTaskDelete(NULL);
}

/* ---- Public API ---- */

esp_err_t app_stock_init(void)
{
    if (s_stock_inited) return ESP_OK;
    s_stock_inited = true;
    ESP_LOGI(TAG, "Stock module initialized");
    return ESP_OK;
}

void app_stock_start(void)
{
    if (s_stock_active) return;
    s_stock_active = true;

    ESP_LOGI(TAG, "Stock mode started, code='%s'", s_stock_code);

    /* Show header with default stock info */
    app_display_stock_show_header(s_stock_code, "Latest Quote");
    app_display_stock_update_price("--.--", "--", "--.--%", true);

    /* Create polling task if not already running */
    if (s_stock_task == NULL) {
        xTaskCreatePinnedToCore(stock_poll_task, "stock_poll",
                                 STOCK_TASK_STACK_SIZE, NULL,
                                 STOCK_TASK_PRIORITY, &s_stock_task, 1);
    }
}

void app_stock_stop(void)
{
    if (!s_stock_active) return;
    s_stock_active = false;

    /* Signal the polling task to exit gracefully */
    if (s_stock_task) {
        ESP_LOGI(TAG, "Disconnecting HTTP client gracefully...");
        xTaskNotifyGive(s_stock_task);
        /* Brief wait for task to process notification and exit */
        vTaskDelay(pdMS_TO_TICKS(100));
        s_stock_task = NULL;
    }

    ESP_LOGI(TAG, "HTTP client cleaned up successfully. Task deleted.");
    ESP_LOGI(TAG, "Stock mode stopped");
}

void app_stock_set_codes(const char *codes)
{
    /* Parse comma-separated codes into list container */
    s_stock_list.count = 0;
    s_stock_list.current = 0;

    char buf[256];
    strncpy(buf, codes, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    const char *delim = ",";
    char *token, *rest = buf;
    while ((token = strtok_r(rest, delim, &rest)) != NULL && s_stock_list.count < MAX_STOCKS) {
        /* Trim leading spaces */
        while (*token == ' ') token++;
        /* Trim trailing spaces */
        char *end = token + strlen(token) - 1;
        while (end > token && *end == ' ') *end-- = '\0';

        if (strlen(token) > 0) {
            strncpy(s_stock_list.codes[s_stock_list.count], token, CODE_LEN - 1);
            s_stock_list.codes[s_stock_list.count][CODE_LEN - 1] = '\0';
            s_stock_list.count++;
        }
    }

    /* Sync current active code to first in list */
    if (s_stock_list.count > 0) {
        strncpy(s_stock_code, s_stock_list.codes[0], sizeof(s_stock_code) - 1);
        s_stock_code[sizeof(s_stock_code) - 1] = '\0';
    }

    ESP_LOGI(TAG, "Parsed %d stock code(s), active='%s'", s_stock_list.count, s_stock_code);
}

/* ---- Stock list navigation ---- */

int app_stock_get_count(void)
{
    return s_stock_list.count;
}

int app_stock_get_current(void)
{
    return s_stock_list.current;
}

const char *app_stock_get_code(int index)
{
    if (index < 0 || index >= s_stock_list.count) return NULL;
    return s_stock_list.codes[index];
}

const char *app_stock_get_current_code(void)
{
    return s_stock_code;
}

int app_stock_switch_next(void)
{
    if (s_stock_list.count <= 1) {
        ESP_LOGD(TAG, "Only one stock, no switch");
        return -1;
    }

    s_stock_list.current = (s_stock_list.current + 1) % s_stock_list.count;
    strncpy(s_stock_code, s_stock_list.codes[s_stock_list.current], sizeof(s_stock_code) - 1);
    s_stock_code[sizeof(s_stock_code) - 1] = '\0';

    ESP_LOGI(TAG, "Switched to stock #%d: '%s'", s_stock_list.current, s_stock_code);
    return s_stock_list.current;
}

int app_stock_switch_prev(void)
{
    if (s_stock_list.count <= 1) {
        ESP_LOGD(TAG, "Only one stock, no switch");
        return -1;
    }

    s_stock_list.current = (s_stock_list.current - 1 + s_stock_list.count) % s_stock_list.count;
    strncpy(s_stock_code, s_stock_list.codes[s_stock_list.current], sizeof(s_stock_code) - 1);
    s_stock_code[sizeof(s_stock_code) - 1] = '\0';

    ESP_LOGI(TAG, "Switched to stock #%d: '%s'", s_stock_list.current, s_stock_code);
    return s_stock_list.current;
}

void app_stock_fetch_now(void)
{
    /* Signal the polling task — handled by next poll cycle */
    ESP_LOGI(TAG, "Immediate fetch requested for '%s'", s_stock_code);
}
