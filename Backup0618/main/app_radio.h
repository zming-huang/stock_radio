#ifndef APP_RADIO_H
#define APP_RADIO_H

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize radio mode
 * 
 * Initializes I2S audio output, ES8311 codec, and HTTP streaming skeleton.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_radio_init(void);

/**
 * @brief Start radio mode (called when entering radio mode)
 */
void app_radio_start(void);

/**
 * @brief Stop radio mode (called when leaving radio mode)
 */
void app_radio_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_RADIO_H */
