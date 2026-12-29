// GX colours as 0xAARRGGBB, for the PPU and the SPUs.
#ifndef PS3_GX_TEXEL_H
#define PS3_GX_TEXEL_H

#include <stdint.h>

static inline uint16_t be16(const uint8_t* p)
{
    return (uint16_t) (p[0] << 8 | p[1]);
}

static inline uint32_t argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
    return a << 24 | r << 16 | g << 8 | b;
}

static inline uint32_t x5(uint32_t v)
{
    return v << 3 | v >> 2;
}

static inline uint32_t x6(uint32_t v)
{
    return v << 2 | v >> 4;
}

static inline uint32_t x3(uint32_t v)
{
    return v << 5 | v << 2 | v >> 1;
}

static inline uint32_t rgb565(uint32_t c)
{
    return argb(0xFF, x5(c >> 11), x6((c >> 5) & 0x3F), x5(c & 0x1F));
}

static inline uint32_t rgb5a3(uint32_t c)
{
    if (c & 0x8000) {
        return argb(0xFF, x5((c >> 10) & 0x1F), x5((c >> 5) & 0x1F), x5(c & 0x1F));
    }
    return argb(x3((c >> 12) & 7), ((c >> 8) & 0xF) * 17, ((c >> 4) & 0xF) * 17, (c & 0xF) * 17);
}

static inline uint32_t ia8(uint32_t c)
{
    uint32_t a = c >> 8, i = c & 0xFF;
    return argb(a, i, i, i);
}

#endif
