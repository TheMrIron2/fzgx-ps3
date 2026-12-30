// Whether a model's part can have a pixel in the picture: its box against the view, as the registers have both. For the
// command reader (fespu.c), and gx_test.c. Never "unseen" by mistake; a part that is only just outside may stay.
#ifndef PS3_GX_FE_UNSEEN_H
#define PS3_GX_FE_UNSEEN_H

#include <stdint.h>
#include <string.h>

#include "fe_shared.h"

// Four numbers at once: GCC's vectors, which the SPU and the host builds both have.
typedef float FeVec __attribute__((vector_size(16)));
typedef uint32_t FeBits __attribute__((vector_size(16)));

#define FE_SPLAT(v, n) __builtin_shuffle(v, (FeBits) { n, n, n, n })
#define FE_ALL(f) ((FeVec) { f, f, f, f })

static inline FeVec fe_vec(const void* p)
{
    FeVec v;

    memcpy(&v, __builtin_assume_aligned(p, 16), sizeof(v));
    return v;
}

static inline FeVec fe_abs4(FeVec v)
{
    return (FeVec) ((FeBits) v & (FeBits) { 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF });
}

static inline float fe_sum3(FeVec v)
{
    return v[0] + v[1] + v[2];
}

// The sides of the view in eye space: a point is in it where all are positive. In the GameCube's pixels, times w. The first four
// are the picture's: their x, y, z and the number without one. The fifth is w itself.
typedef struct FeView {
    FeVec x, y, z, w;
    uint32_t flat; // orthographic: w is 1
} FeView;

