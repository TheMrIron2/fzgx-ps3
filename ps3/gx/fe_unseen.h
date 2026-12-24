// Whether a model's part can have a pixel in the picture: its box against the view, as the registers have both. For the
// command reader (fespu.c), and gx_test.c. Never "unseen" by mistake; a part that is only just outside may stay.
#ifndef PS3_GX_FE_UNSEEN_H
#define PS3_GX_FE_UNSEEN_H

#include <stdint.h>
#include <string.h>

#include "fe_shared.h"

// The sides of the view in eye space: a point is in it where all are positive. In the GameCube's pixels, times w.
#define FE_SIDES 5
typedef struct FeView {
    float side[FE_SIDES][4];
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
        v->side[0][i] = x[i] + (ox - x0) * w[i];
        v->side[1][i] = (x1 - ox) * w[i] - x[i];
        v->side[2][i] = y[i] + (oy - y0) * w[i];
        v->side[3][i] = (y1 - oy) * w[i] - y[i];
        // Behind the eye nothing is drawn. Nearer or farther than the depths there are, it is: the RSX clamps them.
        v->side[4][i] = w[i];
    }
}

// The sides of which the box is wholly on the outer side, a bit for each. m: the 3x4 matrix to eye space.
static inline uint32_t fe_outside(const FeView* v, const float center[3], const float half[3], const uint32_t* m)
{
    uint32_t out = 0;
    float eye[3], size[3], spread[3][3];
    int i, j, k;

    for (i = 0; i < 3; i++) {
        eye[i] = fe_float(m[4 * i + 3]);
        size[i] = fe_abs(eye[i]);
        for (j = 0; j < 3; j++) {
            float a = fe_float(m[4 * i + j]);

            spread[i][j] = a * half[j];
            eye[i] += a * center[j];
            size[i] += fe_abs(a * center[j]) + fe_abs(spread[i][j]);
        }
    }
    for (k = 0; k < FE_SIDES; k++) {
        const float* s = v->side[k];
        float most = s[3], error = fe_abs(s[3]);

        for (i = 0; i < 3; i++) {
            most += s[i] * eye[i];
            error += fe_abs(s[i]) * size[i];
        }
        for (j = 0; j < 3; j++) {
            most += fe_abs(s[0] * spread[0][j] + s[1] * spread[1][j] + s[2] * spread[2][j]);
        }
        // Each sum is right to some 2^-20 of its largest term, here and on the RSX.
        out |= (uint32_t) (most + error * 1e-5f < 0.0f) << k;
    }
    return out;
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

static inline uint32_t fe_box_check(const FeBox* b)
{
    uint32_t w[16], h = 0x9E3779B9u, i;

    memcpy(w, b, sizeof(w));
    for (i = 0; i < 15; i++) {
        h = (h << 5 | h >> 27) ^ w[i];
    }
    return h;
}

#endif
