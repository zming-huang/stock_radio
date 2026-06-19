#ifndef BOARD_POWER_H
#define BOARD_POWER_H

#include <stdint.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize power control GPIOs
 * 
 * @param epd_pwr_pin    EPD power enable pin (active LOW)
 * @param audio_pwr_pin  Audio power enable pin (active LOW)
 * @param vbat_pwr_pin   VBAT measurement enable pin (active HIGH)
 */
esp_err_t board_power_init(uint8_t epd_pwr_pin, uint8_t audio_pwr_pin, uint8_t vbat_pwr_pin);

/**
 * @brief Turn EPD power ON
 */
void board_power_epd_on(void);

/**
 * @brief Turn EPD power OFF
 */
void board_power_epd_off(void);

/**
 * @brief Turn Audio power ON
 */
void board_power_audio_on(void);

/**
 * @brief Turn Audio power OFF
 */
void board_power_audio_off(void);

/**
 * @brief Turn VBAT measurement ON
 */
void board_power_vbat_on(void);

/**
 * @brief Turn VBAT measurement OFF
 */
void board_power_vbat_off(void);

#ifdef __cplusplus
}
#endif

#endif /* BOARD_POWER_H */
