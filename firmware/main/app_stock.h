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
 * @brief Set the stock code list (comma-separated) and switch to first
 * 
 * @param codes Comma-separated stock codes, e.g. "sh600519,sh688018"
 */
void app_stock_set_codes(const char *codes);

/**
 * @brief Get the current stock list count
 * @return int Number of stocks configured
 */
int app_stock_get_count(void);

/**
 * @brief Get the current stock index
 * @return int Current index (0-based)
 */
int app_stock_get_current(void);

/**
 * @brief Get stock code at index
 * @param index 0-based index
 * @return const char* Stock code string, or NULL if invalid
 */
const char *app_stock_get_code(int index);

/**
 * @brief Switch to the next stock in list (cyclic)
 * @return int New index, or -1 if only one stock
 */
int app_stock_switch_next(void);

/**
 * @brief Switch to the previous stock in list (cyclic)
 * @return int New index, or -1 if only one stock
 */
int app_stock_switch_prev(void);

/**
 * @brief Get the current active stock code
 * @return const char* Current stock code
 */
const char *app_stock_get_current_code(void);

/**
 * @brief Trigger an immediate stock data fetch
 */
void app_stock_fetch_now(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_STOCK_H */
