// The texels of GX textures in the RSX's formats, a block of a level at a time: for the PPU (texdec.c, texjob.c) and the SPUs
// (texspu.c). stdint types only.
#ifndef PS3_GX_TEXBLOCK_H
#define PS3_GX_TEXBLOCK_H

#include <stdint.h>

extern const uint8_t tex_tile_w[16], tex_tile_h[16];
extern const uint8_t tex_tile_bytes[16];
extern const uint8_t tex_kind_bytes[]; // a texel's, by TEX_ kind; 0 for TEX_DXT1

// The RSX swizzled (Morton) offset of texel (x, y) in a 2^lw x 2^lh texture, in texels.
uint32_t tex_swizzle(uint32_t x, uint32_t y, uint32_t lw, uint32_t lh);

// A 4x4 part of CMPR data at (x0, y0) of dst, as far as it is inside width x height; pitch in bytes.
void tex_cmpr(uint32_t* dst, uint32_t pitch, const uint8_t* s, uint32_t x0, uint32_t y0, uint32_t width, uint32_t height);

// w x h texels from the tiles at s, whose rows are skip bytes apart, to texel xs[x] + ys[y] of dst. pal: the palette of C4 and C8 as
// texels. Not for C14X2 and TEX_DXT1.
void tex_place(void* dst, uint32_t kind, const uint8_t* s, uint32_t skip, uint32_t fmt, uint32_t w, uint32_t h, const uint32_t* xs,
               const uint32_t* ys, const uint32_t* pal);
// The same for CMPR as TEX_DXT1: bw x bh blocks of 4x4, row blocks a line in dst.
void tex_dxt1(uint32_t* dst, uint32_t row, const uint32_t* s, uint32_t skip, uint32_t bw, uint32_t bh);

// Adds to cells (cut.h) those of the n_x x n_y texels from (x0, y0) on of a w x h level; dst, xs and ys as above.
void tex_cells(uint16_t* cells, const void* dst, uint32_t kind, const uint32_t* xs, const uint32_t* ys, uint32_t x0, uint32_t y0,
               uint32_t n_x, uint32_t n_y, uint32_t w, uint32_t h);

// The levels of a texture that go block by block: both sides are TEX_BLOCK or more. Every address is below 4 GB.
enum { TEX_BLOCK = 64, TEX_BLOCK_BYTES = TEX_BLOCK * TEX_BLOCK * 4, TEX_JOB_LEVELS = 5 };
typedef struct TexJob {
    uint32_t fmt, kind, pitch; // pitch: 0 when swizzled, else the bytes of a line
    uint32_t cells;            // the texture's clear cells are wanted
    uint32_t levels;
    struct {
        uint32_t src, dst, w, h;
        uint32_t first; // the number of its first block
    } level[TEX_JOB_LEVELS];
    uint32_t pad[2];
} TexJob;

// What the blocks add up to.
typedef struct TexSum {
    uint16_t cells[16];
} TexSum;

// Where block n is: its tiles, rows of them, in main memory, and its lines at the destination.
typedef struct TexPlace {
    uint32_t level, x, y, w, h;
    uint32_t src, src_row, src_step, src_rows; // src_rows rows of src_row bytes, src_step apart
    uint32_t dst, dst_row, dst_step, dst_rows; // as many as fit are one: a swizzled block is one row
} TexPlace;
void tex_block_place(const TexJob* j, uint32_t n, TexPlace* p);
// Converts it: in has the rows of tiles skip bytes apart; out gets the lines one after the other.
void tex_block(const TexJob* j, const TexPlace* p, const void* in, uint32_t skip, void* out, const uint32_t* pal, TexSum* sum);

// The levels from the first with a side below TEX_BLOCK on: one after the other on both sides.
typedef struct TexTail {
    uint32_t src, dst, src_bytes, dst_bytes;
    uint32_t w, h; // the texture's
    uint32_t level, levels;
} TexTail;
// Converts them from in to out. xs and ys: place for the texels of a side each. Not for C4, C8 and C14X2.
void tex_tail(const TexJob* j, const TexTail* t, const uint8_t* in, uint8_t* out, uint32_t* xs, uint32_t* ys, TexSum* sum);

#endif
