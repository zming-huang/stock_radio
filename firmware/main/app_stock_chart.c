/*
 * app_stock_chart.c — Phase 2.5: Intraday Minute Chart on EPD
 *
 * Fetches minute-level price data from Tencent's stock API,
 * renders a line chart in the Y:111–190 area of the 200×200 EPD.
 *
 * Spec: gemini-code-1781757411722.md
 * Hardware: ESP32-S3-PICO-1N8R8 (8MB PSRAM)
 * Framework: ESP-IDF v5.5.4
 */

#include "app_stock_chart.h"
#include "app_display.h"
#include "app_wifi.h"
#include "epaper_driver.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <esp_log.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <cJSON.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/timers.h>

#define TAG "AppStockChart"
#define EPD_TAG "EPD"              /* Per spec §7 log format */

/* ---- cJSON PSRAM hooks (§3.2) ---- */
static void *cjson_malloc_psram(size_t size)
{
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
}
static void cjson_free_psram(void *ptr)
{
    heap_caps_free(ptr);
}

/* ---- Timing ---- */
#define CHART_POLL_INTERVAL_MS    (5 * 60 * 1000)   /* 5 minutes between auto-fetches */
#define CHART_RETRY_INTERVAL_MS   (10 * 1000)        /* 10s retry on failure */

/* ---- Chart geometry (per spec §1) ---- */
#define CHART_Y_TOP               111                /* Start of chart canvas */
#define CHART_Y_BOTTOM            190                /* End of chart canvas */
#define CHART_HEIGHT              (CHART_Y_BOTTOM - CHART_Y_TOP + 1)  /* 80px */
#define CHART_WIDTH               200                /* Full sensor width */

/* ---- Data limits ---- */
#define CHART_URL_MAX             128
#define MAX_PRICE_POINTS          240                /* Full trading day = 240 min */

/* ---- Ghosting prevention (§5.3) ---- */
#define GHOSTING_CLEAN_INTERVAL   10                 /* Full refresh every N chart updates */

/* ---- API response format ----
   {
     "code":0,
     "data":{
       "sh600519":{
         "data":{
           "data":["HHMM price volume turnover", ...],
           "date":"..."
         },
         "qt":{
           "sh600519":["1","name","code","cur","yclose",...]
         }
       }
     }
   }
   Yesterday close = qt.sh600519[4]
   Minute data = data.sh600519.data.data[]
*/

static char s_chart_code[32] = "sh600519";
static bool s_chart_active = false;
static TimerHandle_t s_chart_timer = NULL;
static TaskHandle_t s_chart_worker = NULL;

/* Ghosting prevention counter (§5.3) */
static int s_chart_refresh_count = 0;

/* ================================================================
 *  PSRAM-safe HTTP fetch (§3.1)
 * ================================================================ */
static char *http_fetch_psram(const char *url, size_t *out_len)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return NULL;

    if (esp_http_client_open(client, 0) != ESP_OK) {
        esp_http_client_cleanup(client);
        return NULL;
    }

    int64_t content_len = esp_http_client_fetch_headers(client);
    if (content_len < 0 || esp_http_client_get_status_code(client) != 200) {
        esp_http_client_cleanup(client);
        return NULL;
    }

    /* Allocate receive buffer in PSRAM (§3.1) */
    size_t buf_size = (content_len <= 0) ? 8192 : (size_t)content_len + 1;
    if (buf_size > 16384) buf_size = 16384;

    char *buf = (char *)heap_caps_malloc(buf_size, MALLOC_CAP_SPIRAM);
    if (!buf) {
        esp_http_client_cleanup(client);
        return NULL;
    }

    int total = esp_http_client_read_response(client, buf, (int)(buf_size - 1));
    if (total < 0) total = 0;
    buf[total] = '\0';

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    *out_len = (size_t)total;
    ESP_LOGI(TAG, "HTTP stream captured. Heap allocated in PSRAM: %u Bytes.", (unsigned)buf_size);
    return buf;
}

/* ================================================================
 *  JSONP stripper — Tencent API returns JSONP with callback wrapper
 *  e.g.  _cb_min_sh600519({"code":0,...});
 *  Strips everything before first '{' and after last '}'.
 *  Modifies buffer IN-PLACE. Returns pointer to clean JSON, or NULL.
 * ================================================================ */
