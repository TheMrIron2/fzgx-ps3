// The pictures of the DualShock 3's buttons, which take the place of the GameCube's in the game's texts.
#ifndef PS3_PAD_GLYPHS_H
#define PS3_PAD_GLYPHS_H

enum {
    GLYPH_CROSS,
    GLYPH_SQUARE,
    GLYPH_CIRCLE,
    GLYPH_TRIANGLE,
    GLYPH_R1,
    GLYPH_L2,
    GLYPH_R2,
    GLYPH_START,
    GLYPH_STICK_L,
    GLYPH_STICK_R,
    GLYPH_DPAD,
    GLYPH_COUNT
};

// A GXTexObj with the picture, good until the next call.
void* ps3_glyph_texture(int glyph);
// The largest level: 64 x 64, GX's RGBA8.
const unsigned char* ps3_glyph_picture(int glyph);

#endif
