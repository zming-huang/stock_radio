#ifndef FT6336_TOUCH_H
#define FT6336_TOUCH_H

#include <stdint.h>
#include <stdbool.h>
#include <esp_err.h>
#include <driver/i2c_master.h>

#ifdef __cplusplus
extern "C" {
#endif

/* FT6336 I2C address */
#define FT6336_I2C_ADDR         0x38

/* Maximum number of touch points supported */
#define FT6336_MAX_TOUCH_POINTS 2

/* Touch point data */
typedef struct {
    uint16_t x;
    uint16_t y;
    uint8_t  id;
    uint8_t  event;    /* 0=down, 1=up, 2=contact, 3=reserved */
} ft6336_touch_point_t;

/* Touch event types */
typedef enum {
    TOUCH_EVENT_NONE = 0,
    TOUCH_EVENT_TAP,
    TOUCH_EVENT_SWIPE_UP,
    TOUCH_EVENT_SWIPE_DOWN,
    TOUCH_EVENT_SWIPE_LEFT,
    TOUCH_EVENT_SWIPE_RIGHT,
} ft6336_touch_event_t;

/**
 * @brief Initialize FT6336 touch controller
 * 
 * @param bus_handle I2C bus handle
 * @return esp_err_t ESP_OK on success
 */
esp_err_t ft6336_touch_init(i2c_master_bus_handle_t bus_handle);

/**
 * @brief Read touch points from the controller
 * 
 * @param[out] points Array to store touch points
 * @param[in]  max_points Maximum number of points to read
 * @return int Number of active touch points (0 = no touch)
 */
int ft6336_touch_read(ft6336_touch_point_t *points, int max_points);

/**
 * @brief Detect gesture from accumulated touch data
 * 
 * Call this periodically, passing the last touch point.
 * Uses internal state to detect swipe direction.
 * 
 * @param point Current/previous touch point
 * @return ft6336_touch_event_t Detected event
 */
ft6336_touch_event_t ft6336_touch_detect_gesture(const ft6336_touch_point_t *point);

/**
 * @brief Reset touch controller
 */
void ft6336_touch_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FT6336_TOUCH_H */
