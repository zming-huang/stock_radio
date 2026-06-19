/*
 * app_radio.c — Network radio pipeline
 *
 * Architecture:
 *   http_reader_task (Core 0)
 *       └─ writes MP3 data → psram_ringbuf (PSRAM 512KB)
 *   audio_pipeline_task (Core 1)
 *       └─ reads MP3 data → minimp3 decode → I2S → ES8311
 *
 * ICY metadata: parsed in http_reader_task, posted via app_event.
 * Volume: delegated to es8311_codec_set_volume().
 */

#include "app_radio.h"
#include "app_display.h"
#include "app_event.h"
#include "user_config.h"
#include "psram_ringbuf.h"
#include "mp3_decoder.h"
#include "es8311_codec.h"
#include "board_power.h"
#include "app_wifi.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <esp_log.h>
#include <esp_err.h>
#include <esp_http_client.h>
#include <driver/i2s_std.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

/* ---- Global I2S singleton handle (created at boot in main.c) ---- */
extern i2s_chan_handle_t g_i2s_tx_handle;

/* I2S HAL log tag for Phase 4 admin spec compliance */
#define I2S_HAL_TAG "I2S_HAL"

/* ------------------------------------------------------------------ */
/*  Constants                                                         */
/* ------------------------------------------------------------------ */
#define TAG                     "AppRadio"

/* Stack high-water-mark tracker — call once per task loop iteration.
 * Logs whenever a new low is reached, so we can detect stack pressure
 * at runtime without a debugger. */
#define TRACK_STACK_HWM(min_var) do { \
    UBaseType_t _hwm = uxTaskGetStackHighWaterMark(NULL); \
    if (_hwm < (min_var)) { \
        (min_var) = _hwm; \
        ESP_LOGW(TAG, "HWM=%u (new low)", (unsigned)_hwm); \
    } \
} while(0)

#define RINGBUF_SIZE            (512 * 1024)        /* 512 KB PSRAM */

#define HTTP_READ_CHUNK         2048
#define ICY_HEADER_BUF          1024

#define TASK_STACK_HTTP         8192
#define TASK_STACK_AUDIO        32768               /* MP3 decode needs stack: minimp3 scratch struct ~16KB
                                                 * plus call chain (mp3dec_decode_frame → L3_decode →
                                                 * mp3d_synth_granule → mp3d_synth). 16384 was too tight
                                                 * and caused stack-overflow manifesting as LoadStoreError
                                                 * in mp3d_synth. Doubled to 32KB for safety margin. */

#define HTTP_READER_PRIO        5
#define AUDIO_PIPELINE_PRIO     8

/* Backpressure watermark: pause HTTP reader when ring buffer fill exceeds
 * this fraction of total capacity. This prevents overwriting unread data
 * and bounds pipeline latency. */
#define BACKPRESSURE_HIGH_WATER (RINGBUF_SIZE * 3 / 4)   /* 75% — pause */
#define BACKPRESSURE_LOW_WATER  (RINGBUF_SIZE * 1 / 4)   /* 25% — resume */

/* Default station (public SHOUTcast test stream — replace as needed) */
#define DEFAULT_STATION_URI     "http://ice1.somafm.com/groovesalad-128-mp3"
#define DEFAULT_STATION_NAME    "SomaFM Groove Salad"
#define DEFAULT_VOLUME          50

/* ---- Station list for left/right swipe switching ---- */
typedef struct {
    const char *name;
    const char *url;
} radio_station_t;

static const radio_station_t s_stations[] = {
    { "SomaFM Groove Salad",  "http://ice1.somafm.com/groovesalad-128-mp3"  },
    { "SomaFM Lush",          "http://ice1.somafm.com/lush-128-mp3"         },
    { "SomaFM Sonic Universe","http://ice1.somafm.com/sonicuniverse-128-mp3" },
    { "SomaFM Indie Pop",     "http://ice2.somafm.com/indiepop-128-mp3"     },
    { "SomaFM Underground",   "http://ice2.somafm.com/ilovelow-128-mp3"     },
    { "Public Domain Jazz",   "http://ice2.somafm.com/jazz-128-mp3"         },
};
#define NUM_STATIONS  (sizeof(s_stations) / sizeof(s_stations[0]))

/* I2S mono output buffer — one decode frame max */
#define PCM_OUT_BUF_SAMPLES     (1152 * 2)          /* max frames per ch × 2ch */

/* ------------------------------------------------------------------ */
/*  Internal state                                                     */
/* ------------------------------------------------------------------ */
typedef enum {
    RADIO_IDLE = 0,
    RADIO_CONNECTING,
    RADIO_PLAYING,
    RADIO_STOPPING,
    RADIO_ERROR,
} radio_state_t;