static inline float fe_float(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

static inline float fe_abs(float v)
{
    return v < 0.0f ? -v : v;
}

// xf: the XF registers (0x1000 on); corner0 and corner1: the scissor's (BP 0x20, 0x21).
static inline void fe_view(FeView* v, const uint32_t* xf, uint32_t corner0, uint32_t corner1)
{
    // More pixels than any rounding, the 1/12 of a pixel that the picture is moved by, or a smaller target's edge.
    const float more = 4.0f;
    const float sx = fe_float(xf[0x1A]), sy = fe_float(xf[0x1B]), ox = fe_float(xf[0x1D]), oy = fe_float(xf[0x1E]);
    const float x0 = (float) ((corner0 >> 12) & 0x7FF) - more, y0 = (float) (corner0 & 0x7FF) - more;
    const float x1 = (float) ((corner1 >> 12) & 0x7FF) + 1.0f + more, y1 = (float) (corner1 & 0x7FF) + 1.0f + more;
    float x[4] = { 0 }, y[4] = { 0 }, w[4] = { 0 };
    // Orthographic: the offsets are added as they are, and w is 1. Else they go with z, and w is -z.
    const int with = (xf[0x26] & 1) ? 3 : 2;
    int i;

    x[0] = sx * fe_float(xf[0x20]);
    x[with] = sx * fe_float(xf[0x21]);
    y[1] = sy * fe_float(xf[0x22]);
    y[with] = sy * fe_float(xf[0x23]);
    w[with] = with == 3 ? 1.0f : -1.0f;
    for (i = 0; i < 4; i++) {
        const FeVec side = { x[i] + (ox - x0) * w[i], (x1 - ox) * w[i] - x[i], y[i] + (oy - y0) * w[i], (y1 - oy) * w[i] - y[i] };

        *(i == 0 ? &v->x : i == 1 ? &v->y : i == 2 ? &v->z : &v->w) = side;
    }
    v->flat = xf[0x26] & 1;
}

// The sides of which the box is wholly on the outer side, a bit for each. center and half: with a fourth number, which does not
// count. m: the 3x4 matrix to eye space. All three are at multiples of 16 bytes.
static inline uint32_t fe_outside(const FeView* v, const float center[4], const float half[4], const uint32_t* m)
{
    const FeVec c = fe_vec(center), h = fe_vec(half), r0 = fe_vec(m), r1 = fe_vec(m + 4), r2 = fe_vec(m + 8);
    // The sides in the box's own space.
    const FeVec nx = v->x * FE_SPLAT(r0, 0) + v->y * FE_SPLAT(r1, 0) + v->z * FE_SPLAT(r2, 0);
    const FeVec ny = v->x * FE_SPLAT(r0, 1) + v->y * FE_SPLAT(r1, 1) + v->z * FE_SPLAT(r2, 1);
    const FeVec nz = v->x * FE_SPLAT(r0, 2) + v->y * FE_SPLAT(r1, 2) + v->z * FE_SPLAT(r2, 2);
    const FeVec off = v->x * FE_SPLAT(r0, 3) + v->y * FE_SPLAT(r1, 3) + v->z * FE_SPLAT(r2, 3) + v->w;
    const FeVec most = off + nx * FE_SPLAT(c, 0) + ny * FE_SPLAT(c, 1) + nz * FE_SPLAT(c, 2) + fe_abs4(nx) * FE_SPLAT(h, 0) +
                       fe_abs4(ny) * FE_SPLAT(h, 1) + fe_abs4(nz) * FE_SPLAT(h, 2);
    // Each sum is right to some 2^-20 of its largest term, here and on the RSX.
    const FeVec reach = fe_abs4(c) + h, a0 = fe_abs4(r0), a1 = fe_abs4(r1), a2 = fe_abs4(r2);
    const FeVec error = fe_abs4(v->w) + fe_abs4(v->x) * FE_ALL(fe_sum3(a0 * reach) + a0[3]) +
                        fe_abs4(v->y) * FE_ALL(fe_sum3(a1 * reach) + a1[3]) + fe_abs4(v->z) * FE_ALL(fe_sum3(a2 * reach) + a2[3]);
    // Below zero: all of its bits are set.
    const FeBits out = (FeBits) (most + error * FE_ALL(1e-5f) < FE_ALL(0.0f)) & (FeBits) { 1, 2, 4, 8 };
    uint32_t sides = out[0] | out[1] | out[2] | out[3];

    // Behind the eye nothing is drawn. Nearer or farther than the depths there are, it is: the RSX clamps them.
    if (!v->flat) {
        const float w = fe_sum3(a2 * h - r2 * c) - r2[3] + (fe_sum3(a2 * reach) + a2[3]) * 1e-5f;

        sides |= (uint32_t) (w < 0.0f) << 4;
    }
    return sides;
}

// What the size and place of a vertex's position depend on, less the array: a number for the format registers.
static inline uint32_t fe_format(uint32_t vcd_lo, uint32_t vcd_hi, uint32_t vat_a, uint32_t vat_b, uint32_t vat_c)
{
    uint32_t h = 2166136261u;

    h = (h ^ vcd_lo) * 2654435761u;
    h = ((h ^ h >> 15) ^ vcd_hi) * 2654435761u;
    h = ((h ^ h >> 15) ^ vat_a) * 2654435761u;
    h = ((h ^ h >> 15) ^ vat_b) * 2654435761u;
    h = ((h ^ h >> 15) ^ vat_c) * 2654435761u;
    return h ^ h >> 15;
}

static inline uint32_t fe_box_slot(uint32_t paddr, uint32_t size)
{
    return ((paddr >> 5) * 2654435761u ^ size * 2246822519u) >> (32 - FE_BOX_LINE_BITS);
}

// A number for n words, a multiple of four at a multiple of 16 bytes, but for the last word: any of them that changes changes it.
static inline uint32_t fe_check(const void* words, uint32_t n, uint32_t seed)
{
    FeBits h = { seed, seed ^ 0x9E3779B9u, seed ^ 0x7F4A7C15u, seed ^ 0x5BD1E995u };
    uint32_t i;

    for (i = 0; i < n; i += 4) {
        FeBits w = (FeBits) fe_vec((const uint32_t*) words + i);

        if (i + 4 == n) {
            w &= (FeBits) { ~0u, ~0u, ~0u, 0 };
        }
        h = (h << 5 | h >> 27) ^ w;
    }
    h ^= __builtin_shuffle(h << 13 | h >> 19, (FeBits) { 2, 3, 0, 1 });
    return h[0] ^ (h[1] << 7 | h[1] >> 25);
}

static inline uint32_t fe_box_check(const FeBox* b)
{
    return fe_check(b, sizeof(*b) / 4, 0);
}

#endif
