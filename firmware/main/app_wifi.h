#ifndef APP_WIFI_H
#define APP_WIFI_H

#include <esp_err.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief WiFi subsystem state
 */
typedef enum {
    WIFI_STATE_NO_CRED = 0,     /* AP only, no STA — waiting for web config */
    WIFI_STATE_APSTA_ACTIVE,    /* AP + STA active, trying to connect */
    WIFI_STATE_STA_CONNECTED,   /* AP + STA, STA has IP */
} app_wifi_state_t;

/**
 * @brief Initialize WiFi subsystem
 * 
 * If NVS has saved credentials → start APSTA dual mode and connect.
 * If NVS is empty → start AP-only mode (no STA), waiting for web config.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_wifi_init(void);

/**
 * @brief Check if NVS has saved STA credentials
 * 
 * @return true if STA SSID/PASS are saved in NVS
 */
bool app_wifi_is_configured(void);

/**
 * @brief Get current WiFi state
 * 
 * @return app_wifi_state_t Current state
 */
app_wifi_state_t app_wifi_get_state(void);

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
 * @brief Switch from AP-only to APSTA mode and connect to STA
 * 
 * Called after web config saves new credentials.
 * Creates STA netif, sets dual mode, configures creds, and connects.
 * 
 * @param ssid STA SSID
 * @param password STA password
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_wifi_switch_to_apsta(const char *ssid, const char *pass);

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
