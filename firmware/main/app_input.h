#ifndef APP_INPUT_H
#define APP_INPUT_H

#include <esp_err.h>
#include "user_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize input subsystem (touch + boot button)
 * 
 * Spawns a task that polls touch controller and button,
 * posting APP_EVENT_TOUCH_TAP / APP_EVENT_BUTTON_PRESS events.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_input_init(void);

/**
 * @brief Get the current mode from stored preference
 * 
 * @return app_mode_t Current mode
 */
app_mode_t app_input_get_mode(void);

/**
 * @brief Set the current mode
 * 
 * @param mode New mode
 */
void app_input_set_mode(app_mode_t mode);

#ifdef __cplusplus
}
#endif

#endif /* APP_INPUT_H */
