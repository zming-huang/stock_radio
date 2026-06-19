#include "epaper_driver.h"

#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <esp_log.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/spi_master.h>
#include <driver/gpio.h>

/* Display dimensions for Waveshare 1.54" 200×200 */
#define EPD_WIDTH           200
#define EPD_HEIGHT          200

#define TAG "EPD"

/* ---------------------------------------------------------------------------
 * Internal state
 * --------------------------------------------------------------------------- */
static spi_device_handle_t  epd_spi = NULL;
static int                  epd_cs, epd_dc, epd_rst, epd_busy;
static uint8_t              frame_buffer[5000];  /* 200×200 / 8 = 5000 bytes */
static bool                 initialized = false;

/* Pin helper macros */
#define CS_H()  gpio_set_level(epd_cs, 1)
#define CS_L()  gpio_set_level(epd_cs, 0)
#define DC_H()  gpio_set_level(epd_dc, 1)
#define DC_L()  gpio_set_level(epd_dc, 0)
#define RST_H() gpio_set_level(epd_rst, 1)
#define RST_L() gpio_set_level(epd_rst, 0)

/* ---------------------------------------------------------------------------
 * Waveform LUTs (from XiaoZhi / Waveshare)
 * --------------------------------------------------------------------------- */
static const uint8_t WF_FULL_1IN54[159] = {
    0x80, 0x48, 0x40, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x40, 0x48, 0x80, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x80, 0x48, 0x40, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x40, 0x48, 0x80, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0xA,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x8,  0x1,  0x0,  0x8, 0x1, 0x0, 0x2,
    0xA,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x0,  0x0,  0x0,  0x0, 0x0, 0x0, 0x0,
    0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x0, 0x0, 0x0,
    0x22, 0x17, 0x41, 0x0, 0x32, 0x20
};

static const uint8_t WF_PARTIAL_1IN54[159] = {
    0x0, 0x40, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x80, 0x80, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x40, 0x40, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x80, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0xF, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x1, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x0, 0x0, 0x0,
    0x02, 0x17, 0x41, 0xB0, 0x32, 0x28
};

/* ---------------------------------------------------------------------------
 * Low-level SPI helpers
 * --------------------------------------------------------------------------- */
