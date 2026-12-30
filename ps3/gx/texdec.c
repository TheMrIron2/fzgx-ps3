// GX texture decoding. Tile layouts and colour expansion as Dolphin's TextureDecoder_Common.
#include "texdec.h"

#include "rsxdev.h"
#include "texblock.h"
#include "texel.h"

u32 tex_size(u32 fmt, u32 width, u32 height)
{
    u32 tw, th;

    fmt &= 0xF;
    if (tex_tile_w[fmt] == 0) {
        return 0;
    }
    // Sides of 4 and 8 only: the PPU takes some 40 cycles for a division, and 11 for a shift by a variable.
    tw = tex_tile_w[fmt] == 8 ? (width + 7) >> 3 : (width + 3) >> 2;
    th = tex_tile_h[fmt] == 8 ? (height + 7) >> 3 : (height + 3) >> 2;
    return tw * th * tex_tile_bytes[fmt];
}

bool tex_is_ci(u32 fmt)
{
    return fmt == TF_C4 || fmt == TF_C8 || fmt == TF_C14X2;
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

void tex_decode(u32* dst, u32 pitch, const u8* src, u32 fmt, u32 width, u32 height, const u8* tlut, u32 tlut_fmt,
                u32 tlut_entries)
{
    u32 tw = tex_tile_w[fmt & 0xF], th = tex_tile_h[fmt & 0xF], tx, ty, x, y;
    const u8* s = src;

    if (tw == 0) {
        return;
    }
    for (ty = 0; ty < height; ty += th) {
        for (tx = 0; tx < width; tx += tw) {
            if (fmt == TF_CMPR) {
                tex_cmpr(dst, pitch, s, tx, ty, width, height);
                tex_cmpr(dst, pitch, s + 8, tx + 4, ty, width, height);
                tex_cmpr(dst, pitch, s + 16, tx, ty + 4, width, height);
                tex_cmpr(dst, pitch, s + 24, tx + 4, ty + 4, width, height);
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
            s += tex_tile_bytes[fmt];
        }
    }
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

static u32 side(u32 v, u32 level)
{
    return v >> level ? v >> level : 1;
}

// CMPR is DXT1 in 8x8 tiles, big-endian, with the first texel in the high bits. The two in-between colours are at thirds
// in DXT1 and at 3/8 and 5/8 here. A transparent texel keeps a colour here and is black in DXT1, which filtering brings
// out as dark edges: a texture that has one is decoded.
static bool cmpr_clear(const u8* src, u32 width, u32 height, u32 levels)
{
    const u32* s = (const u32*) src;
    u32 level, tx, ty, i;

    for (level = 0; level < levels; level++) {
        const u32 bw = (side(width, level) + 3) / 4, bh = (side(height, level) + 3) / 4;

        for (ty = 0; ty < bh; ty += 2) {
            for (tx = 0; tx < bw; tx += 2) {
                // The PPE does not fetch ahead by itself.
                __builtin_prefetch(s + 128);
                for (i = 0; i < 4; i++, s += 2) {
                    if ((s[0] >> 16) <= (s[0] & 0xFFFF) && (s[1] & (s[1] >> 1) & 0x55555555) != 0 && tx + (i & 1) < bw &&
                        ty + (i >> 1) < bh) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

static u32 log2_of(u32 v)
{
    u32 n = 0;

    while ((1u << n) < v) {
        n++;
    }
    return n;
}

u32 tex_level_bytes(const TexPlan* p, u32 level)
{
    const u32 w = side(p->width, level), h = side(p->height, level);

    return p->kind == TEX_DXT1 ? (w + 3) / 4 * ((h + 3) / 4) * 8 : p->pitch != 0 ? p->pitch * h : w * h * tex_kind_bytes[p->kind];
}

void tex_plan(TexPlan* p, const u8* src, u32 fmt, u32 width, u32 height, u32 levels, const u8* tlut, u32 tlut_fmt, u32 tlut_entries)
{
    const bool swizzled = (width & (width - 1)) == 0 && (height & (height - 1)) == 0;
    u32 bytes = 0, i;

    p->fmt = fmt;
    p->width = width;
    p->height = height;
    p->levels = levels;
    p->tlut = tlut;
    p->tlut_fmt = tlut_fmt;
    p->tlut_entries = tlut_entries;
    p->pitch = 0;
    if (fmt == TF_CMPR && swizzled && !cmpr_clear(src, width, height, levels)) {
        p->kind = TEX_DXT1;
    } else {
        for (i = 0; i < levels; i++) {
            bytes += tex_size(fmt, side(width, i), side(height, i));
        }
        p->kind = kind_of(src, fmt, bytes);
        p->pitch = swizzled ? 0 : (width * tex_kind_bytes[p->kind] + 63) & ~63u;
    }
    if (fmt == TF_C4 || fmt == TF_C8) {
        for (i = 0; i < (fmt == TF_C4 ? 16u : 256u); i++) {
            p->pal[i] = palette(tlut, tlut_fmt, tlut_entries, i);
        }
    }
    p->bytes = 0;
    for (i = 0; i < levels; i++) {
        p->bytes += tex_level_bytes(p, i);
    }
    p->bytes = (p->bytes + 3) & ~3u;
}

bool tex_is_opaque(const TexPlan* p, const u8* src)
{
    const u32* s = (const u32*) src;
    u32 bytes = 0, all = 0xFF00FF00, i;

    if (p->kind != TEX_ARGB8) {
        return p->kind != TEX_I8 && p->kind != TEX_AI8;
    }
    if (p->fmt == TF_CMPR) {
        return !cmpr_clear(src, p->width, p->height, p->levels);
    }
    for (i = 0; i < p->levels; i++) {
        bytes += tex_size(p->fmt, side(p->width, i), side(p->height, i));
    }
    switch (p->fmt) {
    case TF_RGB5A3:
        for (i = 0; i < bytes / 4; i++) {
            // Without the top bit three more are the alpha.
            const u32 clear = ~s[i] & 0x80008000;

            if ((~s[i] & (clear >> 1 | clear >> 2 | clear >> 3)) != 0) {
                return false;
            }
        }
        return true;
    case TF_RGBA8:
        for (i = 0; i < bytes / 4 && all == 0xFF00FF00; i++) {
            all &= i & 8 ? all : s[i];
        }
        return all == 0xFF00FF00;
    default:
        return false;
    }
}

bool tex_level(void* dst, const TexPlan* p, const u8* src, u32 level, u16* cells)
{
    static u32 xs[TEX_SIDE_MAX], ys[TEX_SIDE_MAX];
    const u32 w = side(p->width, level), h = side(p->height, level), lw = log2_of(w), lh = log2_of(h);
    u32 x, y, all = 0xFF000000;

    if (p->kind == TEX_DXT1) {
        tex_dxt1(dst, (w + 3) / 4, (const u32*) src, 0, (w + 3) / 4, (h + 3) / 4);
        return true;
    }
    for (x = 0; x < w; x++) {
        xs[x] = p->pitch == 0 ? tex_swizzle(x, 0, lw, lh) : x;
    }
    for (y = 0; y < h; y++) {
        ys[y] = p->pitch == 0 ? tex_swizzle(0, y, lw, lh) : y * (p->pitch / tex_kind_bytes[p->kind]);
    }
    if (p->fmt == TF_C14X2) {
        // Too large a palette to expand first; no texture of the game has it.
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                const u16* tile = (const u16*) (src + ((y / 4) * ((w + 3) / 4) + x / 4) * 32);

                ((u32*) dst)[xs[x] + ys[y]] = palette(p->tlut, p->tlut_fmt, p->tlut_entries, tile[(y & 3) * 4 + (x & 3)] & 0x3FFF);
            }
        }
    } else {
        tex_place(dst, p->kind, src, 0, p->fmt, w, h, xs, ys, p->pal);
    }
    if (cells != NULL) {
        tex_cells(cells, dst, p->kind, xs, ys, 0, 0, w, h, w, h);
    }
    if (p->kind == TEX_ARGB8) {
        for (y = 0; y < h && all == 0xFF000000; y++) {
            for (x = 0; x < w; x++) {
                all &= ((const u32*) dst)[xs[x] + ys[y]];
            }
        }
    }
    return p->kind != TEX_I8 && p->kind != TEX_AI8 && all == 0xFF000000;
}

u32 tex_convert(void* dst, u32* kind, u32* pitch, bool* opaque, const u8* src, u32 fmt, u32 width, u32 height, u32 levels,
                const u8* tlut, u32 tlut_fmt, u32 tlut_entries)
{
    TexPlan p;
    u8* d = dst;
    u32 i;

    tex_plan(&p, src, fmt, width, height, levels, tlut, tlut_fmt, tlut_entries);
    *kind = p.kind;
    *pitch = p.pitch;
    *opaque = true;
    for (i = 0; i < levels; i++) {
        *opaque = tex_level(d, &p, src, i, NULL) && *opaque;
        d += tex_level_bytes(&p, i);
        src += tex_size(fmt, side(width, i), side(height, i));
    }
    return p.bytes;
}
