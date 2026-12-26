// The menu's pictures (art.h). The program holds none of the game's: they are read from the disc at the start.
#include "art.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>

#include "../dvd/dvd.h"
#include "../gx/texdec.h"
#include "glyphs.h"

#define LETTER 24
#define LETTERS 120 // the file goes on with Japanese
#define LETTER_BYTES (LETTER * LETTER / 2)
#define ACROSS 16

static const struct {
    const char* file;
    int first, texture;
} sources[] = {
    { "/bmp_e/bmp_opt.tpl.lz", ART_OPTIONS, 4 }, { "/bmp_e/bmp_sel.tpl.lz", ART_COURSE, 17 },
    { "/bmp_e/bmp_sel.tpl.lz", ART_MACHINE, 20 }, { "/bmp_e/bmp_sel.tpl.lz", ART_SLOT, 6 },
    { "/bmp_e/bmp_sel.tpl.lz", ART_ARROW, 12 },
    { "/bmp_e/bmp_com.tpl.lz", ART_WINDOW, 2 },    { "/bmp_e/bmp_rac.tpl.lz", ART_LOGO, 31 },
    { "/bmp_e/bmp_rac.tpl.lz", ART_SPEED, 44 },   { "/bmp_e/bmp_rac.tpl.lz", ART_TIME, 78 },
};

static Image art[ART_COUNT];
static struct {
    u8 left, right; // the columns with ink
} ink[LETTERS];

static u32 be32(const u8* p)
{
    return (u32) p[0] << 24 | (u32) p[1] << 16 | (u32) p[2] << 8 | p[3];
}

static u32 le32(const u8* p)
{
    return (u32) p[3] << 24 | (u32) p[2] << 16 | (u32) p[1] << 8 | p[0];
}

static Image new_image(int w, int h)
{
    Image m = { calloc((size_t) (w * h), 4), w, h };

    return m;
}

// LZSS with a window of 4 KB that begins 18 bytes before its end, as the game's own files have it.
static u8* unpack(const u8* d, u32 length, u32* size)
{
    u8* out;
    u32 i = 8, n = 0, flags = 0;
    int left = 0;

    if (length < 8 || (*size = le32(d + 4)) > (4 << 20) || (out = calloc(1, *size)) == NULL) {
        return NULL;
    }
    while (n < *size && i < length) {
        if (left == 0) {
            flags = d[i++];
            left = 8;
            continue;
        }
        if (flags & 1) {
            out[n++] = d[i++];
        } else if (i + 1 < length) {
            u32 at = d[i] | (u32) (d[i + 1] & 0xF0) << 4, count = (d[i + 1] & 0xF) + 3;
            u32 back = (0xFEE + n - at) & 0xFFF;

            i += 2;
            back = back == 0 ? 0x1000 : back;
            for (; count != 0 && n < *size; count--, n++) {
                out[n] = n >= back ? out[n - back] : 0;
            }
        } else {
            break;
        }
        flags >>= 1;
        left--;
    }
    return out;
}

static bool take(const u8* tpl, u32 size, u32 texture, Image* to)
{
    const u8* e = tpl + 4 + 16 * texture;
    u32 fmt, at, w, h;

    if (size < 4 || texture >= be32(tpl) || 20 + 16 * texture > size) {
        return false;
    }
    fmt = be32(e);
    at = be32(e + 4);
    w = be32(e + 8) >> 16;
    h = be32(e + 8) & 0xFFFF;
    if (w == 0 || h == 0 || w > 1024 || h > 1024 || at > size || tex_size(fmt, w, h) > size - at) {
        return false;
    }
    *to = new_image((int) w, (int) h);
    if (to->pixels == NULL) {
        return false;
    }
    tex_decode(to->pixels, w * 4, tpl + at, fmt, w, h, NULL, 0, 0);
    return true;
}

static bool load_letters(void)
{
    static u32 cell[LETTER * LETTER];
    u8* d;
    u32 size;
    Image* m = &art[ART_LETTERS];
    int g, x, y;

    d = ps3_dvd_read_file("/font/fnt_asc_24x24.bin", &size);
    if (d == NULL || size < LETTERS * LETTER_BYTES) {
        free(d);
        return false;
    }
    *m = new_image(ACROSS * LETTER, (LETTERS + ACROSS - 1) / ACROSS * LETTER);
    for (g = 0; m->pixels != NULL && g < LETTERS; g++) {
        tex_decode(cell, LETTER * 4, d + g * LETTER_BYTES, TF_I4, LETTER, LETTER, NULL, 0, 0);
        ink[g].left = LETTER;
        for (y = 0; y < LETTER; y++) {
            for (x = 0; x < LETTER; x++) {
                u32 a = cell[y * LETTER + x] & 0xFF;

                m->pixels[(g / ACROSS * LETTER + y) * m->w + g % ACROSS * LETTER + x] = a << 24 | 0xFFFFFF;
                if (a > 0x40) {
                    ink[g].left = x < ink[g].left ? x : ink[g].left;
                    ink[g].right = x > ink[g].right ? x : ink[g].right;
                }
            }
        }
    }
    free(d);
    return m->pixels != NULL;
}