static const char *s_state_names[] = {
    "IDLE", "CONNECTING", "PLAYING", "STOPPING", "ERROR",
};

/* Per-stream ICY context (parsed from headers + in-band metadata) */
typedef struct {
    char     station_name[64];
    char     stream_title[256];
    int      metaint;               /* 0 = no ICY metadata */
    int      meta_bytes_remaining;  /* within current meta block */
    int      data_bytes_until_meta; /* data bytes before next meta block */
} icy_ctx_t;

/* ------------------------------------------------------------------ */
/*  Static variables                                                   */
/* ------------------------------------------------------------------ */
static radio_state_t    s_state = RADIO_IDLE;
static SemaphoreHandle_t s_state_mutex = NULL;

static TaskHandle_t     s_http_task = NULL;
static TaskHandle_t     s_audio_task = NULL;

static psram_ringbuf_t *s_ringbuf = NULL;

static i2s_chan_handle_t s_i2s_tx_handle = NULL;

/* Current station URI (heap-allocated, updated on switch) */
static char *s_current_uri = NULL;

static icy_ctx_t s_icy;

/* Current I2S sample rate — tracks decoder output for reconfig */
static int s_current_sample_rate = 0;

/* Current station index (for left/right swipe) */
static int s_current_station_idx = 0;

/* Current volume (0-100) */
static int s_current_volume = DEFAULT_VOLUME;

/* Switching protection — true while a station switch is in progress */
static bool s_radio_switching = false;

/* Resource Epoch — incremented on every start/stop transition.
 * Tasks capture the current epoch at start and compare on each loop
 * iteration. If mismatched, the task is stale and must self-exit.
 * This provides a robust cancellation token that works even if
 * task notifications are delayed. */
static uint32_t s_radio_epoch = 0;

/* ------------------------------------------------------------------ */
/*  Forward declarations                                               */
/* ------------------------------------------------------------------ */
static void http_reader_task(void *arg);
static void audio_pipeline_task(void *arg);
static void set_state(radio_state_t new_state);
static radio_state_t get_state(void);

/* ------------------------------------------------------------------ */
/*  State helper                                                       */
/* ------------------------------------------------------------------ */
static void set_state(radio_state_t new_state)
{
    if (s_state_mutex) xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    radio_state_t old = s_state;
    s_state = new_state;
    if (s_state_mutex) xSemaphoreGive(s_state_mutex);
    ESP_LOGD(TAG, "State: %s → %s", s_state_names[old], s_state_names[new_state]);
}

static radio_state_t get_state(void)
{
    radio_state_t st;
    if (!s_state_mutex) return RADIO_IDLE;
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    st = s_state;
    xSemaphoreGive(s_state_mutex);
    return st;
}

/* ------------------------------------------------------------------ */
/*  ICY helpers                                                        */
/* ------------------------------------------------------------------ */

/** Temporary storage for header capture during HTTP event handler */
static char s_temp_station[64] = "";
static int  s_temp_metaint = 0;

/** HTTP event handler — captures ICY response headers */
static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
    case HTTP_EVENT_ON_HEADER:
        if (evt->header_key && evt->header_value) {
            if (strcasecmp(evt->header_key, "icy-name") == 0) {
                strncpy(s_temp_station, evt->header_value, sizeof(s_temp_station) - 1);
                ESP_LOGI(TAG, "ICY station: %s", s_temp_station);
            } else if (strcasecmp(evt->header_key, "icy-metaint") == 0) {
                s_temp_metaint = atoi(evt->header_value);
                ESP_LOGI(TAG, "ICY metaint: %d", s_temp_metaint);
            }
        }
        break;
    default:
        break;
    }
    return ESP_OK;
}

/** Extract StreamTitle from a zero-terminated metadata string. */
static void icy_parse_metadata(icy_ctx_t *ctx, const uint8_t *data, int len)
{
    /* Metadata format: "StreamTitle='something';StreamUrl='...';" */
    if (len <= 0) return;

    /* Ensure null-terminated for string searching */
    char buf[512];
    int copy_len = (len < (int)sizeof(buf) - 1) ? len : (int)sizeof(buf) - 1;
    memcpy(buf, data, copy_len);
    buf[copy_len] = '\0';

    const char *title_start = strstr(buf, "StreamTitle='");
    if (!title_start) return;

    title_start += 13; /* skip "StreamTitle='" */
    const char *title_end = strchr(title_start, '\'');
    if (!title_end) return;

    int title_len = (int)(title_end - title_start);
    if (title_len <= 0) return;
    if (title_len > (int)sizeof(ctx->stream_title) - 1)
        title_len = (int)sizeof(ctx->stream_title) - 1;

    memcpy(ctx->stream_title, title_start, title_len);
    ctx->stream_title[title_len] = '\0';

    ESP_LOGI(TAG, "ICY StreamTitle: %s", ctx->stream_title);

    /* Post event so display can update */
    app_event_post(APP_EVENT_RADIO_META_UPDATE, ctx->stream_title,
                   strlen(ctx->stream_title) + 1);
}

