#ifndef I2C_BSP_H
#define I2C_BSP_H

#include <stdint.h>
#include <stdbool.h>
#include <esp_err.h>
#include <driver/i2c_master.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the shared I2C master bus
 * 
 * Creates the I2C master bus and initializes the internal mutex
 * for thread-safe access.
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
 * Deletes the mutex and frees the I2C bus.
 * 
 * @param bus_handle Handle to the I2C bus
 * @return esp_err_t ESP_OK on success
 */
esp_err_t i2c_bsp_deinit(i2c_master_bus_handle_t bus_handle);

/**
 * @brief Thread-safe I2C transmit (master write)
 * 
 * Wraps i2c_master_transmit with a FreeRTOS mutex.
 * All I2C device drivers MUST use this instead of the raw API.
 * 
 * @param dev_handle I2C device handle
 * @param data Data buffer to transmit
 * @param len Data length in bytes
 * @param timeout_ms Timeout in milliseconds (-1 = wait forever)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t i2c_bsp_transmit(i2c_master_dev_handle_t dev_handle,
                            const uint8_t *data, size_t len,
                            int timeout_ms);

/**
 * @brief Thread-safe I2C transmit/receive (master write then read)
 * 
 * Wraps i2c_master_transmit_receive with a FreeRTOS mutex.
 * All I2C device drivers MUST use this instead of the raw API.
 * 
 * @param dev_handle I2C device handle
 * @param write_buf Data buffer to transmit (register address)
 * @param write_len Length of write data
 * @param read_buf Buffer for received data
 * @param read_len Length of data to read
 * @param timeout_ms Timeout in milliseconds (-1 = wait forever)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t i2c_bsp_transmit_receive(i2c_master_dev_handle_t dev_handle,
                                    const uint8_t *write_buf, size_t write_len,
                                    uint8_t *read_buf, size_t read_len,
                                    int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* I2C_BSP_H */
