// Where a model's part is, and whether it may change places with another: for the command reader (fespu.c), which draws
// far parts last, so that the RSX need not shade what nearer ones cover.
//
// Solid parts that test and write depths look the same in any order, but for one case: two surfaces at the same depth in the same
// pixel, where the later one wins. Such surfaces meet in space, but for the depth buffer's rounding. So parts whose boxes are
// apart by more than that may change places.
#ifndef PS3_GX_FE_SORT_H
#define PS3_GX_FE_SORT_H

#include "fe_unseen.h"

typedef struct FePart {
    float near, far; // distances from the eye: no point of the part is outside of them
    float wide;      // about how much of the view it could take: its size by its distance
    float center[3], radius; // in eye space
    float side[3][3]; // from the center to the middle of three faces
    float axis[3][3]; // of length 1, along the sides
    float hollow;     // no point is nearer to the center than this
} FePart;

// Depths of the view, from its registers: 24-bit depth = something - scale / z.
typedef struct FeDepths {
    float scale, near, far;
} FeDepths;

static inline float fe_root(float v)
{
    float r = v > 1.0f ? v : 1.0f;
    int i;

    // From above, so it is never too small by more than rounding.
    for (i = 0; i < 40 && r * r > v * 1.000002f; i++) {
        r = 0.5f * (r + v / r);
    }
    return r;
}