/* ------------------------------------------------------------------ */
/*  I2S helper — reconfigure when sample rate changes                   */
/* ------------------------------------------------------------------ */
static esp_err_t i2s_reconfigure(int sample_rate_hz)
{
    if (s_i2s_tx_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Changing sample rate on-the-fly: disable, reconfig clock only, re-enable.
     * Slot and GPIO configs stay unchanged — only sample rate changes during playback. */
    esp_err_t ret = i2s_channel_disable(s_i2s_tx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S disable failed: %s", esp_err_to_name(ret));
        return ret;
    }

    i2s_std_clk_config_t clk_cfg = {
        .sample_rate_hz = sample_rate_hz,
        .clk_src = I2S_CLK_SRC_DEFAULT,
        .mclk_multiple = I2S_MCLK_MULTIPLE_256,
    };

    ret = i2s_channel_reconfig_std_clock(s_i2s_tx_handle, &clk_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S clock reconfig failed @ %d Hz: %s",
                 sample_rate_hz, esp_err_to_name(ret));
        return ret;
    }

    ret = i2s_channel_enable(s_i2s_tx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S re-enable failed: %s", esp_err_to_name(ret));
        return ret;
    }

    s_current_sample_rate = sample_rate_hz;
    ESP_LOGI(TAG, "I2S reconfigured to %d Hz", sample_rate_hz);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/*  Audio pipeline task (Core 1)                                        */
/* ------------------------------------------------------------------ */
static void audio_pipeline_task(void *arg)
{
    (void)arg;

    mp3_decoder_t *dec = mp3_decoder_create();
    if (!dec) {
        ESP_LOGE(TAG, "Failed to create MP3 decoder");
        set_state(RADIO_ERROR);
        vTaskDelete(NULL);
        return;
    }

    /* PCM output buffer — owned by this task, reused every frame */
    int16_t *pcm_buf = (int16_t *)heap_caps_malloc(
        PCM_OUT_BUF_SAMPLES * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!pcm_buf) {
        ESP_LOGE(TAG, "Failed to allocate PCM buffer");
        mp3_decoder_destroy(dec);
        set_state(RADIO_ERROR);
        vTaskDelete(NULL);
        return;
    }

    /* MP3 input buffer — accumulates partial frames */
    #define MP3_IN_BUF_SIZE 4096
    uint8_t *mp3_buf = (uint8_t *)heap_caps_malloc(MP3_IN_BUF_SIZE, MALLOC_CAP_INTERNAL);
    if (!mp3_buf) {
        ESP_LOGE(TAG, "Failed to allocate MP3 input buffer");
        heap_caps_free(pcm_buf);
        mp3_decoder_destroy(dec);
        set_state(RADIO_ERROR);
        vTaskDelete(NULL);
        return;
    }
    int mp3_buf_fill = 0;

    /* Underrun silence buffer */
    int16_t zero_buf[256] = {0};

    int consecutive_errors = 0;

    /* Stack high-water-mark tracking */
    UBaseType_t audio_min_hwm = 0xFFFF;

    ESP_LOGI(TAG, "Audio pipeline task started on Core %d", xPortGetCoreID());

    /* Capture epoch — if it changes externally, we must self-exit */
    uint32_t my_epoch = s_radio_epoch;
    set_state(RADIO_PLAYING);

    while (get_state() == RADIO_PLAYING || get_state() == RADIO_CONNECTING)
    {
        /* Track stack depth — flag if we dip below safety threshold */
        TRACK_STACK_HWM(audio_min_hwm);
        /* Resource Epoch check: if cancelled by mode switch, exit immediately */
        if (my_epoch != s_radio_epoch) {
            ESP_LOGI(TAG, "Epoch changed (task cancelled) — exiting");
            break;
        }
        /* ---- 1. Read raw MP3 data from ringbuf ---- */
        int need = MP3_IN_BUF_SIZE - mp3_buf_fill;
        if (need > 0) {
            int got = (int)psram_ringbuf_read(s_ringbuf,
                                              mp3_buf + mp3_buf_fill,
                                              need, 50); /* 50 ms timeout */
            if (got > 0) {
                mp3_buf_fill += got;
                consecutive_errors = 0;
            }
        }

        if (mp3_buf_fill == 0) {
            /* Underrun — write silence and retry (non-blocking timeout) */
            size_t written = 0;
            i2s_channel_write(s_i2s_tx_handle, zero_buf, sizeof(zero_buf),
                              &written, pdMS_TO_TICKS(20));
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        /* ---- 2. Decode one frame ---- */
        mp3_decoder_frame_t frame = {
            .pcm = pcm_buf,
            .samples = 0,
            .channels = 0,
            .hz = 0,
            .bitrate_kbps = 0,
        };

        int consumed = mp3_decoder_decode_frame(dec, mp3_buf, mp3_buf_fill, &frame);

        if (consumed < 0) {
            /* Decode error — skip a byte and try again */
            consecutive_errors++;
            mp3_buf_fill--;
            memmove(mp3_buf, mp3_buf + 1, mp3_buf_fill);
            if (consecutive_errors > 100) {
                ESP_LOGW(TAG, "Too many decode errors, resetting decoder");
                mp3_decoder_reset(dec);
                consecutive_errors = 0;
            }
            continue;
        }

        consecutive_errors = 0;

        /* Move unconsumed data to front */
        if (consumed > 0 && consumed < mp3_buf_fill) {
            memmove(mp3_buf, mp3_buf + consumed, mp3_buf_fill - consumed);
        }
        mp3_buf_fill -= (consumed > 0) ? consumed : 0;
        if (mp3_buf_fill < 0) mp3_buf_fill = 0;

        if (frame.samples <= 0) {
            continue; /* Need more data */
        }

        /* ---- 3. Reconfigure I2S if sample rate changed ---- */
        if (frame.hz > 0 && frame.hz != s_current_sample_rate) {
            i2s_reconfigure(frame.hz);
        }

        /* ---- 4. Mix stereo → mono if needed ---- */
        int16_t *i2s_data = pcm_buf;
        int i2s_samples = frame.samples * frame.channels; /* total samples */

        if (frame.channels == 2) {
            /* Simple (L+R)/2 downmix into the same buffer (in-place) */
            int n = frame.samples; /* per channel */
            for (int i = 0; i < n; i++) {
                int32_t mixed = (int32_t)pcm_buf[i * 2] + (int32_t)pcm_buf[i * 2 + 1];
                pcm_buf[i] = (int16_t)(mixed >> 1);
            }
            i2s_samples = n;
        }

        /* ---- 5. Write to I2S (bounded timeout — periodically check state) ---- */
        size_t bytes_written = 0;
        i2s_channel_write(s_i2s_tx_handle, i2s_data,
                          i2s_samples * sizeof(int16_t),
                          &bytes_written, pdMS_TO_TICKS(100));
    }

    /* Cleanup */
    ESP_LOGI(TAG, "Audio pipeline task exiting");
    mp3_decoder_destroy(dec);
    heap_caps_free(pcm_buf);
    heap_caps_free(mp3_buf);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------ */
/*  HTTP reader task (Core 0)                                           */
/* ------------------------------------------------------------------ */
static void http_reader_task(void *arg)
{
    (void)arg;

    const char *uri = s_current_uri ? s_current_uri : DEFAULT_STATION_URI;

    /* ---- Wait for STA connection (retry forever while user is in Radio mode) ----
     * Previously this aborted after 10s if WiFi wasn't up, which left the user
     * staring at a stale "Connecting..." screen with no audio. Instead we keep
     * waiting (and refreshing the status line) as long as we're still in
     * CONNECTING/PLAYING state. A stop() flips the state to STOPPING and we
     * exit cleanly. This survives slow AP association / DHCP. */
    int wait_sec = 0;
    while (!app_wifi_sta_is_connected()) {
        if (get_state() == RADIO_STOPPING) {
            ESP_LOGI(TAG, "Stop requested while waiting for WiFi — exiting");
            vTaskDelete(NULL);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        wait_sec++;
        /* Refresh the status line every ~5s so the user sees it's still trying,
           and nudge a reconnect in case the STA gave up. */
        if (wait_sec % 10 == 0) {
            app_wifi_sta_reconnect();
            app_display_radio_connecting(app_radio_get_station_name(),
                                         "Connecting WiFi...");
            ESP_LOGW(TAG, "Waiting for WiFi... (%ds)", wait_sec / 2);
        }
    }

    /* Reset temp header storage */
    s_temp_station[0] = '\0';
    s_temp_metaint = 0;

    esp_http_client_config_t cfg = {
        .url = uri,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 10000,
        .buffer_size = HTTP_READ_CHUNK + 256,
        .buffer_size_tx = 512,
        .keep_alive_enable = true,
        .event_handler = http_event_handler,
    };

    /* ---- Open the HTTP stream with a bounded number of retries ---- */
    esp_http_client_handle_t client = NULL;
    esp_err_t err = ESP_FAIL;
    int connect_attempts = 0;
    while (get_state() != RADIO_STOPPING) {
        if (!client) {
            client = esp_http_client_init(&cfg);
            if (!client) {
                ESP_LOGE(TAG, "Failed to init HTTP client");
                set_state(RADIO_ERROR);
                app_display_radio_connecting(app_radio_get_station_name(),
                                             "Stream init failed");
                vTaskDelete(NULL);
                return;
            }
            esp_http_client_set_header(client, "Icy-MetaData", "1");
            esp_http_client_set_header(client, "User-Agent",
                                       "stock_radio/1.0 ESP32-S3");
        }

        err = esp_http_client_open(client, 0);
        if (err == ESP_OK) {
            break;  /* success */
        }

        connect_attempts++;
        ESP_LOGW(TAG, "HTTP connect failed (attempt %d): %s",
                 connect_attempts, esp_err_to_name(err));
        /* Tear down and rebuild the client for a clean retry (avoids reusing a
           half-open connection). */
        esp_http_client_cleanup(client);
        client = NULL;

        if (connect_attempts >= 6) {
            ESP_LOGE(TAG, "HTTP connect failed after %d attempts, aborting",
                     connect_attempts);
            set_state(RADIO_ERROR);
            app_display_radio_connecting(app_radio_get_station_name(),
                                         "Connect failed - retry?");
            vTaskDelete(NULL);
            return;
        }
        app_display_radio_connecting(app_radio_get_station_name(),
                                     "Reconnecting...");
        /* Backoff: 1s,2s,3s... */
        vTaskDelay(pdMS_TO_TICKS(1000 * connect_attempts));
    }

    /* If we exited the loop because of a stop request, clean up and leave. */
    if (get_state() == RADIO_STOPPING) {
        if (client) esp_http_client_cleanup(client);
        vTaskDelete(NULL);
        return;
    }
    if (err != ESP_OK) {
        if (client) esp_http_client_cleanup(client);
        vTaskDelete(NULL);
        return;
    }

    /* Read content length and headers */
    int content_length = esp_http_client_fetch_headers(client);
    ESP_LOGI(TAG, "Connected to %s (status=%d, content_length=%d)",
             uri, esp_http_client_get_status_code(client), content_length);

    /* ---- Read ICY headers captured by event handler ---- */
    if (s_temp_station[0] != '\0') {
        strncpy(s_icy.station_name, s_temp_station, sizeof(s_icy.station_name) - 1);
    } else {
        /* Fall back to a readable name from the URL */
        snprintf(s_icy.station_name, sizeof(s_icy.station_name), "%s", uri);
        char *q = strchr(s_icy.station_name, '?');
        if (q) *q = '\0';
        char *slash = s_icy.station_name;
        /* Skip protocol */
        char *p = strstr(s_icy.station_name, "://");
        if (p) slash = p + 3;
        /* Use the host part as station name */
        if (strlen(slash) > 0) {
            char *path = strchr(slash, '/');
            if (path) *path = '\0';
        }
    }

    s_icy.metaint = s_temp_metaint;
    s_icy.data_bytes_until_meta = (s_icy.metaint > 0) ? s_icy.metaint : 0;
    ESP_LOGI(TAG, "Station: %s (metaint=%d)", s_icy.station_name, s_icy.metaint);

    /* Update display with station name */
    app_display_radio_show(s_icy.station_name, "");
    app_display_radio_update_volume(s_current_volume);
    app_display_radio_update_nav(s_current_station_idx, NUM_STATIONS);

    uint8_t *read_buf = (uint8_t *)heap_caps_malloc(HTTP_READ_CHUNK,
                           MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!read_buf) {
        ESP_LOGE(TAG, "Failed to allocate read buffer");
        set_state(RADIO_ERROR);
        esp_http_client_cleanup(client);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "HTTP reader task started on Core %d", xPortGetCoreID());

    /* Stack high-water-mark tracking — http_reader has only 4096 bytes */
    UBaseType_t http_min_hwm = 0xFFFF;

    /* Capture epoch — if it changes externally, we must self-exit */
    uint32_t my_epoch = s_radio_epoch;

    while (get_state() == RADIO_PLAYING || get_state() == RADIO_CONNECTING)
    {
        /* Track stack depth — high risk task, log every new low */
        TRACK_STACK_HWM(http_min_hwm);

        /* Resource Epoch check: if cancelled by mode switch, exit immediately */
        if (my_epoch != s_radio_epoch) {
            ESP_LOGI(TAG, "Epoch changed (task cancelled) — exiting");
            break;
        }

        /* Check for stop notification from app_radio_stop() */
        if (ulTaskNotifyTake(pdTRUE, 0) > 0) {
            ESP_LOGI(TAG, "Received stop notification, exiting task");
            break;
        }

        /* ---- Backpressure: pause if ring buffer is near capacity ----
         * This prevents the HTTP producer from overwhelming the decoder
         * and keeps pipeline latency bounded. When fill exceeds the
         * high-water mark, we skip read cycles and let the decoder
         * consume data until we're below the resume threshold. */
        if (psram_ringbuf_free_space(s_ringbuf) < BACKPRESSURE_LOW_WATER) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;  /* re-check epoch/notification/free_space */
        }

        int read_len = esp_http_client_read(client, (char *)read_buf, HTTP_READ_CHUNK);
        if (read_len <= 0) {
            if (get_state() != RADIO_STOPPING) {
                ESP_LOGW(TAG, "HTTP read error: %d, aborting stream", read_len);
            } else {
                ESP_LOGI(TAG, "HTTP read interrupted by stop signal (ret=%d)", read_len);
            }
            break;  /* Short-circuit: exit loop immediately — don't retry on broken client */
        }

        if (s_icy.metaint > 0) {
            /* ---- ICY metadata interleaved ---- */
            uint8_t *ptr = read_buf;
            int remaining = read_len;

            while (remaining > 0) {
                int to_data = (s_icy.data_bytes_until_meta < remaining)
                              ? s_icy.data_bytes_until_meta : remaining;

                if (to_data > 0) {
                    psram_ringbuf_write(s_ringbuf, ptr, to_data);
                    ptr += to_data;
                    remaining -= to_data;
                    s_icy.data_bytes_until_meta -= to_data;
                }

                if (s_icy.data_bytes_until_meta == 0 && remaining > 0) {
                    /* Read metadata block: first byte = length * 16 */
                    int meta_len = ptr[0] * 16;
                    ptr++;
                    remaining--;

                    if (meta_len > 0) {
                        if (meta_len <= remaining) {
                            icy_parse_metadata(&s_icy, ptr, meta_len);
                            ptr += meta_len;
                            remaining -= meta_len;
                        } else {
                            /* Partial — skip what we have and move on */
                            remaining = 0;
                        }
                    }

                    s_icy.data_bytes_until_meta = s_icy.metaint;
                }
            }
        } else {
            /* No ICY — write raw data to ringbuf */
            psram_ringbuf_write(s_ringbuf, read_buf, read_len);
        }
    }

    /* Cleanup */
    ESP_LOGI(TAG, "HTTP reader task exiting");
    heap_caps_free(read_buf);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

esp_err_t app_radio_init(void)
{
    /* ---- Create state mutex ---- */
    s_state_mutex = xSemaphoreCreateMutex();
    if (!s_state_mutex) {
        ESP_LOGE(TAG, "Failed to create state mutex");
        return ESP_ERR_NO_MEM;
    }

    /* ---- Default ICY context ---- */
    memset(&s_icy, 0, sizeof(s_icy));

    /* ---- Allocate ring buffer in PSRAM ---- */
    s_ringbuf = psram_ringbuf_create(RINGBUF_SIZE);
    if (!s_ringbuf) {
        ESP_LOGE(TAG, "Failed to create PSRAM ring buffer");
        return ESP_ERR_NO_MEM;
    }

    /* ---- Reference global I2S singleton (created at boot in main.c) ---- */
    s_i2s_tx_handle = g_i2s_tx_handle;
    if (!s_i2s_tx_handle) {
        ESP_LOGE(TAG, "I2S handle is NULL — call app_main I2S init first");
        return ESP_ERR_INVALID_STATE;
    }
    s_current_sample_rate = 0;   /* not enabled yet — will enable on app_radio_start() */

    /* Copy default URI (first station in list) */
    s_current_station_idx = 0;
    s_current_uri = strdup(s_stations[0].url);
    if (!s_current_uri) {
        return ESP_ERR_NO_MEM;
    }

    /* Default volume */
    s_current_volume = DEFAULT_VOLUME;
    es8311_codec_set_volume(s_current_volume);

    ESP_LOGI(TAG, "Radio module initialized (I2S, ringbuf %d KB, volume=%d)",
             RINGBUF_SIZE / 1024, s_current_volume);
    return ESP_OK;
}

void app_radio_start(void)
{
    radio_state_t st = get_state();
    if (st != RADIO_IDLE && st != RADIO_ERROR) {
        ESP_LOGW(TAG, "Already active (state=%s)", s_state_names[st]);
        return;
    }

    if (!app_wifi_sta_is_connected()) {
        ESP_LOGW(TAG, "WiFi STA not connected — will wait in reader task");
    }

    /* Ensure audio power rail is on (safe to call even if already on) */
    board_power_audio_on();
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Enable I2S singleton channel (disabled after boot codec probe) */
    if (s_i2s_tx_handle) {
        esp_err_t ret = i2s_channel_enable(s_i2s_tx_handle);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "I2S enable failed: %s", esp_err_to_name(ret));
            set_state(RADIO_ERROR);
            return;
        }
        ESP_LOGI(I2S_HAL_TAG, "Enabling I2S channel DMA transport... OK.");
    }

    /* Reset ring buffer */
    psram_ringbuf_reset(s_ringbuf);

    /* Unmute codec */
    es8311_codec_mute(false);

    /* Advance epoch — invalidates any stale tasks still running */
    s_radio_epoch++;
    ESP_LOGD(TAG, "Radio epoch advanced to %lu", (unsigned long)s_radio_epoch);

    /* Set state (triggers task creation below) */
    set_state(RADIO_CONNECTING);

    /* Create HTTP reader on Core 0 (WiFi is on Core 0) */
    BaseType_t created;
    created = xTaskCreatePinnedToCore(http_reader_task, "http_reader",
                                      TASK_STACK_HTTP, NULL,
                                      HTTP_READER_PRIO, &s_http_task, 0);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "Failed to create http_reader_task");
        set_state(RADIO_ERROR);
        return;
    }

    /* Create audio pipeline on Core 1 (audio processing) */
    created = xTaskCreatePinnedToCore(audio_pipeline_task, "audio_pipe",
                                      TASK_STACK_AUDIO, NULL,
                                      AUDIO_PIPELINE_PRIO, &s_audio_task, 1);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "Failed to create audio_pipeline_task");
        set_state(RADIO_ERROR);
        return;
    }

    ESP_LOGI(TAG, "Radio streaming started: %s", s_current_uri);
}

