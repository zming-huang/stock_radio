/*
 * stock_radio — ESP32-S3 Waveshare ePaper 1.54" Stock Market + Network Radio
 *
 * Phase 1: Project skeleton with EPD display, audio I2S, touch input, event bus
 * Phase 2: Stock data fetching + display (qt.gtimg.cn)
 * Phase 3: Web server + NVS for phone configuration
 * Phase 4: Radio streaming (HTTP → MP3 → I2S)
 * Phase 5: Polish, deep sleep, finishing touches
 */

#include <stdio.h>
#include <string.h>
#include <esp_log.h>
#include <esp_err.h>
#include <nvs_flash.h>
#include <esp_event.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "user_config.h"
#include "app_event.h"
#include "app_display.h"
#include "app_input.h"
#include "app_stock.h"
#include "app_radio.h"
#include "app_wifi.h"
#include "app_web.h"
#include "board_power.h"
#include "i2c_bsp.h"
#include "es8311_codec.h"
#include "ft6336_touch.h"

#define TAG "main"

/* Forward declaration */
static void on_mode_switch(void *arg, esp_event_base_t base, int32_t id, void *data);

void app_main(void) {
    ESP_LOGI(TAG, "=== stock_radio v%s ===", "0.1.0");

    /* ---- 1. Init NVS ---- */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS...");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* ---- 2. Init event loop ---- */
    ESP_ERROR_CHECK(app_event_init());

    /* ---- 3. Init WiFi (SoftAP + STA) ---- */
    ESP_ERROR_CHECK(app_wifi_init());

    /* ---- 4. Init power control ---- */
    ESP_ERROR_CHECK(board_power_init(EPD_PWR_PIN, AUDIO_PWR_EN_PIN, VBAT_PWR_EN_PIN));

    /* ---- 5. Init I2C bus ---- */
    i2c_master_bus_handle_t i2c_bus;
    ESP_ERROR_CHECK(i2c_bsp_init(&i2c_bus, I2C_SDA_PIN, I2C_SCL_PIN, I2C_CLOCK_HZ));

    /* ---- 6. Init touch controller ---- */
    ESP_ERROR_CHECK(ft6336_touch_init(i2c_bus));

    /* ---- 7. Init ES8311 audio codec ---- */
    es8311_codec_config_t codec_cfg = {
        .i2c_bus     = i2c_bus,
        .i2c_addr    = CODEC_ES8311_ADDR,
        .sample_rate = AUDIO_SAMPLE_RATE,
        .mclk_pin    = AUDIO_I2S_MCLK_PIN,
        .bclk_pin    = AUDIO_I2S_BCLK_PIN,
        .ws_pin      = AUDIO_I2S_WS_PIN,
        .dout_pin    = AUDIO_I2S_DOUT_PIN,
        .din_pin     = AUDIO_I2S_DIN_PIN,
        .pa_pin      = AUDIO_PA_EN_PIN,
    };
    ret = es8311_codec_init(&codec_cfg);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ES8311 init failed (non-fatal): %s", esp_err_to_name(ret));
    }

    /* ---- 8. Init display ---- */
    ESP_ERROR_CHECK(app_display_init());

    /* ---- 9. Init web server (on 192.168.4.1:8080) ---- */
    ret = app_web_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Web server init failed (non-fatal): %s", esp_err_to_name(ret));
    }

    /* ---- 10. Load saved stock codes from NVS ---- */
    char saved_codes[256] = {0};
    if (app_wifi_load_stock_codes(saved_codes, sizeof(saved_codes)) == ESP_OK) {
        app_stock_set_codes(saved_codes);
        ESP_LOGI(TAG, "Loaded saved stock codes: '%s'", saved_codes);
    }

    /* ---- 11. Init application modules ---- */
    ESP_ERROR_CHECK(app_stock_init());
    ESP_ERROR_CHECK(app_radio_init());

    /* ---- 12. Init input (button + touch) ---- */
    ESP_ERROR_CHECK(app_input_init());

    /* ---- 13. Register event handlers ---- */
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_MODE_SWITCH, on_mode_switch, NULL));

    /* ---- 14. Start with stock mode ---- */
    app_stock_start();

    /* Register mode switch handler for touch events */
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_BUTTON_PRESS, on_mode_switch, NULL));
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_TOUCH_TAP, on_mode_switch, NULL));

    /* Show splash with AP info */
    char subtitle[64];
    snprintf(subtitle, sizeof(subtitle), "%s :8080", app_wifi_ap_ip());
    app_display_show_splash(
        "StockRadio",
        subtitle
    );

    ESP_LOGI(TAG, "System ready. Mode: %d, AP_IP: %s", app_input_get_mode(), app_wifi_ap_ip());

    /* Main loop — keep idle, everything is event-driven */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ---- Event handlers ---- */

static void on_mode_switch(void *arg, esp_event_base_t base, int32_t id, void *data) {
    app_mode_t new_mode;

    if (id == APP_EVENT_TOUCH_TAP) {
        /* Touch tap cycles mode */
        app_mode_t current = app_input_get_mode();
        new_mode = (current + 1) % APP_MODE_COUNT;
        app_input_set_mode(new_mode);
    } else if (id == APP_EVENT_BUTTON_PRESS) {
        new_mode = app_input_get_mode();
    } else {
        new_mode = app_input_get_mode();
    }

    ESP_LOGI(TAG, "Switching to mode %d", new_mode);

    /* Stop current mode */
    switch (new_mode) {
        case APP_MODE_STOCK:
            app_radio_stop();
            app_stock_start();
            break;
        case APP_MODE_RADIO:
            app_stock_stop();
            app_radio_start();
            break;
        default:
            break;
    }
}
