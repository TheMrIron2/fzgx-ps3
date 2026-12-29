// Motion blur, a tile at a time: a part of the program of the spare SPUs (texspu.c). See blur_shared.h and blur.c.
//
// First each depth becomes the motion of its point: rows of tiles that the workers share. When all are done, each tile with a motion
// takes the mean of the pixels along it. What stands still, or moves with the eye, is neither spread nor taken into the mean
// of what is beside it: the player's machine keeps its edge, and leaves no trail on the road.
#include "blurspu.h"

#include <string.h>

#include "vxspu_io.h"

typedef uint8_t V __attribute__((vector_size(16)));
typedef uint16_t H __attribute__((vector_size(16)));
typedef uint32_t W __attribute__((vector_size(16)));
typedef int32_t I __attribute__((vector_size(16)));
typedef float F __attribute__((vector_size(16)));

// The host tests run it on threads, with the same steps on vectors of the compiler.
#ifdef __SPU__
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#define LOCAL static
#define SHUFFLE(a, b, m) spu_shuffle((V) (a), (V) (b), m)
#define MADD(a, b, c) ((F) spu_madd((vec_float4) (a), (vec_float4) (b), (vec_float4) (c)))
#define ABOVE(a, b) ((W) spu_cmpgt((vec_float4) (a), (vec_float4) (b)))
#define TO_FLOAT(a) ((F) spu_convtf((vec_uint4) (a), 0))
#define TO_INT(a) ((I) spu_convts((vec_float4) (a), 0))
#define ANY(a) (spu_extract(spu_orx((vec_uint4) (a)), 0) != 0)

static inline F inverse_of(F a)
{
    const vec_float4 e = spu_re((vec_float4) a);

    return (F) spu_madd(spu_nmsub((vec_float4) a, e, spu_splats(1.0f)), e, e);
}

static inline F inverse_root(F a)
{
    return (F) spu_rsqrte((vec_float4) a);
}

// The upper halves of the products.
static inline H scaled(H a, H b)
{
    const V high = { 0, 1, 16, 17, 4, 5, 20, 21, 8, 9, 24, 25, 12, 13, 28, 29 };

    return (H) SHUFFLE(spu_mule((vec_ushort8) a, (vec_ushort8) b), spu_mulo((vec_ushort8) a, (vec_ushort8) b), high);
}

static uint32_t ticks(void)
{
    return spu_read_decrementer();
}

static void tell(uint32_t label, uint32_t value)
{
    uint32_t v[4] __attribute__((aligned(16)));

    v[(label & 15) / 4] = value;
    mfc_put(&v[(label & 15) / 4], label, 4, 1, 0, 0);
    mfc_write_tag_mask(1 << 1);
    mfc_read_tag_status_all();
}
#else
#define LOCAL static __thread
#define SHUFFLE(a, b, m) __builtin_shuffle((V) (a), (V) (b), m)
#define MADD(a, b, c) ((a) * (b) + (c))
#define ABOVE(a, b) ((W) ((a) > (b)))
#define TO_FLOAT(a) __builtin_convertvector(a, F)
#define TO_INT(a) __builtin_convertvector(a, I)
#define ANY(a) any((W) (a))

static inline int any(W a)
{
    return (a[0] | a[1] | a[2] | a[3]) != 0;
}

static inline F inverse_of(F a)
{
    return 1.0f / a;
}

static inline F inverse_root(F a)
{
    int i;

    for (i = 0; i < 4; i++) {
        // As far off as the SPU's estimate can be, so that a test sees what comes of it.
        a[i] = (1.0f + 1.0f / 4096) / __builtin_sqrtf(a[i]);
    }
    return a;
}

static inline H scaled(H a, H b)
{
    int i;

    for (i = 0; i < 8; i++) {
        a[i] = (uint16_t) ((uint32_t) a[i] * b[i] >> 16);
    }
    return a;
}

static uint32_t ticks(void)
{
    return 0;
}

static void tell(uint32_t label, uint32_t value)
{
    *(volatile uint32_t*) (uintptr_t) label = value;
}
#endif

#define PICK(a, b, m) (((W) (a) & ~(m)) | ((W) (b) & (m)))
#define ALL(x) ((F) { x, x, x, x })

