#include "app_web.h"
#include "app_wifi.h"
#include "app_event.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <esp_log.h>
#include <esp_http_server.h>
#include <nvs_flash.h>

#define TAG "AppWeb"
#define WEB_PORT 8080

/* ---- Auto-prefix stock code: "600519" → "sh600519" ---- */
static void auto_prefix_code(const char *input, char *output, size_t out_len)
{
    /* If already has alpha prefix (sh/sz/bj), keep as-is */
    if (strlen(input) >= 2 && isalpha((unsigned char)input[0]) && isalpha((unsigned char)input[1])) {
        strncpy(output, input, out_len - 1);
        output[out_len - 1] = '\0';
        return;
    }

    /* Strip whitespace */
    while (*input == ' ') input++;

    /* Truncate input to prevent buffer overflow in snprintf (prefix "sh"/"sz"/"bj" + input) */
    char trunc[24];
    strncpy(trunc, input, sizeof(trunc) - 1);
    trunc[sizeof(trunc) - 1] = '\0';

    char first = trunc[0];
    if (first == '6' || first == '5') {
        snprintf(output, out_len, "sh%s", trunc);
    } else if (first == '0' || first == '2' || first == '3') {
        snprintf(output, out_len, "sz%s", trunc);
    } else if (first == '4' || first == '8') {
        snprintf(output, out_len, "bj%s", trunc);
    } else {
        snprintf(output, out_len, "sh%s", trunc);  /* default fallback */
    }
}

