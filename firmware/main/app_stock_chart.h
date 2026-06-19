#ifndef APP_STOCK_CHART_H
#define APP_STOCK_CHART_H

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize chart module (registers timer, etc.)
 */
esp_err_t app_stock_chart_init(void);

/**
 * @brief Start the chart polling timer
 */
void app_stock_chart_start(void);

/**
 * @brief Stop the chart polling timer
 */
void app_stock_chart_stop(void);

/**
 * @brief Set stock code for chart queries
 */
void app_stock_chart_set_code(const char *code);

/**
 * @brief Trigger an immediate chart fetch + render (for touch/switch events)
 */
void app_stock_chart_fetch_now(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_STOCK_CHART_H */