bool art_load(void)
{
    static int loaded; // 1: yes, 2: it failed
    const char* have = "";
    u8 *packed, *tpl = NULL;
    u32 length, size = 0;
    size_t i;

    if (loaded != 0) {
        return loaded == 1;
    }
    loaded = load_letters() ? 1 : 2;
    if (loaded == 2) {
        OSReport("menu: the disc has no letters\n");
    }
    for (i = 0; i < sizeof(sources) / sizeof(sources[0]) && loaded == 1; i++) {
        if (strcmp(have, sources[i].file) != 0) {
            have = sources[i].file;
            free(tpl);
            packed = ps3_dvd_read_file(have, &length);
            tpl = packed != NULL ? unpack(packed, length, &size) : NULL;
            free(packed);
        }
        if (tpl == NULL || !take(tpl, size, (u32) sources[i].texture, &art[sources[i].first])) {
            OSReport("menu: %s has no picture %d\n", have, sources[i].texture);
            loaded = 2;
        }
    }
    free(tpl);
    return loaded == 1;
}

const Image* art_get(int which)
{
    return &art[which];
}

Image art_glyph(int glyph)
{
    static Image glyphs[GLYPH_COUNT];
    Image* m = &glyphs[glyph];

    if (m->pixels == NULL) {
        *m = new_image(64, 64);
        if (m->pixels != NULL) {
            tex_decode(m->pixels, 64 * 4, ps3_glyph_picture(glyph), TF_RGBA8, 64, 64, NULL, 0, 0);
        }
    }
    return *m;
}

// s over d, both with their own alpha.
static inline u32 over(u32 d, u32 s, u32 a)
{
    u32 da, out, k, c = 0;

    if (a == 0) {
        return d;
    }
    da = (d >> 24) * (255 - a) / 255;
    out = a + da;
    for (k = 0; k < 24; k += 8) {
        c |= (((s >> k) & 0xFF) * a + ((d >> k) & 0xFF) * da) / out << k;
    }
    return out << 24 | c;
}

void art_copy(const Image* to, int x, int y, const u32* from, int w, int h)
{
    int i, j;

    for (j = 0; j < h && y + j < to->h; j++) {
        for (i = 0; i < w && x + i < to->w; i++) {
            u32 c = from[j * w + i], *d = &to->pixels[(y + j) * to->w + x + i];

            *d = over(*d, c, c >> 24);
        }
    }
}

void art_fill(const Image* to, Box at, u32 argb)
{
    int x, y, x0 = (int) lroundf(at.x), x1 = (int) lroundf(at.x + at.w), y0 = (int) lroundf(at.y), y1 = (int) lroundf(at.y + at.h);

    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > to->w ? to->w : x1;
    y1 = y1 > to->h ? to->h : y1;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            to->pixels[y * to->w + x] = over(to->pixels[y * to->w + x], argb, argb >> 24);
        }
    }
}

// The texels that make up one pixel, along one axis: a tent as wide as the pixel, and at least as a texel.
#define TAPS 8
typedef struct Span {
    int first, n;
    float weight[TAPS];
} Span;

static void make_spans(Span* s, int first, int count, float at, float size, float from, float part)
{
    const float step = part / size, reach = fabsf(step) > 1.0f ? fabsf(step) : 1.0f;
    int i, k;

    for (i = 0; i < count; i++) {
        float c = from + ((float) (first + i) + 0.5f - at) * step - 0.5f, sum = 0.0f;
        int a = (int) ceilf(c - reach), b = (int) floorf(c + reach);

        s[i].first = a;
        s[i].n = b - a + 1 > TAPS ? TAPS : b - a + 1;
        for (k = 0; k < s[i].n; k++) {
            float w = 1.0f - fabsf((float) (a + k) - c) / reach;

            s[i].weight[k] = w;
            sum += w;
        }
        for (k = 0; k < s[i].n; k++) {
            s[i].weight[k] /= sum;
        }
    }
}

static int clamp(int v, float from, float size)
{
    int lo = (int) (size < 0 ? from + size : from), hi = (int) (size < 0 ? from : from + size) - 1; // below 0: mirrored

    return v < lo ? lo : v > hi ? hi : v;
}

#define MAX_SIDE 1024

