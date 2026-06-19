#include "i2c_bsp.h"

#include <esp_log.h>

#define TAG "I2C_BSP"

esp_err_t i2c_bsp_init(i2c_master_bus_handle_t *bus_handle,
                        uint8_t sda_pin, uint8_t scl_pin, uint32_t clk_speed) {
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
        ESP_LOGI(TAG, "I2C master bus initialized (SDA=%d, SCL=%d, %lu Hz)",
                 sda_pin, scl_pin, (unsigned long)clk_speed);
    } else {
        ESP_LOGE(TAG, "I2C master bus init failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t i2c_bsp_deinit(i2c_master_bus_handle_t bus_handle) {
    esp_err_t ret = i2c_del_master_bus(bus_handle);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "I2C bus deinitialized");
    }
    return ret;
}