void app_radio_stop(void)
{
    radio_state_t st = get_state();
    if (st == RADIO_IDLE) return;

    ESP_LOGI(TAG, "Stopping radio (state=%s)...", s_state_names[st]);

    /* Advance epoch — all existing tasks will see the mismatch and self-exit
     * on their next iteration check. This is a cancellation-broadcast that
     * works independently of task notifications (defense in depth). */
    s_radio_epoch++;
    ESP_LOGD(TAG, "Radio epoch advanced to %lu", (unsigned long)s_radio_epoch);

    /* Signal stop — tasks watch the state and run their OWN cleanup
     * (esp_http_client_cleanup, mp3_decoder_destroy, vTaskDelete(NULL))
     * before exiting. We only join them with a timeout; force-deleting a
     * task that is blocked inside esp_http_client_read / i2s_channel_write
     * leaks its socket / DMA state and breaks subsequent re-entry. */
    set_state(RADIO_STOPPING);

    /* ---- Graceful HTTP reader shutdown via task notification ---- */
    if (s_http_task) {
        ESP_LOGI(TAG, "Signalling http_reader_task to terminate...");

        /* Notify the reader task (checked via ulTaskNotifyTake in main loop) */
        xTaskNotifyGive(s_http_task);

        /* Wait for the task to self-exit (up to ~5s).
         * The reader's main loop checks notifications before each read,
         * so it will see the signal within one read timeout (~3s max). */
        for (int i = 0; i < 50; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
            if (eTaskGetState(s_http_task) == eDeleted) {
                ESP_LOGI(TAG, "http_reader_task self-exited cleanly.");
                break;
            }
        }

        /* If the task is still blocked on a socket read, abort its delay to
         * force the read to fail, then let the error path (read_len <= 0 →
         * break) handle the exit. */
        if (eTaskGetState(s_http_task) != eDeleted) {
            ESP_LOGW(TAG, "http_reader still blocked — aborting delay");
            xTaskAbortDelay(s_http_task);
            vTaskDelay(pdMS_TO_TICKS(200));

            /* One last check */
            for (int i = 0; i < 10; i++) {
                if (eTaskGetState(s_http_task) == eDeleted) {
                    ESP_LOGI(TAG, "http_reader_task exited after delay abort.");
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(50));
            }
        }

        /* Last resort — force delete (will leak socket, but avoids deadlock) */
        if (eTaskGetState(s_http_task) != eDeleted) {
            ESP_LOGW(TAG, "http_reader_task did not self-exit — force deleting");
            vTaskDelete(s_http_task);
        }
        s_http_task = NULL;
    }

    /* Audio pipeline: it writes silence to I2S with a bounded timeout, so it
     * will see STOPPING within a few hundred ms. */
    if (s_audio_task) {
        for (int i = 0; i < 20; i++) {            /* up to ~2s */
            vTaskDelay(pdMS_TO_TICKS(100));
            if (eTaskGetState(s_audio_task) == eDeleted) break;
        }
        if (eTaskGetState(s_audio_task) != eDeleted) {
            ESP_LOGW(TAG, "audio_pipe did not self-exit — force deleting");
            vTaskDelete(s_audio_task);
        }
        s_audio_task = NULL;
    }

    /* Disable I2S singleton channel (don't destroy — preserve handle) */
    if (s_i2s_tx_handle) {
        esp_err_t ret = i2s_channel_disable(s_i2s_tx_handle);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "I2S disable: %s", esp_err_to_name(ret));
        } else {
            ESP_LOGI(I2S_HAL_TAG, "Disabling I2S channel DMA transport safely... OK.");
        }
    }

    /* Reset ring buffer */
    psram_ringbuf_reset(s_ringbuf);

    /* Mute */
    es8311_codec_mute(true);

    s_current_sample_rate = 0;
    set_state(RADIO_IDLE);
    ESP_LOGI(TAG, "Radio stopped");
}

