#ifndef I2C_BSP_H
#define I2C_BSP_H

#include <stdint.h>
#include <esp_err.h>
#include <driver/i2c_master.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the shared I2C master bus
 * 
 * @param[out] bus_handle Handle to the created I2C bus
 * @param sda_pin GPIO for SDA
 * @param scl_pin GPIO for SCL
 * @param clk_speed Clock frequency in Hz
 * @return esp_err_t ESP_OK on success
 */
esp_err_t i2c_bsp_init(i2c_master_bus_handle_t *bus_handle, 
                        uint8_t sda_pin, uint8_t scl_pin, uint32_t clk_speed);

/**
 * @brief Deinitialize and free the I2C bus
 * 
 * @param bus_handle Handle to the I2C bus
 * @return esp_err_t ESP_OK on success
 */
esp_err_t i2c_bsp_deinit(i2c_master_bus_handle_t bus_handle);

#ifdef __cplusplus
}
#endif

#endif /* I2C_BSP_H */
