#ifndef ES8311_CODEC_H
#define ES8311_CODEC_H

#include <stdint.h>
#include <esp_err.h>
#include <driver/i2c_master.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ES8311 I2C address (ADDR=LOW → 0x18, ADDR=HIGH → 0x19) */
#define ES8311_I2C_ADDR         0x18
#define ES8311_I2C_ADDR_ALT    0x19

/**
 * @brief Audio codec configuration
 */
typedef struct {
    i2c_master_bus_handle_t i2c_bus;    /* I2C bus handle */
    int                     i2c_addr;   /* I2C address (usually 0x18) */
    int                     sample_rate;/* Sample rate (24000) */
    uint8_t                 mclk_pin;   /* MCLK GPIO */
    uint8_t                 bclk_pin;   /* BCLK GPIO */
    uint8_t                 ws_pin;     /* WS/LRCLK GPIO */
    uint8_t                 dout_pin;   /* I2S data out (to codec) */
    uint8_t                 din_pin;    /* I2S data in (from codec) */
    uint8_t                 pa_pin;     /* PA enable pin */
} es8311_codec_config_t;

/**
 * @brief Initialize the ES8311 audio codec
 * 
 * Configures I2S interface and ES8311 registers for playback.
 * 
 * @param config Codec configuration
 * @return esp_err_t ESP_OK on success
 */
esp_err_t es8311_codec_init(const es8311_codec_config_t *config);

/**
 * @brief Set ES8311 output volume
 * 
 * @param volume Volume level (0-100)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t es8311_codec_set_volume(uint8_t volume);

/**
 * @brief Get current volume
 * 
 * @return uint8_t Current volume (0-100)
 */
uint8_t es8311_codec_get_volume(void);

/**
 * @brief Mute/unmute the codec output
 * 
 * @param mute true to mute, false to unmute
 * @return esp_err_t ESP_OK on success
 */
esp_err_t es8311_codec_mute(bool mute);

#ifdef __cplusplus
}
#endif

#endif /* ES8311_CODEC_H */
