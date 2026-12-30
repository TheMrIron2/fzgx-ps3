// What a display list's converted vertices are drawn with and looked at for: the indices of its triangles, the box around them,
// how near they come to its middle, and the directions they face. For the PPU (backend.c) and the spare SPUs (listspu.c); stdint
// types only.
#ifndef PS3_GX_LIST_LOOK_H
#define PS3_GX_LIST_LOOK_H

#include <stdint.h>

#include "fe_facing.h"

// GX's primitives, as in a draw command's bits 3 to 5.
enum { LIST_QUADS, LIST_QUADS2, LIST_TRIANGLES, LIST_STRIP, LIST_FAN, LIST_LINES, LIST_LINE_STRIP, LIST_POINTS };

// Indices of count vertices of primitive prim as triangles, lines or points.
static inline uint32_t list_index_count(int prim, uint32_t count)
{
    switch (prim) {
    case LIST_QUADS:
    case LIST_QUADS2:
        return count / 4 * 6;
    case LIST_TRIANGLES:
        return count / 3 * 3;
    case LIST_STRIP:
    case LIST_FAN:
        return count >= 3 ? 3 * (count - 2) : 0;
    case LIST_LINES:
        return count / 2 * 2;
    case LIST_LINE_STRIP:
        return count >= 2 ? 2 * (count - 1) : 0;
    default:
        return count;
    }
}

// The triangles as the RSX splits quads, strips and fans: each keeps the facing it had.
static inline void list_put_indices(uint16_t* d, int prim, uint32_t b, uint32_t count)
{
    uint32_t i, n;

    switch (prim) {
    case LIST_QUADS:
    case LIST_QUADS2:
        for (i = 0; i + 3 < count; i += 4, d += 6) {
            d[0] = (uint16_t) (b + i);
            d[1] = (uint16_t) (b + i + 1);
            d[2] = (uint16_t) (b + i + 2);
            d[3] = (uint16_t) (b + i);
            d[4] = (uint16_t) (b + i + 2);
            d[5] = (uint16_t) (b + i + 3);
        }
        break;
    case LIST_STRIP:
        // Odd triangles swap their first two vertices.
        for (i = 0; i + 2 < count; i++, d += 3) {
            d[0] = (uint16_t) (b + i + (i & 1));
            d[1] = (uint16_t) (b + i + 1 - (i & 1));
            d[2] = (uint16_t) (b + i + 2);
        }
        break;
    case LIST_FAN:
        for (i = 1; i + 1 < count; i++, d += 3) {
            d[0] = (uint16_t) b;
            d[1] = (uint16_t) (b + i);
            d[2] = (uint16_t) (b + i + 1);
        }
        break;
    case LIST_LINE_STRIP:
        for (i = 0; i + 1 < count; i++, d += 2) {
            d[0] = (uint16_t) (b + i);
            d[1] = (uint16_t) (b + i + 1);
        }
        break;
    default:
        // Triangles, lines and points in order, whole primitives only.
        n = list_index_count(prim, count);
        for (i = 0; i < n; i++) {
            d[i] = (uint16_t) (b + i);
        }
        break;
    }
}

// Where a converted vertex has its position and matrix, and how.
typedef struct ListShape {
    float scale;
    uint16_t out_size;
    uint8_t offset, numbers; // of the position: 2 or 3 numbers
    uint8_t is_float;        // else 16-bit integers
    uint8_t has_matrix, matrix_offset;
    uint8_t pad;
} ListShape;

enum { LIST_HAS_BOX = 1, LIST_HAS_FACING = 2 };
typedef struct ListLook {
    float center[3], half[3]; // of the box
    uint32_t matrices;        // FeBox's, with its hollow
    uint32_t has;
    FeFacing facing;
} ListLook;

