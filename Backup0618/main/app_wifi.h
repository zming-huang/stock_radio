#ifndef APP_WIFI_H
#define APP_WIFI_H

#include <esp_err.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize WiFi subsystem and NVS config storage
 * 
 * Starts SoftAP (StockRadio / 12345678) for phone configuration,
 * then tries to connect to saved STA credentials if they exist.
 * Both AP and STA run simultaneously (dual mode).
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_wifi_init(void);

/**
 * @brief Check if STA is connected to the internet
 * 
 * @return true if STA has an IP address
 */
bool app_wifi_sta_is_connected(void);

/**
 * @brief Get the current STA IP address string
 * 
 * @return const char* IP string, or "0.0.0.0" if not connected
 */
const char *app_wifi_sta_ip(void);

/**
 * @brief Get the SoftAP IP address string (always 192.168.4.1)
 * 
 * @return const char* AP IP string
 */
const char *app_wifi_ap_ip(void);

/**
 * @brief Save WiFi STA credentials to NVS
 * 
 * @param ssid WiFi SSID (max 32 chars)
 * @param password WiFi password (max 64 chars)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_wifi_save_sta_creds(const char *ssid, const char *password);

/**
 * @brief Save stock codes to NVS
 * 
 * @param codes Comma-separated stock codes (e.g. "sh600519,sh688018")
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_wifi_save_stock_codes(const char *codes);

/**
 * @brief Load stock codes from NVS
 * 
 * @param codes Output buffer for stock codes
 * @param len Buffer size
 * @return esp_err_t ESP_OK if found, ESP_ERR_NVS_NOT_FOUND if none saved
 */
esp_err_t app_wifi_load_stock_codes(char *codes, size_t len);

/**
 * @brief Connect to STA using saved credentials (retry)
 * 
 * Called after web config saves new credentials.
 */
void app_wifi_sta_reconnect(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_WIFI_H */
