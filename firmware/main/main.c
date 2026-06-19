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
#include <stdlib.h>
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
#include "app_stock_chart.h"
#include "app_radio.h"
#include "app_wifi.h"
#include "app_web.h"
#include "board_power.h"
#include "i2c_bsp.h"
#include "es8311_codec.h"
#include "ft6336_touch.h"
#include "epaper_driver.h"

#include <driver/i2s_std.h>

#define TAG "main"
#define I2S_HAL_TAG "I2S_HAL"

/* Global I2S TX handle — singleton, created once at boot */
i2s_chan_handle_t g_i2s_tx_handle = NULL;

/* Forward declarations */
static void on_mode_switch(void *arg, esp_event_base_t base, int32_t id, void *data);
static void on_stock_switch(void *arg, esp_event_base_t base, int32_t id, void *data);
static void on_cred_saved(void *arg, esp_event_base_t base, int32_t id, void *data);
static void on_radio_meta(void *arg, esp_event_base_t base, int32_t id, void *data);

/*
 * Start I2S on I2S_NUM_0 with MCLK output on GPIO14.
 * ES8311 requires MCLK to be active before its I2C registers become accessible.
 * The XiaoZhi project uses this same approach — I2S MCLK enabled BEFORE codec probe.
 *
 * Singleton architecture (Phase 4 repair):
 *   - I2S channel created ONCE at boot
 *   - After codec probe, channel is DISABLED but NOT destroyed
 *   - Radio mode:  i2s_channel_enable() / i2s_channel_disable() only
 *   - Sample rate reconfigured via i2s_channel_reconfig_std_clock()
 *
 * Stores handle in global g_i2s_tx_handle. Returns true on success.
 */