// The distance of p from the triangle abc, squared (the nearest point is a corner, on a side, or inside).
static inline float list_off_triangle(const float p[3], const float a[3], const float b[3], const float c[3])
{
    const float* at[3] = { a, b, c };
    float n[3], e[3][3], best = 1e30f, nn = 0.0f, d = 0.0f;
    int i, k, inside = 1;

    for (i = 0; i < 3; i++) {
        for (k = 0; k < 3; k++) {
            e[i][k] = at[(i + 1) % 3][k] - at[i][k];
        }
    }
    for (k = 0; k < 3; k++) {
        n[k] = e[0][(k + 1) % 3] * e[1][(k + 2) % 3] - e[0][(k + 2) % 3] * e[1][(k + 1) % 3];
        nn += n[k] * n[k];
        d += n[k] * (p[k] - a[k]);
    }
    for (i = 0; i < 3; i++) {
        float ee = 0.0f, t = 0.0f, side = 0.0f, dd = 0.0f;

        for (k = 0; k < 3; k++) {
            const float q = p[k] - at[i][k], x = n[(k + 1) % 3] * e[i][(k + 2) % 3] - n[(k + 2) % 3] * e[i][(k + 1) % 3];

            ee += e[i][k] * e[i][k];
            t += q * e[i][k];
            side += q * x;
        }
        inside = inside && side >= 0.0f;
        t = ee > 0.0f ? fe_over(t, ee) : 0.0f;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        for (k = 0; k < 3; k++) {
            const float q = p[k] - at[i][k] - t * e[i][k];

            dd += q * q;
        }
        best = dd < best ? dd : best;
    }
    if (inside && nn > 0.0f) {
        d = fe_over(d * d, nn);
        best = d < best ? d : best;
    }
    return best;
}

// Looks at a list of triangles. at: place for most positions; a list with more has a box only.
static inline void list_look(ListLook* o, const ListShape* s, const uint8_t* verts, uint32_t nverts, const uint16_t* idx, uint32_t nidx,
                             float (*at)[3], uint32_t most)
{
    float lo[3] = { 0 }, hi[3] = { 0 }, longest, best;
    uint32_t i, k;

    o->has = 0;
    o->matrices = 0;
    for (i = 0; i < nverts; i++, verts += s->out_size) {
        const uint8_t* from = verts + s->offset;
        float v[3] = { 0 };

        for (k = 0; k < s->numbers; k++) {
            v[k] = (s->is_float ? ((const float*) from)[k] : (float) ((const int16_t*) from)[k]) * s->scale;
            lo[k] = i == 0 || v[k] < lo[k] ? v[k] : lo[k];
            hi[k] = i == 0 || v[k] > hi[k] ? v[k] : hi[k];
        }
        if (i < most) {
            at[i][0] = v[0];
            at[i][1] = v[1];
            at[i][2] = v[2];
        }
        if (s->has_matrix) {
            const uint32_t row = verts[s->matrix_offset] & 0x3F;

            if (row % 3 != 0) {
                return;
            }
            o->matrices |= 1u << (row / 3);
        }
    }
    if (!s->has_matrix) {
        o->matrices = FE_BOX_ANY_MATRIX;
    }
    for (k = 0; k < 3; k++) {
        o->center[k] = (lo[k] + hi[k]) * 0.5f;
        // A little more than the rounding of the two.
        o->half[k] = (hi[k] - lo[k]) * 0.500001f + fe_abs(o->center[k]) * 1e-6f;
    }
    o->has = LIST_HAS_BOX;
    // With more matrices each part has a middle of its own.
    if ((o->matrices & (o->matrices - 1)) != 0 || nverts > most) {
        return;
    }
    // How near a triangle comes to the middle of the box, for fe_sort.h: 0 to 1023 of 1024 parts of the longest side's half.
    longest = o->half[0] > o->half[1] ? o->half[0] : o->half[1];
    longest = o->half[2] > longest ? o->half[2] : longest;
    best = longest * longest;
    for (i = 0; i + 3 <= nidx && best > 0.0f; i += 3) {
        const float d = list_off_triangle(o->center, at[idx[i]], at[idx[i + 1]], at[idx[i + 2]]);

        best = d < best ? d : best;
    }
    if (longest > 0.0f) {
        o->matrices |= ((uint32_t) (fe_over(fe_root(best), longest) * 1023.0f) & FE_BOX_HOLLOW_MASK) << FE_BOX_HOLLOW_SHIFT;
    }
    if (fe_facing(&o->facing, at[0], idx, nidx, o->center)) {
        o->has |= LIST_HAS_FACING;
    }
}

#endif
