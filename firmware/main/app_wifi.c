#include "app_wifi.h"
#include "app_display.h"
#include "user_config.h"

#include <string.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <esp_event.h>
#include <esp_timer.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>
#include <lwip/dns.h>

#define TAG "AppWiFi"

/* ---- SoftAP configuration ---- */
#define AP_SSID             "StockRadio"
#define AP_PASS             "12345678"
#define AP_MAX_CONN         4
#define AP_CHANNEL          6

/* ---- Debug credentials (fallback when NVS is empty) ---- */
#define DEBUG_SSID          "pudding"
#define DEBUG_PASS          "huang87096890"

/* ---- STA fallback ---- */
#define STA_MAX_RETRY       10
#define BACKOFF_BASE_MS     1000    /* 1 second base interval */
#define BACKOFF_MAX_MS      60000   /* max 60 seconds between retries */
#define BACKOFF_NOAP_MS     10000   /* 10s base when AP not found (avoid hammering) */

/* ---- NVS ---- */
#define NVS_NAMESPACE       "stock_radio"
#define NVS_KEY_STA_SSID    "sta_ssid"
#define NVS_KEY_STA_PASS    "sta_pass"
#define NVS_KEY_STOCK_CODES "stock_codes"

/* ---- Internal state ---- */
static app_wifi_state_t s_wifi_state = WIFI_STATE_NO_CRED;
static bool         s_sta_connected = false;
static char         s_sta_ip_str[16] = "0.0.0.0";
static char         s_ap_ip_str[16] = "0.0.0.0";
static int          s_sta_retry_count = 0;
static bool         s_wifi_inited = false;
static esp_netif_t *s_sta_netif = NULL;

/* ---- Reconnect backoff ---- */
static esp_timer_handle_t s_reconnect_timer = NULL;
static uint8_t s_last_disconnect_reason = 0;

/* ---- Forward declarations ---- */
static void reconnect_timer_cb(void *arg);

/* ---- WiFi event handler ---- */
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                                int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        /* STA started — connect using saved creds (must exist, else we wouldn't be here) */
        nvs_handle_t nvs;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
            char ssid[33] = {0}, pass[65] = {0};
            size_t len = sizeof(ssid);
            bool has_creds = false;
            if (nvs_get_str(nvs, NVS_KEY_STA_SSID, ssid, &len) == ESP_OK) {
                len = sizeof(pass);
                if (nvs_get_str(nvs, NVS_KEY_STA_PASS, pass, &len) == ESP_OK) {
                    has_creds = true;
                }
            }
            nvs_close(nvs);
            if (has_creds) {
                /* Trim trailing whitespace from SSID */
                int slen = strlen(ssid);
                while (slen > 0 && ssid[slen-1] == ' ') { ssid[--slen] = '\0'; }
                ESP_LOGI(TAG, "Connecting to saved STA '%s'", ssid);
                wifi_config_t sta_cfg = {0};
                strncpy((char*)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid) - 1);
                strncpy((char*)sta_cfg.sta.password, pass, sizeof(sta_cfg.sta.password) - 1);
                sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
                esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
                esp_wifi_connect();
            } else {
                ESP_LOGW(TAG, "STA started but no creds — using debug fallback");
                wifi_config_t sta_cfg = {0};
                strncpy((char*)sta_cfg.sta.ssid, DEBUG_SSID, sizeof(sta_cfg.sta.ssid) - 1);
                strncpy((char*)sta_cfg.sta.password, DEBUG_PASS, sizeof(sta_cfg.sta.password) - 1);
                sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
                esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
                esp_wifi_connect();
            }
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_connected = false;
        s_wifi_state = WIFI_STATE_APSTA_ACTIVE;
        strcpy(s_sta_ip_str, "0.0.0.0");
        app_display_update_wifi_icon(false);

        /* Capture disconnect reason */
        wifi_event_sta_disconnected_t *disc = (wifi_event_sta_disconnected_t *)event_data;
        s_last_disconnect_reason = disc ? disc->reason : 0;

        /* ---- Reason=4 (ASSOC_EXPIRE): log RSSI for diagnostics ---- */
        if (s_last_disconnect_reason == WIFI_REASON_ASSOC_EXPIRE) {
            wifi_ap_record_t ap_info;
            if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
                ESP_LOGW(TAG, "STA disconnected (reason=%d, ASSOC_EXPIRE), RSSI=%d, backoff %s",
                         s_last_disconnect_reason, ap_info.rssi,
                         s_sta_retry_count < STA_MAX_RETRY ? "scheduled" : "max retries reached");
            } else {
                ESP_LOGW(TAG, "STA disconnected (reason=%d, ASSOC_EXPIRE, RSSI=N/A)",
                         s_last_disconnect_reason);
            }
        }

        if (s_sta_retry_count < STA_MAX_RETRY) {
            /* Calculate backoff delay */
            int delay_ms;
            if (s_last_disconnect_reason == WIFI_REASON_NO_AP_FOUND) {
                /* AP not in range — use longer base interval to avoid pointless scanning */
                delay_ms = BACKOFF_NOAP_MS;
                ESP_LOGW(TAG, "STA: AP not found (reason=%d), backoff %dms, retry %d/%d",
                         s_last_disconnect_reason, delay_ms,
                         s_sta_retry_count + 1, STA_MAX_RETRY);
            } else if (s_last_disconnect_reason != WIFI_REASON_ASSOC_EXPIRE) {
                /* Exponential backoff: 1s, 2s, 4s, 8s, ... capped at 60s */
                delay_ms = BACKOFF_BASE_MS * (1 << s_sta_retry_count);
                if (delay_ms > BACKOFF_MAX_MS) delay_ms = BACKOFF_MAX_MS;
                ESP_LOGW(TAG, "STA disconnected (reason=%d), backoff %dms, retry %d/%d",
                         s_last_disconnect_reason, delay_ms,
                         s_sta_retry_count + 1, STA_MAX_RETRY);
            } else {
                /* Reason=4 uses same exponential backoff (already logged RSSI above) */
                delay_ms = BACKOFF_BASE_MS * (1 << s_sta_retry_count);
                if (delay_ms > BACKOFF_MAX_MS) delay_ms = BACKOFF_MAX_MS;
            }

            /* Start/re-arm one-shot reconnect timer */
            if (s_reconnect_timer) {
                esp_timer_stop(s_reconnect_timer);
                esp_timer_start_once(s_reconnect_timer, delay_ms * 1000);
            }
        } else {
            ESP_LOGE(TAG, "STA max retries (%d) reached — stopped retrying", STA_MAX_RETRY);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        esp_ip4addr_ntoa(&event->ip_info.ip, s_sta_ip_str, sizeof(s_sta_ip_str));
        s_sta_connected = true;
        s_wifi_state = WIFI_STATE_STA_CONNECTED;
        s_sta_retry_count = 0;
        s_last_disconnect_reason = 0;
        /* Cancel any pending reconnect timer */
        if (s_reconnect_timer) {
            esp_timer_stop(s_reconnect_timer);
        }
        ESP_LOGI(TAG, "STA got IP: %s", s_sta_ip_str);
        app_display_update_wifi_icon(true);
    }
}

