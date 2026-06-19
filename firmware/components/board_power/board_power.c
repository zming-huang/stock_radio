#include "board_power.h"

#include <esp_log.h>
#include <driver/gpio.h>

#define TAG "BoardPower"

static uint8_t s_epd_pwr = 0;
static uint8_t s_audio_pwr = 0;
static uint8_t s_vbat_pwr = 0;
static bool    s_inited = false;

esp_err_t board_power_init(uint8_t epd_pwr_pin, uint8_t audio_pwr_pin, uint8_t vbat_pwr_pin) {
    s_epd_pwr = epd_pwr_pin;
    s_audio_pwr = audio_pwr_pin;
    s_vbat_pwr = vbat_pwr_pin;

    /* Configure all power GPIOs as outputs */
    const uint64_t mask = (1ULL << s_epd_pwr) | (1ULL << s_audio_pwr) | (1ULL << s_vbat_pwr);
    gpio_config_t conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = mask,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&conf));

    /* Start with everything OFF (safe state) */
    gpio_set_level(s_epd_pwr, 1);    /* EPD_PWR active LOW */
    gpio_set_level(s_audio_pwr, 1);   /* AUDIO_PWR active LOW */
    gpio_set_level(s_vbat_pwr, 0);    /* VBAT_PWR active HIGH */

    s_inited = true;
    ESP_LOGI(TAG, "Power GPIOs initialized (EPD=%d, AUDIO=%d, VBAT=%d)",
             s_epd_pwr, s_audio_pwr, s_vbat_pwr);
    return ESP_OK;
}

void board_power_epd_on(void) {
    if (!s_inited) return;
    gpio_set_level(s_epd_pwr, 0);   /* active LOW */
    ESP_LOGD(TAG, "EPD power ON");
}

void board_power_epd_off(void) {
    if (!s_inited) return;
    gpio_set_level(s_epd_pwr, 1);   /* active LOW */
    ESP_LOGD(TAG, "EPD power OFF");
}

void board_power_audio_on(void) {
    if (!s_inited) return;
    gpio_set_level(s_audio_pwr, 0); /* active LOW */
    ESP_LOGI(TAG, "Audio power ON (GPIO%d=0)", s_audio_pwr);
}

void board_power_audio_off(void) {
    if (!s_inited) return;
    gpio_set_level(s_audio_pwr, 1); /* active LOW */
    ESP_LOGD(TAG, "Audio power OFF");
}

void board_power_vbat_on(void) {
    if (!s_inited) return;
    gpio_set_level(s_vbat_pwr, 1);  /* active HIGH */
}

void board_power_vbat_off(void) {
    if (!s_inited) return;
    gpio_set_level(s_vbat_pwr, 0);  /* active HIGH */
}
