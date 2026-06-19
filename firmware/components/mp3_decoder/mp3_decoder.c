#include "mp3_decoder.h"

#include <stdlib.h>
#include <string.h>
#include <esp_log.h>

/* Define this before including minimp3.h to compile the implementation */
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define TAG "MP3_DEC"

struct mp3_decoder_s {
    mp3dec_t       handle;
    mp3dec_frame_info_t last_info;
    bool           inited;
};

mp3_decoder_t *mp3_decoder_create(void)
{
    mp3_decoder_t *dec = calloc(1, sizeof(mp3_decoder_t));
    if (!dec) {
        ESP_LOGE(TAG, "Failed to allocate decoder");
        return NULL;
    }

    mp3dec_init(&dec->handle);
    dec->inited = true;

    ESP_LOGD(TAG, "Decoder created");
    return dec;
}

int mp3_decoder_decode_frame(mp3_decoder_t *dec,
                              const uint8_t *mp3_data, int mp3_bytes,
                              mp3_decoder_frame_t *frame)
{
    if (!dec || !dec->inited || !mp3_data || !frame) {
        return -1;
    }

    mp3dec_frame_info_t info;
    int16_t *pcm_buf = NULL;

    /* If frame already has a buffer, use it; otherwise allocate one */
    if (frame->pcm) {
        pcm_buf = frame->pcm;
    }

    int samples = mp3dec_decode_frame(&dec->handle,
                                       mp3_data, mp3_bytes,
                                       pcm_buf, &info);

    if (samples < 0) {
        ESP_LOGW(TAG, "Decode error");
        return -1;
    }

    /* Store output info */
    dec->last_info = info;

    if (frame->pcm == NULL && samples > 0) {
        /* Caller didn't provide buffer — cannot return data */
        frame->samples = 0;
    } else {
        frame->samples = samples;
    }
    frame->channels     = info.channels;
    frame->hz           = info.hz;
    frame->bitrate_kbps = info.bitrate_kbps;

    /* Return number of bytes consumed */
    return (info.frame_bytes > 0) ? info.frame_bytes : 0;
}

void mp3_decoder_reset(mp3_decoder_t *dec)
{
    if (!dec || !dec->inited) return;
    mp3dec_init(&dec->handle);
    memset(&dec->last_info, 0, sizeof(dec->last_info));
    ESP_LOGD(TAG, "Decoder reset");
}

void mp3_decoder_destroy(mp3_decoder_t *dec)
{
    if (!dec) return;
    dec->inited = false;
    free(dec);
    ESP_LOGD(TAG, "Decoder destroyed");
}