/* ---- Check if a prefixed code exists in the comma-separated list ---- */
static bool code_exists_in_list(const char *list, const char *code)
{
    if (!list || !code || strlen(list) == 0) return false;

    char buf[512];
    strncpy(buf, list, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    const char *delim = ",";
    char *token, *rest = buf;
    while ((token = strtok_r(rest, delim, &rest)) != NULL) {
        /* Trim spaces */
        while (*token == ' ') token++;
        char *end = token + strlen(token) - 1;
        while (end > token && *end == ' ') *end-- = '\0';
        if (strcmp(token, code) == 0) return true;
    }
    return false;
}

/* ================================================================
 *  HTML page — WiFi config + stock management
 * ================================================================ */
static const char *CONFIG_HTML =
    "<!DOCTYPE html>"
    "<html>"
    "<head>"
    "<meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no'>"
    "<title>StockRadio</title>"
    "<style>"
    "*{box-sizing:border-box;margin:0;padding:0}"
    "body{font-family:-apple-system,BlinkMacSystemFont,sans-serif;background:#f5f5f5;padding:0;font-size:15px}"
    ".container{max-width:380px;margin:0 auto;padding:12px}"
    ".card{background:#fff;border-radius:10px;padding:14px;margin-bottom:12px;box-shadow:0 1px 3px rgba(0,0,0,.1)}"
    "h2{font-size:18px;margin:0 0 4px 0;color:#333}"
    ".sub{font-size:12px;color:#999;margin-bottom:10px}"

    /* ---- Add row ---- */
    ".add-row{display:flex;gap:8px}"
    ".add-row input{flex:1;padding:12px 10px;border:1px solid #ddd;border-radius:6px;font-size:16px;outline:none}"
    ".add-row input:focus{border-color:#2196F3}"
    ".add-row button{padding:12px 20px;background:#2196F3;color:#fff;border:0;border-radius:6px;font-size:15px;font-weight:600;cursor:pointer;white-space:nowrap}"
    ".add-row button:active{background:#1976D2}"

    /* ---- Stock list ---- */
    ".empty{color:#bbb;text-align:center;padding:20px 0;font-size:14px}"
    ".stock-item{display:flex;align-items:center;justify-content:space-between;padding:10px 0;border-bottom:1px solid #f0f0f0}"
    ".stock-item:last-child{border-bottom:0}"
    ".stock-code{font-family:Menlo,monospace;font-size:16px;font-weight:700;color:#333}"
    ".stock-meta{font-size:11px;color:#999;margin-top:1px}"
    ".btn-icon{background:0;border:0;color:#f44336;font-size:20px;cursor:pointer;padding:4px 8px;border-radius:4px;line-height:1}"
    ".btn-icon:active{background:#ffe0e0}"

    /* ---- Toast ---- */
    ".toast{display:none;position:fixed;top:16px;left:50%;transform:translateX(-50%);padding:10px 20px;border-radius:8px;font-size:14px;z-index:99;text-align:center;max-width:320px;box-shadow:0 2px 8px rgba(0,0,0,.15)}"
    ".toast.ok{background:#4CAF50;color:#fff;display:block}"
    ".toast.err{background:#f44336;color:#fff;display:block}"

    /* ---- WiFi section collapsible ---- */
    ".wifi-toggle{background:0;border:0;color:#999;font-size:13px;cursor:pointer;padding:6px 0;display:inline-flex;align-items:center;gap:4px}"
    ".wifi-toggle:active{color:#666}"
    ".wifi-body{padding-top:10px}"
    ".wifi-label{display:block;font-size:13px;color:#666;margin:8px 0 4px}"
    ".wifi-body input{width:100%;padding:10px;border:1px solid #ddd;border-radius:6px;font-size:15px;outline:none}"
    ".wifi-body input:focus{border-color:#2196F3}"
    ".wifi-body button{width:100%;padding:12px;background:#2196F3;color:#fff;border:0;border-radius:6px;font-size:15px;font-weight:600;cursor:pointer;margin-top:10px}"
    ".wifi-body button:active{background:#1976D2}"
    ".wifi-body button:disabled{opacity:.5}"
    ".wifi-msg{font-size:13px;color:#4CAF50;padding:8px 0;display:none}"
    "</style>"
    "</head>"
    "<body>"
    "<div class=container>"

    /* ---- Header ---- */
    "<h2>StockRadio</h2>"
    "<div class=sub>192.168.4.1:8080</div>"

    /* ---- Stock watchlist card ---- */
    "<div class=card>"
    "<div style='font-size:15px;font-weight:600;color:#333;margin-bottom:10px'>自选股</div>"
    "<div class=add-row>"
    "<input id=codeInput placeholder='输入代码, 如 600519' autocomplete=off>"
    "<button onclick=addStock()>添加</button>"
    "</div>"
    "<div id=stockList class=empty>暂无自选股</div>"
    "</div>"

    /* ---- WiFi config card (collapsible) ---- */
    "<div class=card>"
    "<button class=wifi-toggle onclick='toggleWifi()' id=wifiToggle>&gt; WiFi</button>"
    "<div class=wifi-body id=wifiBody style=display:none>"
    "<label class=wifi-label>WiFi 名称 (SSID)</label>"
    "<input id=ssidInput placeholder='输入 WiFi 名称'>"
    "<label class=wifi-label>WiFi 密码</label>"
    "<input id=passInput type=password placeholder='输入 WiFi 密码'>"
    "<button id=wifiBtn onclick=saveWifi()>保存并连接</button>"
    "<div class=wifi-msg id=wifiMsg>已保存，正在连接...</div>"
    "</div>"
    "</div>"

    "</div>"

    /* ---- Toast container ---- */
    "<div class=toast id=toast></div>"

    "<script>"
    /* Use only simple JS with no complex escaping. All event binding via load(). */
    "function showToast(m,t){var d=document.getElementById('toast');d.textContent=m;d.className='toast '+t;setTimeout(function(){d.className='toast'},2000)}"

    "function loadStocks(){"
    "fetch('/stock_list').then(function(r){return r.json()}).then(function(data){"
    "var el=document.getElementById('stockList');"
    "if(!data.codes||data.codes.length===0){el.className='empty';el.textContent='暂无自选股，输入代码添加';return}"
    "el.className='';el.innerHTML='';"
    "data.codes.forEach(function(c){"
    "var m=c.indexOf('sh')===0?'沪':c.indexOf('sz')===0?'深':'北';"
    "var d=document.createElement('div');d.className='stock-item';"
    "var l=document.createElement('div');"
    "var n=document.createElement('div');n.className='stock-code';n.textContent=c;"
    "var s=document.createElement('div');s.className='stock-meta';s.textContent=m+'市';"
    "l.appendChild(n);l.appendChild(s);"
    "var b=document.createElement('button');b.className='btn-icon';b.textContent='X';"
    "b.onclick=function(){removeStock(c)};"
    "d.appendChild(l);d.appendChild(b);el.appendChild(d)"
    "})"
    "}).catch(function(e){console.log(e)})"
    "}"

    "function addStock(){"
    "var inp=document.getElementById('codeInput');"
    "var code=inp.value.trim();"
    "if(!code){showToast('请输入股票代码','err');return}"
    "inp.disabled=true;"
    "var f=new URLSearchParams();f.append('code',code);"
    "fetch('/stock_add',{method:'POST',body:f}).then(function(r){return r.text()}).then(function(t){"
    "showToast('已添加 '+t.split(':')[1],'ok');inp.value='';loadStocks();inp.disabled=false;inp.focus()"
    "}).catch(function(e){showToast('网络错误','err');inp.disabled=false})"
    "}"

    "function removeStock(code){"
    "var f=new URLSearchParams();f.append('code',code);"
    "fetch('/stock_remove',{method:'POST',body:f}).then(function(r){"
    "if(r.ok){showToast('已移除','ok');loadStocks()}else{showToast('移除失败','err')}"
    "}).catch(function(e){showToast('网络错误','err')})"
    "}"

    "function saveWifi(){"
    "var s=document.getElementById('ssidInput').value.trim();"
    "var p=document.getElementById('passInput').value.trim();"
    "if(!s){showToast('请输入 WiFi 名称','err');return}"
    "document.getElementById('wifiBtn').disabled=true;"
    "document.getElementById('wifiMsg').style.display='block';"
    "var f=new URLSearchParams();f.append('ssid',s);f.append('pass',p);"
    "fetch('/config',{method:'POST',body:f}).then(function(r){"
    "if(r.ok){showToast('WiFi 已保存','ok')}else{showToast('保存失败','err')}"
    "}).catch(function(e){showToast('网络错误','err')})"
    "}"

    "function toggleWifi(){"
    "var b=document.getElementById('wifiBody');var t=document.getElementById('wifiToggle');"
    "if(b.style.display==='none'){b.style.display='block';t.textContent='v WiFi'}else{b.style.display='none';t.textContent='> WiFi'}"
    "}"

    /* ---- Event binding on page load ---- */
    "document.addEventListener('DOMContentLoaded',function(){"
    "document.getElementById('codeInput').addEventListener('keydown',function(e){if(e.key==='Enter')addStock()});"
    "loadStocks()"
    "})"
    "</script>"
    "</body>"
    "</html>";

/* ================================================================
 *  POST /stock_add — add a stock to the watchlist
 *  Input:  code=600519  (pure number, auto-prefixed)
 *  Output: "ok:sh600519" or error message
 * ================================================================ */
static esp_err_t stock_add_handler(httpd_req_t *req)
{
    char buf[128] = {0};
    int ret, remaining = req->content_len;
    if (remaining >= (int)sizeof(buf) - 1) remaining = sizeof(buf) - 1;
    ret = httpd_req_recv(req, buf, remaining);
    if (ret <= 0) { httpd_resp_send_408(req); return ESP_FAIL; }
    buf[ret] = '\0';

    /* Parse: code=600519 */
    char raw_code[32] = {0};
    char *eq = strchr(buf, '=');
    if (eq) {
        /* Slightly tricky: URL decode after '=' */
        const char *val = eq + 1;
        /* URL decode manually */
        char *d = raw_code;
        while (*val && d - raw_code < (int)sizeof(raw_code) - 1) {
            if (*val == '+') { *d++ = ' '; val++; }
            else if (*val == '%' && val[1] && val[2]) {
                int hi = val[1] <= '9' ? val[1]-'0' : (val[1]|0x20)-'a'+10;
                int lo = val[2] <= '9' ? val[2]-'0' : (val[2]|0x20)-'a'+10;
                *d++ = (hi << 4) | lo;
                val += 3;
            } else { *d++ = *val++; }
        }
        *d = '\0';
    }

    if (strlen(raw_code) == 0) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_send(req, "Missing 'code' parameter", -1);
        return ESP_FAIL;
    }

    /* Auto-prefix */
    char prefixed[32] = {0};
    auto_prefix_code(raw_code, prefixed, sizeof(prefixed));

    ESP_LOGI(TAG, "stock_add: '%s' → '%s'", raw_code, prefixed);

    /* Load current list */
    char current[512] = {0};
    esp_err_t err = app_wifi_load_stock_codes(current, sizeof(current));
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "NVS read error", -1);
        return ESP_FAIL;
    }

    /* Check duplicate */
    if (code_exists_in_list(current, prefixed)) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "Already in watchlist", -1);
        return ESP_FAIL;
    }

    /* Append (using larger buffer to avoid truncation warning) */
    char new_list[1024];
    if (strlen(current) > 0) {
        snprintf(new_list, sizeof(new_list), "%s,%s", current, prefixed);
    } else {
        snprintf(new_list, sizeof(new_list), "%s", prefixed);
    }
    new_list[sizeof(new_list) - 1] = '\0';

    /* Truncate if too long for NVS */
    if (strlen(new_list) > 400) new_list[400] = '\0';

    err = app_wifi_save_stock_codes(new_list);
    if (err != ESP_OK) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "NVS write error", -1);
        return ESP_FAIL;
    }

    char resp[64];
    snprintf(resp, sizeof(resp), "ok:%s", prefixed);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, resp, strlen(resp));
    return ESP_OK;
}

