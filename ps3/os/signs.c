// The neon signs of Casino Palace, of the arcade's courses and of the winning run, and the lettering that runs there, say
// PlayStation instead of GameCube; so does the small print of the interview's screens. The pictures: tools/signs.py.
#include <stdbool.h>

#include <ps3_dolphin.h>

typedef struct Header { // of a texture in the game's file
    u32 format, offset;
    u16 width, height, levels, unk_E;
} Header;

typedef struct Picture {
    u16 width, height, levels, unk_6;
    u32 offset, unk_C;
} Picture;

typedef struct Sign {
    s32 count; // the file's textures; with the offset, that tells the file
    u32 index, offset;
    u16 width, height;
    s32 picture;
} Sign;

// Pictures of the game's with small print in them: x is its middle and y its top, for a picture 512 wide.
typedef struct Print {
    s32 count;
    u32 index, offset;
    u16 width, height;
    s32 x, y;
} Print;

enum { BLUE, RED, STRIP, LABEL };
#define CMPR 14

static const Sign signs[] = {
    {195, 57, 0x1102E0, 256, 256, BLUE}, // bg_cas
    {158, 34, 0x5DCC0, 256, 256, RED},   // bg_com
    {129, 78, 0xE2CE0, 128, 128, RED},   // bg_win_gx
    {129, 84, 0xFE6C0, 256, 32, STRIP},  // bg_win_gx
};

static const Print prints[] = {
    {15, 12, 0x47A60, 256, 128, 262, 214}, // st49
    {15, 13, 0x4D000, 512, 256, 248, 224}, // st49
    {15, 14, 0x625A0, 256, 128, 262, 220}, // st49
};
static const s32 print_colour[3] = {130, 232, 226};

// In .data: GX takes textures from the game's data segment (os.c).
__asm__(".pushsection .data.ps3_signs,\"aw\",@progbits\n"
        "        .balign 32\n"
        "ps3_sign_pictures:\n"
        "        .incbin \"" SIGNS_BIN "\"\n"
        "        .popsection\n");
extern unsigned char ps3_sign_pictures[] __attribute__((visibility("hidden")));

static void unpack565(u32 v, s32* c)
{
    c[0] = (s32) (v >> 11) * 255 / 31;
    c[1] = (s32) (v >> 5 & 63) * 255 / 63;
    c[2] = (s32) (v & 31) * 255 / 31;
}

static void block_read(const u8* p, s32 c[16][3])
{
    const u32 a = p[0] << 8 | p[1], b = p[2] << 8 | p[3];
    s32 four[4][3];
    int i, k;

    unpack565(a, four[0]);
    unpack565(b, four[1]);
    for (k = 0; k < 3; k++) {
        four[2][k] = a > b ? (2 * four[0][k] + four[1][k]) / 3 : (four[0][k] + four[1][k]) / 2;
        four[3][k] = a > b ? (four[0][k] + 2 * four[1][k]) / 3 : four[2][k];
    }
    for (i = 0; i < 16; i++) {
        const s32* from = four[p[4 + i / 4] >> (6 - 2 * (i % 4)) & 3];

        for (k = 0; k < 3; k++) {
            c[i][k] = from[k];
        }
    }
}

// Between the brightest and the darkest of its pixels.
static void block_write(u8* p, s32 c[16][3])
{
    static const u8 order[2][4] = {{0, 2, 3, 1}, {1, 3, 2, 0}};
    s32 light[16], low = 0, high = 0;
    u32 a, b;
    int i;

    for (i = 0; i < 16; i++) {
        light[i] = 2 * c[i][0] + 5 * c[i][1] + c[i][2];
        low = light[i] < light[low] ? i : low;
        high = light[i] > light[high] ? i : high;
    }
#define PACK565(v) ((u32) ((v)[0] >> 3) << 11 | (u32) ((v)[1] >> 2) << 5 | (u32) ((v)[2] >> 3))
    a = PACK565(c[high]);
    b = PACK565(c[low]);
    p[0] = (a > b ? a : b) >> 8;
    p[1] = (u8) (a > b ? a : b);
    p[2] = (a > b ? b : a) >> 8;
    p[3] = (u8) (a > b ? b : a);
    p[4] = p[5] = p[6] = p[7] = 0;
    for (i = 0; i < 16; i++) {
        // From the brightest, in thirds.
        const s32 span = a != b ? light[high] - light[low] : 0;
        const s32 third = span != 0 ? (3 * (light[high] - light[i]) + span / 2) / span : 0;

        p[4 + i / 4] |= order[a < b][third] << (6 - 2 * (i % 4));
    }
}