static inline float fe_dot(const float* a, const float* b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// False when it is no perspective, or has no use for depths.
static inline int fe_depths(FeDepths* d, const uint32_t* xf)
{
    const float a = fe_float(xf[0x24]), b = fe_float(xf[0x25]);

    if ((xf[0x26] & 1) || !(a < 0.0f) || !(b < 0.0f)) {
        return 0;
    }
    d->scale = fe_abs(fe_float(xf[0x1C]) * b);
    d->far = b / a;
    d->near = b / (a - 1.0f);
    return d->scale > 0.0f;
}

// Whether no point of a and point of b can have the same depth in one pixel.
static inline int fe_apart(const FeDepths* d, const FePart* a, const FePart* b)
{
    // Some steps of the depth buffer, as a length along the view, where the two are farthest: a step is z * z / scale. The factor of 2
    // is for lines that are not in the middle of the view.
    const float most = a->far < b->far ? a->far : b->far, z = most < d->far ? most : d->far;
    const float gap = 16.0f * z * z / d->scale + 1e-4f * (a->far + b->far);
    float between[3], away;
    int i, j, k;

    // All that is beyond the last depth is at it, and all before the first depth is at that one.
    if ((a->far >= 0.99f * d->far && b->far >= 0.99f * d->far) || (a->near <= 4.0f * d->near && b->near <= 4.0f * d->near)) {
        return 0;
    }
    for (i = 0; i < 3; i++) {
        between[i] = b->center[i] - a->center[i];
    }
    away = fe_dot(between, between);
    if (away > (a->radius + b->radius + gap) * (a->radius + b->radius + gap)) {
        return 1;
    }
    // One inside the hollow of the other.
    away = fe_root(away) + gap;
    if (away + b->radius < a->hollow || away + a->radius < b->hollow) {
        return 1;
    }
    for (k = 0; k < 2; k++) {
        const FePart* p = k ? b : a;

        for (i = 0; i < 3; i++) {
            const float* n = p->axis[i];
            float reach = gap;

            for (j = 0; j < 3; j++) {
                reach += fe_abs(fe_dot(a->side[j], n)) + fe_abs(fe_dot(b->side[j], n));
            }
            if (fe_abs(fe_dot(between, n)) > reach) {
                return 1;
            }
        }
    }
    return 0;
}

// The hollow of a box: no triangle comes nearer to its center than this part of its longest side's half, in 1/1024.
#define FE_BOX_HOLLOW_SHIFT 21
#define FE_BOX_HOLLOW_MASK 0x3FFu
#define FE_BOX_MATRICES 0x801FFFFFu

// The rest, from center, side and hollow.
static inline void fe_part_done(FePart* p)
{
    float length[3], most = 0.0f, apart = 0.0f, away = fe_root(fe_dot(p->center, p->center)), far = 0.0f, inner;
    int i, j, k, square = 1;

    for (j = 0; j < 3; j++) {
        length[j] = fe_dot(p->side[j], p->side[j]);
    }
    for (j = 0; j < 3; j++) {
        const float *s = p->side[(j + 1) % 3], *t = p->side[(j + 2) % 3];
        float n[3], c = fe_dot(s, t), long_;

        square = square && c * c <= 1e-6f * length[(j + 1) % 3] * length[(j + 2) % 3];
        // A flat box has the direction that its two others leave.
        for (i = 0; i < 3; i++) {
            n[i] = length[j] > 0.0f ? p->side[j][i] : s[(i + 1) % 3] * t[(i + 2) % 3] - s[(i + 2) % 3] * t[(i + 1) % 3];
        }
        long_ = fe_dot(n, n);
        long_ = long_ > 1e-20f ? 1.0f / fe_root(long_) : 0.0f;
        for (i = 0; i < 3; i++) {
            p->axis[j][i] = n[i] * long_;
        }
    }
    // The farthest points are corners.
    for (k = 0; k < 4; k++) {
        float at = 0.0f, eye[2] = { 0 };

        for (i = 0; i < 3; i++) {
            float s = p->side[0][i] + ((k & 1) ? -1.0f : 1.0f) * p->side[1][i] + ((k & 2) ? -1.0f : 1.0f) * p->side[2][i];

            at += s * s;
            eye[0] += (p->center[i] + s) * (p->center[i] + s);
            eye[1] += (p->center[i] - s) * (p->center[i] - s);
        }
        most = at > most ? at : most;
        far = eye[0] > far ? eye[0] : far;
        far = eye[1] > far ? eye[1] : far;
    }
    p->radius = fe_root(most) * 1.0001f;
    p->far = fe_root(far) * 1.0001f;
    p->wide = (p->far - away) / (away + 0.1f * p->far);
    // From the eye to the box, along its own three directions.
    for (j = 0; j < 3 && square; j++) {
        float along = fe_abs(fe_dot(p->center, p->axis[j])) - fe_root(length[j]);

        apart += along > 0.0f ? along * along : 0.0f;
    }
    p->near = apart > 0.0f ? fe_root(apart) * 0.999f : 0.0f;
    // From the eye inside a hollow box to what is around it.
    inner = (p->hollow - away) * 0.999f;
    p->near = inner > p->near ? inner : p->near;
    // Rounding.
    p->near -= 1e-5f * p->far;
    p->near = p->near > 0.0f ? p->near : 0.0f;
}

// m: the 3x4 matrix to eye space; hollow: in the box's own space.
static inline void fe_part(FePart* p, const float center[3], const float half[3], float hollow, const uint32_t* m)
{
    float least = 0.0f, square = 1.0f;
    int i, j;

    for (i = 0; i < 3; i++) {
        p->center[i] = fe_float(m[4 * i + 3]);
        for (j = 0; j < 3; j++) {
            p->center[i] += fe_float(m[4 * i + j]) * center[j];
            p->side[j][i] = fe_float(m[4 * i + j]);
        }
    }
    // The hollow is a ball only while the matrix just turns and scales.
    for (j = 0; j < 3 && hollow > 0.0f; j++) {
        const float *s = p->side[j], *t = p->side[(j + 1) % 3], length = fe_dot(s, s), c = fe_dot(s, t);

        least = j == 0 || length < least ? length : least;
        square = c * c <= 1e-6f * length * fe_dot(t, t) ? square : 0.0f;
    }
    p->hollow = hollow > 0.0f ? hollow * square * fe_root(least) * 0.999f : 0.0f;
    for (j = 0; j < 3; j++) {
        for (i = 0; i < 3; i++) {
            p->side[j][i] *= half[j];
        }
    }
    fe_part_done(p);
}

// The box around both, along the eye's directions.
static inline void fe_part_join(FePart* p, const FePart* q)
{
    float lo[3], hi[3];
    int i, j, k;

    for (i = 0; i < 3; i++) {
        for (k = 0; k < 2; k++) {
            const FePart* a = k ? q : p;
            float r = 0.0f;

            for (j = 0; j < 3; j++) {
                r += fe_abs(a->side[j][i]);
            }
            lo[i] = k == 0 || a->center[i] - r < lo[i] ? a->center[i] - r : lo[i];
            hi[i] = k == 0 || a->center[i] + r > hi[i] ? a->center[i] + r : hi[i];
        }
    }
    memset(p->side, 0, sizeof(p->side));
    for (i = 0; i < 3; i++) {
        p->center[i] = 0.5f * (lo[i] + hi[i]);
        p->side[i][i] = 0.5f * (hi[i] - lo[i]);
    }
    p->hollow = 0.0f;
    fe_part_done(p);
}

#endif