static bool start_i2s_mclk(void) {
    i2s_chan_handle_t rx_handle = NULL;
    g_i2s_tx_handle = NULL;

    i2s_chan_config_t chan_cfg = {
        .id = I2S_NUM_0,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = 2,
        .dma_frame_num = 64,
        .auto_clear_after_cb = true,
        .auto_clear_before_cb = false,
        .intr_priority = 0,
    };
    esp_err_t ret = i2s_new_channel(&chan_cfg, &g_i2s_tx_handle, &rx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(I2S_HAL_TAG, "Channel creation failed: %s", esp_err_to_name(ret));
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = AUDIO_SAMPLE_RATE,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = {
            .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
            .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
            .slot_mode = I2S_SLOT_MODE_MONO,
            .slot_mask = I2S_STD_SLOT_LEFT,
            .ws_width = I2S_DATA_BIT_WIDTH_16BIT,
            .ws_pol = false,
            .bit_shift = true,
        },
        .gpio_cfg = {
            .mclk = AUDIO_I2S_MCLK_PIN,
            .bclk = AUDIO_I2S_BCLK_PIN,
            .ws = AUDIO_I2S_WS_PIN,
            .dout = AUDIO_I2S_DOUT_PIN,
            .din = AUDIO_I2S_DIN_PIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ret = i2s_channel_init_std_mode(g_i2s_tx_handle, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(I2S_HAL_TAG, "Std mode init failed: %s", esp_err_to_name(ret));
        i2s_del_channel(g_i2s_tx_handle);
        g_i2s_tx_handle = NULL;
        return false;
    }

    ret = i2s_channel_enable(g_i2s_tx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(I2S_HAL_TAG, "Enable failed: %s", esp_err_to_name(ret));
        i2s_del_channel(g_i2s_tx_handle);
        g_i2s_tx_handle = NULL;
        return false;
    }

    ESP_LOGI(I2S_HAL_TAG, "Single Instance Initialized Successfully. Handle locked.");
    ESP_LOGI(I2S_HAL_TAG, "MCLK on GPIO%d @ %.1f MHz", AUDIO_I2S_MCLK_PIN,
             (float)AUDIO_SAMPLE_RATE * 512 / 1000000);

    /* Write dummy silence to start BCLK+WS transitions (ES8311 needs them) */
    uint8_t silence[128] = {0};
    size_t bytes_written = 0;
    ret = i2s_channel_write(g_i2s_tx_handle, silence, sizeof(silence), &bytes_written, 100);
    if (ret == ESP_OK) {
        ESP_LOGI(I2S_HAL_TAG, "BCLK+WS started (%u bytes silence written)", bytes_written);
    } else {
        ESP_LOGW(I2S_HAL_TAG, "Silence write returned %s", esp_err_to_name(ret));
    }

    return true;
}

/*
 * Probe ES8311 at a specific 7-bit I2C address.
 * Called AFTER MCLK is already running.
 */
static bool probe_es8311_addr(i2c_master_bus_handle_t bus, uint8_t addr) {
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,  /* slower speed for reliable probe */
    };
    i2c_master_dev_handle_t probe_dev;
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &probe_dev);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "ES8311 0x%02X: add_device %s", addr, esp_err_to_name(err));
        return false;
    }

    /* Verify device responds */
    uint8_t reg0 = 0;
    uint8_t reg_addr = 0x00;
    err = i2c_master_transmit_receive(probe_dev, &reg_addr, 1, &reg0, 1, 100);
    bool ok = (err == ESP_OK);
    ESP_LOGI(TAG, "ES8311 probe 0x%02X: err=%s reg0=0x%02X %s",
             addr, esp_err_to_name(err), reg0, ok ? "FOUND" : "not found");
    i2c_master_bus_rm_device(probe_dev);
    return ok;
}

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

    /* ---- Power on audio codec BEFORE I2C init ---- */
    /* Full power-up sequence: toggle off→on to ensure clean POR state */
    board_power_audio_off();                          /* ensure off first */
    vTaskDelay(pdMS_TO_TICKS(20));
    board_power_audio_on();                           /* GPIO42 = LOW → power ON */
    vTaskDelay(pdMS_TO_TICKS(300));                  /* allow power rail + XTAL to stabilize */

    /* ---- 5. Init I2C bus ---- */
    i2c_master_bus_handle_t i2c_bus;
    ESP_ERROR_CHECK(i2c_bsp_init(&i2c_bus, I2C_SDA_PIN, I2C_SCL_PIN, I2C_CLOCK_HZ));

    /* ---- 6. Init touch controller ---- */
    ESP_ERROR_CHECK(ft6336_touch_init(i2c_bus));

    /* ---- 7. ES8311 audio codec probe (with I2S MCLK active) ---- *
     * ES8311 requires MCLK before its I2C registers respond (verified:
     * chip ACKs but registers read 0x00 without MCLK).
     * Start I2S in std mode to generate 12.288 MHz MCLK on GPIO14.
     * This aligns with the XiaoZhi project (78/xiaozhi-esp32). */
    {
        uint8_t codec_addr = CODEC_ES8311_ADDR;
        bool codec_found = false;

        /* Start I2S singleton to enable MCLK output for codec probe */
        if (start_i2s_mclk()) {
            /* Keep BCLK+WS running continuously while probing (ES8311 needs them) */
            uint8_t *silence = (uint8_t *)heap_caps_malloc(512, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (!silence) silence = (uint8_t *)malloc(512);
            memset(silence, 0, 512);
            for (int retry = 0; retry < 2 && !codec_found; retry++) {
                size_t written = 0;
                i2s_channel_write(g_i2s_tx_handle, silence, 512, &written, 50);
                vTaskDelay(pdMS_TO_TICKS(100));

                if (retry == 0) {
                    codec_found = probe_es8311_addr(i2c_bus, CODEC_ES8311_ADDR);
                } else {
                    codec_found = probe_es8311_addr(i2c_bus, codec_addr);
                }

                if (!codec_found && retry == 1) {
                    codec_found = probe_es8311_addr(i2c_bus, ES8311_I2C_ADDR_ALT);
                    if (codec_found) codec_addr = ES8311_I2C_ADDR_ALT;
                }
            }
            free(silence);
        } else {
            ESP_LOGW(TAG, "Could not start MCLK — probing anyway");
            codec_found = probe_es8311_addr(i2c_bus, CODEC_ES8311_ADDR);
            if (!codec_found) {
                codec_found = probe_es8311_addr(i2c_bus, ES8311_I2C_ADDR_ALT);
                if (codec_found) codec_addr = ES8311_I2C_ADDR_ALT;
            }
        }

        /* Full init with the working address (MCLK must be running) */
        es8311_codec_config_t codec_cfg = {
            .i2c_bus     = i2c_bus,
            .i2c_addr    = codec_addr,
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

        /* Disable I2S channel — keep handle alive for radio mode */
        if (g_i2s_tx_handle) {
            i2s_channel_disable(g_i2s_tx_handle);
            ESP_LOGI(I2S_HAL_TAG, "I2S channel disabled after codec probe. Handle preserved.");
        }
    }

    /* ---- 8. Init display ---- */
    ESP_ERROR_CHECK(app_display_init());

    /* ---- Show splash on boot ---- */
    app_display_show_splash("StockRadio", "Connecting WiFi...");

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
    ESP_ERROR_CHECK(app_stock_chart_init());
    ESP_ERROR_CHECK(app_radio_init());

    /* ---- 12. Init input (button + touch) ---- */
    ESP_ERROR_CHECK(app_input_init());

    /* ---- 13. Register event handlers ---- */
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_STOCK_NEXT, on_stock_switch, NULL));
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_STOCK_PREV, on_stock_switch, NULL));
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_CRED_SAVED, on_cred_saved, NULL));

    /* ---- 14. Start stock modules (always, debug WiFi fallback exists) ---- */
    app_stock_start();
    app_stock_chart_start();

    /* Mode switch events:
     * - APP_EVENT_MODE_SWITCH: long-press on touch (primary)
     * - APP_EVENT_BUTTON_PRESS: BOOT button (alternative)
     * - APP_EVENT_TOUCH_TAP:   tap on touch (future use — currently no-op for mode) */
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_MODE_SWITCH, on_mode_switch, NULL));
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_BUTTON_PRESS, on_mode_switch, NULL));
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_TOUCH_TAP, on_mode_switch, NULL));
    ESP_ERROR_CHECK(app_event_register(APP_EVENT_RADIO_META_UPDATE, on_radio_meta, NULL));

    ESP_LOGI(TAG, "System ready. WiFiState=%d, AP_IP: %s",
             app_wifi_get_state(), app_wifi_ap_ip());

    /* Main loop — keep idle, everything is event-driven */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ---- Event handlers ---- */

