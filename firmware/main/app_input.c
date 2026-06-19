#include "app_input.h"
#include "app_event.h"
#include "app_radio.h"
#include "ft6336_touch.h"
#include "i2c_bsp.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/gpio.h>

#define TAG "AppInput"

#define INPUT_TASK_STACK_SIZE   3072
#define INPUT_TASK_PRIORITY     3
#define INPUT_POLL_MS           50

/* Debounce for boot button */
#define BUTTON_DEBOUNCE_MS      50
#define BUTTON_LONG_PRESS_MS    3000

/* Long press on touch: 2 seconds (40 polls at 50ms) for mode switch */
#define LONG_PRESS_POLLS        40

static app_mode_t s_current_mode = APP_MODE_STOCK;
static bool s_inited = false;

static void input_task(void *arg) {
    ESP_LOGI(TAG, "Input task started");

    ft6336_touch_point_t touch_point;
    int touch_down_ticks = 0;
    bool long_press_triggered = false;

    while (1) {
        /* Read touch */
        int touches = ft6336_touch_read(&touch_point, 1);
        if (touches > 0) {
            /* Feed raw data to gesture tracker (return value NONE while touching) */
            ft6336_touch_detect_gesture(&touch_point);

            /* Long press detection: finger held still for 2s */
            touch_down_ticks++;
            if (touch_down_ticks >= LONG_PRESS_POLLS && !long_press_triggered) {
                long_press_triggered = true;
                ESP_LOGI(TAG, "[Input] Mode switch gesture detected.");
                app_event_post(APP_EVENT_MODE_SWITCH, NULL, 0);
            }
        } else {
            /* No touch — gesture tracker returns the classified gesture on release */
            ft6336_touch_event_t gesture = ft6336_touch_detect_gesture(NULL);

            /* Process gesture only if long press was NOT already triggered */
            if (!long_press_triggered) {
                switch (gesture) {
                    case TOUCH_EVENT_SWIPE_LEFT:
                        if (s_current_mode == APP_MODE_RADIO) {
                            if (!app_radio_is_switching()) {
                                app_radio_next_station();
                            }
                        } else {
                            app_event_post(APP_EVENT_STOCK_NEXT, NULL, 0);
                        }
                        break;
                    case TOUCH_EVENT_SWIPE_RIGHT:
                        if (s_current_mode == APP_MODE_RADIO) {
                            if (!app_radio_is_switching()) {
                                app_radio_prev_station();
                            }
                        } else {
                            app_event_post(APP_EVENT_STOCK_PREV, NULL, 0);
                        }
                        break;
                    case TOUCH_EVENT_SWIPE_UP:
                        if (s_current_mode == APP_MODE_RADIO) {
                            app_radio_volume_up();
                        }
                        break;
                    case TOUCH_EVENT_SWIPE_DOWN:
                        if (s_current_mode == APP_MODE_RADIO) {
                            app_radio_volume_down();
                        }
                        break;
                    case TOUCH_EVENT_TAP:
                        app_event_post(APP_EVENT_TOUCH_TAP, &touch_point, sizeof(touch_point));
                        break;
                    default:
                        break;
                }
            }

            /* Reset long press tracking on finger release */
            touch_down_ticks = 0;
            long_press_triggered = false;

            /* Check boot button (poll inline to avoid blocking the task) */
            if (gpio_get_level(BOOT_BUTTON_PIN) == 0) {
                vTaskDelay(pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS));
                if (gpio_get_level(BOOT_BUTTON_PIN) == 0) {
                    /* Button pressed — cycle mode */
                    s_current_mode = (s_current_mode + 1) % APP_MODE_COUNT;
                    app_event_post(APP_EVENT_BUTTON_PRESS, &s_current_mode, sizeof(s_current_mode));
                    ESP_LOGI(TAG, "Button pressed, switching to mode %d", s_current_mode);

                    /* Wait for release */
                    while (gpio_get_level(BOOT_BUTTON_PIN) == 0) {
                        vTaskDelay(pdMS_TO_TICKS(10));
                    }
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(INPUT_POLL_MS));
    }
}

esp_err_t app_input_init(void) {
    /* Configure boot button as input with pull-up */
    gpio_config_t btn_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BOOT_BUTTON_PIN),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn_conf));

    /* Create input polling task on Core 0 (Wi-Fi + system core) */
    /* Core 1 is reserved for audio pipeline (mp3 decode + I2S output) */
    TaskHandle_t task_handle = NULL;
    BaseType_t ret = xTaskCreatePinnedToCore(input_task, "app_input",
                                               INPUT_TASK_STACK_SIZE, NULL,
                                               INPUT_TASK_PRIORITY, &task_handle, 0);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create input task");
        return ESP_ERR_NO_MEM;
    }

    s_inited = true;
    ESP_LOGI(TAG, "Input subsystem initialized");
    return ESP_OK;
}

app_mode_t app_input_get_mode(void) {
    return s_current_mode;
}

void app_input_set_mode(app_mode_t mode) {
    if (mode < APP_MODE_COUNT) {
        s_current_mode = mode;
    }
}