static char *strip_jsonp(char *buf)
{
    if (!buf) return NULL;

    /* Skip leading whitespace */
    char *p = buf;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;

    /* Already pure JSON — no stripping needed */
    if (*p == '{' || *p == '[') {
        return p;
    }

    ESP_LOGW(TAG, "JSONP wrapper detected. Executing shell stripping...");

    /* Find first '{' as the JSON root start */
    char *json_start = strchr(p, '{');
    if (!json_start) {
        /* Try array start */
        json_start = strchr(p, '[');
    }
    if (!json_start) {
        ESP_LOGE(TAG, "No JSON object/array found in response");
        return NULL;
    }

    ESP_LOGI(TAG, "Extracted Payload Start at Clear '%c'.", *json_start);

    /* Reverse scan: find the LAST '}' — guaranteed to be the outermost
     * JSON root closing brace (JSONP format: callback({...}); ).
     * This avoids matching a nested inner '}' prematurely. */
    char *json_end = strrchr(json_start, '}');
    if (!json_end) {
        /* No } found — try array root */
        json_end = strrchr(json_start, ']');
        if (!json_end) {
            ESP_LOGE(TAG, "No closing brace/bracket found for JSON root");
            return NULL;
        }
    }

    ESP_LOGI(TAG, "Truncating Tail via Reverse-Scan... Terminated at absolute last '%c'.", *json_end);

    /* Trim trailing content after the last '}' */
    json_end[1] = '\0';

    /* ---- Brace balance validation with string-aware state machine ----
     * Simple brace counting fails when JSON contains literal { or } inside
     * string values (e.g. {"a":"}"}). We must track string nesting and
     * escape sequences to count only *structural* braces. */
    int open_braces = 0, close_braces = 0;
    int in_string = 0;
    int escaped = 0;
    for (char *c = json_start; c <= json_end; c++) {
        if (escaped) {
            escaped = 0;               /* consume the escape, ignore next char */
        } else if (*c == '\\') {
            escaped = 1;               /* start of escape sequence */
        } else if (*c == '"') {
            in_string = !in_string;    /* toggle string state */
        } else if (!in_string) {
            if (*c == '{') open_braces++;
            else if (*c == '}') close_braces++;
        }
    }
    if (open_braces != close_braces) {
        ESP_LOGE(TAG, "Brace mismatch: %d open vs %d close — rejecting",
                 open_braces, close_braces);
        return NULL;
    }

    ESP_LOGI(TAG, "cJSON: Checking balance... Braces match perfectly. Passing to parser.");
    return json_start;
}

/* ================================================================
 *  JSON parser (§2.1)
 * ================================================================ */
static int parse_chart_json(const char *json_str,
                            float *prices_out, int max_points,
                            float *yclose_out)
{
    cJSON *root = cJSON_Parse(json_str);
    if (!root) {
        ESP_LOGE(TAG, "JSON parse failed");
        return 0;
    }

    /* Navigate: data → stock_code */
    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!data) { cJSON_Delete(root); return 0; }

    cJSON *stock = cJSON_GetObjectItem(data, s_chart_code);
    if (!stock) { cJSON_Delete(root); return 0; }

    /* ---- Extract yesterday close from qt.stock_code[4] (§5.1) ---- */
    cJSON *qt = cJSON_GetObjectItem(stock, "qt");
    if (qt) {
        cJSON *qt_arr = cJSON_GetObjectItem(qt, s_chart_code);
        if (qt_arr && cJSON_IsArray(qt_arr)) {
            cJSON *yclose_item = cJSON_GetArrayItem(qt_arr, 4);
            if (yclose_item && cJSON_IsString(yclose_item)) {
                *yclose_out = atof(yclose_item->valuestring);
            }
        }
    }

    /* ---- Extract minute data array: stock.data.data[] ---- */
    cJSON *inner = cJSON_GetObjectItem(stock, "data");
    if (!inner) { cJSON_Delete(root); return 0; }

    cJSON *data_arr = cJSON_GetObjectItem(inner, "data");
    if (!data_arr || !cJSON_IsArray(data_arr)) {
        cJSON_Delete(root);
        return 0;
    }

    int count = cJSON_GetArraySize(data_arr);
    if (count > max_points) count = max_points;

    for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_GetArrayItem(data_arr, i);
        if (!item || !cJSON_IsString(item)) continue;

        /* Format: "HHMM price volume turnover" — extract 2nd token */
        const char *s = item->valuestring;
        while (*s && *s != ' ') s++;
        if (*s == ' ') s++;
        prices_out[i] = atof(s);
    }

    /* Free cJSON tree immediately (§3.3) */
    cJSON_Delete(root);

    return count;
}

/* ================================================================
 *  Chart renderer (§4, §5)
 * ================================================================ */
