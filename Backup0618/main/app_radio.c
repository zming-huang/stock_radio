#include "app_radio.h"
#include "app_display.h"
#include "app_event.h"
#include "es8311_codec.h"
#include "i2c_bsp.h"
#include "board_power.h"
#include "user_config.h"

#include <esp_log.h>
#include <driver/i2s_std.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "AppRadio"

static bool s_radio_active = false;
static i2s_chan_handle_t s_i2s_tx_handle = NULL;

/* Default radio station */
static const char *s_station_name = "Radio";

esp_err_t app_radio_init(void) {
    /* ---- Initialize I2S for audio output ---- */
    i2s_chan_config_t chan_cfg = {
        .id = I2S_NUM_0,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = 6,
        .dma_frame_num = 256,
        .auto_clear = true,
    };
    esp_err_t ret = i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S channel creation failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* I2S standard config: I2S Philips, 16-bit, mono */
    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = AUDIO_SAMPLE_RATE,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = {
            .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
            .slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT,
            .slot_mode = I2S_SLOT_MODE_MONO,
            .slot_mask = I2S_STD_SLOT_LEFT,
            .ws_width = 16,
            .ws_pol = false,
            .bit_shift = false,
            .left_align = false,
            .big_endian = false,
            .bit_order_lsb = false,
        },
        .gpio_cfg = {
            .mclk = AUDIO_I2S_MCLK_PIN,
            .bclk = AUDIO_I2S_BCLK_PIN,
            .ws   = AUDIO_I2S_WS_PIN,
            .dout = AUDIO_I2S_DOUT_PIN,
            .din  = AUDIO_I2S_DIN_PIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv  = false,
            },
        },
    };
    ret = i2s_channel_init_std_mode(s_i2s_tx_handle, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S std mode init failed: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx_handle);
        s_i2s_tx_handle = NULL;
        return ret;
    }

    /* Enable I2S TX channel */
    ret = i2s_channel_enable(s_i2s_tx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S channel enable failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Radio module initialized (I2S ready, rate=%d Hz)", AUDIO_SAMPLE_RATE);
    /* Phase 3: initialize HTTP stream reader + MP3 decoder */
    return ESP_OK;
}

void app_radio_start(void) {
    if (s_radio_active) return;
    s_radio_active = true;

    ESP_LOGI(TAG, "Radio mode started");

    /* Power on audio */
    board_power_audio_on();
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Unmute codec */
    es8311_codec_mute(false);

    /* Show radio screen */
    app_display_radio_show(s_station_name, "192.168.4.1:8080");

    /* Phase 3: start HTTP streaming + MP3 decode task */
}

void app_radio_stop(void) {
    if (!s_radio_active) return;
    s_radio_active = false;

    ESP_LOGI(TAG, "Radio mode stopped");

    /* Mute and power down audio */
    es8311_codec_mute(true);
    board_power_audio_off();

    /* Phase 3: stop HTTP stream + MP3 decode task */
}
