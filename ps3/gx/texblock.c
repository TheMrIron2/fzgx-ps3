// GX textures for the RSX, block by block. See texblock.h.
#include "texblock.h"

#include "rsxdev.h"
#include "texdec.h"
#include "texel.h"

const uint8_t tex_tile_w[16] = { 8, 8, 8, 4, 4, 4, 4, 0, 8, 8, 4, 0, 0, 0, 8, 0 };
const uint8_t tex_tile_h[16] = { 8, 4, 4, 4, 4, 4, 4, 0, 8, 4, 4, 0, 0, 0, 8, 0 };
const uint8_t tex_tile_bytes[16] = { 32, 32, 32, 32, 32, 32, 64, 0, 32, 32, 32, 0, 0, 0, 32, 0 };
const uint8_t tex_kind_bytes[TEX_KINDS] = { 4, 0, 1, 2, 2, 2 };

uint32_t tex_swizzle(uint32_t x, uint32_t y, uint32_t lw, uint32_t lh)
{
    uint32_t offset = 0, bit = 0, i, n = lw > lh ? lw : lh;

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

static inline uint32_t blend(uint32_t a, uint32_t b)
{
    return (a * 5 + b * 3) >> 3;
}

void tex_cmpr(uint32_t* dst, uint32_t pitch, const uint8_t* s, uint32_t x0, uint32_t y0, uint32_t width, uint32_t height)
{
    uint32_t c0 = be16(s), c1 = be16(s + 2), idx = (uint32_t) s[4] << 24 | (uint32_t) s[5] << 16 | (uint32_t) s[6] << 8 | s[7];
    uint32_t r0 = x5(c0 >> 11), g0 = x6((c0 >> 5) & 0x3F), b0 = x5(c0 & 0x1F);
    uint32_t r1 = x5(c1 >> 11), g1 = x6((c1 >> 5) & 0x3F), b1 = x5(c1 & 0x1F);
    uint32_t pal[4], x, y;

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
                uint32_t* row = (uint32_t*) ((uint8_t*) dst + (y0 + y) * pitch);
                row[x0 + x] = pal[(idx >> (30 - 2 * (y * 4 + x))) & 3];
            }
        }
    }
}

