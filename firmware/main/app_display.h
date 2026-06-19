#ifndef APP_DISPLAY_H
#define APP_DISPLAY_H

#include <stdint.h>
#include <esp_err.h>
#include "user_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize display subsystem
 * 
 * Powers up the EPD and shows a splash screen.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_display_init(void);

/**
 * @brief Clear the display to white
 */
void app_display_clear(void);

/**
 * @brief Show a splash/title screen
 * 
 * @param title Title text (UTF-8)
 * @param subtitle Subtitle text (UTF-8)
 */
void app_display_show_splash(const char *title, const char *subtitle);

/**
 * @brief Enter stock display mode — show stock header
 * 
 * @param stock_code Stock code (e.g., "sh688018")
 * @param stock_name Stock name (UTF-8)
 */
void app_display_stock_show_header(const char *stock_code, const char *stock_name);

/**
 * @brief Update stock price display
 * 
 * @param price Current price string
 * @param change Change amount string (e.g., "+1.23")
 * @param change_pct Change percentage string (e.g., "+2.34%")
 * @param is_up true if price went up
 */
void app_display_stock_update_price(const char *price, const char *change,
                                     const char *change_pct, bool is_up);

/**
 * @brief Show radio mode screen
 *
 * @param station_name Radio station name
 * @param frequency_or_info Additional info
 */
void app_display_radio_show(const char *station_name, const char *frequency_or_info);

/**
 * @brief Show the radio console immediately with station name + status line
 *
 * Drawn on entering Radio mode before the HTTP stream is up, so the user
 * sees the mode switch instantly instead of the stale stock screen.
 * `station_name` is the playlist entry (known immediately); `status`
 * replaces the "Streaming..." line (e.g. "Connecting WiFi...", "Buffering...").
 *
 * @param station_name Playlist station name (UTF-8), centered
 * @param status Short status line (UTF-8)
 */
void app_display_radio_connecting(const char *station_name, const char *status);

/**
 * @brief Update radio track/stream title (partial refresh)
 * 
 * @param track_title Currently playing track / StreamTitle
 */
void app_display_radio_update_track(const char *track_title);

/**
 * @brief Update the radio volume bar (partial refresh)
 * 
 * @param volume Current volume 0-100
 */
void app_display_radio_update_volume(int volume);

/**
 * @brief Update the radio station navigation indicator (partial refresh)
 * 
 * @param current Current station index (0-based)
 * @param total Total number of stations
 */
void app_display_radio_update_nav(int current, int total);

/**
 * @brief Show an update message (e.g., "Updating...")
 * 
 * @param message Short status message
 */
void app_display_show_status(const char *message);

/**
 * @brief Update the WiFi signal icon in the top-right corner
 * 
 * @param connected true = show filled bars, false = show outlines
 */
void app_display_update_wifi_icon(bool connected);

/**
 * @brief Clear the chart area (Y:111-190) in framebuffer
 */
void app_display_chart_clear(void);

/**
 * @brief Partial refresh the chart area (Y:111-190)
 */
void app_display_chart_refresh(void);

/**
 * @brief Perform a full display refresh
 */
void app_display_refresh(void);

/**
 * @brief Perform a full EPD refresh (clears ghosting entirely)
 */
void app_display_refresh_full(void);

/**
 * @brief Perform a partial display refresh (faster)
 */
void app_display_refresh_partial(void);

/**
 * @brief Go to sleep (EPD deep sleep)
 */
void app_display_sleep(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_DISPLAY_H */
