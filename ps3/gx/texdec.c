// GX texture decoding. Tile layouts and colour expansion as Dolphin's TextureDecoder_Common.
#include "texdec.h"

#include "rsxdev.h"

static const u8 tile_w[16] = { 8, 8, 8, 4, 4, 4, 4, 0, 8, 8, 4, 0, 0, 0, 8, 0 };
static const u8 tile_h[16] = { 8, 4, 4, 4, 4, 4, 4, 0, 8, 4, 4, 0, 0, 0, 8, 0 };
// Bytes per tile.
static const u8 tile_bytes[16] = { 32, 32, 32, 32, 32, 32, 64, 0, 32, 32, 32, 0, 0, 0, 32, 0 };

u32 tex_size(u32 fmt, u32 width, u32 height)
{
    u32 tw, th;

    fmt &= 0xF;
    if (tile_w[fmt] == 0) {
        return 0;
    }
    tw = (width + tile_w[fmt] - 1) / tile_w[fmt];
    th = (height + tile_h[fmt] - 1) / tile_h[fmt];
    return tw * th * tile_bytes[fmt];
}

bool tex_is_ci(u32 fmt)
{
    return fmt == TF_C4 || fmt == TF_C8 || fmt == TF_C14X2;
}

static inline u16 be16(const u8* p)
{
    return (u16) (p[0] << 8 | p[1]);
}

static inline u32 argb(u32 a, u32 r, u32 g, u32 b)
{
    return a << 24 | r << 16 | g << 8 | b;
}

static inline u32 x5(u32 v)
{
    return v << 3 | v >> 2;
}

static inline u32 x6(u32 v)
{
    return v << 2 | v >> 4;
}

static inline u32 x3(u32 v)
{
    return v << 5 | v << 2 | v >> 1;
}

static inline u32 rgb565(u32 c)
{
    return argb(0xFF, x5(c >> 11), x6((c >> 5) & 0x3F), x5(c & 0x1F));
}

static inline u32 rgb5a3(u32 c)
{
    if (c & 0x8000) {
        return argb(0xFF, x5((c >> 10) & 0x1F), x5((c >> 5) & 0x1F), x5(c & 0x1F));
    }
    return argb(x3((c >> 12) & 7), ((c >> 8) & 0xF) * 17, ((c >> 4) & 0xF) * 17, (c & 0xF) * 17);
}

static inline u32 ia8(u32 c)
{
    u32 a = c >> 8, i = c & 0xFF;
    return argb(a, i, i, i);
}

static u32 palette(const u8* tlut, u32 tlut_fmt, u32 entries, u32 index)
{
    u32 c;

    if (tlut == NULL || index >= entries) {
        return 0;
    }
    c = be16(tlut + 2 * index);
    return tlut_fmt == TL_IA8 ? ia8(c) : tlut_fmt == TL_RGB565 ? rgb565(c) : rgb5a3(c);
}

static inline u32 blend(u32 a, u32 b)
{
    return (a * 5 + b * 3) >> 3;
}