static inline void read_busy(void) {
    while (gpio_get_level(epd_busy) == 1) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void spi_send_byte(uint8_t data) {
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = 8;
    t.tx_buffer = &data;
    esp_err_t ret = spi_device_polling_transmit(epd_spi, &t);
    assert(ret == ESP_OK);
}

static void epd_send_cmd(uint8_t cmd) {
    DC_L();
    CS_L();
    spi_send_byte(cmd);
    CS_H();
}

static void epd_send_data(uint8_t data) {
    DC_H();
    CS_L();
    spi_send_byte(data);
    CS_H();
}

static void write_bytes(const uint8_t *buffer, int len) {
    DC_H();
    CS_L();
    esp_err_t ret;
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = 8 * len;
    t.tx_buffer = buffer;
    ret = spi_device_polling_transmit(epd_spi, &t);
    assert(ret == ESP_OK);
    CS_H();
}

static void epd_set_windows(uint16_t xs, uint16_t ys, uint16_t xe, uint16_t ye) {
    epd_send_cmd(0x44);  /* SET_RAM_X_ADDRESS_START_END_POSITION */
    epd_send_data((xs >> 3) & 0xFF);
    epd_send_data((xe >> 3) & 0xFF);

    epd_send_cmd(0x45);  /* SET_RAM_Y_ADDRESS_START_END_POSITION */
    epd_send_data(ys & 0xFF);
    epd_send_data((ys >> 8) & 0xFF);
    epd_send_data(ye & 0xFF);
    epd_send_data((ye >> 8) & 0xFF);
}

static void epd_set_cursor(uint16_t x, uint16_t y) {
    epd_send_cmd(0x4E);  /* SET_RAM_X_ADDRESS_COUNTER */
    epd_send_data(x & 0xFF);
    epd_send_cmd(0x4F);  /* SET_RAM_Y_ADDRESS_COUNTER */
    epd_send_data(y & 0xFF);
    epd_send_data((y >> 8) & 0xFF);
}

static void epd_set_lut(const uint8_t *lut) {
    epd_send_cmd(0x32);
    write_bytes(lut, 153);
    read_busy();

    epd_send_cmd(0x3f);
    epd_send_data(lut[153]);

    epd_send_cmd(0x03);
    epd_send_data(lut[154]);

    epd_send_cmd(0x04);
    epd_send_data(lut[155]);
    epd_send_data(lut[156]);
    epd_send_data(lut[157]);

    epd_send_cmd(0x2c);
    epd_send_data(lut[158]);
}

static void epd_turn_on_display(void) {
    epd_send_cmd(0x22);
    epd_send_data(0xc7);
    epd_send_cmd(0x20);
    read_busy();
}

static void epd_turn_on_display_part(void) {
    epd_send_cmd(0x22);
    epd_send_data(0xcf);
    epd_send_cmd(0x20);
    read_busy();
}

/* ---------------------------------------------------------------------------
 * Public API
 * --------------------------------------------------------------------------- */
esp_err_t epd_init(const epd_spi_config_t *cfg) {
    assert(cfg);

    epd_cs   = cfg->cs;
    epd_dc   = cfg->dc;
    epd_rst  = cfg->rst;
    epd_busy = cfg->busy;

    ESP_LOGI(TAG, "Initializing EPD: CS=%d, DC=%d, RST=%d, BUSY=%d, MOSI=%d, SCLK=%d, SPI_HOST=%d",
             cfg->cs, cfg->dc, cfg->rst, cfg->busy, cfg->mosi, cfg->sclk, cfg->spi_host);

    /* ---- Configure GPIOs ---- */
    const uint64_t output_mask = (1ULL << cfg->cs) | (1ULL << cfg->dc) | (1ULL << cfg->rst);
    gpio_config_t gpio_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = output_mask,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));

    gpio_conf.mode = GPIO_MODE_INPUT;
    gpio_conf.pin_bit_mask = (1ULL << cfg->busy);
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));

    /* ---- Initialize SPI ---- */
    spi_bus_config_t buscfg = {
        .mosi_io_num = cfg->mosi,
        .miso_io_num = -1,
        .sclk_io_num = cfg->sclk,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = EPD_WIDTH * EPD_HEIGHT,
    };

    spi_device_interface_config_t devcfg = {
        .spics_io_num = -1,
        .clock_speed_hz = 40 * 1000 * 1000,  /* 40 MHz */
        .mode = 0,
        .queue_size = 7,
    };

    esp_err_t ret = spi_bus_initialize((spi_host_device_t)cfg->spi_host, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = spi_bus_add_device((spi_host_device_t)cfg->spi_host, &devcfg, &epd_spi);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI device add failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* ---- Hardware reset ---- */
    RST_H();
    vTaskDelay(pdMS_TO_TICKS(50));
    RST_L();
    vTaskDelay(pdMS_TO_TICKS(20));
    RST_H();
    vTaskDelay(pdMS_TO_TICKS(50));

    /* ---- EPD controller init sequence ---- */
    read_busy();
    epd_send_cmd(0x12);  /* SWRESET */
    read_busy();

    epd_send_cmd(0x01);  /* Driver output control */
    epd_send_data(0xC7);
    epd_send_data(0x00);
    epd_send_data(0x01);

    epd_send_cmd(0x11);  /* Data entry mode */
    epd_send_data(0x01);

    epd_set_windows(0, EPD_WIDTH - 1, EPD_HEIGHT - 1, 0);

    epd_send_cmd(0x3C);  /* BorderWavefrom */
    epd_send_data(0x01);

    epd_send_cmd(0x18);
    epd_send_data(0x80);

    epd_send_cmd(0x22);  /* Load Temperature and waveform setting */
    epd_send_data(0xB1);
    epd_send_cmd(0x20);

    epd_set_cursor(0, EPD_HEIGHT - 1);
    read_busy();

    epd_set_lut(WF_FULL_1IN54);

    /* Clear framebuffer to white */
    memset(frame_buffer, 0xFF, sizeof(frame_buffer));

    initialized = true;
    ESP_LOGI(TAG, "EPD initialized successfully (%dx%d)", EPD_WIDTH, EPD_HEIGHT);
    return ESP_OK;
}

