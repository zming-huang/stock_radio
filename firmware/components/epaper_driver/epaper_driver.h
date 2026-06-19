#ifndef EPAPER_DRIVER_H
#define EPAPER_DRIVER_H

#include <stdint.h>
#include <stdbool.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Color definitions */
#define EPD_COLOR_WHITE     0xff
#define EPD_COLOR_BLACK     0x00

/* SPI configuration for EPD */
typedef struct {
    uint8_t cs;
    uint8_t dc;
    uint8_t rst;
    uint8_t busy;
    uint8_t mosi;
    uint8_t sclk;
    int     spi_host;
} epd_spi_config_t;

/**
 * @brief Initialize the EPD display
 * 
 * @param config SPI pin configuration
 * @return esp_err_t ESP_OK on success
 */
esp_err_t epd_init(const epd_spi_config_t *config);

/**
 * @brief Clear the framebuffer (fills with white)
 */
void epd_clear_buffer(void);

/**
 * @brief Draw a single pixel in the framebuffer
 * 
 * @param x 0-199
 * @param y 0-199
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 */
void epd_draw_pixel(int x, int y, uint8_t color);

/**
 * @brief Fill a rectangle in the framebuffer
 * 
 * @param x0 top-left x
 * @param y0 top-left y
 * @param x1 bottom-right x (inclusive)
 * @param y1 bottom-right y (inclusive)
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 */
void epd_fill_rect(int x0, int y0, int x1, int y1, uint8_t color);

/**
 * @brief Draw a single character (ASCII) using the built-in 8x16 font
 * 
 * @param x character left position
 * @param y character top position
 * @param ch ASCII character to draw
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int width of character in pixels (8 for ASCII)
 */
int epd_draw_char_8x16(int x, int y, char ch, uint8_t color);

/**
 * @brief Draw a string (ASCII) using the built-in 8x16 font
 * 
 * @param x starting x position
 * @param y starting y position
 * @param str null-terminated string
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int total width consumed in pixels
 */
int epd_draw_string_8x16(int x, int y, const char *str, uint8_t color);

/**
 * @brief Draw a single ASCII character at 2x scale (16x32 pixels)
 * 
 * Scales the built-in 8x16 font by 2x in both dimensions.
 * 
 * @param x character left position
 * @param y character top position
 * @param ch ASCII character to draw
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int width of character in pixels (16)
 */
int epd_draw_char_16x32(int x, int y, char ch, uint8_t color);

/**
 * @brief Draw a string (ASCII) at 2x scale (16x32 pixels per char)
 * 
 * @param x starting x position
 * @param y starting y position
 * @param str null-terminated string
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int total width consumed in pixels
 */
int epd_draw_string_16x32(int x, int y, const char *str, uint8_t color);

/**
 * @brief Draw a single ASCII character at 1.5x scale (12x24 pixels)
 * 
 * Scales the built-in 8x16 font by 1.5x using 2,1,2,1 pixel distribution.
 * 
 * @param x character left position
 * @param y character top position
 * @param ch ASCII character to draw
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int width of character in pixels (12)
 */
int epd_draw_char_12x24(int x, int y, char ch, uint8_t color);

/**
 * @brief Draw a string (ASCII) at 1.5x scale (12x24 pixels per char)
 * 
 * @param x starting x position
 * @param y starting y position
 * @param str null-terminated string
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int total width consumed in pixels
 */
int epd_draw_string_12x24(int x, int y, const char *str, uint8_t color);

/**
 * @brief Draw a single Chinese character (16x16) from a hardcoded lookup table
 * 
 * @param x character left position
 * @param y character top position
 * @param utf8_bytes UTF-8 bytes of the character (3 bytes)
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int width of character (16 on success, 0 if not found)
 */
int epd_draw_chinese_16x16(int x, int y, const char utf8_bytes[3], uint8_t color);

/**
 * @brief Draw a string that may contain both ASCII and UTF-8 Chinese characters
 * 
 * @param x starting x position
 * @param y starting y position
 * @param str null-terminated UTF-8 string
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 * @return int total width consumed in pixels
 */
int epd_draw_utf8_string(int x, int y, const char *str, uint8_t color);

/**
 * @brief Draw a line between two points using Bresenham's algorithm
 * 
 * @param x0 start x
 * @param y0 start y
 * @param x1 end x
 * @param y1 end y
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 */
void epd_draw_line(int x0, int y0, int x1, int y1, uint8_t color);

/**
 * @brief Draw a horizontal dashed line (6px period: 3 on, 3 off)
 * 
 * @param y y-coordinate of the line
 * @param color EPD_COLOR_WHITE or EPD_COLOR_BLACK
 */
void epd_draw_hline_dashed(int y, uint8_t color);

/**
 * @brief Perform a full refresh of the display (all pixels)
 * Takes approximately 2-3 seconds
 */
void epd_refresh_full(void);

/**
 * @brief Perform a partial refresh of the display
 * Takes approximately 0.5-1 second
 */
void epd_refresh_partial(void);

/**
 * @brief Enter deep sleep mode (EPD retains last image)
 */
void epd_sleep(void);

/**
 * @brief Get the width of the display
 */
int epd_get_width(void);

/**
 * @brief Get the height of the display
 */
int epd_get_height(void);

#ifdef __cplusplus
}
#endif

#endif /* EPAPER_DRIVER_H */
