// The button pictures: Kenney's Input Prompts (glyphs/LICENSE.txt), packed by tools/glyphs.py in the order of glyphs.h.
#include "glyphs.h"

#include <dolphin/gx/GXPriv.h>

// GXTexture.c; no header of the game's declares them.
void GXInitTexObj(GXTexObj* obj, void* image, u16 width, u16 height, u32 format, u32 wrap_s, u32 wrap_t, u8 mipmap);
void GXInitTexObjLOD(GXTexObj* obj, u32 min_filter, u32 mag_filter, f32 min_lod, f32 max_lod, f32 lod_bias, u8 bias_clamp,
                     u8 edge_lod, u32 max_aniso);

#define TF_RGBA8 6
#define LINEAR 1
#define LINEAR_MIP_LINEAR 5
#define SIZE 64
#define LEVELS 3
#define BYTES ((64 * 64 + 32 * 32 + 16 * 16) * 4)

// In .data: GX takes textures from the game's data segment (os.c).
__asm__(".pushsection .data.ps3_glyphs,\"aw\",@progbits\n"
        "        .balign 32\n"
        "ps3_glyph_pictures:\n"
        "        .incbin \"" GLYPHS_BIN "\"\n"
        "        .popsection\n");
extern unsigned char ps3_glyph_pictures[GLYPH_COUNT][BYTES] __attribute__((visibility("hidden")));

const unsigned char* ps3_glyph_picture(int glyph)
{
    return ps3_glyph_pictures[glyph];
}

void* ps3_glyph_texture(int glyph)
{
    static GXTexObj texture;

    GXInitTexObj(&texture, ps3_glyph_pictures[glyph], SIZE, SIZE, TF_RGBA8, 0, 0, 1);
    // The bias keeps the largest level at the 2X size, 48 pixels.
    GXInitTexObjLOD(&texture, LINEAR_MIP_LINEAR, LINEAR, 0.0f, LEVELS - 1, -0.4f, 0, 0, 0);
    return &texture;
}
