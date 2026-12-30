// Textures that the PPU (texjob.c) and the spare SPUs (texspu.c) convert together. stdint types only.
#ifndef PS3_GX_TEX_SHARED_H
#define PS3_GX_TEX_SHARED_H

#include <stdint.h>

#include "spu_load.h"
#include "texblock.h"

#define TEX_WORKERS 4

// Each 128-byte line has one side that writes it, but for the first.
typedef struct TexShared {
    // Atomic: the blocks of the job that nobody has taken, and its number. The PPU sets the number while there are none.
    uint32_t left, number;
    uint32_t leave; // the programs end
    uint32_t jpeg;  // a JpegShared: worker 0 decodes the video's pictures too; 0: none
    uint32_t lists; // a ListShared: display lists to convert, after the textures; 0: none
    uint32_t atomic_pad[27];

    // PPU, while no block is left.
    TexJob job __attribute__((aligned(128)));
    uint32_t pal[256] __attribute__((aligned(128)));

    // Each worker: of the job with this number, the blocks it has done and what they add up to; written after each block.
    struct {
        uint32_t number, done;
        TexSum sum;
        SpuLoad load;
    } __attribute__((aligned(128))) worker[TEX_WORKERS];
} __attribute__((aligned(128))) TexShared;

#endif
