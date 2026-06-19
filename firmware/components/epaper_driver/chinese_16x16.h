#ifndef CHINESE_16X16_H
#define CHINESE_16X16_H

#include <stdint.h>

/**
 * @brief Get 16x16 bitmap for a UTF-8 Chinese character
 * 
 * @param utf8_bytes 3-byte UTF-8 sequence
 * @return const uint8_t* Pointer to 32-byte glyph, or NULL if not in table
 */
const uint8_t *chinese_16x16_get(const char utf8_bytes[3]);

#endif /* CHINESE_16X16_H */