enum { HALF = BLUR_TILE / 2, STRIP = 4 * HALF, SIDE = BLUR_TILE + 2 * BLUR_REACH, HALF_SIDE = SIDE / 2, TAPS = 16, TAPS_LATE = 8 };
enum { AT_ATOMIC = 256, AT_DONE = 384, AT_WORKER = 512, NEXT_ROW = 1, DONE_ROWS, NEXT_TILE, DONE_TILES };
#define NONE 0x10000u
_Static_assert(sizeof(BlurAsk) == 256 && __builtin_offsetof(BlurShared, picture) == AT_ATOMIC &&
               __builtin_offsetof(BlurShared, done) == AT_DONE && __builtin_offsetof(BlurShared, worker) == AT_WORKER, "layout");

typedef struct Memory {
    uint32_t in[SIDE][SIDE];    // the tile and what is around it; the pixels that count have 1 as their alpha, the others are 0
    V end;                      // a load of four pixels reads up to here
    uint32_t motion[HALF_SIDE][HALF_SIDE];
    uint32_t out[BLUR_TILE][BLUR_TILE];
    BlurJob job;
} Memory;
_Static_assert(sizeof(Memory) <= BLUR_MEMORY, "the memory");

LOCAL BlurAsk got __attribute__((aligned(128)));
LOCAL uint32_t atom[32] __attribute__((aligned(128)));
LOCAL uint8_t reach[BLUR_ROWS][128] __attribute__((aligned(128)));
LOCAL struct {
    uint32_t left, blurred, spent[BLUR_STEPS], coarse, pad[29 - BLUR_STEPS];
} mine __attribute__((aligned(128)));
LOCAL uint32_t picture, shared_at;
LOCAL uint32_t clock_at;
LOCAL int begun;
// The most points along a motion: fewer when the picture may be late.
LOCAL int finest;

