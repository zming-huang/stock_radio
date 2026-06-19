#ifndef APP_RADIO_H
#define APP_RADIO_H

#include <esp_err.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize radio module
 *
 * Initialises I2S audio output and ES8311 codec.
 * Called once at boot from main().
 *
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_radio_init(void);

/**
 * @brief Start radio streaming (uses default / last station URL)
 *
 * Creates HTTP reader task (Core 0) and MP3 decoder+I2S task (Core 1),
 * connected via a PSRAM ring buffer.
 */
void app_radio_start(void);

/**
 * @brief Stop radio streaming
 *
 * Signals all tasks to stop, waits for them to exit, and cleans up.
 */
void app_radio_stop(void);

/**
 * @brief Switch to a different station URL while playing
 *
 * Stops current stream, resets decoder, and starts new URI.
 *
 * @param uri  The new station URL (e.g. "http://example.com/stream")
 * @return esp_err_t ESP_OK or ESP_ERR_INVALID_ARG
 */
esp_err_t app_radio_switch(const char *uri);

/**
 * @brief Set output volume
 *
 * @param volume  Volume level 0..100
 */
void app_radio_set_volume(int volume);

/**
 * @brief Switch to next station in the list (right swipe)
 */
void app_radio_next_station(void);

/**
 * @brief Switch to previous station in the list (left swipe)
 */
void app_radio_prev_station(void);

/**
 * @brief Increase volume by 10
 */
void app_radio_volume_up(void);

/**
 * @brief Decrease volume by 10
 */
void app_radio_volume_down(void);

/**
 * @brief Get current volume (0-100)
 * @return int current volume
 */
int app_radio_get_volume(void);

/**
 * @brief Check if a station switch is in progress
 *
 * During switching, touch input events should be ignored
 * to prevent race conditions.
 *
 * @return true if a station switch is in progress
 */
bool app_radio_is_switching(void);

/**
 * @brief Get the name of the currently selected station
 *
 * The playlist name is known immediately (before the HTTP stream is up),
 * so the Radio UI can be drawn on mode entry without waiting for ICY.
 *
 * @return Station name string (static, do not free). Never NULL.
 */
const char *app_radio_get_station_name(void);

/**
 * @brief Get current station index (0-based) and total count
 *
 * @param[out] total If non-NULL, receives the total number of stations
 * @return Current station index (0-based)
 */
int app_radio_get_station(int *total);

/**
 * @brief Get total number of stations in the playlist
 * @return Station count
 */
int app_radio_get_station_count(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_RADIO_H */
