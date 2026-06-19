#include "ft6336_touch.h"

#include <string.h>
#include <esp_log.h>
#include <driver/i2c_master.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "FT6336"

/* FT6336 register addresses */
#define FT6336_REG_DEVICE_MODE   0x00
#define FT6336_REG_GESTURE_ID    0x01
#define FT6336_REG_TD_STATUS     0x02
#define FT6336_REG_P1_XH         0x03
#define FT6336_REG_P1_XL         0x04
#define FT6336_REG_P1_YH         0x05
#define FT6336_REG_P1_YL         0x06

/* Gesture detection thresholds */
#define SWIPE_THRESHOLD_PX       40
#define GESTURE_IDLE_TICKS       5

static i2c_master_dev_handle_t s_touch_dev = NULL;
static bool s_inited = false;

/* Gesture state tracking */
static int  s_last_x = 0;
static int  s_last_y = 0;
static bool s_touch_active = false;
static int  s_no_touch_count = 0;

static esp_err_t ft6336_write_reg(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_touch_dev, buf, sizeof(buf), -1);
}

static esp_err_t ft6336_read_regs(uint8_t reg, uint8_t *data, size_t len) {
    return i2c_master_transmit_receive(s_touch_dev, &reg, 1, data, len, -1);
}

esp_err_t ft6336_touch_init(i2c_master_bus_handle_t bus_handle) {
    /* Add I2C device */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = FT6336_I2C_ADDR,
        .scl_speed_hz = 400000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus_handle, &dev_cfg, &s_touch_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add FT6336 I2C device: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Verify chip by reading device mode register */
    uint8_t mode = 0;
    ret = ft6336_read_regs(FT6336_REG_DEVICE_MODE, &mode, 1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "FT6336 not responding");
        return ret;
    }
    ESP_LOGI(TAG, "FT6336 found, mode=0x%02X", mode);

    /* Configure: enable auto-scan, set interrupt polarity */
    ft6336_write_reg(0x86, 0x00);   /* Interrupt mode: polling, not triggered */
    ft6336_write_reg(0x80, 0x00);   /* No gesture mode */

    s_inited = true;
    return ESP_OK;
}

int ft6336_touch_read(ft6336_touch_point_t *points, int max_points) {
    if (!s_inited || !points || max_points < 1) return 0;

    uint8_t status = 0;
    esp_err_t ret = ft6336_read_regs(FT6336_REG_TD_STATUS, &status, 1);
    if (ret != ESP_OK) return 0;

    int touch_count = status & 0x0F;
    if (touch_count > max_points) touch_count = max_points;

    if (touch_count == 0) {
        /* No touch — accumulate idle ticks */
        s_no_touch_count++;
        if (s_no_touch_count >= GESTURE_IDLE_TICKS) {
            s_touch_active = false;
        }
        return 0;
    }

    /* Read first touch point data (3 registers: XH, XL, YH, YL) */
    uint8_t regs[4] = {0};
    ret = ft6336_read_regs(FT6336_REG_P1_XH, regs, 4);
    if (ret != ESP_OK) return 0;

    points[0].x = ((uint16_t)(regs[0] & 0x0F) << 8) | regs[1];
    points[0].y = ((uint16_t)(regs[2] & 0x0F) << 8) | regs[3];
    points[0].id = 0;
    points[0].event = 2;  /* contact */

    s_last_x = points[0].x;
    s_last_y = points[0].y;
    s_touch_active = true;
    s_no_touch_count = 0;

    if (touch_count > 1 && max_points > 1) {
        /* Read second touch point (regs 0x09-0x0C) */
        ret = ft6336_read_regs(0x09, regs, 4);
        if (ret == ESP_OK) {
            points[1].x = ((uint16_t)(regs[0] & 0x0F) << 8) | regs[1];
            points[1].y = ((uint16_t)(regs[2] & 0x0F) << 8) | regs[3];
            points[1].id = 1;
        }
    }

    return touch_count;
}

ft6336_touch_event_t ft6336_touch_detect_gesture(const ft6336_touch_point_t *point) {
    static int start_x = 0, start_y = 0;
    static bool tracking = false;

    if (!point) {
        tracking = false;
        return TOUCH_EVENT_NONE;
    }

    if (!tracking) {
        /* Start tracking a new touch */
        start_x = point->x;
        start_y = point->y;
        tracking = true;
        return TOUCH_EVENT_NONE;
    }

    int dx = (int)point->x - start_x;
    int dy = (int)point->y - start_y;

    if (abs(dx) < SWIPE_THRESHOLD_PX && abs(dy) < SWIPE_THRESHOLD_PX) {
        return TOUCH_EVENT_TAP;
    }

    tracking = false;

    if (abs(dx) > abs(dy)) {
        return (dx > 0) ? TOUCH_EVENT_SWIPE_RIGHT : TOUCH_EVENT_SWIPE_LEFT;
    } else {
        return (dy > 0) ? TOUCH_EVENT_SWIPE_DOWN : TOUCH_EVENT_SWIPE_UP;
    }
}

void ft6336_touch_reset(void) {
    s_inited = false;
    s_touch_active = false;
    s_no_touch_count = 0;
}