void tex_place(void* dst, uint32_t kind, const uint8_t* s, uint32_t skip, uint32_t fmt, uint32_t w, uint32_t h, const uint32_t* xs, const uint32_t* ys, const uint32_t* pal)
{
    const uint32_t tw = tex_tile_w[fmt], th = tex_tile_h[fmt], step = tex_tile_bytes[fmt];
    uint8_t* d8 = dst;
    uint16_t* d16 = dst;
    uint32_t* d32 = dst;
    uint32_t tx, ty, x, y;

    for (ty = 0; ty < h; ty += th, s += skip) {
        for (tx = 0; tx < w; tx += tw, s += step) {
            const uint32_t xn = w - tx < tw ? w - tx : tw, yn = h - ty < th ? h - ty : th;
            const uint32_t* xt = xs + tx;

            if (fmt == TF_CMPR) {
                uint32_t t[64];

                tex_cmpr(t, 32, s, 0, 0, 8, 8);
                tex_cmpr(t, 32, s + 8, 4, 0, 8, 8);
                tex_cmpr(t, 32, s + 16, 0, 4, 8, 8);
                tex_cmpr(t, 32, s + 24, 4, 4, 8, 8);
                for (y = 0; y < yn; y++) {
                    for (x = 0; x < xn; x++) {
                        d32[xt[x] + ys[ty + y]] = t[y * 8 + x];
                    }
                }
                continue;
            }
            for (y = 0; y < yn; y++) {
                const uint32_t yt = ys[ty + y];
                const uint8_t* p = s + step / th * y;
                const uint16_t* p16 = (const uint16_t*) p;

                switch (fmt) {
                case TF_I4:
                    for (x = 0; x < xn; x++) {
                        d8[xt[x] + yt] = (uint8_t) (((x & 1) ? p[x >> 1] & 15 : p[x >> 1] >> 4) * 17);
                    }
                    break;
                case TF_I8:
                    for (x = 0; x < xn; x++) {
                        d8[xt[x] + yt] = p[x];
                    }
                    break;
                case TF_IA4:
                    for (x = 0; x < xn; x++) {
                        d16[xt[x] + yt] = (uint16_t) ((p[x] >> 4) * 0x1100 | (p[x] & 15) * 17);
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
                    p16 = (const uint16_t*) (s + 8 * y);
                    for (x = 0; x < xn; x++) {
                        d32[xt[x] + yt] = (uint32_t) p16[x] << 16 | p16[16 + x];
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

void tex_dxt1(uint32_t* dst, uint32_t row, const uint32_t* s, uint32_t skip, uint32_t bw, uint32_t bh)
{
    uint32_t tx, ty, i;

    for (ty = 0; ty < bh; ty += 2, s += skip / 4) {
        for (tx = 0; tx < bw; tx += 2) {
            for (i = 0; i < 4; i++, s += 2) {
                uint32_t x = tx + (i & 1), y = ty + (i >> 1), c = s[0], b = s[1];
                uint32_t* d = dst + (y * row + x) * 2;

                if (x >= bw || y >= bh) {
                    continue;
                }
                b = (b & 0x33333333) << 2 | ((b >> 2) & 0x33333333);
                d[0] = (c & 0x00FF00FF) << 8 | ((c >> 8) & 0x00FF00FF);
                d[1] = (b & 0x0F0F0F0F) << 4 | ((b >> 4) & 0x0F0F0F0F);
            }
        }
    }
}

// The cells with places where a linear filter mixes texel i of n in: up to one texel from its middle, and 1/256 of the
// texture more for the rounding of texcoords, but not over a texel. The texture may repeat.
static uint32_t cells_near(uint32_t i, uint32_t n)
{
    const float more = n > 256 ? 1.0f : (float) n / 256.0f, cell = 16.0f / (float) n;
    const int from = (int) (((float) i - 0.5f - more) * cell + 16) - 16;
    const int to = (int) (((float) i + 1.5f + more) * cell);
    uint32_t bits = 0;
    int c;

    for (c = from; c <= to; c++) {
        bits |= 1u << (c & 15);
    }
    return bits;
}

void tex_cells(uint16_t* cells, const void* dst, uint32_t kind, const uint32_t* xs, const uint32_t* ys, uint32_t x0, uint32_t y0, uint32_t n_x, uint32_t n_y, uint32_t w, uint32_t h)
{
    uint32_t near_x[n_x], x, y, c;

    for (x = 0; x < n_x; x++) {
        near_x[x] = cells_near(x0 + x, w);
    }
    for (y = 0; y < n_y; y++) {
        const uint32_t rows = cells_near(y0 + y, h);
        uint32_t bits = 0;

        if (kind == TEX_ARGB8) {
            const uint32_t* t = (const uint32_t*) dst + ys[y];

            for (x = 0; x < n_x; x++) {
                bits |= t[xs[x]] >> 24 ? near_x[x] : 0;
            }
        } else if (kind == TEX_AI8) {
            const uint16_t* t = (const uint16_t*) dst + ys[y];

            for (x = 0; x < n_x; x++) {
                bits |= t[xs[x]] >> 8 ? near_x[x] : 0;
            }
        } else {
            const uint8_t* t = (const uint8_t*) dst + ys[y];

            for (x = 0; x < n_x; x++) {
                bits |= t[xs[x]] ? near_x[x] : 0;
            }
        }
        for (c = 0; c < 16; c++) {
            cells[c] |= (rows >> c) & 1 ? (uint16_t) bits : 0;
        }
    }
}

static uint32_t log2_of(uint32_t v)
{
    uint32_t n = 0;

    while ((1u << n) < v) {
        n++;
    }
    return n;
}

void tex_block_place(const TexJob* j, uint32_t n, TexPlace* p)
{
    const uint32_t tw = tex_tile_w[j->fmt], th = tex_tile_h[j->fmt], bytes = tex_tile_bytes[j->fmt];
    uint32_t l = j->levels - 1, w, h, across;

    while (n < j->level[l].first) {
        l--;
    }
    n -= j->level[l].first;
    w = j->level[l].w;
    h = j->level[l].h;
    across = (w + TEX_BLOCK - 1) / TEX_BLOCK;
    p->level = l;
    p->x = n % across * TEX_BLOCK;
    p->y = n / across * TEX_BLOCK;
    p->w = w - p->x < TEX_BLOCK ? w - p->x : TEX_BLOCK;
    p->h = h - p->y < TEX_BLOCK ? h - p->y : TEX_BLOCK;
    p->src_step = (w + tw - 1) / tw * bytes;
    p->src_row = (p->w + tw - 1) / tw * bytes;
    p->src_rows = (p->h + th - 1) / th;
    p->src = j->level[l].src + p->y / th * p->src_step + p->x / tw * bytes;
    if (j->kind == TEX_DXT1) {
        // Lines of blocks, 8 bytes each.
        p->dst_step = w * 2;
        p->dst_row = p->w * 2;
        p->dst_rows = p->h / 4;
        p->dst = j->level[l].dst + p->y / 4 * p->dst_step + p->x * 2;
    } else if (j->pitch == 0) {
        // Its texels are one after the other.
        p->dst_row = p->dst_step = TEX_BLOCK * TEX_BLOCK * tex_kind_bytes[j->kind];
        p->dst_rows = 1;
        p->dst = j->level[l].dst + tex_swizzle(p->x, p->y, log2_of(w), log2_of(h)) * tex_kind_bytes[j->kind];
    } else {
        p->dst_step = j->pitch;
        p->dst_row = (p->w * tex_kind_bytes[j->kind] + 15) & ~15u;
        p->dst_rows = p->h;
        p->dst = j->level[l].dst + p->y * j->pitch + p->x * tex_kind_bytes[j->kind];
    }
}

void tex_block(const TexJob* j, const TexPlace* p, const void* in, uint32_t skip, void* out, const uint32_t* pal, TexSum* sum)
{
    uint32_t xs[TEX_BLOCK], ys[TEX_BLOCK], i;

    if (j->kind == TEX_DXT1) {
        tex_dxt1(out, p->w / 4, in, skip, p->w / 4, p->h / 4);
        return;
    }
    for (i = 0; i < TEX_BLOCK; i++) {
        xs[i] = j->pitch == 0 ? tex_swizzle(i, 0, 6, 6) : i;
        ys[i] = j->pitch == 0 ? tex_swizzle(0, i, 6, 6) : i * (p->dst_row / tex_kind_bytes[j->kind]);
    }
    tex_place(out, j->kind, in, skip, j->fmt, p->w, p->h, xs, ys, pal);
    if (j->cells && p->level < 2) {
        tex_cells(sum->cells, out, j->kind, xs, ys, p->x, p->y, p->w, p->h, j->level[p->level].w, j->level[p->level].h);
    }
}

void tex_tail(const TexJob* j, const TexTail* t, const uint8_t* in, uint8_t* out, uint32_t* xs, uint32_t* ys, TexSum* sum)
{
    const uint32_t tw = tex_tile_w[j->fmt], th = tex_tile_h[j->fmt], bytes = tex_kind_bytes[j->kind];
    uint32_t level, i;

    for (level = t->level; level < t->levels; level++) {
        const uint32_t w = t->w >> level ? t->w >> level : 1, h = t->h >> level ? t->h >> level : 1;

        if (j->kind == TEX_DXT1) {
            const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;

            tex_dxt1((uint32_t*) out, bw, (const uint32_t*) in, 0, bw, bh);
            out += bw * bh * 8;
        } else {
            const uint32_t lw = log2_of(w), lh = log2_of(h);

            for (i = 0; i < w; i++) {
                xs[i] = j->pitch == 0 ? tex_swizzle(i, 0, lw, lh) : i;
            }
            for (i = 0; i < h; i++) {
                ys[i] = j->pitch == 0 ? tex_swizzle(0, i, lw, lh) : i * (j->pitch / bytes);
            }
            tex_place(out, j->kind, in, 0, j->fmt, w, h, xs, ys, 0);
            if (j->cells && level < 2) {
                tex_cells(sum->cells, out, j->kind, xs, ys, 0, 0, w, h, w, h);
            }
            out += j->pitch != 0 ? j->pitch * h : w * h * bytes;
        }
        in += (w + tw - 1) / tw * ((h + th - 1) / th) * tex_tile_bytes[j->fmt];
    }
}
