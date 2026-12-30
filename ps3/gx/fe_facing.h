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
    uint32_t w[8], h = box_check ^ 0x5BD1E995u, i;

    memcpy(w, f, sizeof(w));
    for (i = 0; i < 7; i++) {
        h = (h << 5 | h >> 27) ^ w[i];
    }
    return h;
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
    // A sliver's direction is mostly rounding.
    if (!(length > 1e-8f * fe_dot(d, d) * fe_dot(e, e)) || !(length > 1e-30f)) {
        return length > 0.0f ? -1 : 0;
    }
    length = 1.0f / __builtin_sqrtf(length);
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
    length = 1.0f / __builtin_sqrtf(length);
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
    f->sine = __builtin_sqrtf(1.0f - f->cosine * f->cosine);
    f->least -= 1e-5f * reach;
    f->most += 1e-5f * reach;
    return found != 0;
}

// m: the 3x4 matrix to eye space; xf: the XF registers (0x1000 on); cull: BP 0x00's, 1 for the triangles that go
// counterclockwise on the screen, 2 for the others.
static inline int fe_away(const FeFacing* f, const float center[3], const uint32_t* m, const uint32_t* xf, uint32_t cull)
{
    // Which way round the view shows a triangle that is seen from its front.
    const float turn = fe_float(xf[0x1A]) * fe_float(xf[0x20]), tilt = fe_float(xf[0x1B]) * fe_float(xf[0x22]);
    float row[3][3], eye[3], size[3], to[3], det, along, across, whole, off, error, most;
    int i, j, front;

    if ((xf[0x26] & 1) || (cull != 1 && cull != 2) || turn == 0.0f || tilt == 0.0f) {
        return 0;
    }
    for (i = 0; i < 3; i++) {
        eye[i] = fe_float(m[4 * i + 3]);
        size[i] = fe_abs(eye[i]);
        for (j = 0; j < 3; j++) {
            row[i][j] = fe_float(m[4 * i + j]);
            eye[i] += row[i][j] * center[j];
            size[i] += fe_abs(row[i][j] * center[j]);
        }
    }
    // From the eye to the center in the part's own space, times the matrix's determinant, whose sign says whether the matrix
    // mirrors: the inverse without its division.
    error = 0.0f;
    for (j = 0; j < 3; j++) {
        const int a = (j + 1) % 3, b = (j + 2) % 3;

        to[j] = 0.0f;
        for (i = 0; i < 3; i++) {
            const int p = (i + 1) % 3, q = (i + 2) % 3;

            to[j] += (row[p][a] * row[q][b] - row[p][b] * row[q][a]) * eye[i];
            error += (fe_abs(row[p][a] * row[q][b]) + fe_abs(row[p][b] * row[q][a])) * size[i];
        }
    }
    det = row[0][0] * (row[1][1] * row[2][2] - row[1][2] * row[2][1]) + row[0][1] * (row[1][2] * row[2][0] - row[1][0] * row[2][2]) +
          row[0][2] * (row[1][0] * row[2][1] - row[1][1] * row[2][0]);
    // The sign that every triangle's normal times the way to it must have.
    front = ((turn > 0.0f) != (tilt > 0.0f)) == (cull == 2);
    along = fe_dot(f->axis, to);
    whole = fe_dot(to, to);
    if (front) {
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
