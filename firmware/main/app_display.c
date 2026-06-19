#include "app_display.h"
#include "epaper_driver.h"
#include "board_power.h"
#include "app_wifi.h"

#include <stdio.h>
#include <string.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "AppDisplay"

static bool s_display_inited = false;
static char s_stock_code[16] = "";
static char s_stock_name[32] = "";
static int s_partial_count = 0;     /* ghosting prevention counter */
#define GHOSTING_CLEAN_INTERVAL 30  /* do a clean partial every 30 refreshes */

esp_err_t app_display_init(void) {
    /* Power on the EPD */
    board_power_epd_on();

    /* Allow power to stabilize */
    vTaskDelay(pdMS_TO_TICKS(20));

    /* Initialize EPD driver */
    epd_spi_config_t spi_cfg = {
        .cs       = EPD_CS_PIN,
        .dc       = EPD_DC_PIN,
        .rst      = EPD_RST_PIN,
        .busy     = EPD_BUSY_PIN,
        .mosi     = EPD_MOSI_PIN,
        .sclk     = EPD_SCLK_PIN,
        .spi_host = EPD_SPI_HOST,
    };

    esp_err_t ret = epd_init(&spi_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "EPD init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Clear and do full refresh — cold EPD needs full flash to show content */
    epd_clear_buffer();
    epd_refresh_full();

    s_display_inited = true;
    ESP_LOGI(TAG, "Display ready (%dx%d)", epd_get_width(), epd_get_height());
    return ESP_OK;
}

void app_display_clear(void) {
    if (!s_display_inited) return;
    epd_clear_buffer();
    epd_refresh_partial();
}

/* ---- Forward declarations ---- */
void app_display_draw_wifi_icon(bool connected);

void app_display_show_splash(const char *title, const char *subtitle) {
    if (!s_display_inited) return;

    epd_clear_buffer();

    /* Draw title centered (8x16 font, 25 chars wide = 200px) */
    int title_len = strlen(title);
    int title_x = (epd_get_width() - title_len * 8) / 2;
    if (title_x < 0) title_x = 0;
    epd_draw_utf8_string(title_x, 60, title, EPD_COLOR_BLACK);

    /* Draw subtitle */
    int sub_len = strlen(subtitle);
    int sub_x = (epd_get_width() - sub_len * 8) / 2;
    if (sub_x < 0) sub_x = 0;
    epd_draw_utf8_string(sub_x, 100, subtitle, EPD_COLOR_BLACK);

    /* Draw WiFi icon in top-right corner */
    app_display_draw_wifi_icon(app_wifi_sta_is_connected());

    epd_refresh_partial();
}

/* Public: update just the WiFi icon on the display (partial refresh of icon area) */
void app_display_update_wifi_icon(bool connected)
{
    if (!s_display_inited) return;
    app_display_draw_wifi_icon(connected);
    epd_refresh_partial();
}

/* ---- Draw WiFi signal strength icon (top-right corner) ---- */
/* Icon: 4 signal bars at x=168, y=2, total 18x15 px */
/* Each bar is 3px wide with 2px gap */
#define WIFI_ICON_X 168
#define WIFI_ICON_Y 2
#define WIFI_BAR_W 3
#define WIFI_BAR_GAP 2
void app_display_draw_wifi_icon(bool connected)
{
    if (!s_display_inited) return;

    /* Clear icon area first */
    epd_fill_rect(WIFI_ICON_X, WIFI_ICON_Y, WIFI_ICON_X + 18, WIFI_ICON_Y + 15, EPD_COLOR_WHITE);

    if (connected) {
        /* Connected: fill all 4 bars with black */
        epd_fill_rect(WIFI_ICON_X,                WIFI_ICON_Y + 12, WIFI_ICON_X + WIFI_BAR_W - 1,             WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(WIFI_ICON_X + WIFI_BAR_W + WIFI_BAR_GAP,  WIFI_ICON_Y + 9,  WIFI_ICON_X + WIFI_BAR_W + WIFI_BAR_GAP + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(WIFI_ICON_X + 2*(WIFI_BAR_W + WIFI_BAR_GAP), WIFI_ICON_Y + 6,  WIFI_ICON_X + 2*(WIFI_BAR_W + WIFI_BAR_GAP) + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(WIFI_ICON_X + 3*(WIFI_BAR_W + WIFI_BAR_GAP), WIFI_ICON_Y + 3,  WIFI_ICON_X + 3*(WIFI_BAR_W + WIFI_BAR_GAP) + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
    } else {
        /* Not connected: draw hollow outline for each bar */
        epd_draw_line(WIFI_ICON_X, WIFI_ICON_Y + 12, WIFI_ICON_X + WIFI_BAR_W - 1, WIFI_ICON_Y + 12, EPD_COLOR_BLACK);
        epd_draw_line(WIFI_ICON_X, WIFI_ICON_Y + 14, WIFI_ICON_X + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(WIFI_ICON_X, WIFI_ICON_Y + 12, WIFI_ICON_X, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(WIFI_ICON_X + WIFI_BAR_W - 1, WIFI_ICON_Y + 12, WIFI_ICON_X + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        int x = WIFI_ICON_X + WIFI_BAR_W + WIFI_BAR_GAP;
        epd_draw_line(x, WIFI_ICON_Y + 9, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 9, EPD_COLOR_BLACK);
        epd_draw_line(x, WIFI_ICON_Y + 14, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(x, WIFI_ICON_Y + 9, x, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(x + WIFI_BAR_W - 1, WIFI_ICON_Y + 9, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        x = WIFI_ICON_X + 2*(WIFI_BAR_W + WIFI_BAR_GAP);
        epd_draw_line(x, WIFI_ICON_Y + 6, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 6, EPD_COLOR_BLACK);
        epd_draw_line(x, WIFI_ICON_Y + 14, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(x, WIFI_ICON_Y + 6, x, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(x + WIFI_BAR_W - 1, WIFI_ICON_Y + 6, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        x = WIFI_ICON_X + 3*(WIFI_BAR_W + WIFI_BAR_GAP);
        epd_draw_line(x, WIFI_ICON_Y + 3, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 3, EPD_COLOR_BLACK);
        epd_draw_line(x, WIFI_ICON_Y + 14, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(x, WIFI_ICON_Y + 3, x, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
        epd_fill_rect(x + WIFI_BAR_W - 1, WIFI_ICON_Y + 3, x + WIFI_BAR_W - 1, WIFI_ICON_Y + 14, EPD_COLOR_BLACK);
    }
}

void app_display_stock_show_header(const char *stock_code, const char *stock_name) {
    if (!s_display_inited) return;

    strncpy(s_stock_code, stock_code, sizeof(s_stock_code) - 1);
    strncpy(s_stock_name, stock_name, sizeof(s_stock_name) - 1);

    /* Draw stock code at top in 12x24 font */
    epd_draw_string_12x24(0, 0, stock_code, EPD_COLOR_BLACK);

    /* Draw WiFi icon in top-right corner */
    app_display_draw_wifi_icon(app_wifi_sta_is_connected());

    /* Separator line at y=30 (boundary: status 0-30, price 31-110, chart 111-190) */
    epd_fill_rect(0, 30, epd_get_width() - 1, 30, EPD_COLOR_BLACK);
}

/* ---- Draw a small ▲ up-arrow (12x10 pixels) ---- */
static void draw_up_arrow(int x, int y) {
    /* Triangle pointing up: fill from top apex (x+5, y) to base (x:x+11, y+9) */
    epd_draw_pixel(x + 5, y, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 1, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 1, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 1, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 2, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 8, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 1, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 2, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 8, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 9, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 1, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 2, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 8, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 9, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 8, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 8, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 9, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 9, EPD_COLOR_BLACK);
}

/* ---- Draw a small ▼ down-arrow (12x10 pixels) ---- */
static void draw_down_arrow(int x, int y) {
    /* Inverted triangle: apex at bottom (x+5, y+9), base at top (x:x+11, y) */
    epd_draw_pixel(x + 0, y, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 1, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 1, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 2, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 3, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 0, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 1, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 9, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 10, y + 4, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 1, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 2, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 8, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 9, y + 5, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 2, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 8, y + 6, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 3, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 7, y + 7, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 4, y + 8, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 8, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 6, y + 8, EPD_COLOR_BLACK);
    epd_draw_pixel(x + 5, y + 9, EPD_COLOR_BLACK);
}

void app_display_stock_update_price(const char *price, const char *change,
                                     const char *change_pct, bool is_up) {
    if (!s_display_inited) return;

    /* Clear header + price area (leave chart area y>=111 untouched) */
    epd_fill_rect(0, 0, epd_get_width() - 1, 110, EPD_COLOR_WHITE);

    /* ---- Always redraw header (12x24 font) ---- */
    epd_draw_string_12x24(0, 0, s_stock_code, EPD_COLOR_BLACK);
    epd_fill_rect(0, 30, epd_get_width() - 1, 30, EPD_COLOR_BLACK);
    app_display_draw_wifi_icon(app_wifi_sta_is_connected());

    /* Price in big 16x32 font, centered.
       price like "1221.40" is 7 chars × 16px = 112px → centered at x = (200-112)/2 = 44 */
    int price_w = strlen(price) * 16;
    int price_x = (epd_get_width() - price_w) / 2;
    if (price_x < 0) price_x = 0;
    epd_draw_string_16x32(price_x, 36, price, EPD_COLOR_BLACK);

    /* Build one-line change string: "-18.60  -1.50%" */
    char line[64];
    snprintf(line, sizeof(line), "%s  %s", change, change_pct);
    /* Draw ▲/▼ arrow, then the combined line */
    int arrow_x = (epd_get_width() - 12 - strlen(line) * 8 - 4) / 2;
    if (arrow_x < 0) arrow_x = 8;
    if (is_up) {
        draw_up_arrow(arrow_x, 76);
    } else {
        draw_down_arrow(arrow_x, 76);
    }
    epd_draw_string_8x16(arrow_x + 16, 74, line, EPD_COLOR_BLACK);

    /* Ghosting prevention: occasionally re-draw header to clean ghosting */
    s_partial_count++;

    epd_refresh_partial();
}

/* ---- Chart area helpers (Y: 111-190) ---- */
void app_display_chart_clear(void)
{
    epd_fill_rect(0, 111, epd_get_width() - 1, 190, EPD_COLOR_WHITE);
}

void app_display_chart_refresh(void)
{
    epd_refresh_partial();
}

void app_display_radio_show(const char *station_name, const char *info) {
    /* Stream is up — show station name with a neutral status line. */
    app_display_radio_connecting(station_name,
                                 info && info[0] ? info : "Streaming...");
}

void app_display_radio_connecting(const char *station_name, const char *status) {
    if (!s_display_inited) return;

    epd_clear_buffer();

    /* ---- Title bar (y=0..30) ---- */
    epd_draw_string_8x16(4, 4, "Radio", EPD_COLOR_BLACK);
    app_display_draw_wifi_icon(app_wifi_sta_is_connected());
    epd_fill_rect(0, 30, epd_get_width() - 1, 30, EPD_COLOR_BLACK);

    /* ---- Station name centered (y=42) ---- */
    const char *name = (station_name && station_name[0]) ? station_name : "Radio";
    int name_len = strlen(name);
    int name_x = (epd_get_width() - name_len * 12) / 2;
    if (name_x < 0) name_x = 0;
    epd_draw_string_12x24(name_x, 42, name, EPD_COLOR_BLACK);

    /* ---- Status line (y=78) — replaces "Streaming..." ---- */
    epd_draw_utf8_string(4, 78, status ? status : "Streaming...", EPD_COLOR_BLACK);

    /* ---- Separator ---- */
    epd_draw_utf8_string(4, 100, "---", EPD_COLOR_BLACK);

    /* ---- Track title placeholder (y=110) ---- */
    epd_draw_utf8_string(4, 112, "Waiting for metadata...", EPD_COLOR_BLACK);

    /* ---- Volume bar outline (y=164) ---- */
    /* Volume fill is refreshed separately via app_display_radio_update_volume()
       to avoid a circular dependency on app_radio.h here. */
    epd_draw_string_8x16(4, 162, "Volume:", EPD_COLOR_BLACK);
    epd_fill_rect(76, 164, 76 + 120, 164 + 8, EPD_COLOR_WHITE);
    epd_draw_line(76, 164, 76 + 120, 164, EPD_COLOR_BLACK);            /* top */
    epd_draw_line(76, 164 + 8, 76 + 120, 164 + 8, EPD_COLOR_BLACK);    /* bottom */
    epd_draw_line(76, 164, 76, 164 + 8, EPD_COLOR_BLACK);              /* left */
    epd_draw_line(76 + 120, 164, 76 + 120, 164 + 8, EPD_COLOR_BLACK);  /* right */

    /* ---- Station nav indicator (y=190) ---- */
    epd_draw_string_8x16(4, 190, "< [1/6] >", EPD_COLOR_BLACK);

    epd_refresh_partial();
}

void app_display_radio_update_track(const char *track_title) {
    if (!s_display_inited) return;

    /* Clear the track area (y=106-140) and draw new title */
    epd_fill_rect(4, 106, epd_get_width() - 4, 140, EPD_COLOR_WHITE);
    epd_draw_utf8_string(4, 112, track_title, EPD_COLOR_BLACK);
    epd_refresh_partial();
}

void app_display_radio_update_volume(int volume) {
    if (!s_display_inited) return;

    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;

    /* Volume bar at y=164, 120px wide, 8px tall */
    int bar_x = 76;
    int bar_y = 164;
    int bar_w = 120;
    int bar_h = 8;

    /* Clear bar area */
    epd_fill_rect(bar_x, bar_y, bar_x + bar_w, bar_y + bar_h, EPD_COLOR_WHITE);

    /* Draw outline using lines */
    epd_draw_line(bar_x, bar_y, bar_x + bar_w, bar_y, EPD_COLOR_BLACK);          /* top */
    epd_draw_line(bar_x, bar_y + bar_h, bar_x + bar_w, bar_y + bar_h, EPD_COLOR_BLACK);  /* bottom */
    epd_draw_line(bar_x, bar_y, bar_x, bar_y + bar_h, EPD_COLOR_BLACK);          /* left */
    epd_draw_line(bar_x + bar_w, bar_y, bar_x + bar_w, bar_y + bar_h, EPD_COLOR_BLACK);  /* right */

    /* Filled portion */
    int fill_w = (volume * bar_w) / 100;
    if (fill_w > 0) {
        epd_fill_rect(bar_x + 1, bar_y + 1, bar_x + fill_w - 1, bar_y + bar_h - 1, EPD_COLOR_BLACK);
    }

    /* Show percentage text */
    char vol_text[8];
    snprintf(vol_text, sizeof(vol_text), "%d%%", volume);
    epd_fill_rect(bar_x + bar_w + 4, bar_y, bar_x + bar_w + 40, bar_y + bar_h, EPD_COLOR_WHITE);
    epd_draw_string_8x16(bar_x + bar_w + 4, bar_y - 4, vol_text, EPD_COLOR_BLACK);

    epd_refresh_partial();
}

void app_display_radio_update_nav(int current, int total) {
    if (!s_display_inited) return;

    char nav[32];
    snprintf(nav, sizeof(nav), "< [%d/%d] >", current + 1, total);
    epd_fill_rect(4, 188, epd_get_width() - 4, 196, EPD_COLOR_WHITE);
    epd_draw_string_8x16(4, 190, nav, EPD_COLOR_BLACK);
    epd_refresh_partial();
}

void app_display_show_status(const char *message) {
    if (!s_display_inited) return;

    epd_fill_rect(0, epd_get_height() - 20, epd_get_width() - 1, epd_get_height() - 1, EPD_COLOR_WHITE);
    epd_draw_utf8_string(4, epd_get_height() - 18, message, EPD_COLOR_BLACK);
    epd_refresh_partial();
}

void app_display_refresh(void) {
    if (!s_display_inited) return;
    epd_refresh_partial();
}

void app_display_refresh_full(void) {
    if (!s_display_inited) return;
    epd_clear_buffer();
    epd_refresh_full();
}

void app_display_refresh_partial(void) {
    if (!s_display_inited) return;
    epd_refresh_partial();
}

void app_display_sleep(void) {
    if (!s_display_inited) return;
    epd_sleep();
    board_power_epd_off();
    s_display_inited = false;
}
