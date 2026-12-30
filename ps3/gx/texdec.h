// GX texture formats to 0xAARRGGBB texels (big-endian words, as the RSX's A8R8G8B8 reads them).
#ifndef PS3_GX_TEXDEC_H
#define PS3_GX_TEXDEC_H

#include <stdbool.h>

#include <dolphin/types.h>

enum {
    TF_I4 = 0, TF_I8 = 1, TF_IA4 = 2, TF_IA8 = 3, TF_RGB565 = 4, TF_RGB5A3 = 5, TF_RGBA8 = 6, TF_C4 = 8,
    TF_C8 = 9, TF_C14X2 = 10, TF_CMPR = 14
};
enum { TL_IA8 = 0, TL_RGB565 = 1, TL_RGB5A3 = 2 };

// Bytes of one level in GX memory (whole tiles).
u32 tex_size(u32 fmt, u32 width, u32 height);
bool tex_is_ci(u32 fmt);
// One level into dst texel by texel, for the tests to compare with (pitch bytes per row). tlut: the palette in GX memory for C4, C8 and C14X2.
void tex_decode(u32* dst, u32 pitch, const u8* src, u32 fmt, u32 width, u32 height, const u8* tlut, u32 tlut_fmt,
                u32 tlut_entries);
// All levels of a texture as the RSX reads them, into dst, with their TEX_ kind (rsxdev.h); returns the bytes. pitch is 0 for a swizzled texture
// (power-of-two sides), else the bytes per row of a linear one of a single level. dst holds 4 bytes a texel.
// opaque: every texel has an alpha of 1.
u32 tex_convert(void* dst, u32* kind, u32* pitch, bool* opaque, const u8* src, u32 fmt, u32 width, u32 height, u32 levels,
                const u8* tlut, u32 tlut_fmt, u32 tlut_entries);

// The same in steps: what the texture becomes, then level by level.
#define TEX_SIDE_MAX 1024
typedef struct TexPlan {
    u32 kind, pitch, bytes; // as tex_convert's
    u32 fmt, width, height, levels;
    const u8* tlut;
    u32 tlut_fmt, tlut_entries;
    u32 pal[256] __attribute__((aligned(16))); // of C4 and C8, as texels
} TexPlan;
void tex_plan(TexPlan* p, const u8* src, u32 fmt, u32 width, u32 height, u32 levels, const u8* tlut, u32 tlut_fmt, u32 tlut_entries);
// Whether every texel has an alpha of 1, from the data as it is. It may say no for one whose unused texels, which fill its tiles, have not.
bool tex_is_opaque(const TexPlan* p, const u8* src);
// The bytes of a level as it becomes; they come one after the other.
u32 tex_level_bytes(const TexPlan* p, u32 level);
// src: the level's own data. cells: gets the level's cells too (cut.h), or NULL. Whether every texel has an alpha of 1.
bool tex_level(void* dst, const TexPlan* p, const u8* src, u32 level, u16* cells);

#endif
