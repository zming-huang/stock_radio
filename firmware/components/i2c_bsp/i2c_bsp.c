#include "i2c_bsp.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#define TAG "I2C_BSP"

static SemaphoreHandle_t s_i2c_mutex = NULL;

esp_err_t i2c_bsp_init(i2c_master_bus_handle_t *bus_handle,
                        uint8_t sda_pin, uint8_t scl_pin, uint32_t clk_speed) {
    /* Create I2C bus mutex */
    s_i2c_mutex = xSemaphoreCreateMutex();
    if (!s_i2c_mutex) {
        ESP_LOGE(TAG, "Failed to create I2C mutex");
        return ESP_ERR_NO_MEM;
    }

    i2c_master_bus_config_t cfg = {
        .i2c_port = (i2c_port_t)0,
        .sda_io_num = sda_pin,
        .scl_io_num = scl_pin,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = {
            .enable_internal_pullup = 1,
        },
    };

    esp_err_t ret = i2c_new_master_bus(&cfg, bus_handle);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "I2C master bus initialized (SDA=%d, SCL=%d, %lu Hz) with mutex",
                 sda_pin, scl_pin, (unsigned long)clk_speed);
    } else {
        ESP_LOGE(TAG, "I2C master bus init failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t i2c_bsp_deinit(i2c_master_bus_handle_t bus_handle) {
    if (s_i2c_mutex) {
        vSemaphoreDelete(s_i2c_mutex);
        s_i2c_mutex = NULL;
    }

    esp_err_t ret = i2c_del_master_bus(bus_handle);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "I2C bus deinitialized");
    }
    return ret;
}

esp_err_t i2c_bsp_transmit(i2c_master_dev_handle_t dev_handle,
                            const uint8_t *data, size_t len,
                            int timeout_ms) {
    if (!s_i2c_mutex) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    esp_err_t ret = i2c_master_transmit(dev_handle, data, len, timeout_ms);
    xSemaphoreGive(s_i2c_mutex);

    return ret;
}

esp_err_t i2c_bsp_transmit_receive(i2c_master_dev_handle_t dev_handle,
                                    const uint8_t *write_buf, size_t write_len,
                                    uint8_t *read_buf, size_t read_len,
                                    int timeout_ms) {
    if (!s_i2c_mutex) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    esp_err_t ret = i2c_master_transmit_receive(dev_handle, write_buf, write_len,
                                                  read_buf, read_len, timeout_ms);
    xSemaphoreGive(s_i2c_mutex);

    return ret;
}
