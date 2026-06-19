#ifndef MP3_DECODER_H
#define MP3_DECODER_H

#include <stdint.h>
#include <stdbool.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief MP3 decoder frame output
 */
typedef struct {
    int16_t *pcm;           /**< PCM samples (interleaved if stereo) */
    int      samples;        /**< Number of PCM samples per channel */
    int      channels;       /**< 1=mono, 2=stereo */
    int      hz;             /**< Sample rate in Hz (e.g. 44100) */
    int      bitrate_kbps;   /**< Bitrate of decoded frame */
} mp3_decoder_frame_t;

/**
 * @brief Opaque MP3 decoder handle
 */
typedef struct mp3_decoder_s mp3_decoder_t;

/**
 * @brief Initialize MP3 decoder
 * 
 * Allocates and initializes a new minimp3 decoder instance.
 * 
 * @return mp3_decoder_t* Decoder handle, or NULL on failure
 */
mp3_decoder_t *mp3_decoder_create(void);

/**
 * @brief Decode a single MP3 frame
 * 
 * Feed raw MP3 data to the decoder. The decoder will consume
 * as many bytes as needed for one frame and produce PCM output.
 * 
 * @param dec Decoder handle
 * @param mp3_data Pointer to MP3 data buffer
 * @param mp3_bytes Number of bytes available in the buffer
 * @param[out] frame Decoded frame output
 * @return int Number of bytes consumed from the input buffer,
 *             0 if need more data, negative on error
 */
int mp3_decoder_decode_frame(mp3_decoder_t *dec,
                              const uint8_t *mp3_data, int mp3_bytes,
                              mp3_decoder_frame_t *frame);

/**
 * @brief Reset decoder state
 * 
 * Call this when seeking or switching streams.
 * 
 * @param dec Decoder handle
 */
void mp3_decoder_reset(mp3_decoder_t *dec);

/**
 * @brief Destroy MP3 decoder and free resources
 * 
 * @param dec Decoder handle
 */
void mp3_decoder_destroy(mp3_decoder_t *dec);

#ifdef __cplusplus
}
#endif

#endif /* MP3_DECODER_H */
