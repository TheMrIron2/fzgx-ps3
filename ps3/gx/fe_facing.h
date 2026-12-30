// Whether all of a model's part faces away from the eye, so that the RSX would throw away each of its triangles: from the
// directions that its triangles face, which the GP thread works out once when it converts the list (backend.c), against the
// matrix and the side to leave out, as the registers have them. For the command reader (fespu.c), and gx_test.c. Never
// "away" by mistake.
#ifndef PS3_GX_FE_FACING_H
#define PS3_GX_FE_FACING_H

#include <stdint.h>
#include <string.h>

#include "fe_shared.h"
#include "fe_sort.h"
#include "fe_unseen.h"

// Wider than this (the cosine of the angle from the middle), some triangle faces the eye from nearly everywhere.
#define FE_FACING_WIDE 0.15f

static inline uint32_t fe_facing_check(const FeFacing* f, uint32_t box_check)
{
    return fe_check(f, sizeof(*f) / 4, box_check ^ 0x5BD1E995u);
}

// a / b. An SPU has only an estimate of 1 / b, which one step makes good to the last bit or two.
static inline float fe_over(float a, float b)
{
#ifdef __SPU__
    const vector float v = spu_promote(b, 0), one = spu_splats(1.0f), e = spu_re(v);

    return a * spu_extract(spu_madd(spu_nmsub(e, v, one), e, e), 0);
#else
    return a / b;
#endif
}

// The normal of a triangle, of length 1. False when it has no area.
static inline int fe_normal(float n[3], const float* a, const float* b, const float* c)
{
    float d[3], e[3], length;
    int i;

    for (i = 0; i < 3; i++) {
        d[i] = b[i] - a[i];
        e[i] = c[i] - a[i];
    }
    for (i = 0; i < 3; i++) {
        n[i] = d[(i + 1) % 3] * e[(i + 2) % 3] - d[(i + 2) % 3] * e[(i + 1) % 3];
    }
    length = fe_dot(n, n);
    // A sliver's direction is mostly rounding, and an SPU's is twice the PPU's.
    if (!(length > 4e-8f * fe_dot(d, d) * fe_dot(e, e)) || !(length > 1e-30f)) {
        return length > 0.0f ? -1 : 0;
    }
    length = fe_over(1.0f, fe_root(length));
    for (i = 0; i < 3; i++) {
        n[i] *= length;
    }
    return 1;
}

// at: three numbers for each vertex; idx: three for each triangle; center: the box's. False when they face too many ways.
static inline int fe_facing(FeFacing* f, const float* at, const uint16_t* idx, uint32_t nidx, const float center[3])
{
    float n[3], length, reach = 0.0f;
    uint32_t i, found = 0;
    int k, is;

    memset(f, 0, sizeof(*f));
    for (i = 0; i + 3 <= nidx; i += 3) {
        is = fe_normal(n, at + 3 * idx[i], at + 3 * idx[i + 1], at + 3 * idx[i + 2]);
        if (is < 0) {
            return 0;
        }
        for (k = 0; k < 3 && is; k++) {
            f->axis[k] += n[k];
        }
    }
    length = fe_dot(f->axis, f->axis);
    if (!(length > 1e-6f)) {
        return 0;
    }
    length = fe_over(1.0f, fe_root(length));
    for (k = 0; k < 3; k++) {
        f->axis[k] *= length;
    }
    f->cosine = 1.0f;
    for (i = 0; i + 3 <= nidx; i += 3) {
        const float* a = at + 3 * idx[i];
        float off = 0.0f, far = 0.0f, c;

        if (!fe_normal(n, a, at + 3 * idx[i + 1], at + 3 * idx[i + 2])) {
            continue;
        }
        c = fe_dot(n, f->axis);
        if (c < FE_FACING_WIDE) {
            return 0;
        }
        for (k = 0; k < 3; k++) {
            off += n[k] * (a[k] - center[k]);
            far += fe_abs(a[k]) + fe_abs(center[k]);
        }
        f->cosine = c < f->cosine ? c : f->cosine;
        f->least = found == 0 || off < f->least ? off : f->least;
        f->most = found == 0 || off > f->most ? off : f->most;
        reach = far > reach ? far : reach;
        found++;
    }
    // Rounding, to the safe side.
    f->cosine -= 1e-5f;
    f->sine = fe_root(1.0f - f->cosine * f->cosine) * 1.000001f;
    f->least -= 1e-5f * reach;
    f->most += 1e-5f * reach;
    return found != 0;
}

