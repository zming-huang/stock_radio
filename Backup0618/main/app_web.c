#include "app_web.h"
#include "app_wifi.h"

#include <stdio.h>
#include <string.h>
#include <esp_log.h>
#include <esp_http_server.h>
#include <nvs_flash.h>

#define TAG "AppWeb"
#define WEB_PORT 8080

/* ---- HTML config page ---- */
static const char *CONFIG_HTML =
    "<!DOCTYPE html><html><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>StockRadio Config</title>"
    "<style>"
    "body{font-family:sans-serif;max-width:400px;margin:20px auto;padding:10px}"
    "label{display:block;margin:12px 0 4px}"
    "input{width:100%;padding:8px;box-sizing:border-box}"
    "button{width:100%;padding:10px;margin:16px 0;background:#2196F3;color:#fff;border:0;border-radius:4px;font-size:16px}"
    ".status{color:green;display:none}"
    "</style>"
    "<h2>StockRadio Config</h2>"
    "<form id=cfg>"
    "<label>WiFi SSID</label><input name=ssid placeholder=MyWiFi>"
    "<label>WiFi Password</label><input name=pass type=password placeholder=password>"
    "<label>Stock Codes (comma separated)</label>"
    "<input name=stock value='sh600519,sh688018' placeholder='sh600519,sh688018'>"
    "<button type=submit>Save</button>"
    "</form>"
    "<div class=status id=status>Saved! Rebooting...</div>"
    "<script>"
    "document.getElementById('cfg').onsubmit=async function(e){"
    "e.preventDefault();"
    "var f=new FormData(this);"
    "var r=await fetch('/config',{method:'POST',body:new URLSearchParams(f)});"
    "if(r.ok){document.getElementById('status').style.display='block'}"
    "}"
    "</script>"
    "</html>";

/* ---- POST handler for /config ---- */
static esp_err_t config_post_handler(httpd_req_t *req)
{
    char buf[512] = {0};
    int ret, remaining = req->content_len;

    if (remaining >= (int)sizeof(buf) - 1) {
        remaining = sizeof(buf) - 1;
    }
    ret = httpd_req_recv(req, buf, remaining);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    /* Parse form fields */
    char *ssid_str = NULL, *pass_str = NULL, *stock_str = NULL;
    char ssid[64] = {0}, pass[128] = {0}, stock[256] = {0};

    /* Simple key=value parser */
    char *token = strtok(buf, "&");
    while (token) {
        char *eq = strchr(token, '=');
        if (eq) {
            *eq++ = '\0';
            /* URL decode: convert + to space, %XX to char */
            if (strcmp(token, "ssid") == 0) {
                ssid_str = eq;
            } else if (strcmp(token, "pass") == 0) {
                pass_str = eq;
            } else if (strcmp(token, "stock") == 0) {
                stock_str = eq;
            }
        }
        token = strtok(NULL, "&");
    }

    /* URL-decode helper */
    #define URL_DECODE(dst, src, maxlen) do { \
        const char *_s = (src); \
        char *_d = (dst); \
        int _n = 0; \
        while (*_s && _n < (maxlen)-1) { \
            if (*_s == '+') { *_d++ = ' '; _s++; _n++; } \
            else if (*_s == '%' && _s[1] && _s[2]) { \
                int _hi = _s[1] <= '9' ? _s[1]-'0' : (_s[1]|0x20)-'a'+10; \
                int _lo = _s[2] <= '9' ? _s[2]-'0' : (_s[2]|0x20)-'a'+10; \
                *_d++ = (_hi << 4) | _lo; \
                _s += 3; _n++; \
            } else { *_d++ = *_s++; _n++; } \
        } \
        *_d = '\0'; \
    } while(0)

    if (ssid_str) URL_DECODE(ssid, ssid_str, sizeof(ssid));
    if (pass_str) URL_DECODE(pass, pass_str, sizeof(pass));
    if (stock_str) URL_DECODE(stock, stock_str, sizeof(stock));

    /* Trim trailing whitespace from SSID and password (URL + decodes as space) */
    #define TRIM_END(s) do { \
        int _l = strlen(s); \
        while (_l > 0 && (s[_l-1] == ' ' || s[_l-1] == '\r' || s[_l-1] == '\n')) { \
            s[--_l] = '\0'; \
        } \
    } while(0)
    TRIM_END(ssid);
    TRIM_END(pass);

    ESP_LOGI(TAG, "Config received: ssid='%s', pass='****', stock='%s'", ssid, stock);

    /* Save to NVS */
    if (strlen(ssid) > 0 && strlen(pass) > 0) {
        app_wifi_save_sta_creds(ssid, pass);
    }
    if (strlen(stock) > 0) {
        app_wifi_save_stock_codes(stock);
    }

    /* Respond with OK */
    const char *resp = "OK";
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, resp, strlen(resp));

    /* Reconnect STA with new creds if changed */
    if (strlen(ssid) > 0 && strlen(pass) > 0) {
        app_wifi_sta_reconnect();
    }

    return ESP_OK;
}

/* ---- GET handler for root ---- */
static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, CONFIG_HTML, strlen(CONFIG_HTML));
    return ESP_OK;
}

/* ---- URI map ---- */
static const httpd_uri_t uri_root = {
    .uri = "/",
    .method = HTTP_GET,
    .handler = root_get_handler,
};

static const httpd_uri_t uri_config = {
    .uri = "/config",
    .method = HTTP_POST,
    .handler = config_post_handler,
};

/* ---- Public API ---- */
esp_err_t app_web_init(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = WEB_PORT;
    config.lru_purge_enable = true;

    httpd_handle_t server = NULL;
    esp_err_t ret = httpd_start(&server, &config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(ret));
        return ret;
    }

    httpd_register_uri_handler(server, &uri_root);
    httpd_register_uri_handler(server, &uri_config);

    ESP_LOGI(TAG, "Web server started at http://192.168.4.1:%d", WEB_PORT);
    return ESP_OK;
}
