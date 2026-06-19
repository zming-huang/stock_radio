#include "es8311_codec.h"
#include "i2c_bsp.h"

#include <esp_log.h>
#include <esp_err.h>
#include <driver/i2c_master.h>
#include <driver/gpio.h>
#include <driver/i2s_std.h>
#include <freertos/FreeRTOS.h>

#define TAG "ES8311"

/* ES8311 register map (relevant registers) */
#define ES8311_RESET_REG00      0x00
#define ES8311_CLK_MANAGER      0x01
#define ES8311_CLK_MANAGER2     0x02
#define ES8311_ADC_DAC_POWER    0x0E
#define ES8311_SDPIN            0x0C
#define ES8311_SDOUT            0x0D
#define ES8311_LR_ADC_VOL       0x14
#define ES8311_LR_DAC_VOL       0x16
#define ES8311_DAC_VOICE        0x17
#define ES8311_ADC_VOICE        0x18
#define ES8311_DAC_MUTE         0x1A
#define ES8311_ADC_MUTE         0x1B

/* I2C transaction timeout */
#define I2C_TIMEOUT_MS           100

/* Default I2S config for ES8311 */
#define ES8311_I2S_NUM          I2S_NUM_0

static i2c_master_dev_handle_t s_codec_dev = NULL;
static uint8_t s_volume = 70;
static bool s_inited = false;
static int s_pa_pin = -1;

/* ---- I2C register helpers (thread-safe via i2c_bsp mutex) ---- */
static esp_err_t es8311_write_reg(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = { reg, val };
    return i2c_bsp_transmit(s_codec_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

static esp_err_t es8311_read_reg(uint8_t reg, uint8_t *val) {
    return i2c_bsp_transmit_receive(s_codec_dev, &reg, 1, val, 1, I2C_TIMEOUT_MS);
}

/* ---- Initialization sequence ---- */
esp_err_t es8311_codec_init(const es8311_codec_config_t *config) {
    assert(config);
    s_pa_pin = config->pa_pin;

    /* Add I2C device */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = config->i2c_addr,
        .scl_speed_hz = 400000,
    };
    esp_err_t ret = i2c_master_bus_add_device(config->i2c_bus, &dev_cfg, &s_codec_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add ES8311 I2C device: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Verify chip ID (accept 0x00 as some ES8311 clones/revisions differ) */
    uint8_t chip_id = 0;
    ret = es8311_read_reg(0x01, &chip_id);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 not responding (err=%s)", esp_err_to_name(ret));
        return ret;
    }
    if (chip_id != 0x30 && chip_id != 0x31) {
        ESP_LOGW(TAG, "ES8311 chip_id=0x%02X (unexpected, continuing)", chip_id);
    } else {
        ESP_LOGI(TAG, "ES8311 found, chip_id=0x%02X", chip_id);
    }

    /* Reset */
    es8311_write_reg(ES8311_RESET_REG00, 0x3F);
    vTaskDelay(pdMS_TO_TICKS(10));
    es8311_write_reg(ES8311_RESET_REG00, 0x00);

    /* Clock config for 24kHz: MCLK=12.288MHz, BCLK=1.536MHz */
    es8311_write_reg(0x03, 0x10);   /* MCLK divider: 1 */
    es8311_write_reg(0x04, 0x00);   /* SCLK divider */
    es8311_write_reg(0x05, 0x00);   /* SCLK_DIV */
    es8311_write_reg(0x06, 0x00);   /* LRCK divider */
    es8311_write_reg(0x07, 0x00);   /* LRCK_DIV */
    es8311_write_reg(ES8311_CLK_MANAGER, 0x30);   /* enable clocks */
    es8311_write_reg(ES8311_CLK_MANAGER2, 0x00);

    /* I2S format: I2S 16-bit */
    es8311_write_reg(ES8311_SDPIN, 0x00);   /* I2S format, 16-bit */
    es8311_write_reg(ES8311_SDOUT, 0x00);   /* I2S format, 16-bit */

    /* Power up DAC & ADC */
    es8311_write_reg(ES8311_ADC_DAC_POWER, 0x06);   /* DAC and ADC power up */
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Volume settings */
    es8311_write_reg(ES8311_LR_DAC_VOL, 0x50);   /* DAC volume 0dB */
    es8311_write_reg(ES8311_DAC_VOICE, 0x00);     /* no boost */
    es8311_write_reg(0x2E, 0x00);   /* DAC soft mute off */

    /* Unmute DAC */
    es8311_write_reg(ES8311_DAC_MUTE, 0x00);
    es8311_write_reg(ES8311_ADC_MUTE, 0x02);   /* mute ADC */

    /* PA enable pin */
    if (s_pa_pin >= 0) {
        gpio_config_t pa_conf = {
            .intr_type = GPIO_INTR_DISABLE,
            .mode = GPIO_MODE_OUTPUT,
            .pin_bit_mask = (1ULL << s_pa_pin),
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&pa_conf);
        gpio_set_level(s_pa_pin, 0);   /* PA off initially */
    }

    s_inited = true;
    es8311_codec_set_volume(70);
    ESP_LOGI(TAG, "ES8311 initialized (rate=%d Hz)", config->sample_rate);
    return ESP_OK;
}

esp_err_t es8311_codec_set_volume(uint8_t volume) {
    if (volume > 100) volume = 100;
    s_volume = volume;

    /* Map 0-100 to DAC volume register (0x50=0dB down to 0x00=-60dB) */
    uint8_t dac_vol = (uint8_t)((uint32_t)volume * 0x50 / 100);
    if (dac_vol > 0x50) dac_vol = 0x50;

    esp_err_t ret = es8311_write_reg(ES8311_LR_DAC_VOL, dac_vol);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Volume set to %d%% (reg=0x%02X)", volume, dac_vol);
    }
    return ret;
}

uint8_t es8311_codec_get_volume(void) {
    return s_volume;
}

esp_err_t es8311_codec_mute(bool mute) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;

    if (mute) {
        gpio_set_level(s_pa_pin, 0);
        return es8311_write_reg(ES8311_DAC_MUTE, 0x02);  /* soft mute */
    } else {
        gpio_set_level(s_pa_pin, 1);
        return es8311_write_reg(ES8311_DAC_MUTE, 0x00);  /* un-mute */
    }
}