static u8* block_at(u8* level, u32 width, u32 bx, u32 by)
{
    return level + ((by / 2) * ((width + 7) / 8) + bx / 2) * 32 + (by % 2) * 16 + (bx % 2) * 8;
}

// Our words over the game's, in the levels that are large enough to read: `each` pixels of the words to one of the level's.
static void print_over(u8* level, u32 width, u32 height, const Print* print)
{
    const Picture* p = (const Picture*) ps3_sign_pictures + LABEL;
    const u8* words = ps3_sign_pictures + p->offset;
    s32 each;

    for (each = 512 / width; each <= 8 && width >= 64; each *= 2) {
        const s32 x0 = print->x - p->width / 2, y0 = print->y;
        u32 bx, by;

        for (by = y0 / each / 4; by <= (u32) (y0 + p->height - 1) / each / 4; by++) {
            s32 plain[16][3]; // the ground, beside the words

            block_read(block_at(level, width, x0 / each / 4 - 1, by), plain);
            for (bx = x0 / each / 4; bx <= (u32) (x0 + p->width - 1) / each / 4; bx++) {
                u8* block = block_at(level, width, bx, by);
                s32 c[16][3];
                int i, k;

                block_read(block, c);
                for (i = 0; i < 16; i++) {
                    const s32 left = (s32) (bx * 4 + i % 4) * each - x0, top = (s32) (by * 4 + i / 4) * each - y0;
                    s32 covered = 0, light = 0, x, y;

                    for (y = top; y < top + each; y++) {
                        for (x = left; x < left + each; x++) {
                            if (x >= 0 && x < p->width && y >= 0 && y < p->height) {
                                covered++;
                                light += words[y * p->width + x];
                            }
                        }
                    }
                    for (k = 0; k < 3; k++) {
                        c[i][k] = (c[i][k] * (each * each - covered) + plain[i / 4 * 4][k] * covered +
                                   (print_colour[k] - plain[i / 4 * 4][k]) * light / 255) / (each * each);
                    }
                }
                block_write(block, c);
            }
        }
        level += ((width + 7) / 8) * ((height + 7) / 8) * 32;
        width /= 2;
        height /= 2;
    }
}

static bool is_there(const s32* file, s32 count, u32 index, u32 offset, u32 width, u32 height)
{
    const Header* h = (const Header*) (file + 1) + index;

    return *file == count && h->format == CMPR && h->offset == offset && h->width == width && h->height == height;
}

// For avload.c, with a file of textures that the game has just loaded: `count`, then the headers.
void ps3_signs(s32* file)
{
    Header* headers = (Header*) (file + 1);
    u32 i;

    for (i = 0; i < sizeof(signs) / sizeof(signs[0]); i++) {
        const Sign* s = &signs[i];
        const Picture* p = (const Picture*) ps3_sign_pictures + s->picture;
        Header* h = &headers[s->index];

        if (is_there(file, s->count, s->index, s->offset, s->width, s->height)) {
            // The game adds the offset to the file's address, in 32 bits.
            h->offset = (u32) (ps3_sign_pictures + p->offset) - (u32) file;
            h->width = p->width;
            h->height = p->height;
            h->levels = p->levels;
        }
    }
    for (i = 0; i < sizeof(prints) / sizeof(prints[0]); i++) {
        const Print* p = &prints[i];

        if (is_there(file, p->count, p->index, p->offset, p->width, p->height)) {
            print_over((u8*) file + p->offset, p->width, p->height, p);
        }
    }
}