// Adds to a counter of the picture; its value before. NONE when the others are past this picture. The first to come begins it.
static uint32_t take(int i, int add)
{
    uint32_t v;

#ifdef __SPU__
    do {
        mfc_getllar(atom, shared_at + AT_ATOMIC, 0, 0);
        mfc_read_atomic_status();
        spu_dsync();
#else
    static char busy;

    while (__atomic_test_and_set(&busy, __ATOMIC_ACQUIRE)) {
    }
    memcpy(atom, (void*) (uintptr_t) (shared_at + AT_ATOMIC), sizeof(atom));
#endif
        if (((volatile uint32_t*) atom)[0] != picture) {
            if ((int32_t) (atom[0] - picture) > 0) {
#ifndef __SPU__
                __atomic_clear(&busy, __ATOMIC_RELEASE);
#endif
                return NONE;
            }
            atom[0] = picture;
            atom[NEXT_ROW] = atom[DONE_ROWS] = atom[NEXT_TILE] = atom[DONE_TILES] = 0;
        }
        v = atom[i];
        atom[i] = v + (uint32_t) add;
#ifdef __SPU__
        spu_dsync();
        mfc_putllc(atom, shared_at + AT_ATOMIC, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
#else
    memcpy((void*) (uintptr_t) (shared_at + AT_ATOMIC), atom, sizeof(atom));
    __atomic_clear(&busy, __ATOMIC_RELEASE);
#endif
    return v;
}

// --- motions ---

typedef struct Along {
    F x, base, q; // of one row of a matrix, along a line of the picture
} Along;

static inline Along along(const float m[4], float y)
{
    return (Along) { ALL(m[0]), ALL(m[1] * y + m[2]), ALL(m[3]) };
}

static inline F at(const Along* a, F x, F q)
{
    return MADD(a->x, x, MADD(a->q, q, a->base));
}

static uint32_t pixels_of(F a)
{
    const float* f = (const float*) &a;
    float m = f[0] > f[1] ? f[0] : f[1];

    m = m > f[2] ? m : f[2];
    m = m > f[3] ? m : f[3];
    return m > 0.0f ? (uint32_t) (m * (1.0f / BLUR_ONE)) + 1 : 0;
}

// The motions of a block of depths, in their place; the pixels of the longest across, with BLUR_STILL, and in the upper half down.
static uint32_t motions(const BlurJob* j, W (*block)[STRIP / 4], int x0, int y0)
{
    const F strength = ALL(j->strength * BLUR_ONE), one = ALL((float) (BLUR_ONE * BLUR_ONE)), most = ALL(j->most * BLUR_ONE);
    const F small = ALL(0.01f), steps = { 0.5f, 2.5f, 4.5f, 6.5f };
    F far = ALL(0.0f), deep = ALL(0.0f);
    W none = { 0, 0, 0, 0 };
    int r, c, i;

    for (r = 0; r < HALF; r++) {
        const float line = (float) (y0 + 2 * r) + 0.5f;
        const Along u = along(j->owner[0].was[0], line), v = along(j->owner[0].was[1], line), w = along(j->owner[0].was[2], line);
        F x = ALL((float) x0) + steps;

        for (c = 0; c < HALF / 4; c++, x += 8.0f) {
            const F q = (ALL(j->q_base) - TO_FLOAT(block[r][c] >> 8)) * ALL(j->q_scale);
            F pu = at(&u, x, q), pv = at(&v, x, q), pw = at(&w, x, q), dx, dy, square, shorter;
            const W owner = block[r][c] & 0xFF;
            W moves, a, b, stands = { 0, 0, 0, 0 };

            if (__builtin_expect(ANY(owner), 0)) {
                uint32_t last = 0;

                for (i = 0; i < 4; i++) {
                    const uint32_t o = ((const uint32_t*) &owner)[i] % BLUR_OWNERS;
                    const W all = { o, o, o, o }, his = (W) (owner == all);

                    if (o == last || o == 0) {
                        continue;
                    }
                    last = o;
                    if (j->stand >> o & 1) {
                        stands |= his;
                    } else {
                        const Along ou = along(j->owner[o].was[0], line), ov = along(j->owner[o].was[1], line), ow = along(j->owner[o].was[2], line);

                        pu = (F) PICK(pu, at(&ou, x, q), his);
                        pv = (F) PICK(pv, at(&ov, x, q), his);
                        pw = (F) PICK(pw, at(&ow, x, q), his);
                    }
                }
            }
            // What was behind the eye goes as far as anything.
            pw = inverse_of((F) PICK(small, pw, ABOVE(pw, small)));
            dx = (x - pu * pw) * strength;
            dy = (ALL(line) - pv * pw) * strength;
            square = dx * dx + dy * dy;
            moves = ~(ABOVE(one, square) | stands);
            shorter = most * inverse_root((F) PICK(one, square, moves));
            shorter = (F) PICK(shorter, ALL(1.0f), ABOVE(shorter, ALL(1.0f)));
            a = (W) TO_INT(dx * shorter) & moves;
            b = (W) TO_INT(dy * shorter) & moves;
            block[r][c] = a << 16 | (b & 0xFFFF);
            none |= (W) (block[r][c] == 0);
            dx = (F) ((W) (dx * shorter) & moves & 0x7FFFFFFF);
            dy = (F) ((W) (dy * shorter) & moves & 0x7FFFFFFF);
            far = (F) PICK(far, dx, ABOVE(dx, far));
            deep = (F) PICK(deep, dy, ABOVE(dy, deep));
        }
    }
    return pixels_of(far) | (ANY(none) ? BLUR_STILL : 0) | pixels_of(deep) << 16;
}

static void row_of_motions(Memory* m, uint32_t row)
{
    const BlurJob* j = &m->job;
    const int wide = (int) (j->width + 1) / 2, lines = (int) (j->height + 1) / 2 - (int) row * HALF, n = lines < HALF ? lines : HALF;
    // Four blocks beside each other at a time.
    uint32_t (*const strip)[STRIP] = (uint32_t(*)[STRIP]) m->out;
    VxGather list[HALF] __attribute__((aligned(16)));
    int from, c, r, x;

    _Static_assert(sizeof(m->out) == HALF * STRIP * 4, "a strip fills it");
    memset(reach[0], 0, sizeof(reach[0]));
    for (from = 0; from < wide; from += STRIP) {
        // The lines in memory are as long as the widest picture's, which is no whole strips.
        const int most = BLUR_WIDTH / 2 - from < STRIP ? BLUR_WIDTH / 2 - from : STRIP;

        for (r = 0; r < n; r++) {
            list[r] = (VxGather) { (uint32_t) most * 4, got.depth + (row * HALF + (uint32_t) r) * got.depth_pitch + (uint32_t) from * 4 };
        }
        for (r = 0; most != STRIP && r < n; r++) {
            vxio_get(strip[r], list[r].ea, list[r].size);
        }
        if (most == STRIP) {
            vxio_gather(strip, list, (uint32_t) n);
        }
        for (x = 0; x < most && from + x < wide; x += HALF) {
            const uint32_t far = motions(j, (W(*)[STRIP / 4]) &strip[0][x], (from + x) * 2, (int) row * BLUR_TILE);

            c = (from + x) / HALF;
            reach[0][c] = (uint8_t) far;
            reach[0][BLUR_DOWN + c] = (uint8_t) (far >> 16);
        }
        for (r = 0; r < n; r++) {
            for (x = wide - from; x < most; x++) {
                strip[r][x] = 0;
            }
        }
        for (r = 0; most != STRIP && r < n; r++) {
            vxio_put(strip[r], list[r].ea, list[r].size);
        }
        if (most == STRIP) {
            vxio_spread(strip, list, (uint32_t) n);
        }
    }
    vxio_put(reach[0], shared_at + (uint32_t) __builtin_offsetof(BlurShared, reach) + row * 128, 128);
}

// --- the mean along a motion ---

// 65536 / n, rounded up: with the half added before, the quotient of up to n * 255 is exact.
static const uint16_t part[TAPS + 1] = { 0, 65535, 32768, 21846, 16384, 13108, 10923, 9363, 8192, 7282, 6554, 5958, 5462, 5042, 4682, 4370, 4096 };

// Four pixels from their sums, 16 bits each: high has those of the upper bytes of each half, the count of the pixels that were taken
// and green; all has those of whole halves, of which the lower 16 bits are left. old: where none was taken. whole: all were, and what
// would be their count is something else.
static inline W mean(H high, H all, int taps, W old, int whole)
{
    const uint32_t t = (uint32_t) taps, p = part[taps] * 0x10001u, s = (taps == 1 ? 1 : t / 2) * 0x10001u;
    const W full = { t, t, t, t }, n = (W) high >> 16;
    // Red and blue: no sum has more than TAPS * 255.
    H low = all - (high << 8);
    W by = { p, p, p, p }, half = { s, s, s, s }, none = { 0, 0, 0, 0 };

    if (!whole && __builtin_expect(ANY(n ^ full), 0)) {
        const uint32_t* c = (const uint32_t*) &n;
#define EACH(a) { a(c[0]) * 0x10001u, a(c[1]) * 0x10001u, a(c[2]) * 0x10001u, a(c[3]) * 0x10001u }
#define HALF_OF(n) ((n) == 1 ? 1 : (n) / 2)
#define PART_OF(n) part[n]
        const W by_each = EACH(PART_OF), half_each = EACH(HALF_OF);

        by = by_each;
        half = half_each;
        none = (W) (n == none);
    }
    low = scaled(low + (H) half, (H) by);
    high = scaled(high + (H) half, (H) by);
    return PICK((W) low | ((W) high & 0xFFFF) << 8, old, none | 0xFF000000);
}

typedef struct Steps {
    int taps, dx, dy, x, y; // in 65536ths of a pixel
} Steps;

static inline Steps steps(uint32_t motion, int turn)
{
    const int vx = (int16_t) (motion >> 16), vy = (int16_t) motion;
    const int ax = vx < 0 ? -vx : vx, ay = vy < 0 ? -vy : vy;
    const int length = (ax > ay ? ax : ay) / BLUR_ONE + 2, taps = length < finest ? length : finest;
    const int dx = (vx * (int) part[taps]) / BLUR_ONE, dy = (vy * (int) part[taps]) / BLUR_ONE;
    // Where the steps are longer than a pixel, each block begins at another part of one.
    const int late = taps == finest ? turn : 0;

    return (Steps) { taps, dx, dy, 0x8000 - vx * (65536 / BLUR_ONE / 2) + dx / 2 + dx / 16 * late,
                     0x8000 - vy * (65536 / BLUR_ONE / 2) + dy / 2 + dy / 16 * late };
}

// The places that a block is taken from, one after the other.
#ifdef __SPU__
typedef struct Way {
    vec_int4 at, step;
    const uint8_t* p;
} Way;

static inline Way way(const uint8_t* p, const Steps* a)
{
    return (Way) { { a->y, a->x, 0, 0 }, { a->dy, a->dx, 0, 0 }, p };
}

static inline const uint8_t* next(Way* w)
{
    const vec_short8 size = { SIDE * 4, 0, 4, 0, 0, 0, 0, 0 };
    // Of the upper halves, which are the whole pixels.
    const vec_int4 o = spu_mule((vec_short8) w->at, size);

    w->at = spu_add(w->at, w->step);
    return w->p + spu_extract(o, 0) + spu_extract(o, 1);
}

// What takes four pixels that begin anywhere out of two vectors.
static inline V from_there(const uint8_t* p)
{
    const vec_uint4 ramp = { 0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F };

    return (V) spu_add(ramp, (vec_uint4) spu_and(spu_splats((uint8_t) (uint32_t) p), 15));
}

// A load leaves out the lower four bits.
#define VECTORS(p) ((const V*) (p))
#else
typedef struct Way {
    int x, y, dx, dy;
    const uint8_t* p;
} Way;

static inline Way way(const uint8_t* p, const Steps* a)
{
    return (Way) { a->x, a->y, a->dx, a->dy, p };
}

static inline const uint8_t* next(Way* w)
{
    const uint8_t* s = w->p + (w->y >> 16) * (SIDE * 4) + (w->x >> 16) * 4;

    w->x += w->dx;
    w->y += w->dy;
    return s;
}

static inline V from_there(const uint8_t* p)
{
    const W ramp = { 0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F };
    const uint32_t a = ((uint32_t) (uintptr_t) p & 15) * 0x01010101u;

    return (V) (ramp + (W) { a, a, a, a });
}

#define VECTORS(p) ((const V*) ((uintptr_t) (p) & ~(uintptr_t) 15))
#endif

#define TAKE(k, a, b) { const H f = (H) SHUFFLE(a, b, there); h##k += f >> 8; t##k += f; }
#define NEXT (SIDE / 4)

// Two lines of four pixels from p on, with one motion; old and new: those of the picture, and what they become.
static inline void spread(const uint8_t* p, uint32_t motion, int turn, const W old[2], W new[2], int whole)
{
    const Steps a = steps(motion, turn);
    Way w = way(p, &a);
    H h0 = { 0 }, h1 = { 0 }, t0 = { 0 }, t1 = { 0 };
    int i;

    for (i = 0; i < a.taps; i++) {
        const uint8_t* s = next(&w);
        const V *v = VECTORS(s), there = from_there(s);

        TAKE(0, v[0], v[1])
        TAKE(1, v[NEXT], v[NEXT + 1])
    }
    new[0] = mean(h0, t0, a.taps, old[0], whole);
    new[1] = mean(h1, t1, a.taps, old[1], whole);
}

// Four lines of eight, straight to out, whose lines are BLUR_TILE pixels long.
static inline void spread_block(const uint8_t* p, uint32_t motion, int turn, W* out, int whole)
{
    const Steps a = steps(motion, turn);
    Way w = way(p, &a);
    H h0 = { 0 }, h1 = { 0 }, h2 = { 0 }, h3 = { 0 }, h4 = { 0 }, h5 = { 0 }, h6 = { 0 }, h7 = { 0 };
    H t0 = { 0 }, t1 = { 0 }, t2 = { 0 }, t3 = { 0 }, t4 = { 0 }, t5 = { 0 }, t6 = { 0 }, t7 = { 0 };
    int i;

#pragma GCC unroll 2
    for (i = 0; i < a.taps; i++) {
        const uint8_t* s = next(&w);
        const V *v = VECTORS(s), there = from_there(s);
        const V m0 = v[1], m1 = v[NEXT + 1], m2 = v[2 * NEXT + 1], m3 = v[3 * NEXT + 1];

        TAKE(0, v[0], m0)
        TAKE(1, m0, v[2])
        TAKE(2, v[NEXT], m1)
        TAKE(3, m1, v[NEXT + 2])
        TAKE(4, v[2 * NEXT], m2)
        TAKE(5, m2, v[2 * NEXT + 2])
        TAKE(6, v[3 * NEXT], m3)
        TAKE(7, m3, v[3 * NEXT + 2])
    }
#define OUT(k, at) out[at] = mean(h##k, t##k, a.taps, out[at], whole);
    OUT(0, 0)
    OUT(1, 1)
    OUT(2, BLUR_TILE / 4)
    OUT(3, BLUR_TILE / 4 + 1)
    OUT(4, BLUR_TILE / 2)
    OUT(5, BLUR_TILE / 2 + 1)
    OUT(6, BLUR_TILE / 4 * 3)
    OUT(7, BLUR_TILE / 4 * 3 + 1)
}

static inline int differ(uint32_t a, uint32_t b)
{
    const int x = (int16_t) (a >> 16) - (int16_t) (b >> 16), y = (int16_t) a - (int16_t) b;

    return a == 0 || b == 0 || x > BLUR_ONE || x < -BLUR_ONE || y > BLUR_ONE || y < -BLUR_ONE;
}

// Which of four motions are none, or beside one: the edge of what stands still, whose pixels are part of both.
static inline W still_near(const W* v, int first_line, int last_line, int first, int last)
{
    const V later = { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 }, sooner = { 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27 };
    const V firsts = { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }, lasts = { 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15 };
    const W *up = first_line ? v : v - HALF_SIDE / 4, *down = last_line ? v : v + HALF_SIDE / 4;
    // At the ends the same four again, which changes nothing.
    const W before = first ? (W) SHUFFLE(*v, *v, firsts) : v[-1];
    const W after = last ? (W) SHUFFLE(*v, *v, lasts) : v[1];

    return (W) (*v == 0) | (W) (*up == 0) | (W) (*down == 0) | (W) ((W) SHUFFLE(before, *v, sooner) == 0) | (W) ((W) SHUFFLE(*v, after, later) == 0);
}

static inline int around(uint32_t motion)
{
    const int need = (int) ((motion + 1) / 2 + 15) & ~15;

    // An estimated root makes the longest motion a little longer than it may be.
    return need < BLUR_REACH ? need : BLUR_REACH;
}

// The time since the last call goes to one of the steps.
static inline void spent(int step)
{
    const uint32_t now = ticks();

    mine.spent[step] += clock_at - now;
    clock_at = now;
}

static const int8_t turns[4][4] = { { -7, 1, -5, 3 }, { 5, -3, 7, -1 }, { -4, 4, -6, 2 }, { 6, -2, 0, -8 } };

// Two lines of four pixels, whose halves may move each their own way.
static inline void small_block(Memory* m, int x, int y, int whole)
{
    const uint32_t* moves = &m->motion[(BLUR_REACH + y) / 2][(BLUR_REACH + x) / 2];
    // Those that do not count stay as they are.
    const uint32_t* counts = &m->in[BLUR_REACH + y][BLUR_REACH + x];
    const uint32_t v[2] = { whole || counts[0] != 0 ? moves[0] : 0, whole || counts[2] != 0 ? moves[1] : 0 };
    W *o0 = (W*) &m->out[y][x], *o1 = (W*) &m->out[y + 1][x];
    const W old[2] = { *o0, *o1 };
    const int turn = turns[(y / 2) & 3][(x / 4) & 3];
    W new[2] = { old[0], old[1] };

    if ((v[0] | v[1]) == 0) {
        return;
    }
    if (!differ(v[0], v[1])) {
        spread((const uint8_t*) counts, v[0], turn, old, new, whole);
    } else {
        static const W sides[2] = { { ~0u, ~0u, 0, 0 }, { 0, 0, ~0u, ~0u } };
        int k;

        for (k = 0; k < 2; k++) {
            W some[2];

            if (v[k] != 0) {
                spread((const uint8_t*) counts, v[k], turn, old, some, whole);
                new[0] = PICK(new[0], some[0], sides[k]);
                new[1] = PICK(new[1], some[1], sides[k]);
            }
        }
    }
    *o0 = new[0];
    *o1 = new[1];
}

static inline __attribute__((always_inline)) void means(Memory* m, int wide, int high, int whole)
{
    int x, y;

    for (y = 0; y < high; y += 4) {
        for (x = 0; x < wide; x += 8) {
            const W* moves = (const W*) &m->motion[(BLUR_REACH + y) / 2][(BLUR_REACH + x) / 2];
            const W* in = (const W*) &m->in[BLUR_REACH + y][BLUR_REACH + x];
            const W four = moves[0], more = moves[HALF_SIDE / 4];
            const uint32_t c0 = ((const uint32_t*) moves)[1], c1 = ((const uint32_t*) moves)[HALF_SIDE + 2];
            // The mean of two in the middle.
            const uint32_t c = (uint32_t) (((int32_t) c0 >> 17) + ((int32_t) c1 >> 17)) << 16 | ((uint32_t) (((int16_t) c0 >> 1) + ((int16_t) c1 >> 1)) & 0xFFFF);
            const H half = { 32, 32, 32, 32, 32, 32, 32, 32 }, near = (H) (W) { c, c, c, c } - half;
            int x2, y2;

            if (!ANY(four | more)) {
                continue;
            }
            // All of it moves alike, but for half a pixel.
            if (x + 8 <= wide && y + 4 <= high &&
                !ANY((W) (((H) four - near) > 64) | (W) (((H) more - near) > 64)) &&
                (whole || !ANY((W) (in[0] == 0) | (W) (in[1] == 0) | (W) (in[2 * NEXT] == 0) | (W) (in[2 * NEXT + 1] == 0)))) {
                spread_block((const uint8_t*) in, c, turns[(y / 4) & 3][(x / 8) & 3], (W*) &m->out[y][x], whole);
                continue;
            }
            for (y2 = y; y2 < y + 4 && y2 < high; y2 += 2) {
                for (x2 = x; x2 < x + 8 && x2 < wide; x2 += 4) {
                    small_block(m, x2, y2, whole);
                }
            }
        }
    }
}

// Whether each point of the tile and of those that its margins touch has a motion.
static int all_move(uint32_t row, uint32_t column)
{
    uint32_t r, c, some = 0;

    for (r = row - 1; r != row + 2; r++) {
        for (c = column - 1; c != column + 2; c++) {
            some |= reach[r][c];
        }
    }
    return !(some & BLUR_STILL);
}

static void tile(Memory* m, uint32_t n)
{
    const uint32_t row = n / BLUR_COLUMNS, column = n % BLUR_COLUMNS;
    const int x0 = (int) column * BLUR_TILE, y0 = (int) row * BLUR_TILE;
    const int w = (int) (m->job.width + 3) & ~3, h = (int) m->job.height;
    // As much around the tile as its motions reach, in whole 16 pixels.
    const int across = around(reach[row][column] & (BLUR_STILL - 1u)), down = around(reach[row][BLUR_DOWN + column]);
    const int left = x0 - across > 0 ? x0 - across : 0, right = x0 + BLUR_TILE + across < w ? x0 + BLUR_TILE + across : w;
    const int top = y0 - down > 0 ? y0 - down : 0, bottom = y0 + BLUR_TILE + down < h ? y0 + BLUR_TILE + down : h;
    const int wide = w - x0 < BLUR_TILE ? w - x0 : BLUR_TILE, high = h - y0 < BLUR_TILE ? h - y0 : BLUR_TILE;
    // The pixel of the picture that m->in begins with.
    const int ox = x0 - BLUR_REACH, oy = y0 - BLUR_REACH;
    const int half_wide = ((right + 1) / 2 - left / 2 + 3) & ~3;
    const int inside = right - left == BLUR_TILE + 2 * across && bottom - top == BLUR_TILE + 2 * down;
    // Then every pixel counts, as most do on a road.
    const int whole = inside && row > 0 && column > 0 && column + 1 < BLUR_COLUMNS && row + 1 < BLUR_ROWS && all_move(row, column);
    VxGather list[SIDE] __attribute__((aligned(16)));
    int x, y;

    if (!inside) {
        // What is outside the picture does not count.
        memset(m->motion, 0, sizeof(m->motion));
        memset(m->in, 0, sizeof(m->in));
    }
    vxio_get_lines(&m->in[top - oy][left - ox], SIDE * 4, got.from + (uint32_t) top * got.pitch + (uint32_t) left * 4, got.pitch,
                   (uint32_t) (right - left) * 4, (uint32_t) (bottom - top));
    vxio_get_lines(&m->motion[(top - oy) / 2][(left - ox) / 2], HALF_SIDE * 4,
                   got.depth + (uint32_t) (top / 2) * got.depth_pitch + (uint32_t) (left / 2) * 4, got.depth_pitch,
                   (uint32_t) half_wide * 4, (uint32_t) ((bottom + 1) / 2 - top / 2));
    spent(BLUR_READ);
    for (y = 0; y < high; y++) {
        memcpy(m->out[y], &m->in[BLUR_REACH + y][BLUR_REACH], sizeof(m->out[y]));
    }
    for (y = top - oy; !whole && y < bottom - oy; y += 2) {
        const V pairs = { 0, 1, 2, 3, 0, 1, 2, 3, 4, 5, 6, 7, 4, 5, 6, 7 }, pairs2 = { 8, 9, 10, 11, 8, 9, 10, 11, 12, 13, 14, 15, 12, 13, 14, 15 };
        const W one = { 0x1000000, 0x1000000, 0x1000000, 0x1000000 };
        const W* v = (const W*) &m->motion[y / 2][(left - ox) / 2];
        W *a = (W*) &m->in[y][left - ox], *b = (W*) &m->in[y + 1][left - ox];

        for (x = left - ox; x < right - ox; x += 8, v++, a += 2, b += 2) {
            const W still = still_near(v, y <= top - oy, y + 2 >= bottom - oy, x <= left - ox, x + 8 >= right - ox), s0 = (W) SHUFFLE(still, still, pairs), s1 = (W) SHUFFLE(still, still, pairs2);

            a[0] = ((a[0] & 0xFFFFFF) | one) & ~s0;
            a[1] = ((a[1] & 0xFFFFFF) | one) & ~s1;
            b[0] = ((b[0] & 0xFFFFFF) | one) & ~s0;
            b[1] = ((b[1] & 0xFFFFFF) | one) & ~s1;
        }
    }
    if (whole) {
        means(m, wide, high, 1);
    } else {
        means(m, wide, high, 0);
    }
    spent(BLUR_MEAN);
    for (y = 0; y < high; y++) {
        list[y] = (VxGather) { (uint32_t) wide * 4, got.to[picture % 4] + (uint32_t) (y0 + y) * got.to_pitch + (uint32_t) x0 * 4 };
        if (wide != BLUR_TILE) {
            vxio_put(m->out[y], list[y].ea, list[y].size);
        }
    }
    if (wide == BLUR_TILE) {
        vxio_spread(m->out, list, (uint32_t) high);
    }
    spent(BLUR_WRITE);
}

int blur_spu_step(uint32_t shared_ea, uint32_t worker, uint8_t* memory)
{
    Memory* m = (Memory*) memory;
    const uint32_t start = ticks();
    uint32_t rows, columns, n;

    if (!begun) {
        // The pictures before this program's time are done.
        vxio_get(atom, shared_ea + AT_DONE, 128);
        picture = atom[0];
        begun = 1;
    }
    vxio_get(&got, shared_ea, 256);
    if (got.asked == picture) {
        return 0;
    }
    shared_at = shared_ea;
    picture = got.asked;
    // What the PPU wrote for it is older than the number.
    vxio_get(&got, shared_ea, 256);
    vxio_get(&m->job, got.job[picture % 4], sizeof(m->job));
    vxio_get(&mine, shared_at + AT_WORKER + worker * 128, 128);
    rows = (m->job.height + BLUR_TILE - 1) / BLUR_TILE;
    columns = (m->job.width + BLUR_TILE - 1) / BLUR_TILE;
    clock_at = start;
    while ((n = take(NEXT_ROW, 1)) < rows) {
        row_of_motions(m, n);
        take(DONE_ROWS, 1);
    }
    spent(BLUR_MOTIONS);
    while ((n = take(DONE_ROWS, 0)) < rows) {
        vxio_wait_us(2);
    }
    spent(BLUR_OTHERS);
    if (n == NONE) {
        return 1;
    }
    vxio_get(reach, shared_at + (uint32_t) __builtin_offsetof(BlurShared, reach), rows * 128);
    finest = TAPS;
    while ((n = take(NEXT_TILE, 1)) < rows * BLUR_COLUMNS) {
        if (n % BLUR_COLUMNS < columns && ((reach[n / BLUR_COLUMNS][n % BLUR_COLUMNS] & (BLUR_STILL - 1u)) | reach[n / BLUR_COLUMNS][BLUR_DOWN + n % BLUR_COLUMNS]) != 0) {
            const uint32_t took = start - ticks(), all = rows * BLUR_COLUMNS;

            // A quarter of the time for the motions, then the tiles in step with it.
            finest = took > got.limit / 4 + got.limit / 10 * 7 / all * n ? TAPS_LATE : TAPS;
            mine.coarse += finest != TAPS;
            // A tile that stays sharp is better than a picture that is late.
            if (took <= got.limit) {
                tile(m, n);
                mine.blurred++;
            } else {
                mine.left++;
            }
        }
        if (take(DONE_TILES, 1) == rows * BLUR_COLUMNS - 1) {
            const uint32_t took = start - ticks();
            uint32_t done[32] __attribute__((aligned(128)));

            vxio_get(done, shared_at + AT_DONE, 128);
            done[0] = picture;
            done[1] += took;
            done[2] = done[2] > took ? done[2] : took;
            vxio_put(done, shared_at + AT_DONE, 128);
            if (got.label != 0) {
                tell(got.label, picture);
            }
        }
    }
    vxio_put(&mine, shared_at + AT_WORKER + worker * 128, 128);
    return 1;
}
