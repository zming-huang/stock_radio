#ifndef PSRAM_RINGBUF_H
#define PSRAM_RINGBUF_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Opaque PSRAM ring buffer handle
 */
typedef struct psram_ringbuf_s psram_ringbuf_t;

/**
 * @brief Create a ring buffer in PSRAM
 * 
 * Allocates a circular buffer of the given size from PSRAM
 * (MALLOC_CAP_SPIRAM). The buffer is 4-byte aligned.
 * 
 * @param size  Buffer size in bytes (will be rounded down to 4-byte alignment)
 * @return psram_ringbuf_t*  Handle, or NULL on allocation failure
 */
psram_ringbuf_t *psram_ringbuf_create(size_t size);

/**
 * @brief Write data to ring buffer
 * 
 * Writes data into the ring buffer. If the buffer is full, the oldest
 * data is silently overwritten (producer never blocks).
 * 
 * @param rb    Ring buffer handle
 * @param data  Source data pointer
 * @param size  Number of bytes to write
 * @return size_t  Number of bytes actually written (always == size unless rb is NULL)
 */
size_t psram_ringbuf_write(psram_ringbuf_t *rb, const uint8_t *data, size_t size);

/**
 * @brief Read data from ring buffer
 * 
 * Reads up to `size` bytes from the ring buffer. If insufficient data
 * is available, the call blocks until data arrives or a timeout expires.
 * 
 * @param rb        Ring buffer handle
 * @param data      Destination buffer
 * @param size      Number of bytes to read
 * @param timeout_ms  Max wait in milliseconds (0 = no wait, portMAX_DELAY = forever)
 * @return size_t   Number of bytes actually read (0 = timeout or no data)
 */
size_t psram_ringbuf_read(psram_ringbuf_t *rb, uint8_t *data, size_t size, int timeout_ms);

/**
 * @brief Get number of bytes available for reading
 * 
 * @param rb  Ring buffer handle
 * @return size_t  Bytes available
 */
size_t psram_ringbuf_bytes_available(psram_ringbuf_t *rb);

/**
 * @brief Get number of bytes free for writing
 * 
 * @param rb  Ring buffer handle
 * @return size_t  Free space in bytes
 */
size_t psram_ringbuf_free_space(psram_ringbuf_t *rb);

/**
 * @brief Reset ring buffer to empty state
 * 
 * Does NOT clear the underlying memory.
 * 
 * @param rb  Ring buffer handle
 */
void psram_ringbuf_reset(psram_ringbuf_t *rb);

/**
 * @brief Destroy ring buffer and free PSRAM
 * 
 * @param rb  Ring buffer handle
 */
void psram_ringbuf_destroy(psram_ringbuf_t *rb);

#ifdef __cplusplus
}
#endif

#endif /* PSRAM_RINGBUF_H */