/* ---- One-shot reconnect timer callback ---- */
static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    s_sta_retry_count++;
    ESP_LOGI(TAG, "Reconnect timer fired — attempt %d/%d", s_sta_retry_count, STA_MAX_RETRY);
    esp_err_t ret = esp_wifi_connect();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(ret));
    }
}

/* ---- Public API ---- */

esp_err_t app_wifi_init(void)
{
    if (s_wifi_inited) return ESP_OK;

    ESP_LOGI(TAG, "Initializing WiFi subsystem");

    /* ---- Init network interface ---- */
    ESP_ERROR_CHECK(esp_netif_init());

    /* ---- Create AP netif (always present) ---- */
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    assert(ap_netif);

    /* ---- Check NVS for saved credentials ---- */
    bool has_creds = false;
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        char ssid[33] = {0};
        size_t len = sizeof(ssid);
        if (nvs_get_str(nvs, NVS_KEY_STA_SSID, ssid, &len) == ESP_OK && strlen(ssid) > 0) {
            has_creds = true;
        }
        nvs_close(nvs);
    }

    if (has_creds) {
        ESP_LOGI(TAG, "Saved credentials found — starting APSTA dual mode");
    } else {
        ESP_LOGI(TAG, "No saved credentials — saving debug '%s' to NVS and using debug fallback", DEBUG_SSID);
        /* Persist debug credentials to NVS so future boots use the primary path */
        nvs_handle_t nvs_w;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_w) == ESP_OK) {
            nvs_set_str(nvs_w, NVS_KEY_STA_SSID, DEBUG_SSID);
            nvs_set_str(nvs_w, NVS_KEY_STA_PASS, DEBUG_PASS);
            nvs_commit(nvs_w);
            nvs_close(nvs_w);
            ESP_LOGI(TAG, "Debug credentials persisted to NVS: ssid='%s'", DEBUG_SSID);
        }
    }
    /* Always create STA netif — uses saved creds or debug fallback */
    s_sta_netif = esp_netif_create_default_wifi_sta();
    assert(s_sta_netif);
    s_wifi_state = WIFI_STATE_APSTA_ACTIVE;

    /* ---- WiFi init config ---- */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    /* ---- Register event handlers ---- */
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                &wifi_event_handler, NULL));

    /* ---- Create reconnect timer (one-shot, reused) ---- */
    esp_timer_create_args_t timer_args = {
        .callback = &reconnect_timer_cb,
        .name = "wifi_reconnect",
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_reconnect_timer));

    /* ---- AP config (always present) ---- */
    wifi_config_t ap_config = {
        .ap = {
            .ssid = AP_SSID,
            .ssid_len = strlen(AP_SSID),
            .password = AP_PASS,
            .max_connection = AP_MAX_CONN,
            .channel = AP_CHANNEL,
            .authmode = WIFI_AUTH_WPA_WPA2_PSK,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    wifi_config_t sta_config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));

    /* ---- Start WiFi ---- */
    ESP_ERROR_CHECK(esp_wifi_start());

    /* Record AP IP */
    esp_netif_ip_info_t ip_info;
    esp_netif_get_ip_info(ap_netif, &ip_info);
    esp_ip4addr_ntoa(&ip_info.ip, s_ap_ip_str, sizeof(s_ap_ip_str));

    s_wifi_inited = true;
    ESP_LOGI(TAG, "WiFi initialized: AP=%s, state=%s", AP_SSID,
             has_creds ? "APSTA (connecting)" : "AP-only (waiting for config)");
    return ESP_OK;
}

