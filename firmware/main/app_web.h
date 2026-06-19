#ifndef APP_WEB_H
#define APP_WEB_H

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Start the HTTP web server on port 8080
 * 
 * Serves a configuration page for setting WiFi credentials
 * and stock codes. Posted data is saved to NVS.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_web_init(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_WEB_H */
