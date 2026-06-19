#ifndef USER_CONFIG_H
#define USER_CONFIG_H

#include <driver/gpio.h>
#include <hal/spi_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========================
 *  Board: Waveshare ESP32-S3-Touch-ePaper-1.54 V2
 *  SoC:   ESP32-S3-PICO-1-N8R8 (8MB Flash + 8MB PSRAM)
 *  Display: 200×200 B/W EPD
 * ======================== */

/* ---- EPD SPI (SPI3_HOST) ---- */
#define EPD_SPI_HOST        SPI3_HOST
#define EPD_MOSI_PIN        GPIO_NUM_13
#define EPD_SCLK_PIN        GPIO_NUM_12
#define EPD_CS_PIN          GPIO_NUM_11
#define EPD_DC_PIN          GPIO_NUM_10
#define EPD_RST_PIN         GPIO_NUM_9
#define EPD_BUSY_PIN        GPIO_NUM_8

#define EPD_WIDTH           200
#define EPD_HEIGHT          200
#define EPD_BUFFER_SIZE     (EPD_WIDTH * EPD_HEIGHT / 8)  /* 5000 bytes */

/* ---- EPD Power (active LOW) ---- */
#define EPD_PWR_PIN         GPIO_NUM_6

/* ---- I2C Shared Bus ---- */
#define I2C_MASTER_PORT     I2C_NUM_0
#define I2C_SDA_PIN         GPIO_NUM_47
#define I2C_SCL_PIN         GPIO_NUM_48
#define I2C_CLOCK_HZ        400000
#define I2C_MASTER_NUM      0

/* I2C device addresses */
#define TOUCH_FT6336_ADDR   0x38      /* FT6336 touch controller */
#define CODEC_ES8311_ADDR   0x18      /* ES8311 audio codec */
#define RTC_PCF85063_ADDR   0x51      /* PCF85063 RTC */
#define SENSOR_SHTC3_ADDR   0x70      /* SHTC3 temp/humidity */

/* ---- I2S Audio (ES8311) ---- */
#define AUDIO_I2S_MCLK_PIN  GPIO_NUM_14
#define AUDIO_I2S_WS_PIN    GPIO_NUM_38
#define AUDIO_I2S_BCLK_PIN  GPIO_NUM_15
#define AUDIO_I2S_DIN_PIN   GPIO_NUM_16    /* ES8311 ADC data */
#define AUDIO_I2S_DOUT_PIN  GPIO_NUM_45    /* ES8311 DAC data */

/* Speaker PA Enable (active HIGH) */
#define AUDIO_PA_EN_PIN     GPIO_NUM_46

/* Audio power (active LOW — corrected in v1.1) */
#define AUDIO_PWR_EN_PIN    GPIO_NUM_42

/* ---- Touch ---- */
#define TOUCH_FT6336_INT_PIN GPIO_NUM_21    /* FT6336 interrupt */
#define TOUCH_FT6336_RST_PIN GPIO_NUM_7     /* EPD TP_RST (shared with touch) */

/* ---- SD Card (SDMMC 1-bit) ---- */
#define SD_CMD_PIN          GPIO_NUM_39
#define SD_CLK_PIN          GPIO_NUM_40
#define SD_D0_PIN           GPIO_NUM_41

/* ---- VBAT sense ---- */
#define VBAT_ADC_PIN        GPIO_NUM_18
#define VBAT_PWR_EN_PIN     GPIO_NUM_17    /* VBAT measurement enable */

/* ---- Boot button ---- */
#define BOOT_BUTTON_PIN     GPIO_NUM_0

/* ---- LED (onboard, active LOW) ---- */
#define LED_PIN             GPIO_NUM_3

/* ---- Display settings ---- */
#define DISPLAY_MIRROR_X    false
#define DISPLAY_MIRROR_Y    false
#define DISPLAY_SWAP_XY     false
#define DISPLAY_OFFSET_X    0
#define DISPLAY_OFFSET_Y    0

/* ---- Audio sample rates ---- */
#define AUDIO_SAMPLE_RATE   24000

/* ---- Application event IDs ---- */
typedef enum {
    APP_EVENT_MODE_SWITCH,      /* Switch between stock/radio modes */
    APP_EVENT_STOCK_UPDATE,     /* Stock data refresh complete */
    APP_EVENT_STOCK_NEXT,       /* Switch to next stock (left swipe) */
    APP_EVENT_STOCK_PREV,       /* Switch to previous stock (right swipe) */
    APP_EVENT_CRED_SAVED,       /* WiFi credentials saved via web config */
    APP_EVENT_TOUCH_TAP,        /* Touch tap detected */
    APP_EVENT_TOUCH_SWIPE,      /* Touch swipe detected */
    APP_EVENT_BUTTON_PRESS,     /* Boot button press */
    APP_EVENT_RADIO_META_UPDATE, /* Radio metadata (StationName, StreamTitle) */
} app_event_id_t;

typedef enum {
    APP_MODE_STOCK = 0,         /* Stock market display */
    APP_MODE_RADIO,             /* Network radio */
    APP_MODE_COUNT
} app_mode_t;

#ifdef __cplusplus
}
#endif

#endif /* USER_CONFIG_H */