static inline FeVec fe_cross(FeVec a, FeVec b)
{
    const FeBits next = { 1, 2, 0, 3 };
    const FeVec c = a * __builtin_shuffle(b, next) - __builtin_shuffle(a, next) * b;

    return __builtin_shuffle(c, next);
}

// With the sum of the sizes of both products.
static inline FeVec fe_cross_size(FeVec a, FeVec b)
{
    const FeBits next = { 1, 2, 0, 3 };
    const FeVec c = a * __builtin_shuffle(b, next) + __builtin_shuffle(a, next) * b;

    return __builtin_shuffle(c, next);
}

// m: the 3x4 matrix to eye space; xf: the XF registers (0x1000 on); cull: BP 0x00's, 1 for the triangles that go
// counterclockwise on the screen, 2 for the others. f, center (with a fourth number, which does not count) and m are at
// multiples of 16 bytes.
static inline int fe_away(const FeFacing* f, const float center[4], const uint32_t* m, const uint32_t* xf, uint32_t cull)
{
    // Which way round the view shows a triangle that is seen from its front.
    const float turn = fe_float(xf[0x1A]) * fe_float(xf[0x20]), tilt = fe_float(xf[0x1B]) * fe_float(xf[0x22]);
    const FeVec c = fe_vec(center), r0 = fe_vec(m), r1 = fe_vec(m + 4), r2 = fe_vec(m + 8);
    const FeVec c0 = fe_cross(r1, r2), c1 = fe_cross(r2, r0), c2 = fe_cross(r0, r1);
    const FeVec ac = fe_abs4(c), a0 = fe_abs4(r0), a1 = fe_abs4(r1), a2 = fe_abs4(r2);
    // From the eye to the center in the part's own space, times the matrix's determinant, whose sign says whether the matrix
    // mirrors: the inverse without its division.
    const FeVec to = c0 * FE_ALL(fe_sum3(r0 * c) + r0[3]) + c1 * FE_ALL(fe_sum3(r1 * c) + r1[3]) + c2 * FE_ALL(fe_sum3(r2 * c) + r2[3]);
    const FeVec size = fe_cross_size(a1, a2) * FE_ALL(fe_sum3(a0 * ac) + a0[3]) + fe_cross_size(a2, a0) * FE_ALL(fe_sum3(a1 * ac) + a1[3]) +
                       fe_cross_size(a0, a1) * FE_ALL(fe_sum3(a2 * ac) + a2[3]);
    const float det = fe_sum3(r0 * c0), whole = fe_sum3(to * to), error = fe_sum3(size);
    float along = fe_sum3(fe_vec(f->axis) * to), across, off, most;

    if ((xf[0x26] & 1) || (cull != 1 && cull != 2) || turn == 0.0f || tilt == 0.0f) {
        return 0;
    }
    // The sign that every triangle's normal times the way to it must have.
    if (((turn > 0.0f) != (tilt > 0.0f)) == (cull == 2)) {
        off = det > 0.0f ? det * f->least : det * f->most;
    } else {
        along = -along;
        off = det > 0.0f ? -det * f->most : -det * f->least;
    }
    across = whole - along * along;
    across = (across > 0.0f ? across : 0.0f) + 1e-5f * whole;
    most = fe_abs(f->least) > fe_abs(f->most) ? fe_abs(f->least) : fe_abs(f->most);
    along = (along > 0.0f ? along * f->cosine : along) + off - 1e-5f * (error + fe_abs(det) * most);
    // Also not away: a triangle that is seen from the side but for a tenth of a degree.
    return along > 0.0f && along * along > f->sine * f->sine * across + 4e-6f * whole;
}

#endif
