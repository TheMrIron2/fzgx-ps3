// The picture of the DualShock 3 behind the list of controls, and its parts that light up: ds3/LICENSE.txt,
// packed by tools/pad_picture.py.
#include "glyphs.h"

#include <ps3_dolphin.h>

#include "../gx/backend.h"
#include "../os/options.h"

typedef struct Picture {
    u16 x, y, width, height;
    u32 offset, format;
} Picture;

// In .data: GX takes textures from the game's data segment (os.c).
__asm__(".pushsection .data.ps3_ds3,\"aw\",@progbits\n"
        "        .balign 32\n"
        "ps3_ds3_pictures:\n"
        "        .incbin \"" DS3_BIN "\"\n"
        "        .popsection\n");
extern unsigned char ps3_ds3_pictures[] __attribute__((visibility("hidden")));

// A pixel of the picture is one of 1920x1080: 4/9 of the 640x480 units that the game places its sprites in.
#define UNIT (4.0f / 9.0f)
#define WIDTH 896
#define LEFT (320.0f - WIDTH * UNIT / 2)
#define TOP 147.0f

// For option/_prolog.c: the whole pad for a glyph of -1, or what lights up of it, and where it goes.
void* ps3_pad_picture(int glyph, f32* x, f32* y, f32* scale, u32* format, u16* width, u16* height)
{
    const Picture* p = (const Picture*) ps3_ds3_pictures;
    // 640x448 has fewer than half of the pixels.
    const bool half = glyph < 0 && ps3_option(OPT_RESOLUTION) == GX_RSX_640X448;

    p += glyph < 0 ? half : 2 + glyph;
    *x = LEFT + p->x * UNIT;
    *y = TOP + p->y * UNIT;
    *scale = half ? 2 * UNIT : UNIT;
    *format = p->format;
    *width = p->width;
    *height = p->height;
    return ps3_ds3_pictures + p->offset;
}