esp_err_t app_radio_switch(const char *uri)
{
    if (!uri || strlen(uri) == 0) return ESP_ERR_INVALID_ARG;

    /* Reject if already switching */
    if (s_radio_switching) {
        ESP_LOGW(TAG, "Switch rejected: already switching");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Switching station: %s", uri);
    s_radio_switching = true;

    /* Mute audio immediately during transition */
    es8311_codec_mute(true);

    /* Update URI */
    if (s_current_uri) free(s_current_uri);
    s_current_uri = strdup(uri);
    if (!s_current_uri) {
        s_radio_switching = false;
        return ESP_ERR_NO_MEM;
    }

    /* Reset ICY context */
    memset(&s_icy, 0, sizeof(s_icy));

    radio_state_t st = get_state();
    if (st == RADIO_IDLE || st == RADIO_ERROR) {
        app_radio_start();
        s_radio_switching = false;
        return ESP_OK;
    }

    /* Stop and restart */
    app_radio_stop();
    app_radio_start();

    s_radio_switching = false;
    return ESP_OK;
}

bool app_radio_is_switching(void)
{
    return s_radio_switching;
}

const char *app_radio_get_station_name(void)
{
    /* Bounds-check the index so we always return a valid string even if
       the playlist is empty (it isn't, but be defensive). */
    if (s_current_station_idx < 0 ||
        s_current_station_idx >= (int)NUM_STATIONS) {
        return "Radio";
    }
    return s_stations[s_current_station_idx].name;
}

int app_radio_get_station(int *total)
{
    if (total) *total = (int)NUM_STATIONS;
    return s_current_station_idx;
}

int app_radio_get_station_count(void)
{
    return (int)NUM_STATIONS;
}

void app_radio_set_volume(int volume)
{
    if (volume < 0)   volume = 0;
    if (volume > 100) volume = 100;
    s_current_volume = volume;
    es8311_codec_set_volume((uint8_t)volume);
    app_display_radio_update_volume(volume);
    ESP_LOGI(TAG, "Volume set to %d", volume);
}

int app_radio_get_volume(void)
{
    return s_current_volume;
}

void app_radio_next_station(void)
{
    s_current_station_idx = (s_current_station_idx + 1) % NUM_STATIONS;
    ESP_LOGI(TAG, "Switching to next station: %s", s_stations[s_current_station_idx].name);
    app_radio_switch(s_stations[s_current_station_idx].url);
}

void app_radio_prev_station(void)
{
    s_current_station_idx = (s_current_station_idx - 1 + NUM_STATIONS) % NUM_STATIONS;
    ESP_LOGI(TAG, "Switching to prev station: %s", s_stations[s_current_station_idx].name);
    app_radio_switch(s_stations[s_current_station_idx].url);
}

void app_radio_volume_up(void)
{
    int v = s_current_volume + 10;
    if (v > 100) v = 100;
    app_radio_set_volume(v);
    ESP_LOGI(TAG, "Volume up: %d%%", v);
}

void app_radio_volume_down(void)
{
    int v = s_current_volume - 10;
    if (v < 0) v = 0;
    app_radio_set_volume(v);
    ESP_LOGI(TAG, "Volume down: %d%%", v);
}