static void render_chart(const float *prices, int count, float yclose)
{
    /* ---- N<2 defense (§6.2): insufficient data, only draw baseline ---- */
    if (count < 2) {
        int cy = (CHART_Y_TOP + CHART_Y_BOTTOM) / 2;
        epd_draw_hline_dashed(cy, EPD_COLOR_BLACK);
        return;
    }

    /* ---- Find min/max (§4.1) ---- */
    float p_min = prices[0], p_max = prices[0];
    for (int i = 1; i < count; i++) {
        if (prices[i] < p_min) p_min = prices[i];
        if (prices[i] > p_max) p_max = prices[i];
    }

    float range = p_max - p_min;

    /* ---- Zero-volatility defense (§6.1) ---- */
    if (range < 0.001f) {
        /*停牌/未开盘: draw all points at center line Y=151 per spec */
        int cy = 151;
        epd_draw_hline_dashed(cy, EPD_COLOR_BLACK);
        epd_draw_line(0, cy, CHART_WIDTH - 1, cy, EPD_COLOR_BLACK);
        return;
    }

    const float inv_range = (float)CHART_HEIGHT / range;

    ESP_LOGI(TAG, "Scale metrics calculated -> Max: %.2f, Min: %.2f, Diff: %.2f",
             p_max, p_min, range);

    /* ---- Draw yesterday close baseline (dashed, §5.1) ---- */
    int base_y = CHART_Y_BOTTOM - (int)((yclose - p_min) * inv_range + 0.5f);
    if (base_y < CHART_Y_TOP)    base_y = CHART_Y_TOP;
    if (base_y > CHART_Y_BOTTOM) base_y = CHART_Y_BOTTOM;
    epd_draw_hline_dashed(base_y, EPD_COLOR_BLACK);

    /* ---- Draw price line using Bresenham (§5.2) ---- */
    for (int i = 0; i < count - 1; i++) {
        /* X mapping: 240 min → 200 px (§4.2) */
        int x0 = (int)((float)i * CHART_WIDTH / 240.0f + 0.5f);
        int y0 = CHART_Y_BOTTOM - (int)((prices[i]   - p_min) * inv_range + 0.5f);
        int x1 = (int)((float)(i + 1) * CHART_WIDTH / 240.0f + 0.5f);
        int y1 = CHART_Y_BOTTOM - (int)((prices[i+1] - p_min) * inv_range + 0.5f);

        /* Clamp to chart area */
        if (y0 < CHART_Y_TOP)    y0 = CHART_Y_TOP;
        if (y0 > CHART_Y_BOTTOM) y0 = CHART_Y_BOTTOM;
        if (y1 < CHART_Y_TOP)    y1 = CHART_Y_TOP;
        if (y1 > CHART_Y_BOTTOM) y1 = CHART_Y_BOTTOM;

        epd_draw_line(x0, y0, x1, y1, EPD_COLOR_BLACK);
    }
}

/* ================================================================
 *  Main fetch-and-render cycle
 * ================================================================ */
static void chart_update(void)
{
    if (!app_wifi_sta_is_connected()) {
        ESP_LOGD(TAG, "WiFi not connected, deferring chart fetch");
        return;
    }

    char url[CHART_URL_MAX];
    snprintf(url, sizeof(url),
             "https://web.ifzq.gtimg.cn/appstock/app/minute/query?code=%s",
             s_chart_code);

    ESP_LOGI(TAG, "Requesting minute chart from web.ifzq.gtimg.cn...");

    /* ---- HTTP fetch into PSRAM (§3.1) ---- */
    size_t resp_len = 0;
    char *resp = http_fetch_psram(url, &resp_len);
    if (!resp) {
        ESP_LOGE(TAG, "HTTP fetch failed");
        return;
    }

    /* ---- Strip JSONP wrapper if present (Phase 4 repair) ---- */
    char *json_clean = strip_jsonp(resp);
    if (!json_clean) {
        ESP_LOGE(TAG, "JSONP stripping failed — raw response is not valid JSON");
        heap_caps_free(resp);
        return;
    }
    /* strip_jsonp() now emits detailed extraction/balance logs internally */

    /* ---- Parse JSON (§3.2) ---- */
    float prices[MAX_PRICE_POINTS];
    float yclose = 0.0f;
    int count = parse_chart_json(json_clean, prices, MAX_PRICE_POINTS, &yclose);

    /* Free HTTP buffer immediately (§3.3) */
    heap_caps_free(resp);

    if (count < 2) {
        ESP_LOGW(TAG, "Insufficient data points: %d (skip chart)", count);
        return;
    }

    ESP_LOGI(TAG, "JSON parsed successfully. Sliced points: %d/240.", count);

    /* Log free PSRAM after cleanup (§3.3) */
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "Memory cleared. cJSON tree destroyed. Free PSRAM: ~%uKB.",
             (unsigned)(free_psram / 1024));

    /* ---- Render into chart area (§4, §5) ---- */
    app_display_chart_clear();
    render_chart(prices, count, yclose);

    /* ---- Refresh chart quadrant (§7 log format) ---- */
    ESP_LOGI(EPD_TAG, "Initiating partial refresh for lower canvas quadrant [Y:%d-%d]...",
             CHART_Y_TOP, CHART_Y_BOTTOM);
    app_display_chart_refresh();
    ESP_LOGI(EPD_TAG, "Chart quadrant partial refresh done.");

    /* ---- Ghosting prevention (§5.3): full clean every 10 updates ---- */
    s_chart_refresh_count++;
    if (s_chart_refresh_count >= GHOSTING_CLEAN_INTERVAL) {
        ESP_LOGI(TAG, "Ghosting clean: full refresh after %d partial updates",
                 s_chart_refresh_count);
        /* Full LUT waveform without clearing the framebuffer */
        epd_refresh_full();
        s_chart_refresh_count = 0;
    }
}