/* ================================================================
 *  POST /stock_remove — remove a stock from the watchlist
 *  Input:  code=sh600519  (prefixed code)
 *  Output: "ok" or error
 * ================================================================ */
static esp_err_t stock_remove_handler(httpd_req_t *req)
{
    char buf[128] = {0};
    int ret, remaining = req->content_len;
    if (remaining >= (int)sizeof(buf) - 1) remaining = sizeof(buf) - 1;
    ret = httpd_req_recv(req, buf, remaining);
    if (ret <= 0) { httpd_resp_send_408(req); return ESP_FAIL; }
    buf[ret] = '\0';

    char target[32] = {0};
    char *eq = strchr(buf, '=');
    if (eq) {
        const char *val = eq + 1;
        /* URL decode */
        char *d = target;
        while (*val && d - target < (int)sizeof(target) - 1) {
            if (*val == '+') { *d++ = ' '; val++; }
            else if (*val == '%' && val[1] && val[2]) {
                int hi = val[1] <= '9' ? val[1]-'0' : (val[1]|0x20)-'a'+10;
                int lo = val[2] <= '9' ? val[2]-'0' : (val[2]|0x20)-'a'+10;
                *d++ = (hi << 4) | lo;
                val += 3;
            } else { *d++ = *val++; }
        }
        *d = '\0';
    }

    if (strlen(target) == 0) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_send(req, "Missing 'code' parameter", -1);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "stock_remove: '%s'", target);

    /* Load current list */
    char current[512] = {0};
    esp_err_t err = app_wifi_load_stock_codes(current, sizeof(current));
    if (err != ESP_OK) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "Watchlist empty", -1);
        return ESP_FAIL;
    }

    /* Rebuild list without the target */
    char new_list[512] = {0};
    char buf_copy[512];
    strncpy(buf_copy, current, sizeof(buf_copy) - 1);
    buf_copy[sizeof(buf_copy) - 1] = '\0';

    const char *delim = ",";
    char *token, *rest = buf_copy;
    bool found = false;
    while ((token = strtok_r(rest, delim, &rest)) != NULL) {
        /* Trim */
        while (*token == ' ') token++;
        char *end = token + strlen(token) - 1;
        while (end > token && *end == ' ') *end-- = '\0';

        if (strcmp(token, target) == 0) {
            found = true;
            continue;  /* skip */
        }
        if (strlen(new_list) > 0) {
            strncat(new_list, ",", sizeof(new_list) - strlen(new_list) - 1);
        }
        strncat(new_list, token, sizeof(new_list) - strlen(new_list) - 1);
    }

    if (!found) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "Code not found in watchlist", -1);
        return ESP_FAIL;
    }

    err = app_wifi_save_stock_codes(new_list);
    if (err != ESP_OK) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "NVS write error", -1);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "ok", 2);
    ESP_LOGI(TAG, "Removed '%s' from watchlist", target);
    return ESP_OK;
}

