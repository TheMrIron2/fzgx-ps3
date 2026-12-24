#include "types.h"
#include "rel/main_rel/frustum.h"
#include "dolphin/gx/GXFunc.h"
#include "dol/gxutil.h"
#include "dol/mathutil.h"
#include "rel/main_rel/globals.h"
#include "rel/main_rel/background.h"


#include "game/main_rel/background_types.h"

typedef struct {
    u8 r, g, b, a;
} BgColor;

typedef struct {
    u8 unk_0[0xC];
    f32 size;
    s16 rotZ;
    u16 flags;
    BgColor color;
} BgSprite;

#include "mathutil_data.h"
/* The color is passed by value: MWCC copies it to the stack and passes the copy's address. */
#ifdef TARGET_PS3
#include <ps3_call.h>
extern void fn_800736C0(s32, Ps3Color);
#define fn_800736C0(a, b) ({ __typeof__(b) v_ = (b); (fn_800736C0)(a, *(const Ps3Color *)PS3_ADDRESS(v_)); })
#else
extern void fn_800736C0();
#endif
extern void lbl_8006E1D8(void *, f32, f32, f32);
extern void mathutil_mtxA_rotate_z(s32);
extern u32 lbl_8006D7B0(void);

#include "dolphin/gx.h"
#include "dolphin/GXVert.h"

