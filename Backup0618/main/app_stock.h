#ifndef APP_STOCK_H
#define APP_STOCK_H

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize stock mode
 * 
 * Prepares HTTP client resources.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_stock_init(void);

/**
 * @brief Start stock display mode (called when entering stock mode)
 * 
 * Spawns periodic polling task if WiFi is connected.
 */
void app_stock_start(void);

/**
 * @brief Stop stock display mode (called when leaving stock mode)
 * 
 * Stops the polling task.
 */
void app_stock_stop(void);

/**
 * @brief Set the current stock code(s) to track
 * 
 * @param codes Comma-separated stock codes, e.g. "sh600519,sh688018"
 */
void app_stock_set_codes(const char *codes);

/**
 * @brief Trigger an immediate stock data fetch
 */
void app_stock_fetch_now(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_STOCK_H */
