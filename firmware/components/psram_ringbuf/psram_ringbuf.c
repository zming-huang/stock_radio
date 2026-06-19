#include "psram_ringbuf.h"

#include <stdlib.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esp_heap_caps.h>
#include <esp_log.h>

#define TAG "PSRAM_RB"

struct psram_ringbuf_s {
    uint8_t       *buffer;      /**< PSRAM backing memory */
    size_t         size;        /**< Total buffer capacity (4-aligned) */
    size_t         write_pos;   /**< Next write offset */
    size_t         read_pos;    /**< Next read offset */
    size_t         fill_count;  /**< Bytes currently in buffer */

    SemaphoreHandle_t mutex;    /**< Exclusive access for read/write */
    SemaphoreHandle_t data_avail; /**< Posted when new data arrives */
};

/* Minimum buffer size enforced */
#define RB_MIN_SIZE 64

/* ------------------------------------------------------------------ */
/*  Internal helpers — must hold mutex already                         */
/* ------------------------------------------------------------------ */

static inline size_t minimal(size_t a, size_t b)
{
    return (a < b) ? a : b;
}

/* Copy data into the ring buffer at a given offset, handling wraparound */
static size_t rb_copy_in(psram_ringbuf_t *rb, size_t offset,
                          const uint8_t *src, size_t len)
{
    size_t first = minimal(len, rb->size - offset);
    memcpy(rb->buffer + offset, src, first);
    if (first < len) {
        memcpy(rb->buffer, src + first, len - first);
    }
    return len;
}

/* Copy data out of the ring buffer from a given offset, handling wraparound */
static size_t rb_copy_out(psram_ringbuf_t *rb, size_t offset,
                           uint8_t *dst, size_t len)
{
    size_t first = minimal(len, rb->size - offset);
    memcpy(dst, rb->buffer + offset, first);
    if (first < len) {
        memcpy(dst + first, rb->buffer, len - first);
    }
    return len;
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

psram_ringbuf_t *psram_ringbuf_create(size_t size)
{
    if (size < RB_MIN_SIZE) {
        size = RB_MIN_SIZE;
    }

    /* Round down to 32-byte alignment (PSRAM cache line size).
     * This prevents false-sharing between CPU cache writeback and
     * DMA reads that land in the same 32-byte cache line. */
    size &= ~(size_t)31;

    psram_ringbuf_t *rb = calloc(1, sizeof(psram_ringbuf_t));
    if (!rb) {
        ESP_LOGE(TAG, "Failed to allocate control struct");
        return NULL;
    }

    rb->buffer = (uint8_t *)heap_caps_aligned_calloc(32, 1, size, MALLOC_CAP_SPIRAM);
    if (!rb->buffer) {
        ESP_LOGE(TAG, "Failed to allocate %zu bytes in PSRAM", size);
        free(rb);
        return NULL;
    }

    rb->size       = size;
    rb->write_pos  = 0;
    rb->read_pos   = 0;
    rb->fill_count = 0;

    rb->mutex = xSemaphoreCreateMutex();
    if (!rb->mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        heap_caps_free(rb->buffer);
        free(rb);
        return NULL;
    }

    rb->data_avail = xSemaphoreCreateBinary();
    if (!rb->data_avail) {
        ESP_LOGE(TAG, "Failed to create data_avail semaphore");
        vSemaphoreDelete(rb->mutex);
        heap_caps_free(rb->buffer);
        free(rb);
        return NULL;
    }

    ESP_LOGI(TAG, "Created ring buffer: %zu bytes in PSRAM @ %p", size, rb->buffer);
    return rb;
}

size_t psram_ringbuf_write(psram_ringbuf_t *rb, const uint8_t *data, size_t size)
{
    if (!rb || !data || size == 0) return 0;

    xSemaphoreTake(rb->mutex, portMAX_DELAY);

    if (size > rb->size) {
        /* Data larger than entire buffer — only keep the tail */
        data += size - rb->size;
        size = rb->size;
    }

    /* If buffer would overflow, advance read_pos to make room */
    size_t overflow = (rb->fill_count + size) - rb->size;
    if (overflow > 0) {
        /* Advance read pointer, discarding oldest data */
        rb->read_pos = (rb->read_pos + overflow) % rb->size;
        rb->fill_count -= overflow;
    }

    /* Write the data */
    rb_copy_in(rb, rb->write_pos, data, size);
    rb->write_pos = (rb->write_pos + size) % rb->size;
    rb->fill_count += size;

    xSemaphoreGive(rb->mutex);

    /* Notify any waiting consumer */
    xSemaphoreGive(rb->data_avail);

    return size;
}

size_t psram_ringbuf_read(psram_ringbuf_t *rb, uint8_t *data,
                           size_t size, int timeout_ms)
{
    if (!rb || !data || size == 0) return 0;

    /* Wait for data with timeout */
    TickType_t ticks = (timeout_ms < 0) ? portMAX_DELAY :
                       (timeout_ms == 0) ? 0 : pdMS_TO_TICKS(timeout_ms);

    if (xSemaphoreTake(rb->data_avail, ticks) != pdTRUE) {
        return 0; /* timeout */
    }

    xSemaphoreTake(rb->mutex, portMAX_DELAY);

    size_t available = rb->fill_count;
    size_t to_read   = minimal(size, available);

    if (to_read == 0) {
        xSemaphoreGive(rb->mutex);
        return 0;
    }

    rb_copy_out(rb, rb->read_pos, data, to_read);
    rb->read_pos = (rb->read_pos + to_read) % rb->size;
    rb->fill_count -= to_read;

    xSemaphoreGive(rb->mutex);

    /* If more data remains, re-arm the semaphore for next consumer */
    if (rb->fill_count > 0) {
        xSemaphoreGive(rb->data_avail);
    }

    return to_read;
}

size_t psram_ringbuf_bytes_available(psram_ringbuf_t *rb)
{
    if (!rb) return 0;
    xSemaphoreTake(rb->mutex, portMAX_DELAY);
    size_t cnt = rb->fill_count;
    xSemaphoreGive(rb->mutex);
    return cnt;
}

size_t psram_ringbuf_free_space(psram_ringbuf_t *rb)
{
    if (!rb) return 0;
    xSemaphoreTake(rb->mutex, portMAX_DELAY);
    size_t free_sz = rb->size - rb->fill_count;
    xSemaphoreGive(rb->mutex);
    return free_sz;
}

void psram_ringbuf_reset(psram_ringbuf_t *rb)
{
    if (!rb) return;
    xSemaphoreTake(rb->mutex, portMAX_DELAY);
    rb->write_pos  = 0;
    rb->read_pos   = 0;
    rb->fill_count = 0;
    xSemaphoreGive(rb->mutex);
}

void psram_ringbuf_destroy(psram_ringbuf_t *rb)
{
    if (!rb) return;

    vSemaphoreDelete(rb->data_avail);
    vSemaphoreDelete(rb->mutex);

    if (rb->buffer) {
        heap_caps_free(rb->buffer);
    }

    free(rb);
    ESP_LOGI(TAG, "Ring buffer destroyed");
}
