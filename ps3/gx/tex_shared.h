// What the spare SPUs' program (texspu.c) is started with. stdint types only.
#ifndef PS3_GX_TEX_SHARED_H
#define PS3_GX_TEX_SHARED_H

#include <stdint.h>

#include "spu_load.h"

#define TEX_WORKERS 4

// Each 128-byte line has one side that writes it, but for the first.
typedef struct TexShared {
    // PPU
    uint32_t leave; // the programs end
    uint32_t jpeg;  // a JpegShared: worker 0 decodes the video's pictures too; 0: none
    uint32_t lists; // a ListShared: display lists and textures to convert; 0: none
    uint32_t ppu_pad[29];

    struct {
        SpuLoad load;
    } __attribute__((aligned(128))) worker[TEX_WORKERS];
} __attribute__((aligned(128))) TexShared;

#endif