/* ================================================================
 *  GET /stock_list — return JSON list of current stocks
 *  Output: {"codes":["sh600519","sh688018"]}
 * ================================================================ */
static esp_err_t stock_list_handler(httpd_req_t *req)
{
    char raw[512] = {0};
    esp_err_t err = app_wifi_load_stock_codes(raw, sizeof(raw));
    if (err != ESP_OK) {
        raw[0] = '\0';
    }

    /* Build JSON array */
    char json[1024];
    snprintf(json, sizeof(json), "{\"codes\":[");

    if (strlen(raw) > 0) {
        char buf[512];
        strncpy(buf, raw, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';

        const char *delim = ",";
        char *token, *rest = buf;
        bool first = true;
        while ((token = strtok_r(rest, delim, &rest)) != NULL) {
            while (*token == ' ') token++;
            char *end = token + strlen(token) - 1;
            while (end > token && *end == ' ') *end-- = '\0';

            if (!first) {
                strncat(json, ",", sizeof(json) - strlen(json) - 1);
            }
            char escaped[32];
            snprintf(escaped, sizeof(escaped), "\"%s\"", token);
            strncat(json, escaped, sizeof(json) - strlen(json) - 1);
            first = false;
        }
    }

    strncat(json, "]}", sizeof(json) - strlen(json) - 1);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, strlen(json));
    return ESP_OK;
}