void epd_clear_buffer(void) {
    memset(frame_buffer, 0xFF, sizeof(frame_buffer));
}

void epd_draw_pixel(int x, int y, uint8_t color) {
    if (!initialized) return;
    if (x < 0 || x >= EPD_WIDTH || y < 0 || y >= EPD_HEIGHT) return;

    uint16_t index = y * 25 + (x >> 3);
    uint8_t  bit   = 7 - (x & 0x07);
    if (color == EPD_COLOR_WHITE) {
        frame_buffer[index] |= (0x01 << bit);
    } else {
        frame_buffer[index] &= ~(0x01 << bit);
    }
}

void epd_fill_rect(int x0, int y0, int x1, int y1, uint8_t color) {
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            epd_draw_pixel(x, y, color);
        }
    }
}

/* ---------------------------------------------------------------------------
 * Font rendering
 * --------------------------------------------------------------------------- */

/* Minimal 8x16 ASCII font (space through ~) */
#include "font_8x16.h"

int epd_draw_char_8x16(int x, int y, char ch, uint8_t color) {
    if (!initialized) return 0;
    if (x < 0 || x > EPD_WIDTH - 8 || y < 0 || y > EPD_HEIGHT - 16) return 0;

    const uint8_t *glyph = font_8x16_get(ch);
    if (!glyph) return 0;

    for (int row = 0; row < 16; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col)) {
                epd_draw_pixel(x + col, y + row, color);
            }
        }
    }
    return 8;
}

int epd_draw_string_8x16(int x, int y, const char *str, uint8_t color) {
    int ox = x;
    while (*str) {
        if (*str == '\n') {
            x = ox;
            y += 18;  /* 16 + 2 spacing */
            str++;
            continue;
        }
        x += epd_draw_char_8x16(x, y, *str, color);
        str++;
    }
    return x - ox;
}

/* ---- 2x scaled font (16x32) from 8x16 glyph data ---- */
int epd_draw_char_16x32(int x, int y, char ch, uint8_t color) {
    if (!initialized) return 0;
    if (x < 0 || x > EPD_WIDTH - 16 || y < 0 || y > EPD_HEIGHT - 32) return 0;

    const uint8_t *glyph = font_8x16_get(ch);
    if (!glyph) return 0;

    /* Scale each pixel of the 8x16 glyph to 2x2 block */
    for (int row = 0; row < 16; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col)) {
                /* Draw 2x2 block */
                epd_draw_pixel(x + col * 2,     y + row * 2,     color);
                epd_draw_pixel(x + col * 2 + 1, y + row * 2,     color);
                epd_draw_pixel(x + col * 2,     y + row * 2 + 1, color);
                epd_draw_pixel(x + col * 2 + 1, y + row * 2 + 1, color);
            }
        }
    }
    return 16;
}

int epd_draw_string_16x32(int x, int y, const char *str, uint8_t color) {
    int ox = x;
    while (*str) {
        if (*str == '\n') {
            x = ox;
            y += 34;  /* 32 + 2 spacing */
            str++;
            continue;
        }
        x += epd_draw_char_16x32(x, y, *str, color);
        str++;
    }
    return x - ox;
}

/* ---- 1.5x scaled font (12x24) from 8x16 glyph data ---- */
/* Distribution: 8 src cols → 12 dst cols = [2,1,2,1,2,1,2,1]
                 16 src rows → 24 dst rows = [2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1] */
static const uint8_t col_map_12[12] = {0,0, 1, 2,2, 3, 4,4, 5, 6,6, 7};
static const uint8_t row_map_24[24] = {0,0, 1, 2,2, 3, 4,4, 5, 6,6, 7, 8,8, 9, 10,10, 11, 12,12, 13, 14,14, 15};

int epd_draw_char_12x24(int x, int y, char ch, uint8_t color) {
    if (!initialized) return 0;
    if (x < 0 || x > EPD_WIDTH - 12 || y < 0 || y > EPD_HEIGHT - 24) return 0;

    const uint8_t *glyph = font_8x16_get(ch);
    if (!glyph) return 0;

    for (int r = 0; r < 24; r++) {
        int src_row = row_map_24[r];
        uint8_t bits = glyph[src_row];
        for (int c = 0; c < 12; c++) {
            int src_col = col_map_12[c];
            if (bits & (0x80 >> src_col)) {
                epd_draw_pixel(x + c, y + r, color);
            }
        }
    }
    return 12;
}