/* ---- Stock switch handler (left/right swipe) ---- */
static void on_stock_switch(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    /* Only switch if in stock mode */
    if (app_input_get_mode() != APP_MODE_STOCK) return;

    int new_idx;
    if (id == APP_EVENT_STOCK_NEXT) {
        new_idx = app_stock_switch_next();
    } else {
        new_idx = app_stock_switch_prev();
    }

    if (new_idx < 0) {
        ESP_LOGD(TAG, "Stock switch skipped (single stock or error)");
        return;
    }

    const char *code = app_stock_get_code(new_idx);
    if (!code) return;

    ESP_LOGI(TAG, "Stock switch to #%d: '%s'", new_idx, code);

    /* Sync code to price and chart modules */
    app_stock_chart_set_code(code);

    /* Full refresh to clear EPD ghosting from previous stock */
    app_display_refresh_full();

    /* Show header with new stock code and placeholder price */
    app_display_stock_show_header(code, "");

    /* Trigger immediate fetch for price and chart */
    app_stock_fetch_now();
    app_stock_chart_fetch_now();
}

/* ---- Credentials saved handler (web config → switch to APSTA) ---- */
static void on_cred_saved(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ESP_LOGI(TAG, "Credentials saved — switching to APSTA mode");

    /* Read saved creds from NVS */
    nvs_handle_t nvs;
    char ssid[33] = {0}, pass[65] = {0};
    if (nvs_open("stock_radio", NVS_READONLY, &nvs) == ESP_OK) {
        size_t len = sizeof(ssid);
        nvs_get_str(nvs, "sta_ssid", ssid, &len);
        len = sizeof(pass);
        nvs_get_str(nvs, "sta_pass", pass, &len);
        nvs_close(nvs);
    }

    if (strlen(ssid) == 0) {
        ESP_LOGW(TAG, "No saved SSID found — skipping APSTA switch");
        return;
    }

    /* Switch WiFi from AP-only to APSTA and connect */
    esp_err_t ret = app_wifi_switch_to_apsta(ssid, pass);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to switch to APSTA: %s", esp_err_to_name(ret));
        return;
    }

    /* Reload stock codes from NVS */
    char saved_codes[256] = {0};
    if (app_wifi_load_stock_codes(saved_codes, sizeof(saved_codes)) == ESP_OK) {
        app_stock_set_codes(saved_codes);
    }

    /* Start stock + chart modules (they were not started in NO_CRED state) */
    app_stock_start();
    app_stock_chart_start();

    /* Show that we're connecting */
    app_display_show_splash("StockRadio", "Connecting...");

    ESP_LOGI(TAG, "APSTA switched — connecting to '%s'", ssid);
}