void art_draw(const Image* to, Box at, const Image* from, Box part, u32 tint)
{
    static Span across[MAX_SIDE], down[MAX_SIDE];
    int x0 = (int) lroundf(at.x), y0 = (int) lroundf(at.y), x1 = (int) lroundf(at.x + at.w), y1 = (int) lroundf(at.y + at.h);
    float t[4] = { (tint >> 24) / 255.0f, ((tint >> 16) & 0xFF) / 255.0f, ((tint >> 8) & 0xFF) / 255.0f, (tint & 0xFF) / 255.0f };
    int x, y, i, j;

    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > to->w ? to->w : x1;
    y1 = y1 > to->h ? to->h : y1;
    if (from->pixels == NULL || x1 <= x0 || y1 <= y0 || x1 - x0 > MAX_SIDE || y1 - y0 > MAX_SIDE) {
        return;
    }
    make_spans(across, x0, x1 - x0, at.x, at.w, part.x, part.w);
    make_spans(down, y0, y1 - y0, at.y, at.h, part.y, part.h);
    for (y = y0; y < y1; y++) {
        const Span* v = &down[y - y0];

        for (x = x0; x < x1; x++) {
            const Span* h = &across[x - x0];
            float a = 0, r = 0, g = 0, b = 0;

            for (j = 0; j < v->n; j++) {
                const u32* row = &from->pixels[clamp(v->first + j, part.y, part.h) * from->w];

                for (i = 0; i < h->n; i++) {
                    u32 c = row[clamp(h->first + i, part.x, part.w)];
                    float w = v->weight[j] * h->weight[i] * (float) (c >> 24);

                    a += w;
                    r += w * (float) ((c >> 16) & 0xFF);
                    g += w * (float) ((c >> 8) & 0xFF);
                    b += w * (float) (c & 0xFF);
                }
            }
            if (a > 0.5f) {
                u32 c = (u32) (r / a * t[1]) << 16 | (u32) (g / a * t[2]) << 8 | (u32) (b / a * t[3]);
                u32* d = &to->pixels[y * to->w + x];

                a *= t[0];
                *d = over(*d, c, a >= 254.5f ? 255 : (u32) (a + 0.5f));
            }
        }
    }
}

void art_frame(const Image* to, Box at, const Image* from, float corner, float size, u32 tint)
{
    const float sx[4] = { 0, corner, (float) from->w - corner, (float) from->w };
    const float sy[4] = { 0, corner, (float) from->h - corner, (float) from->h };
    const float dx[4] = { at.x, at.x + size, at.x + at.w - size, at.x + at.w };
    const float dy[4] = { at.y, at.y + size, at.y + at.h - size, at.y + at.h };
    int i, j;

    for (j = 0; j < 3; j++) {
        for (i = 0; i < 3; i++) {
            art_draw(to, (Box) { dx[i], dy[j], dx[i + 1] - dx[i], dy[j + 1] - dy[j] }, from,
                     (Box) { sx[i], sy[j], sx[i + 1] - sx[i], sy[j + 1] - sy[j] }, tint);
        }
    }
}

// The letter's place in the game's font, whose order is that of its table lbl_1_data_1A3B8 (font.c); -1: a space.
static int letter(char c)
{
    static const char other[] = ".,:?!/()+-='&*";
    static const u8 places[] = { 4, 3, 6, 8, 9, 18, 27, 28, 39, 40, 42, 24, 49, 50 };
    const char* p;

    if (c >= '0' && c <= '9') {
        return 58 + c - '0';
    }
    if (c >= 'A' && c <= 'Z') {
        return 68 + c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return 94 + c - 'a';
    }
    p = c != '\0' ? strchr(other, c) : NULL;
    return p != NULL ? places[p - other] : -1;
}

float art_text(const Image* to, float x, float y, float size, const char* s, u32 argb)
{
    const float scale = size / LETTER, start = x;

    for (; *s != '\0'; s++) {
        int g = letter(*s);
        bool digit = *s >= '0' && *s <= '9';
        float left, w;

        if (g < 0) {
            x += 8 * scale;
            continue;
        }
        // All digits are as wide as a 0, so that a number that changes stays in its place.
        left = digit ? ink[58].left : ink[g].left;
        w = (digit ? ink[58].right : ink[g].right) - left + 1;
        if (to != NULL) {
            // A texel more at each side, for the soft edge.
            art_draw(to, (Box) { x - scale, y, (w + 2) * scale, size }, &art[ART_LETTERS],
                     (Box) { g % ACROSS * LETTER + left - 1, g / ACROSS * LETTER, w + 2, LETTER }, argb);
        }
        x += (w + 3) * scale;
    }
    return x - start;
}