/* ================================================================
 *  POST /config — handle WiFi config form
 * ================================================================ */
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
    char *ssid_str = NULL, *pass_str = NULL;
    char ssid[64] = {0}, pass[128] = {0};

    /* Simple key=value parser */
    char *token = strtok(buf, "&");
    while (token) {
        char *eq = strchr(token, '=');
        if (eq) {
            *eq++ = '\0';
            if (strcmp(token, "ssid") == 0) {
                ssid_str = eq;
            } else if (strcmp(token, "pass") == 0) {
                pass_str = eq;
            }
        }
        token = strtok(NULL, "&");
    }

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

    #define TRIM_END(s) do { \
        int _l = strlen(s); \
        while (_l > 0 && (s[_l-1] == ' ' || s[_l-1] == '\r' || s[_l-1] == '\n')) { \
            s[--_l] = '\0'; \
        } \
    } while(0)
    TRIM_END(ssid);
    TRIM_END(pass);

    ESP_LOGI(TAG, "Config received: ssid='%s'", ssid);

    /* Save WiFi creds only (stock management is separate) */
    if (strlen(ssid) > 0 && strlen(pass) > 0) {
        app_wifi_save_sta_creds(ssid, pass);
    }

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "OK", 2);

    if (strlen(ssid) > 0 && strlen(pass) > 0) {
        app_event_post(APP_EVENT_CRED_SAVED, NULL, 0);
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

static const httpd_uri_t uri_stock_add = {
    .uri = "/stock_add",
    .method = HTTP_POST,
    .handler = stock_add_handler,
};

static const httpd_uri_t uri_stock_remove = {
    .uri = "/stock_remove",
    .method = HTTP_POST,
    .handler = stock_remove_handler,
};

static const httpd_uri_t uri_stock_list = {
    .uri = "/stock_list",
    .method = HTTP_GET,
    .handler = stock_list_handler,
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
    httpd_register_uri_handler(server, &uri_stock_add);
    httpd_register_uri_handler(server, &uri_stock_remove);
    httpd_register_uri_handler(server, &uri_stock_list);

    ESP_LOGI(TAG, "Web server started at http://192.168.4.1:%d", WEB_PORT);
    return ESP_OK;
}