#ifdef TARGET_PS3
static void sprite_list(s32 count, BgSprite *list) {
#else
void bg_draw_sprite_list(s32 count, BgSprite *list) {
#endif
    BgSprite *sprites;
    s32 remaining;
    f32 v[4][3];
    BgColor col;
    s32 i;
    BgSprite *start;
    BgSprite *last;
    BgSprite *s;
    s32 visible;
    s32 n;
    f32 neg;
    f32 size;

    s = list;
    visible = 0;
    for (i = count; i > 0; i--, s++) {
        if (test_sphere_in_frustum(s, s->size) != 0) {
            visible++;
            s->flags &= ~1;
        } else {
            s->flags |= 1;
        }
    }
    if (visible == 0) {
        return;
    }

    fn_800724C8();
    fn_8007245C(0x2200);
    lbl_8006DAEC();
    lbl_8006D758();
    GXLoadPosMtxImm(lbl_801A6D00->mtxA, 0);
    lbl_8006DB30();

    sprites = list;
    remaining = count;
    while (remaining > 0) {
        while (remaining > 0) {
            if (!(sprites->flags & 1)) {
                break;
            }
            remaining--;
            sprites++;
        }
        if (remaining == 0) {
            return;
        }
        col = sprites->color;
        fn_800736C0(0, col);
        GXBegin(0x90, 0, 8);
        start = sprites;
        remaining--;
        sprites++;
        for (i = 0; i < 8; i++) {
            GXPosition3f32(0.0f, 0.0f, 0.0f);
            GXTexCoord2f32(0.0f, 0.0f);
        }
        n = 1;
        while (remaining > 0) {
            if (!(sprites->flags & 1)) {
                if (col.r != sprites->color.r || col.g != sprites->color.g ||
                    col.b != sprites->color.b || col.a != sprites->color.a) {
                    remaining++;
                    last = sprites - 1;
                    break;
                }
                n++;
            }
            remaining--;
            sprites++;
        }
        GXBegin(0x80, 0, (u16)(n * 4));
        sprites = start;
        while (n > 0) {
            if (!(sprites->flags & 1)) {
                size = sprites->size;
                neg = -size;
                lbl_8006DAEC();
                lbl_8006E0A4(sprites);
                lbl_8006D7B0();
                if (sprites->rotZ != 0) {
                    mathutil_mtxA_rotate_z(sprites->rotZ);
                }
                lbl_8006E1D8(v[0], neg, neg, 0.0f);
                lbl_8006E1D8(v[1], size, neg, 0.0f);
                lbl_8006E1D8(v[2], size, size, 0.0f);
                lbl_8006E1D8(v[3], neg, size, 0.0f);
                lbl_8006DB30();
                n--;
                GXPosition3f32(v[0][0], v[0][1], v[0][2]);
                GXTexCoord2f32(0.0f, 0.0f);
                GXPosition3f32(v[1][0], v[1][1], v[1][2]);
                GXTexCoord2f32(1.0f, 0.0f);
                GXPosition3f32(v[2][0], v[2][1], v[2][2]);
                GXTexCoord2f32(1.0f, 1.0f);
                GXPosition3f32(v[3][0], v[3][1], v[3][2]);
                GXTexCoord2f32(0.0f, 1.0f);
            }
            sprites++;
        }
        remaining--;
        sprites = last + 1;
    }
}

#ifdef TARGET_PS3
/* The flame behind an engine: up to 20 additive sprites, each a little farther. Close to the camera each can cover the screen,
 * and then the RSX adds them up at a smaller size first (ps3_gx_glow, ps3/gx/gp.h). */
enum { GLOW_END, GLOW_JOIN, GLOW_REST };
extern void ps3_gx_glow(int step, const f32 *bounds);
extern f32 get_perspective_tan(void);
extern f32 lbl_8006D0B4(f32);

/* From here on, in screens of pixels, it is faster. */
#define GLOW_SCREENS 1.5f
/* The screen's width over its height, for the estimate. */
#define GLOW_ASPECT 1.5f
/* Half of a sprite over half of the screen's height: below, a smaller size would lose some of the texture's 64 pixels. */
#define GLOW_SMALLEST 0.18f
/* The near plane. */
#define GLOW_NEAR 0.1f
#define GLOW_MOST 21

static f32 glow_overlap(f32 at, f32 half, f32 limit) {
    f32 a = at - half < -limit ? -limit : at - half;
    f32 b = at + half > limit ? limit : at + half;

    return b > a ? (b - a) / (2.0f * half) : 0.0f;
}

/* Puts the large ones of the visible sprites in large, the others in small. Returns the number of large ones, or 0 when
 * joining those is not worth it. */
static s32 glow_split(s32 count, const BgSprite *s, BgSprite *large, BgSprite *small, s32 *small_count, f32 *bounds) {
    f32 tan = get_perspective_tan(), screens = 0.0f;
    f32 near = 1e30f, far = 0.0f, x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    s32 n = 0, m = 0;

    for (; count > 0; count--, s++) {
        const f32 *pos = (const f32 *)s->unk_0;
        f32 v[3], d, half, x, y, r;

        if (test_sphere_in_frustum((void *)s, s->size) == 0) {
            continue;
        }
        lbl_8006E1D8(v, pos[0], pos[1], pos[2]);
        d = -v[2];
        if (d <= GLOW_NEAR) {
            /* a sprite faces the camera: the near plane takes all of it */
            continue;
        }
        half = s->size / d;
        if (half < GLOW_SMALLEST * tan) {
            small[m++] = *s;
            continue;
        }
        large[n++] = *s;
        x = v[0] / d;
        y = v[1] / d;
        /* turned by any angle */
        r = 1.4143f * half;
        screens += half * half / (tan * tan * GLOW_ASPECT) * glow_overlap(x, r, tan * GLOW_ASPECT) * glow_overlap(y, r, tan);
        near = d < near ? d : near;
        far = d > far ? d : far;
        x0 = x - r < x0 ? x - r : x0;
        y0 = y - r < y0 ? y - r : y0;
        x1 = x + r > x1 ? x + r : x1;
        y1 = y + r > y1 ? y + r : y1;
    }
    bounds[0] = near * 0.999f;
    bounds[1] = far * 1.001f;
    bounds[2] = x0;
    bounds[3] = y0;
    bounds[4] = x1;
    bounds[5] = y1;
    *small_count = m;
    return screens > GLOW_SCREENS ? n : 0;
}

/* The same for quads turned any way, with a texture each: sets large[i] for those to join, and their bounds. Returns whether
 * joining them is worth it. The matrix is the identity, as bg_draw_quad_nostate's quads bring their own. */
s32 bg_quads_join(s32 count, const BackgroundQuad *q, u8 *large, f32 *bounds) {
    const f32 tan = get_perspective_tan(), smallest = 2.0f * GLOW_SMALLEST * tan;
    f32 screens = 0.0f, near = 1e30f, far = 0.0f, lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
    s32 i, k, a;

    for (i = 0; i < count; i++, q++) {
        static const s8 corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
        f32 p[4][2], from[2] = { 1e30f, 1e30f }, to[2] = { -1e30f, -1e30f }, qn = 1e30f, qf = 0.0f;
        f32 shortest = 1e30f, longest = 0.0f, area;
        s32 behind = 0;

        large[i] = FALSE;
        for (k = 0; k < 4; k++) {
            const f32 x = corner[k][0] * q->width, y = corner[k][1] * q->width;
            const f32 d = -(q->mtx[2][0] * x + q->mtx[2][1] * y + q->mtx[2][3]);

            qf = d > qf ? d : qf;
            if (d <= GLOW_NEAR * 1.01f) {
                behind++;
                continue;
            }
            qn = d < qn ? d : qn;
            for (a = 0; a < 2; a++) {
                p[k][a] = (q->mtx[a][0] * x + q->mtx[a][1] * y + q->mtx[a][3]) / d;
                from[a] = p[k][a] < from[a] ? p[k][a] : from[a];
                to[a] = p[k][a] > to[a] ? p[k][a] : to[a];
            }
        }
        if (behind == 4) {
            continue;
        }
        if (behind > 0) {
            /* Through the near plane: as large as its far end is, if it does not lie along the view. */
            const f32 *m0 = q->mtx[0], *m1 = q->mtx[1], *m2 = q->mtx[2];
            const f32 nx = m1[0] * m2[1] - m2[0] * m1[1], ny = m2[0] * m0[1] - m0[0] * m2[1], nz = m0[0] * m1[1] - m1[0] * m0[1];
            const f32 across = nx * m0[3] + ny * m1[3] + nz * m2[3];
            const f32 away = m0[3] * m0[3] + m1[3] * m1[3] + m2[3] * m2[3], sharp = smallest * qf / (2.0f * q->width);

            if (sharp > 1.0f || across * across < sharp * sharp * away * (nx * nx + ny * ny + nz * nz)) {
                continue;
            }
            qn = GLOW_NEAR * 1.01f;
            from[0] = from[1] = -1000.0f;
            to[0] = to[1] = 1000.0f;
            screens += 0.5f;
        } else {
            for (k = 0; k < 4; k++) {
                const f32 *b = p[k], *c = p[(k + 1) & 3];
                const f32 side = lbl_8006D0B4((b[0] - c[0]) * (b[0] - c[0]) + (b[1] - c[1]) * (b[1] - c[1]));

                shortest = side < shortest ? side : shortest;
                longest = side > longest ? side : longest;
            }
            area = 0.5f * ((p[2][0] - p[0][0]) * (p[3][1] - p[1][1]) - (p[2][1] - p[0][1]) * (p[3][0] - p[1][0]));
            area = area < 0.0f ? -area : area;
            if (shortest < smallest || area < smallest * longest) {
                continue;
            }
            screens += area / (4.0f * tan * tan * GLOW_ASPECT) *
                       glow_overlap(0.5f * (from[0] + to[0]), 0.5f * (to[0] - from[0]), tan * GLOW_ASPECT) *
                       glow_overlap(0.5f * (from[1] + to[1]), 0.5f * (to[1] - from[1]), tan);
        }
        large[i] = TRUE;
        near = qn < near ? qn : near;
        far = qf > far ? qf : far;
        for (a = 0; a < 2; a++) {
            lo[a] = from[a] < lo[a] ? from[a] : lo[a];
            hi[a] = to[a] > hi[a] ? to[a] : hi[a];
        }
    }
    bounds[0] = near * 0.999f;
    bounds[1] = far * 1.001f;
    bounds[2] = lo[0];
    bounds[3] = lo[1];
    bounds[4] = hi[0];
    bounds[5] = hi[1];
    return screens > GLOW_SCREENS;
}

void bg_draw_sprite_list(s32 count, BgSprite *list) {
    BgSprite large[GLOW_MOST], small[GLOW_MOST];
    f32 bounds[6];
    s32 n = 0, m;

    if (count <= GLOW_MOST) {
        n = glow_split(count, list, large, small, &m, bounds);
    }
    if (n == 0) {
        sprite_list(count, list);
        return;
    }
    /* They only add to the picture, so their order does not matter. */
    if (m > 0) {
        sprite_list(m, small);
    }
    ps3_gx_glow(GLOW_JOIN, bounds);
    sprite_list(n, large);
    ps3_gx_glow(GLOW_REST, NULL);
    sprite_list(n, large);
    ps3_gx_glow(GLOW_END, NULL);
}
#endif

void bg_draw_sprite(BgSprite *sprite) {
    f32 v[4][3];
    BgColor col;
    f32 neg;
    f32 size;

    if (test_sphere_in_frustum(sprite, sprite->size) == 0) {
        sprite->flags |= 1;
        return;
    }
    sprite->flags &= ~1;
    fn_800724C8();
    fn_8007245C(0x2200);
    lbl_8006DAEC();
    lbl_8006D758();
    GXLoadPosMtxImm(lbl_801A6D00->mtxA, 0);
    lbl_8006DB30();
    col = sprite->color;
    fn_800736C0(0, col);
    GXBegin(0x90, 0, 8);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXBegin(0x80, 0, 4);
    size = sprite->size;
    neg = -size;
    lbl_8006DAEC();
    lbl_8006E0A4(sprite);
    if (sprite->rotZ != 0) {
        mathutil_mtxA_rotate_z(sprite->rotZ);
    }
    lbl_8006E1D8(v[0], neg, neg, 0.0f);
    lbl_8006E1D8(v[1], size, neg, 0.0f);
    lbl_8006E1D8(v[2], size, size, 0.0f);
    lbl_8006E1D8(v[3], neg, size, 0.0f);
    lbl_8006DB30();
    GXPosition3f32(v[0][0], v[0][1], v[0][2]);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(v[1][0], v[1][1], v[1][2]);
    GXTexCoord2f32(1.0f, 0.0f);
    GXPosition3f32(v[2][0], v[2][1], v[2][2]);
    GXTexCoord2f32(1.0f, 1.0f);
    GXPosition3f32(v[3][0], v[3][1], v[3][2]);
    GXTexCoord2f32(0.0f, 1.0f);
}

void bg_draw_quad(BackgroundQuad *quad) {
    f32 pos[3];
    u32 color;
    f32 v[4][3];
    f32 radius;
    f32 neg;
    f32 size;

    pos[0] = quad->mtx[0][3];
    pos[1] = quad->mtx[1][3];
    pos[2] = quad->mtx[2][3];
    if (quad->flags & 2) {
        radius = quad->height;
    } else {
        radius = quad->width;
    }
    if (!(quad->flags & 4) && test_sphere_in_frustum(pos, radius) == 0) {
        quad->flags |= 1;
        return;
    }
    quad->flags &= ~1;
    fn_800724C8();
    fn_8007245C(0x2200);
    lbl_8006DAEC();
    lbl_8006D758();
    GXLoadPosMtxImm(lbl_801A6D00->mtxA, 0);
    lbl_8006DB30();
    color = quad->color.word;
    fn_800736C0(0, &color);
    GXBegin(0x90, 0, 8);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(0.0f, 0.0f, 0.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXBegin(0x80, 0, 4);
    size = quad->width;
    neg = -size;
    lbl_8006DAEC();
    lbl_8006DFC4(quad->mtx);
    lbl_8006E1D8(v[0], neg, neg, 0.0f);
    lbl_8006E1D8(v[1], size, neg, 0.0f);
    lbl_8006E1D8(v[2], size, size, 0.0f);
    lbl_8006E1D8(v[3], neg, size, 0.0f);
    lbl_8006DB30();
    GXPosition3f32(v[0][0], v[0][1], v[0][2]);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(v[1][0], v[1][1], v[1][2]);
    GXTexCoord2f32(1.0f, 0.0f);
    GXPosition3f32(v[2][0], v[2][1], v[2][2]);
    GXTexCoord2f32(1.0f, 1.0f);
    GXPosition3f32(v[3][0], v[3][1], v[3][2]);
    GXTexCoord2f32(0.0f, 1.0f);
}

#ifndef TARGET_PS3
extern void fn_800736C0();
#endif
extern void lbl_8006E1D8(void *, f32, f32, f32);
void bg_draw_quad_nostate(BackgroundQuad *quad) {
    f32 pos[3];
    f32 radius;
    f32 v[4][3];
    u32 color;
    f32 neg;
    f32 size;

    pos[0] = quad->mtx[0][3];
    pos[1] = quad->mtx[1][3];
    pos[2] = quad->mtx[2][3];
    if (quad->flags & 2) {
        radius = quad->height;
    } else {
        radius = quad->width;
    }
    if (!(quad->flags & 4) && test_sphere_in_frustum(pos, radius) == 0) {
        quad->flags |= 1;
    } else {
        quad->flags &= ~1;
        color = quad->color.word;
        fn_800736C0(0, &color);
        GXBegin(0x90, 0, 8);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXBegin(0x80, 0, 4);
        size = quad->width;
        neg = -size;
        lbl_8006DAEC();
        lbl_8006DFC4(quad->mtx);
        lbl_8006E1D8(v[0], neg, neg, 0.0f);
        lbl_8006E1D8(v[1], size, neg, 0.0f);
        lbl_8006E1D8(v[2], size, size, 0.0f);
        lbl_8006E1D8(v[3], neg, size, 0.0f);
        lbl_8006DB30();
        GXPosition3f32(v[0][0], v[0][1], v[0][2]);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(v[1][0], v[1][1], v[1][2]);
        GXTexCoord2f32(1.0f, 0.0f);
        GXPosition3f32(v[2][0], v[2][1], v[2][2]);
        GXTexCoord2f32(1.0f, 1.0f);
        GXPosition3f32(v[3][0], v[3][1], v[3][2]);
        GXTexCoord2f32(0.0f, 1.0f);
    }
}

void bg_draw_sprite_nostate(BgSprite *sprite) {
    f32 v[4][3];
    BgColor col;
    f32 neg;
    f32 size;

    if (test_sphere_in_frustum(sprite, sprite->size) == 0) {
        sprite->flags |= 1;
    } else {
        sprite->flags &= ~1;
        col = sprite->color;
        fn_800736C0(0, col);
        GXBegin(0x90, 0, 8);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(0.0f, 0.0f, 0.0f);
        GXTexCoord2f32(0.0f, 0.0f);
        GXBegin(0x80, 0, 4);
        size = sprite->size;
        neg = -size;
        lbl_8006DAEC();
        lbl_8006E0A4(sprite);
        if (sprite->rotZ != 0) {
            mathutil_mtxA_rotate_z(sprite->rotZ);
        }
        lbl_8006E1D8(v[0], neg, neg, 0.0f);
        lbl_8006E1D8(v[1], size, neg, 0.0f);
        lbl_8006E1D8(v[2], size, size, 0.0f);
        lbl_8006E1D8(v[3], neg, size, 0.0f);
        lbl_8006DB30();
        GXPosition3f32(v[0][0], v[0][1], v[0][2]);
        GXTexCoord2f32(0.0f, 0.0f);
        GXPosition3f32(v[1][0], v[1][1], v[1][2]);
        GXTexCoord2f32(1.0f, 0.0f);
        GXPosition3f32(v[2][0], v[2][1], v[2][2]);
        GXTexCoord2f32(1.0f, 1.0f);
        GXPosition3f32(v[3][0], v[3][1], v[3][2]);
        GXTexCoord2f32(0.0f, 1.0f);
    }
}