int epd_draw_string_12x24(int x, int y, const char *str, uint8_t color) {
    int ox = x;
    while (*str) {
        if (*str == '\n') {
            x = ox;
            y += 26;  /* 24 + 2 spacing */
            str++;
            continue;
        }
        x += epd_draw_char_12x24(x, y, *str, color);
        str++;
    }
    return x - ox;
}

/* Hardcoded Chinese 16x16 characters */
#include "chinese_16x16.h"

int epd_draw_chinese_16x16(int x, int y, const char utf8_bytes[3], uint8_t color) {
    if (!initialized) return 0;
    if (x < 0 || x > EPD_WIDTH - 16 || y < 0 || y > EPD_HEIGHT - 16) return 0;

    const uint8_t *glyph = chinese_16x16_get(utf8_bytes);
    if (!glyph) return 0;

    for (int row = 0; row < 16; row++) {
        uint16_t line = (glyph[row * 2] << 8) | glyph[row * 2 + 1];
        for (int col = 0; col < 16; col++) {
            if (line & (0x8000 >> col)) {
                epd_draw_pixel(x + col, y + row, color);
            }
        }
    }
    return 16;
}

int epd_draw_utf8_string(int x, int y, const char *str, uint8_t color) {
    int ox = x;
    while (*str) {
        uint8_t c = (uint8_t)*str;
        if (c < 0x80) {
            /* ASCII */
            x += epd_draw_char_8x16(x, y, c, color);
            str++;
        } else if ((c & 0xE0) == 0xC0) {
            /* 2-byte UTF-8 — skip (not implemented) */
            str += 2;
            x += 16;
        } else if ((c & 0xF0) == 0xE0) {
            /* 3-byte UTF-8 (Chinese) */
            if (str[1] && str[2]) {
                x += epd_draw_chinese_16x16(x, y, str, color);
            }
            str += 3;
        } else {
            str++;
        }
    }
    return x - ox;
}

/* ---------------------------------------------------------------------------
 * Line drawing (Bresenham)
 * --------------------------------------------------------------------------- */
void epd_draw_line(int x0, int y0, int x1, int y1, uint8_t color) {
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int dy = (y1 > y0) ? (y1 - y0) : (y0 - y1);
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx - dy;

    while (1) {
        epd_draw_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

/* Draw a horizontal dashed line (3px on, 3px off) */
void epd_draw_hline_dashed(int y, uint8_t color) {
    int on = 1;
    for (int x = 0; x < EPD_WIDTH; x++) {
        if (on) {
            epd_draw_pixel(x, y, color);
        }
        /* toggle every 3 pixels */
        if ((x % 6) == 5) on = !on;
    }
}

/* ---------------------------------------------------------------------------
 * Display refresh
 * --------------------------------------------------------------------------- */
void epd_refresh_full(void) {
    if (!initialized) return;

    epd_send_cmd(0x24);
    write_bytes(frame_buffer, sizeof(frame_buffer));
    epd_turn_on_display();

    ESP_LOGI(TAG, "Full refresh done");
}

void epd_refresh_partial(void) {
    if (!initialized) return;

    /* Switch to partial waveform LUT for non-flashing update */
    epd_set_lut(WF_PARTIAL_1IN54);
    epd_send_cmd(0x24);
    write_bytes(frame_buffer, sizeof(frame_buffer));
    epd_turn_on_display_part();
    /* Restore full LUT for next full refresh */
    epd_set_lut(WF_FULL_1IN54);

    ESP_LOGI(TAG, "Partial refresh done");
}

void epd_sleep(void) {
    if (!initialized) return;

    epd_send_cmd(0x10);  /* Deep sleep */
    epd_send_data(0x01);

    initialized = false;
    ESP_LOGI(TAG, "EPD sleep");
}

int epd_get_width(void)  { return EPD_WIDTH; }
int epd_get_height(void) { return EPD_HEIGHT; }