static void on_radio_meta(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const char *track = (const char *)data;
    if (track && strlen(track) > 0) {
        app_display_radio_update_track(track);
    }
}

static void on_mode_switch(void *arg, esp_event_base_t base, int32_t id, void *data) {
    app_mode_t new_mode;

    if (id == APP_EVENT_MODE_SWITCH) {
        /* Long press — cycle mode */
        app_mode_t current = app_input_get_mode();
        new_mode = (current + 1) % APP_MODE_COUNT;
        app_input_set_mode(new_mode);
        ESP_LOGI(TAG, "Long press detected. Switching to %s mode.",
                 new_mode == APP_MODE_RADIO ? "RADIO" : "STOCK");
    } else if (id == APP_EVENT_BUTTON_PRESS) {
        /* BOOT button — mode already set by input task */
        new_mode = app_input_get_mode();
    } else {
        /* APP_EVENT_TOUCH_TAP — not a mode switch event, ignore */
        return;
    }

    /* Transition to new mode */
    switch (new_mode) {
        case APP_MODE_STOCK:
            ESP_LOGI(TAG, "Suspending radio pipeline.");
            app_radio_stop();
            ESP_LOGI(TAG, "Starting stock worker, clearing timers.");
            app_stock_start();
            app_stock_chart_start();
            ESP_LOGI(TAG, "EPD triggering full refresh to clear artifacts.");
            app_display_refresh_full();
            {
                const char *code = app_stock_get_current_code();
                if (code) {
                    app_display_stock_show_header(code, "");
                    app_stock_fetch_now();
                    app_stock_chart_fetch_now();
                }
            }
            break;
        case APP_MODE_RADIO:
            ESP_LOGI(TAG, "Suspending stock fetching worker.");
            app_stock_stop();
            app_stock_chart_stop();
            ESP_LOGI(TAG, "EPD triggering full refresh to clear stock artifacts.");
            app_display_refresh_full();
            app_display_radio_connecting(app_radio_get_station_name(),
                                         app_wifi_sta_is_connected()
                                            ? "Connecting..."
                                            : "Connecting WiFi...");
            app_display_radio_update_volume(app_radio_get_volume());
            {
                int total = 0;
                int idx = app_radio_get_station(&total);
                app_display_radio_update_nav(idx, total);
            }
            ESP_LOGI(TAG, "Custom pipeline active. Buffer charging...");
            app_radio_start();
            break;
        default:
            break;
    }
}
