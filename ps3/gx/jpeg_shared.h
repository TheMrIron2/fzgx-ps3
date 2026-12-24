// What the PPU (jpeg.c) and the picture decoder's SPU program (jpegspu.c) share. No other header: both sides include it.
#ifndef PS3_GX_JPEG_SHARED_H
#define PS3_GX_JPEG_SHARED_H

#include <stdint.h>

#define JPEG_IN_MAX (32 * 1024)
#define JPEG_OUT_SIZE (128 * 128 * 4) // one RGBA8 texture
#define JPEG_WORK_SIZE (16 * 1024)    // what the game gives the decoder

#define JPEG_MEMORY (JPEG_IN_MAX + JPEG_OUT_SIZE + JPEG_WORK_SIZE)

// Each 128-byte line has one side that writes it.
typedef struct JpegShared {
    // PPU.
    uint32_t asked; // the number of pictures asked for; written last
    uint32_t in_ea, in_size, out_ea;
    uint32_t leave; // the program ends once it has done what was asked for: another goes on (smoothspu.c)
    uint32_t ppu_pad[27];

    // SPU. Written after the picture.
    uint32_t done; // the last picture that the SPU is done with
    uint32_t good; // the pictures it could decode
    uint32_t spu_pad[30];
} __attribute__((aligned(128))) JpegShared;

#endif
