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

static bool         s_stock_active = false;
static bool         s_stock_inited = false;
static char         s_stock_code[32] = "sh600519";  /* default */
static TaskHandle_t s_stock_task = NULL;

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
static void stock_poll_task(void *arg)
{
    ESP_LOGI(TAG, "Stock polling task started");

    char price[16], change[16], change_pct[16];
    bool is_up;

    while (1) {
        /* Wait for WiFi STA to be connected */
        if (!app_wifi_sta_is_connected()) {
            ESP_LOGD(TAG, "WiFi not connected, waiting...");
            vTaskDelay(pdMS_TO_TICKS(5000));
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

        /* Wait for next poll interval */
        vTaskDelay(pdMS_TO_TICKS(STOCK_POLL_INTERVAL_MS));
    }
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

    /* Delete polling task */
    if (s_stock_task) {
        vTaskDelete(s_stock_task);
        s_stock_task = NULL;
    }

    ESP_LOGI(TAG, "Stock mode stopped");
}

void app_stock_set_codes(const char *codes)
{
    /* Take the first code from comma-separated list */
    const char *comma = strchr(codes, ',');
    if (comma) {
        size_t len = comma - codes;
        if (len > sizeof(s_stock_code) - 1) len = sizeof(s_stock_code) - 1;
        strncpy(s_stock_code, codes, len);
        s_stock_code[len] = '\0';
    } else {
        strncpy(s_stock_code, codes, sizeof(s_stock_code) - 1);
        s_stock_code[sizeof(s_stock_code) - 1] = '\0';
    }
    ESP_LOGI(TAG, "Stock code set to '%s'", s_stock_code);
}

void app_stock_fetch_now(void)
{
    /* Signal the polling task by restarting it — handled by next poll cycle */
    ESP_LOGI(TAG, "Immediate fetch requested");
}