// One 4x4 CMPR sub-block at (x0, y0).
static void cmpr_block(u32* dst, u32 pitch, const u8* s, u32 x0, u32 y0, u32 width, u32 height)
{
    u32 c0 = be16(s), c1 = be16(s + 2), idx = (u32) s[4] << 24 | (u32) s[5] << 16 | (u32) s[6] << 8 | s[7];
    u32 r0 = x5(c0 >> 11), g0 = x6((c0 >> 5) & 0x3F), b0 = x5(c0 & 0x1F);
    u32 r1 = x5(c1 >> 11), g1 = x6((c1 >> 5) & 0x3F), b1 = x5(c1 & 0x1F);
    u32 pal[4], x, y;

    pal[0] = argb(0xFF, r0, g0, b0);
    pal[1] = argb(0xFF, r1, g1, b1);
    if (c0 > c1) {
        pal[2] = argb(0xFF, blend(r0, r1), blend(g0, g1), blend(b0, b1));
        pal[3] = argb(0xFF, blend(r1, r0), blend(g1, g0), blend(b1, b0));
    } else {
        pal[2] = argb(0xFF, (r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2);
        pal[3] = argb(0x00, r1, g1, b1);
    }
    for (y = 0; y < 4; y++) {
        for (x = 0; x < 4; x++) {
            if (x0 + x < width && y0 + y < height) {
                u32* row = (u32*) ((u8*) dst + (y0 + y) * pitch);
                row[x0 + x] = pal[(idx >> (30 - 2 * (y * 4 + x))) & 3];
            }
        }
    }
}

void tex_decode(u32* dst, u32 pitch, const u8* src, u32 fmt, u32 width, u32 height, const u8* tlut, u32 tlut_fmt,
                u32 tlut_entries)
{
    u32 tw = tile_w[fmt & 0xF], th = tile_h[fmt & 0xF], tx, ty, x, y;
    const u8* s = src;

    if (tw == 0) {
        return;
    }
    for (ty = 0; ty < height; ty += th) {
        for (tx = 0; tx < width; tx += tw) {
            if (fmt == TF_CMPR) {
                cmpr_block(dst, pitch, s, tx, ty, width, height);
                cmpr_block(dst, pitch, s + 8, tx + 4, ty, width, height);
                cmpr_block(dst, pitch, s + 16, tx, ty + 4, width, height);
                cmpr_block(dst, pitch, s + 24, tx + 4, ty + 4, width, height);
                s += 32;
                continue;
            }
            for (y = 0; y < th; y++) {
                for (x = 0; x < tw; x++) {
                    u32 i = y * tw + x, c;
                    bool inside = tx + x < width && ty + y < height;

                    switch (fmt) {
                    case TF_I4:
                        c = (s[i / 2] >> ((i & 1) ? 0 : 4)) & 0xF;
                        c *= 17;
                        c = argb(c, c, c, c);
                        break;
                    case TF_I8:
                        c = argb(s[i], s[i], s[i], s[i]);
                        break;
                    case TF_IA4:
                        c = argb((s[i] >> 4) * 17, (s[i] & 0xF) * 17, (s[i] & 0xF) * 17, (s[i] & 0xF) * 17);
                        break;
                    case TF_IA8:
                        c = ia8(be16(s + 2 * i));
                        break;
                    case TF_RGB565:
                        c = rgb565(be16(s + 2 * i));
                        break;
                    case TF_RGB5A3:
                        c = rgb5a3(be16(s + 2 * i));
                        break;
                    case TF_RGBA8:
                        // 32 bytes of AR pairs, then 32 bytes of GB pairs.
                        c = argb(s[2 * i], s[2 * i + 1], s[32 + 2 * i], s[32 + 2 * i + 1]);
                        break;
                    case TF_C4:
                        c = palette(tlut, tlut_fmt, tlut_entries, (s[i / 2] >> ((i & 1) ? 0 : 4)) & 0xF);
                        break;
                    case TF_C8:
                        c = palette(tlut, tlut_fmt, tlut_entries, s[i]);
                        break;
                    case TF_C14X2:
                        c = palette(tlut, tlut_fmt, tlut_entries, be16(s + 2 * i) & 0x3FFF);
                        break;
                    default:
                        c = 0;
                        break;
                    }
                    if (inside) {
                        ((u32*) ((u8*) dst + (ty + y) * pitch))[tx + x] = c;
                    }
                }
            }
            s += tile_bytes[fmt];
        }
    }
}

u32 tex_swizzle(u32 x, u32 y, u32 lw, u32 lh)
{
    u32 offset = 0, bit = 0, i, n = lw > lh ? lw : lh;

    for (i = 0; i < n; i++) {
        if (i < lw) {
            offset |= ((x >> i) & 1) << bit++;
        }
        if (i < lh) {
            offset |= ((y >> i) & 1) << bit++;
        }
    }
    return offset;
}

// CMPR is DXT1 in 8x8 tiles, big-endian, with the first texel in the high bits. The two in-between colours are at thirds
// in DXT1 and at 3/8 and 5/8 here. A transparent texel keeps a colour here and is black in DXT1, which filtering brings
// out as dark edges: such a texture gives 0, and is decoded.
static u32 to_dxt1(u32* dst, const u8* src, u32 width, u32 height, u32 levels)
{
    const u32* s = (const u32*) src;
    u32 level, total = 0;

    for (level = 0; level < levels; level++) {
        u32 w = width >> level ? width >> level : 1, h = height >> level ? height >> level : 1;
        u32 bw = (w + 3) / 4, bh = (h + 3) / 4, tx, ty, i;

        for (ty = 0; ty < bh; ty += 2) {
            for (tx = 0; tx < bw; tx += 2) {
                for (i = 0; i < 4; i++, s += 2) {
                    u32 x = tx + (i & 1), y = ty + (i >> 1), c = s[0], b = s[1];
                    u32* d = dst + (y * bw + x) * 2;

                    if (x >= bw || y >= bh) {
                        continue;
                    }
                    if ((c >> 16) <= (c & 0xFFFF) && (b & (b >> 1) & 0x55555555) != 0) {
                        return 0;
                    }
                    b = (b & 0x33333333) << 2 | ((b >> 2) & 0x33333333);
                    d[0] = (c & 0x00FF00FF) << 8 | ((c >> 8) & 0x00FF00FF);
                    d[1] = (b & 0x0F0F0F0F) << 4 | ((b >> 4) & 0x0F0F0F0F);
                }
            }
        }
        dst += bw * bh * 2;
        total += bw * bh * 8;
    }
    return total;
}

static u32 kind_of(const u8* src, u32 fmt, u32 bytes)
{
    const u32* s = (const u32*) src;
    u32 all = 0x80008000, i;

    switch (fmt) {
    case TF_I4:
    case TF_I8:
        return TEX_I8;
    case TF_IA4:
    case TF_IA8:
        return TEX_AI8;
    case TF_RGB565:
        return TEX_RGB565;
    case TF_RGB5A3:
        // The top bit marks an opaque texel of 5 bits a colour; the others have 4, and an alpha.
        for (i = 0; i < bytes / 4 && all == 0x80008000; i++) {
            all &= s[i];
        }
        return all == 0x80008000 ? TEX_RGB555 : TEX_ARGB8;
    default:
        return TEX_ARGB8;
    }
}

// Where column x and row y of a level go: at xs[x] + ys[y].
#define MAX_SIDE 1024
static u32 xs[MAX_SIDE], ys[MAX_SIDE];

static u32 log2_of(u32 v)
{
    u32 n = 0;

    while ((1u << n) < v) {
        n++;
    }
    return n;
}

// The texels of one level, tile by tile, straight to their places.
static void place(void* dst, u32 kind, const u8* s, u32 fmt, u32 w, u32 h, const u32* pal)
{
    const u32 tw = tile_w[fmt], th = tile_h[fmt], step = tile_bytes[fmt];
    u8* d8 = dst;
    u16* d16 = dst;
    u32* d32 = dst;
    u32 tx, ty, x, y;

    for (ty = 0; ty < h; ty += th) {
        for (tx = 0; tx < w; tx += tw, s += step) {
            const u32 xn = w - tx < tw ? w - tx : tw, yn = h - ty < th ? h - ty : th;
            const u32* xt = xs + tx;

            if (fmt == TF_CMPR) {
                u32 t[64];

                cmpr_block(t, 32, s, 0, 0, 8, 8);
                cmpr_block(t, 32, s + 8, 4, 0, 8, 8);
                cmpr_block(t, 32, s + 16, 0, 4, 8, 8);
                cmpr_block(t, 32, s + 24, 4, 4, 8, 8);
                for (y = 0; y < yn; y++) {
                    for (x = 0; x < xn; x++) {
                        d32[xt[x] + ys[ty + y]] = t[y * 8 + x];
                    }
                }
                continue;
            }
            for (y = 0; y < yn; y++) {
                const u32 yt = ys[ty + y];
                const u8* p = s + step / th * y;
                const u16* p16 = (const u16*) p;

                switch (fmt) {
                case TF_I4:
                    for (x = 0; x < xn; x++) {
                        d8[xt[x] + yt] = (u8) (((x & 1) ? p[x >> 1] & 15 : p[x >> 1] >> 4) * 17);
                    }
                    break;
                case TF_I8:
                    for (x = 0; x < xn; x++) {
                        d8[xt[x] + yt] = p[x];
                    }
                    break;
                case TF_IA4:
                    for (x = 0; x < xn; x++) {
                        d16[xt[x] + yt] = (u16) ((p[x] >> 4) * 0x1100 | (p[x] & 15) * 17);
                    }
                    break;
                case TF_IA8:
                case TF_RGB565:
                    for (x = 0; x < xn; x++) {
                        d16[xt[x] + yt] = p16[x];
                    }
                    break;
                case TF_RGB5A3:
                    if (kind == TEX_RGB555) {
                        for (x = 0; x < xn; x++) {
                            d16[xt[x] + yt] = p16[x];
                        }
                    } else {
                        for (x = 0; x < xn; x++) {
                            d32[xt[x] + yt] = rgb5a3(p16[x]);
                        }
                    }
                    break;
                case TF_RGBA8:
                    // 32 bytes of AR pairs, then 32 bytes of GB pairs.
                    p16 = (const u16*) (s + 8 * y);
                    for (x = 0; x < xn; x++) {
                        d32[xt[x] + yt] = (u32) p16[x] << 16 | p16[16 + x];
                    }
                    break;
                case TF_C4:
                    for (x = 0; x < xn; x++) {
                        d32[xt[x] + yt] = pal[(x & 1) ? p[x >> 1] & 15 : p[x >> 1] >> 4];
                    }
                    break;
                case TF_C8:
                    for (x = 0; x < xn; x++) {
                        d32[xt[x] + yt] = pal[p[x]];
                    }
                    break;
                }
            }
        }
    }
}

u32 tex_convert(void* dst, u32* kind, u32* pitch, bool* opaque, const u8* src, u32 fmt, u32 width, u32 height, u32 levels,
                const u8* tlut, u32 tlut_fmt, u32 tlut_entries)
{
    static const u8 texel_bytes[TEX_KINDS] = { 4, 0, 1, 2, 2, 2 };
    const bool swizzled = (width & (width - 1)) == 0 && (height & (height - 1)) == 0;
    u32 pal[256], bytes = 0, texels = 0, level, i, unit;

    if (fmt == TF_CMPR && swizzled && (bytes = to_dxt1(dst, src, width, height, levels)) != 0) {
        *kind = TEX_DXT1;
        *pitch = 0;
        *opaque = true;
        return bytes;
    }
    for (level = 0; level < levels; level++) {
        bytes += tex_size(fmt, width >> level ? width >> level : 1, height >> level ? height >> level : 1);
    }
    *kind = kind_of(src, fmt, bytes);
    *opaque = *kind != TEX_I8 && *kind != TEX_AI8;
    unit = texel_bytes[*kind];
    if (fmt == TF_C4 || fmt == TF_C8) {
        for (i = 0; i < (fmt == TF_C4 ? 16u : 256u); i++) {
            pal[i] = palette(tlut, tlut_fmt, tlut_entries, i);
        }
    }
    *pitch = swizzled ? 0 : (width * unit + 63) & ~63u;
    for (level = 0; level < levels; level++) {
        u32 w = width >> level ? width >> level : 1, h = height >> level ? height >> level : 1;
        u32 lw = log2_of(w), lh = log2_of(h), row = *pitch / unit;
        u8* to = (u8*) dst + texels * unit;

        if (fmt == TF_C14X2) {
            // Too large a palette to expand first; no texture of the game has it.
            u32 x, y;

            for (y = 0; y < h; y++) {
                for (x = 0; x < w; x++) {
                    const u16* tile = (const u16*) (src + ((y / 4) * ((w + 3) / 4) + x / 4) * 32);
                    u32 at = swizzled ? tex_swizzle(x, y, lw, lh) : y * row + x;

                    ((u32*) to)[at] = palette(tlut, tlut_fmt, tlut_entries, tile[(y & 3) * 4 + (x & 3)] & 0x3FFF);
                }
            }
        } else {
            for (i = 0; i < w; i++) {
                xs[i] = swizzled ? tex_swizzle(i, 0, lw, lh) : i;
            }
            for (i = 0; i < h; i++) {
                ys[i] = swizzled ? tex_swizzle(0, i, lw, lh) : i * row;
            }
            place(to, *kind, src, fmt, w, h, pal);
        }
        if (*kind == TEX_ARGB8) {
            const u32* t = (const u32*) to;
            u32 all = 0xFF000000, y;

            for (y = 0; y < h && all == 0xFF000000; y++, t += swizzled ? w : row) {
                for (i = 0; i < w; i++) {
                    all &= t[i];
                }
            }
            *opaque = *opaque && all == 0xFF000000;
        }
        texels += swizzled ? w * h : row * h;
        src += tex_size(fmt, w, h);
    }
    return (texels * unit + 3) & ~3u;
}