bool app_wifi_is_configured(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) return false;
    char ssid[33] = {0};
    size_t len = sizeof(ssid);
    bool ret = (nvs_get_str(nvs, NVS_KEY_STA_SSID, ssid, &len) == ESP_OK && strlen(ssid) > 0);
    nvs_close(nvs);
    return ret;
}

app_wifi_state_t app_wifi_get_state(void)
{
    return (app_wifi_state_t)s_wifi_state;
}

esp_err_t app_wifi_switch_to_apsta(const char *ssid, const char *pass)
{
    ESP_LOGI(TAG, "Switching from AP-only to APSTA mode");

    /* Create STA netif if not already created */
    if (!s_sta_netif) {
        s_sta_netif = esp_netif_create_default_wifi_sta();
        if (!s_sta_netif) {
            ESP_LOGE(TAG, "Failed to create STA netif");
            return ESP_ERR_NO_MEM;
        }
    }

    /* Set mode to APSTA */
    esp_err_t ret = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set APSTA mode: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Configure STA with provided creds */
    wifi_config_t sta_cfg = {0};
    strncpy((char*)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid) - 1);
    strncpy((char*)sta_cfg.sta.password, pass, sizeof(sta_cfg.sta.password) - 1);
    sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ret = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set STA config: %s", esp_err_to_name(ret));
        return ret;
    }

    s_wifi_state = WIFI_STATE_APSTA_ACTIVE;
    s_sta_retry_count = 0;

    /* Connect */
    ret = esp_wifi_connect();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "APSTA mode active, connecting to '%s'", ssid);
    return ESP_OK;
}

bool app_wifi_sta_is_connected(void)
{
    return s_sta_connected;
}

const char *app_wifi_sta_ip(void)
{
    return s_sta_ip_str;
}

const char *app_wifi_ap_ip(void)
{
    return s_ap_ip_str;
}

esp_err_t app_wifi_save_sta_creds(const char *ssid, const char *password)
{
    nvs_handle_t nvs;
    char ssid_trimmed[33] = {0}, pass_trimmed[65] = {0};
    int slen;

    /* Trim trailing whitespace from SSID */
    strncpy(ssid_trimmed, ssid, sizeof(ssid_trimmed) - 1);
    slen = strlen(ssid_trimmed);
    while (slen > 0 && ssid_trimmed[slen-1] == ' ') { ssid_trimmed[--slen] = '\0'; }

    /* Trim trailing whitespace from password */
    strncpy(pass_trimmed, password, sizeof(pass_trimmed) - 1);
    slen = strlen(pass_trimmed);
    while (slen > 0 && pass_trimmed[slen-1] == ' ') { pass_trimmed[--slen] = '\0'; }

    esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS open failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = nvs_set_str(nvs, NVS_KEY_STA_SSID, ssid_trimmed);
    if (ret != ESP_OK) goto exit;
    ret = nvs_set_str(nvs, NVS_KEY_STA_PASS, pass_trimmed);
    if (ret != ESP_OK) goto exit;

    ret = nvs_commit(nvs);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "STA credentials saved: ssid='%s'", ssid_trimmed);
    }

exit:
    nvs_close(nvs);
    return ret;
}

esp_err_t app_wifi_save_stock_codes(const char *codes)
{
    nvs_handle_t nvs;
    esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (ret != ESP_OK) return ret;

    ret = nvs_set_str(nvs, NVS_KEY_STOCK_CODES, codes);
    if (ret == ESP_OK) {
        ret = nvs_commit(nvs);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "Stock codes saved: '%s'", codes);
        }
    }
    nvs_close(nvs);
    return ret;
}

esp_err_t app_wifi_load_stock_codes(char *codes, size_t len)
{
    nvs_handle_t nvs;
    esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (ret != ESP_OK) return ret;

    size_t required = len;
    ret = nvs_get_str(nvs, NVS_KEY_STOCK_CODES, codes, &required);
    nvs_close(nvs);
    return ret;
}

void app_wifi_sta_reconnect(void)
{
    s_sta_retry_count = 0;
    esp_err_t ret = esp_wifi_connect();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(ret));
    }
}
