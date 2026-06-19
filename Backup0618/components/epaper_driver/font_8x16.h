#ifndef FONT_8X16_H
#define FONT_8X16_H

#include <stdint.h>

/**
 * @brief Get 8x16 bitmap for an ASCII character
 * 
 * @param ch ASCII character
 * @return const uint8_t* Pointer to 16-byte glyph, or NULL if not found
 */
const uint8_t *font_8x16_get(char ch);

#endif /* FONT_8X16_H */