/* ================================================================
 *  Worker task (keeps HTTP/cJSON off timer stack)
 * ================================================================ */
#define WORKER_STACK_SIZE 8192
#define WORKER_PRIORITY   3

static void chart_worker_task(void *arg)
{
    /* Stack high-water-mark tracking */
    UBaseType_t chart_min_hwm = 0xFFFF;

    /* Initial delay to let WiFi connect */
    vTaskDelay(pdMS_TO_TICKS(10000));

    while (1) {
        /* Track stack depth — cJSON recursive parsing can spike usage */
        UBaseType_t _hwm = uxTaskGetStackHighWaterMark(NULL);
        if (_hwm < chart_min_hwm) {
            chart_min_hwm = _hwm;
            ESP_LOGW(TAG, "ChartWorker HWM=%u", (unsigned)_hwm);
        }

        chart_update();
        /* Sleep until next notification or timeout */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CHART_POLL_INTERVAL_MS));
    }
}

/* ---- Timer callback: lightweight, just wakes the worker ---- */
static void chart_timer_cb(TimerHandle_t xTimer)
{
    if (s_chart_worker) {
        xTaskNotifyGive(s_chart_worker);
    }
}

void app_stock_chart_fetch_now(void)
{
    if (s_chart_worker) {
        xTaskNotifyGive(s_chart_worker);
    }
}

/* ================================================================
 *  Public API
 * ================================================================ */

esp_err_t app_stock_chart_init(void)
{
    /* Route all cJSON allocations to PSRAM per spec §3.2 */
    cJSON_Hooks hooks = {
        .malloc_fn = cjson_malloc_psram,
        .free_fn = cjson_free_psram
    };
    cJSON_InitHooks(&hooks);

    s_chart_timer = xTimerCreate("chart_tmr",
                                  pdMS_TO_TICKS(CHART_POLL_INTERVAL_MS),
                                  pdTRUE,  /* auto-reload */
                                  NULL,
                                  chart_timer_cb);
    if (!s_chart_timer) {
        ESP_LOGE(TAG, "Failed to create chart timer");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Chart module initialized (interval=%dms)", CHART_POLL_INTERVAL_MS);
    return ESP_OK;
}

void app_stock_chart_start(void)
{
    if (s_chart_active) return;
    s_chart_active = true;
    s_chart_refresh_count = 0;

    BaseType_t ret = xTaskCreate(chart_worker_task, "chart_work",
                                  WORKER_STACK_SIZE, NULL,
                                  WORKER_PRIORITY, &s_chart_worker);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create chart worker task");
        s_chart_active = false;
        return;
    }

    if (s_chart_timer) {
        xTimerStart(s_chart_timer, 0);
    }
    ESP_LOGI(TAG, "Chart polling started");
}

void app_stock_chart_stop(void)
{
    if (!s_chart_active) return;
    s_chart_active = false;

    if (s_chart_timer) {
        xTimerStop(s_chart_timer, 0);
    }

    if (s_chart_worker) {
        vTaskDelete(s_chart_worker);
        s_chart_worker = NULL;
    }
    ESP_LOGI(TAG, "Chart polling stopped");
}

void app_stock_chart_set_code(const char *code)
{
    strncpy(s_chart_code, code, sizeof(s_chart_code) - 1);
    s_chart_code[sizeof(s_chart_code) - 1] = '\0';

    /* Reset ghosting counter on stock switch (§5.3) */
    s_chart_refresh_count = 0;

    /* Per spec §5.3: full refresh to wipe previous stock's ghosting */
    ESP_LOGI(EPD_TAG, "Stock switch: full refresh to eliminate particle residue");
    epd_refresh_full();

    ESP_LOGI(TAG, "Chart stock code set to '%s'", s_chart_code);
}
