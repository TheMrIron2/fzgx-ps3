// The engine's maths kernels (decomp/src/dol/av/mathutil.c and mathutil_vec.c), which are Gekko assembly in the
// original. They work on matrix A at the start of the "locked cache", with a matrix stack beside it.
//
// The results are the original's, bit for bit (tests/mathutil_test.c runs its machine code beside these): physics,
// replays and ghosts depend on them. So a product is fused with a sum only where the original does it, through
// __builtin_fmaf, and this file is compiled with -ffp-contract=off.
#include <types.h>

#include <mathutil_lc.h>

typedef f32 (*Mtx34)[4];

#define DATA ((MathutilData*) __LCMemory)
#define A (DATA->mtxA)
#define B (DATA->mtxB)

// sin and tan of a quarter turn, in 0x4000 steps; slope and offset pairs for the arc tangent.
extern f32 lbl_80132820[16392];
extern f32 lbl_80142840[16392];
extern f32 lbl_80152860[8192];

static inline f32 madd(f32 a, f32 c, f32 b)
{
    return __builtin_fmaf(a, c, b);
}

static inline f32 msub(f32 a, f32 c, f32 b)
{
    return __builtin_fmaf(a, c, -b);
}

static inline f32 nmadd(f32 a, f32 c, f32 b)
{
    return -__builtin_fmaf(a, c, b);
}

static inline f32 nmsub(f32 a, f32 c, f32 b)
{
    return -__builtin_fmaf(a, c, -b);
}

#define INFINITE __builtin_inff()
#define NOT_A_NUMBER __builtin_nanf("0x7F0000")  // 7FFF0000: the original's answer for a NaN

// Square roots ----------------------------------------------------------------------------------------------------

// The Gekko's estimate of 1/sqrt(x), as measured on the console by the Dolphin emulator's authors: a line for each of
// 32 parts of [1, 4). The Cell's estimate is much coarser.
static const struct {
    u32 base, slope;
} estimate[32] = {
    { 0x3FFA000, 0x7A4 }, { 0x3C29000, 0x700 }, { 0x38AA000, 0x670 }, { 0x3572000, 0x5F2 }, { 0x3279000, 0x584 },
    { 0x2FB7000, 0x524 }, { 0x2D26000, 0x4CC }, { 0x2AC0000, 0x47E }, { 0x2881000, 0x43A }, { 0x2665000, 0x3FA },
    { 0x2468000, 0x3C2 }, { 0x2287000, 0x38E }, { 0x20C1000, 0x35E }, { 0x1F12000, 0x332 }, { 0x1D79000, 0x30A },
    { 0x1BF4000, 0x2E6 }, { 0x1A7E800, 0x568 }, { 0x17CB800, 0x4F3 }, { 0x1552800, 0x48D }, { 0x130C000, 0x435 },
    { 0x10F2000, 0x3E7 }, { 0x0EFF000, 0x3A2 }, { 0x0D2E000, 0x365 }, { 0x0B7C000, 0x32E }, { 0x09E5000, 0x2FC },
    { 0x0867000, 0x2D0 }, { 0x06FF000, 0x2A8 }, { 0x05AB800, 0x283 }, { 0x046A000, 0x261 }, { 0x0339800, 0x243 },
    { 0x0218800, 0x226 }, { 0x0105800, 0x20B },
};

static inline u32 float_bits(f32 x)
{
    union {
        f32 f;
        u32 u;
    } v = { x };

    return v.u;
}

f64 ps3_frsqrte(f64 x)
{
    union {
        f64 f;
        u64 u;
    } v = { x };
    s32 exponent = v.u >> 52;
    u32 i = (v.u >> 37 & 0x7FFF) | (~exponent & 1) << 15;

    if (exponent - 1u >= 0x7FE) {  // 0, denormal, infinite, NaN or negative
        return 1.0 / __builtin_sqrt(x);
    }
    v.u = (u64) (0x3FF - ((exponent - 0x3FD) >> 1)) << 52;
    v.u |= (u64) (estimate[i >> 11].base - estimate[i >> 11].slope * (i & 0x7FF)) << 26;
    return v.f;
}

// The Gekko's estimate of 1/x, from the same source: a line for each of 32 parts of [1, 2).
f32 ps3_fres(f32 x)
{
    static const struct {
        u32 base, slope;
    } table[32] = {
        { 0x7FF800, 0x3E1 }, { 0x783800, 0x3A7 }, { 0x70EA00, 0x371 }, { 0x6A0800, 0x340 }, { 0x638800, 0x313 },
        { 0x5D6200, 0x2EA }, { 0x579000, 0x2C4 }, { 0x520800, 0x2A0 }, { 0x4CC800, 0x27F }, { 0x47CA00, 0x261 },
        { 0x430800, 0x245 }, { 0x3E8000, 0x22A }, { 0x3A2C00, 0x212 }, { 0x360800, 0x1FB }, { 0x321400, 0x1E5 },
        { 0x2E4A00, 0x1D1 }, { 0x2AA800, 0x1BE }, { 0x272C00, 0x1AC }, { 0x23D600, 0x19B }, { 0x209E00, 0x18B },
        { 0x1D8800, 0x17C }, { 0x1A9000, 0x16E }, { 0x17AE00, 0x15B }, { 0x14F800, 0x15B }, { 0x124400, 0x143 },
        { 0x0FBE00, 0x143 }, { 0x0D3800, 0x12D }, { 0x0ADE00, 0x12D }, { 0x088400, 0x11A }, { 0x065000, 0x11A },
        { 0x041C00, 0x108 }, { 0x020C00, 0x106 },
    };
    union {
        f32 f;
        u32 u;
    } v = { x };
    s32 exponent = v.u >> 23 & 0xFF;
    u32 i = v.u >> 8 & 0x7FFF;

    if (exponent == 0 || exponent >= 253) {  // 0, a denormal, infinite, NaN, or a result that is a denormal
        return 1.0f / x;
    }
    v.u = (v.u & 0x80000000) | (253 - exponent) << 23;
    v.u |= table[i >> 10].base - (table[i >> 10].slope * (i & 0x3FF) + 1) / 2;
    return v.f;
}

// approx_rsqrt: the estimate, then two steps of Newton's method.
static f32 rsqrt(f32 x)
{
    union {
        u64 u;
        f64 f;
    } e, e25;
    f32 half = 0.5f * x, y, t, scale = 1.0f;
    u32 bits = float_bits(x);
    s32 exponent = bits >> 23;
    u32 mantissa = bits & 0x7FFFFF;

    if (exponent - 1u >= 254) {  // 0, denormal, infinite, NaN or negative
        if (mantissa != 0 && exponent == 0) {
            bits = float_bits(x * 16777216.0f);
            exponent = bits >> 23;
            mantissa = bits & 0x7FFFFF;
            scale = 4096.0f;
        } else {
            return __builtin_nanf("");  // The steps make a NaN of each.
        }
    }
    e.u = (u64) (0x3FF - ((exponent - 125) >> 1)) << 52;
    {
        u32 i = mantissa >> 19 | (~exponent & 1) << 4;

        e.u |= (u64) (estimate[i].base - estimate[i].slope * (mantissa >> 8 & 0x7FF)) << 26;
    }
    // The Gekko's single precision multiplier takes 25 bits of its second factor.
    e25.u = (e.u & ~(u64) 0x7FFFFFF) + (e.u & 0x8000000);
    e.f *= scale;
    e25.f *= scale;
    t = nmsub((f32) (e.f * e25.f), half, 1.5f);
    y = (f32) (e.f * t);
    t = nmsub(y * y, half, 1.5f);
    return y * t;
}

// The values that the kernels do not pass to approx_rsqrt: NaN, infinite, denormal, 0 or negative.
static inline int is_special(f32 x)
{
    return !(x >= 1.17549435e-38f && x <= 3.40282347e+38f);
}

f32 lbl_8006D0B4(f32 x)  // sqrt
{
    if (is_special(x)) {
        return x != x ? NOT_A_NUMBER : x == INFINITE ? x : 0.0f;
    }
    return rsqrt(x) * x;
}

f32 lbl_8006D0E8(f32 x)  // 1 / sqrt
{
    if (is_special(x)) {
        return x != x ? NOT_A_NUMBER : x == INFINITE ? 0.0f : INFINITE;
    }
    return rsqrt(x);
}

f32 lbl_8006D118(f32* root, f32 x)  // both; the result is 1 / sqrt
{
    f32 r;

    if (is_special(x)) {
        // The original's answers for +-infinity are each other's.
        *root = x != x ? NOT_A_NUMBER : x == -INFINITE ? INFINITE : 0.0f;
        return x != x ? NOT_A_NUMBER : x == -INFINITE ? 0.0f : INFINITE;
    }
    r = rsqrt(x);
    *root = r * x;
    return r;
}

// Angles: 0x10000 is a full turn ------------------------------------------------------------------------------------

f32 lbl_8006D188(s32 angle)  // sin
{
    u32 i = angle & 0x3FFF;
    f32 s;

    if (angle & 0x4000) {
        i = 0x4000 - i;
    }
    s = lbl_80132820[i];
    return angle & 0x8000 ? -s : s;
}

static inline void sin_cos(s32 angle, f32* s, f32* c)
{
    u32 i = angle & 0x3FFF;

    if (angle & 0x4000) {
        i = 0x4000 - i;
    }
    *s = angle & 0x8000 ? -lbl_80132820[i] : lbl_80132820[i];
    i = 0x4000 - i;
    *c = (angle ^ angle << 1) & 0x8000 ? -lbl_80132820[i] : lbl_80132820[i];
}

void lbl_8006D1BC(s32 angle, f32* s, f32* c)
{
    f32 sine, cosine;

    sin_cos(angle, &sine, &cosine);
    *s = sine;
    *c = cosine;
}

void lbl_8006D1B8(s32 angle, f32* sincos)
{
    lbl_8006D1BC(angle, &sincos[0], &sincos[1]);
}

f32 lbl_8006D21C(s32 angle)  // tan
{
    u32 i = angle & 0x3FFF;

    return angle & 0x4000 ? -lbl_80142840[0x4000 - i] : lbl_80142840[i];
}

// The angle of a ratio from 0 to 1.
static inline s32 arc(f32 ratio)
{
    u32 bits = float_bits(ratio), shift = 0x87 - (bits >> 23), i;
    f32 angle;
    union {
        f64 f;
        s64 i;
    } rounded;

    i = shift < 32 ? ((bits & 0x7FFFFF) | 0x800000) >> shift & 0x7FF8 : 0;
    angle = madd(ratio, lbl_80152860[i / 4], lbl_80152860[i / 4 + 1]);
    __asm__("fctiw %0,%1" : "=d"(rounded.f) : "d"((f64) angle));  // to the nearest
    return (s32) rounded.i;
}

s32 lbl_8006D24C(f32 y, f32 x)  // atan2
{
    f32 ax = __builtin_fabsf(x), ay = __builtin_fabsf(y);
    f32 inf = INFINITE;
    int differ = (y < 0.0f) != (x < 0.0f);
    s32 r;

    if (x != x || y != y || (x == 0.0f && y == 0.0f)) {
        return 0;
    }
    if (ax == ay) {
        r = (y < 0.0f ? 0x8000 : 0) | (differ ? 0x4000 : 0) | 0x2000;
    } else if (ay == inf) {
        r = (differ ? 0x8000 : 0) | 0x4000;
    } else if (ax == inf) {
        r = differ ? 0x8000 : 0;
    } else {
        r = ax < ay ? 0x4000 - arc(ax / ay) : arc(ay / ax);
        if (differ) {
            r = 0x8000 - r;
        }
        if (y < 0.0f) {
            r -= 0x8000;
        }
    }
    return (s16) r;
}

s32 lbl_8006D2AC(f32 x)  // atan
{
    f32 ax = __builtin_fabsf(x);
    s32 r;

    if (x != x || x == 0.0f) {
        return 0;
    }
    if (ax == __builtin_inff()) {
        r = 0x4000;
    } else if (ax == 1.0f) {
        r = 0x2000;
    } else {
        r = ax > 1.0f ? 0x4000 - arc(1.0f / ax) : arc(ax);
    }
    // -infinity gives 0xC000, as the rest does.
    return x < 0.0f ? -r : r;
}

// Vectors -----------------------------------------------------------------------------------------------------------

static inline f32 dot(const f32* a, const f32* b)
{
    return madd(a[2], b[2], madd(a[1], b[1], a[0] * b[0]));
}

f32 lbl_8006D534(void* a, void* b)  // the cosine of the angle between a and b
{
    f32 d = dot(a, b), product = dot(a, a) * dot(b, b);

    if (is_special(product)) {
        return product != product ? NOT_A_NUMBER : product == INFINITE ? product : 0.0f;
    }
    return rsqrt(product) * d;
}

f32 lbl_8006D6FC(void* a, void* b)  // the same, for vectors that are not 0
{
    return rsqrt(dot(a, a) * dot(b, b)) * dot(a, b);
}

void lbl_8006D5F0(const void* vec, void* out, f32 length)
{
    const f32* v = vec;
    f32* o = out;
    f32 x = v[0], y = v[1], z = v[2], square = dot(v, v), scale;

    if (is_special(square)) {
        o[0] = o[1] = o[2] = 0.0f;
        return;
    }
    scale = rsqrt(square) * length;
    o[0] = x * scale;
    o[1] = y * scale;
    o[2] = z * scale;
}

f32 lbl_8006D668(void* vec)  // makes the length 1 and returns the old one
{
    f32* v = vec;
    f32 square = dot(v, v), r;

    if (is_special(square)) {
        v[0] = v[1] = v[2] = 0.0f;
        return 0.0f;
    }
    r = rsqrt(square);
    v[0] *= r;
    v[1] *= r;
    v[2] *= r;
    return r * square;
}

// Setting matrix A --------------------------------------------------------------------------------------------------

static inline void set(Mtx34 m, f32 m00, f32 m01, f32 m02, f32 m03, f32 m10, f32 m11, f32 m12, f32 m13, f32 m20,
                       f32 m21, f32 m22, f32 m23)
{
    m[0][0] = m00, m[0][1] = m01, m[0][2] = m02, m[0][3] = m03;
    m[1][0] = m10, m[1][1] = m11, m[1][2] = m12, m[1][3] = m13;
    m[2][0] = m20, m[2][1] = m21, m[2][2] = m22, m[2][3] = m23;
}

static inline void set33(Mtx34 m, f32 m00, f32 m01, f32 m02, f32 m10, f32 m11, f32 m12, f32 m20, f32 m21, f32 m22)
{
    m[0][0] = m00, m[0][1] = m01, m[0][2] = m02;
    m[1][0] = m10, m[1][1] = m11, m[1][2] = m12;
    m[2][0] = m20, m[2][1] = m21, m[2][2] = m22;
}

void lbl_8006D784(void* mtx)
{
    set(mtx, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0);
}

void lbl_8006D758(void)
{
    lbl_8006D784(A);
}

void lbl_8006D7B0(void)  // the identity, but keeps the translation
{
    set33(A, 1, 0, 0, 0, 1, 0, 0, 0, 1);
}

void lbl_8006D7F4(f32 x, f32 y, f32 z)
{
    set(A, 1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z);
}

void lbl_8006D7DC(void* vec)
{
    f32* v = vec;

    lbl_8006D7F4(v[0], v[1], v[2]);
}

void lbl_8006D860(f32 x, f32 y, f32 z)
{
    set(A, x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0);
}

void fn_8006D830(void* vec)
{
    f32* v = vec;

    lbl_8006D860(v[0], v[1], v[2]);
}

void lbl_8006D848(f32 scale)
{
    lbl_8006D860(scale, scale, scale);
}

void lbl_8006D89C(f32 s, f32 c)
{
    set(A, 1, 0, 0, 0, 0, c, -s, 0, 0, s, c, 0);
}

void lbl_8006D890(s32 angle)
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    lbl_8006D89C(s, c);
}

void lbl_8006D8E4(f32 s, f32 c)
{
    set(A, c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0);
}

void lbl_8006D8D8(s32 angle)
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    lbl_8006D8E4(s, c);
}

void lbl_8006D91C(s32 angle)
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    set(A, c, -s, 0, 0, s, c, 0, 0, 0, 0, 1, 0);
}

void lbl_8006D95C(s32 angle)  // as lbl_8006D8D8, but keeps the translation
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    set33(A, c, 0, s, 0, 1, 0, -s, 0, c);
}

void lbl_8006D998(s32 angle)  // as lbl_8006D91C, but keeps the translation
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    set33(A, c, -s, 0, s, c, 0, 0, 0, 1);
}

void mathutil_mtxA_from_quat(void* quat)
{
    f32* q = quat;
    f32 x = q[0], y = q[1], z = q[2], w = q[3];
    f32 xx_zz = madd(z, z, x * x), yy_xx = madd(x, x, y * y), zz_yy = madd(y, y, z * z);
    f32 x2 = x + x, y2 = y + y, z2 = z + z;
    f32 wx = w * x2, wy = w * y2, wz = w * z2;

    set(A, nmsub(zz_yy, 2.0f, 1.0f), msub(x, y2, wz), madd(x, z2, wy), 0,  //
        madd(x, y2, wz), nmsub(xx_zz, 2.0f, 1.0f), msub(y, z2, wx), 0,     //
        msub(x, z2, wy), madd(y, z2, wx), nmsub(yy_xx, 2.0f, 1.0f), 0);
}

// Copies ------------------------------------------------------------------------------------------------------------

static inline void copy(Mtx34 to, Mtx34 from)
{
    set(to, from[0][0], from[0][1], from[0][2], from[0][3], from[1][0], from[1][1], from[1][2], from[1][3], from[2][0],
        from[2][1], from[2][2], from[2][3]);
}

static inline void copy33(Mtx34 to, Mtx34 from)
{
    set33(to, from[0][0], from[0][1], from[0][2], from[1][0], from[1][1], from[1][2], from[2][0], from[2][1],
          from[2][2]);
}

#define STACK_TOP ((Mtx34) (uintptr_t) DATA->unk_94)

void lbl_8006DAEC(void)  // push A
{
    DATA->unk_94 -= 0x30;
    copy(STACK_TOP, A);
}

void lbl_8006DB30(void)  // pop A
{
    copy(A, STACK_TOP);
    DATA->unk_94 += 0x30;
}

void lbl_8006DBE4(void)  // A from the top of the stack
{
    copy(A, STACK_TOP);
}

void lbl_8006DC20(void)  // drop the top of the stack
{
    DATA->unk_94 += 0x30;
}

void lbl_8006DB74(void* mtx)
{
    copy(mtx, A);
}

void lbl_8006DBAC(void* mtx)
{
    copy(A, mtx);
}

void* lbl_8006DC34(void* mtx)
{
    copy33(mtx, A);
    return mtx;
}

void lbl_8006DC6C(void* mtx)
{
    copy33(A, mtx);
}

void lbl_8006DCA4(void)
{
    copy(A, B);
}

void lbl_8006DCDC(void)
{
    copy(B, A);
}

void lbl_8006DD14(void* from, void* to)
{
    copy(to, from);
}

void* lbl_8006DD48(void* from, void* to)
{
    copy33(to, from);
    return from;
}

// Changing matrix A -------------------------------------------------------------------------------------------------

void lbl_8006DA50(void)  // makes each column's length 1
{
    int j;

    for (j = 0; j < 3; j++) {
        f32 r = rsqrt(madd(A[2][j], A[2][j], madd(A[1][j], A[1][j], A[0][j] * A[0][j])));

        A[0][j] *= r;
        A[1][j] *= r;
        A[2][j] *= r;
    }
}

void lbl_8006DD7C(void)  // the inverse
{
    f32 a = A[0][0], b = A[0][1], c = A[0][2], tx = A[0][3];
    f32 d = A[1][0], e = A[1][1], f = A[1][2], ty = A[1][3];
    f32 g = A[2][0], h = A[2][1], i = A[2][2], tz = A[2][3];
    f32 m00 = msub(e, i, h * f), m01 = msub(h, c, b * i), m02 = msub(b, f, e * c);
    f32 m10 = msub(f, g, i * d), m11 = msub(i, a, c * g), m12 = msub(c, d, f * a);
    f32 m20 = msub(d, h, g * e), m21 = msub(g, b, a * h), m22 = msub(a, e, d * b);
    f32 r = 1.0f / madd(g, m02, madd(d, m01, a * m00));
    f32 x = nmadd(tz, m02, madd(ty, m01, tx * m00));
    f32 y = nmadd(tz, m12, madd(ty, m11, tx * m10));
    f32 z = nmadd(tz, m22, madd(ty, m21, tx * m20));

    set(A, m00 * r, m01 * r, m02 * r, x * r, m10 * r, m11 * r, m12 * r, y * r, m20 * r, m21 * r, m22 * r, z * r);
}

void lbl_8006DF44(void)  // the inverse of a rotation and translation
{
    f32 tx = A[0][3], ty = A[1][3], tz = A[2][3];
    f32 x = nmadd(tz, A[2][0], madd(ty, A[1][0], tx * A[0][0]));
    f32 y = nmadd(tz, A[2][1], madd(ty, A[1][1], tx * A[0][1]));
    f32 z = nmadd(tz, A[2][2], madd(ty, A[1][2], tx * A[0][2]));

    set(A, A[0][0], A[1][0], A[2][0], x, A[0][1], A[1][1], A[2][1], y, A[0][2], A[1][2], A[2][2], z);
}

// out = a * b; out may be either.
void lbl_8006DFFC(void* left, void* right, void* out)
{
    // All of it in registers: a result that goes through memory stalls the PPE at each load.
    Mtx34 a = left, b = right;
    const f32 b00 = b[0][0], b01 = b[0][1], b02 = b[0][2], b03 = b[0][3];
    const f32 b10 = b[1][0], b11 = b[1][1], b12 = b[1][2], b13 = b[1][3];
    const f32 b20 = b[2][0], b21 = b[2][1], b22 = b[2][2], b23 = b[2][3];
// The original adds 0 * z to the third: it decides the sign of a 0.
#define ROW(i)                                                                        \
    const f32 x##i = a[i][0], y##i = a[i][1], z##i = a[i][2];                         \
    const f32 m##i##0 = madd(b20, z##i, madd(b10, y##i, b00 * x##i));                 \
    const f32 m##i##1 = madd(b21, z##i, madd(b11, y##i, b01 * x##i));                 \
    const f32 m##i##2 = madd(0.0f, z##i, madd(b22, z##i, madd(b12, y##i, b02 * x##i))); \
    const f32 m##i##3 = madd(1.0f, a[i][3], madd(b23, z##i, madd(b13, y##i, b03 * x##i)))

    ROW(0);
    ROW(1);
    ROW(2);
#undef ROW
    set(out, m00, m01, m02, m03, m10, m11, m12, m13, m20, m21, m22, m23);
}

void lbl_8006DFC4(void* mtx)  // A = A * mtx
{
    lbl_8006DFFC(A, mtx, A);
}

void lbl_8006DFD8(void* mtx)  // A = mtx * A
{
    lbl_8006DFFC(mtx, A, A);
}

void lbl_8006DFE8(void* mtx)  // A = B * mtx
{
    lbl_8006DFFC(B, mtx, A);
}

// A row times (x, y, z, w), summed as the paired singles do it.
static inline f32 row(const f32* m, f32 x, f32 y, f32 z, f32 w)
{
    return madd(m[2], z, m[0] * x) + madd(m[3], w, m[1] * y);
}

void lbl_8006D9E8(f32 x, f32 y, f32 z)  // A = B * translation
{
    int i;

    for (i = 0; i < 3; i++) {
        f32 t = row(B[i], x, y, z, 1.0f);

        A[i][0] = B[i][0];
        A[i][1] = B[i][1];
        A[i][2] = B[i][2];
        A[i][3] = t;
    }
}

void lbl_8006D9D8(void* vec)
{
    f32* v = vec;

    lbl_8006D9E8(v[0], v[1], v[2]);
}

void lbl_8006E0B4(f32 x, f32 y, f32 z)  // A = A * translation
{
    A[0][3] = row(A[0], x, y, z, 1.0f);
    A[1][3] = row(A[1], x, y, z, 1.0f);
    A[2][3] = row(A[2], x, y, z, 1.0f);
}

void lbl_8006E0A4(void* vec)
{
    f32* v = vec;

    lbl_8006E0B4(v[0], v[1], v[2]);
}

void lbl_8006E0D8(f32 x, f32 y, f32 z)
{
    lbl_8006E0B4(-x, -y, -z);
}

void lbl_8006E0C8(void* vec)
{
    f32* v = vec;

    lbl_8006E0B4(-v[0], -v[1], -v[2]);
}

void lbl_8006E15C(f32 x, f32 y, f32 z)  // A = A * scale
{
    int i;

    for (i = 0; i < 3; i++) {
        A[i][0] *= x;
        A[i][1] *= y;
        A[i][2] *= z;
    }
}

void lbl_8006E13C(void* vec)
{
    f32* v = vec;

    lbl_8006E15C(v[0], v[1], v[2]);
}

void lbl_8006E14C(f32 scale)
{
    lbl_8006E15C(scale, scale, scale);
}

// Turns columns j and k of A: j = j * c + k * s, k = k * c - j * s.
static inline void rotate(int j, int k, f32 s, f32 c)
{
    int i;

    for (i = 0; i < 3; i++) {
        f32 u = A[i][j], v = A[i][k];

        A[i][j] = u * c + v * s;
        A[i][k] = u * -s + v * c;
    }
}

void mathutil_mtxA_rotate_x_s_c(f32 s, f32 c)
{
    rotate(1, 2, s, c);
}

void mathutil_mtxA_rotate_x(s32 angle)
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    rotate(1, 2, s, c);
}

void mathutil_mtxA_rotate_y(s32 angle)
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    rotate(2, 0, s, c);
}

void mathutil_mtxA_rotate_z_s_c(f32 s, f32 c)
{
    rotate(0, 1, s, c);
}

void mathutil_mtxA_rotate_z(s32 angle)
{
    f32 s, c;

    sin_cos(angle, &s, &c);
    rotate(0, 1, s, c);
}

// Points and directions through matrix A ----------------------------------------------------------------------------

static inline void transform(f32* out, f32 x, f32 y, f32 z, f32 w)
{
    f32 rx = row(A[0], x, y, z, w), ry = row(A[1], x, y, z, w), rz = row(A[2], x, y, z, w);

    out[0] = rx;
    out[1] = ry;
    out[2] = rz;
}

void lbl_8006E1D8(void* out, f32 x, f32 y, f32 z)
{
    transform(out, x, y, z, 1.0f);
}

void lbl_8006E1F0(void* out, f32 x, f32 y, f32 z)
{
    transform(out, x, y, z, 0.0f);
}

void lbl_8006E1B0(void* point, void* out)
{
    f32* p = point;

    transform(out, p[0], p[1], p[2], 1.0f);
}

void lbl_8006E1C0(void* direction, void* out)
{
    f32* d = direction;

    transform(out, d[0], d[1], d[2], 0.0f);
}

void lbl_8006E2C0(void* out, f32 x, f32 y, f32 z)  // a direction through the inverse of a rotation
{
    f32* o = out;
    f32 rx = madd(A[2][0], z, madd(A[1][0], y, A[0][0] * x));
    f32 ry = madd(A[2][1], z, madd(A[1][1], y, A[0][1] * x));
    f32 rz = madd(A[2][2], z, madd(A[1][2], y, A[0][2] * x));

    o[0] = rx;
    o[1] = ry;
    o[2] = rz;
}

void fn_8006E2B0(void* direction, void* out)
{
    f32* d = direction;

    lbl_8006E2C0(out, d[0], d[1], d[2]);
}

void fn_8006E250(void* point, void* out)  // a point through the inverse of a rotation and translation
{
    f32* p = point;

    lbl_8006E2C0(out, p[0] - A[0][3], p[1] - A[1][3], p[2] - A[2][3]);
}

void fn_8006E294(void* out)  // the origin through that inverse
{
    f32* o = out;

    lbl_8006E2C0(o, A[0][3], A[1][3], A[2][3]);
    o[0] = -o[0];
    o[1] = -o[1];
    o[2] = -o[2];
}

// The products are exact doubles, which only the instruction itself can fuse with one rounding to a float.
static inline f32 msubs(f64 a, f64 c, f64 b)
{
    f64 r;

    __asm__("fmsubs %0,%1,%2,%3" : "=d"(r) : "d"(a), "d"(c), "d"(b));
    return (f32) r;
}

void mathutil_quat_mult(f32* out, f32* p, f32* q)
{
    f32 px = p[0], py = p[1], pz = p[2], pw = p[3], qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    f32 x = msubs(py, qz, (f64) pz * qy);
    f32 y = msubs(pz, qx, (f64) px * qz);
    f32 z = msubs(px, qy, (f64) py * qx);
    f32 w = msubs(py, qy, -((f64) pz * qz));

    out[0] = madd(pw, qx, madd(px, qw, x));
    out[1] = madd(pw, qy, madd(py, qw, y));
    out[2] = madd(pw, qz, madd(pz, qw, z));
    out[3] = msub(pw, qw, madd(px, qx, w));
}

// Strings (mathutil_vec.c) ------------------------------------------------------------------------------------------

s32 fn_8006FC1C(const void* a, const void* b)  // whether two strings are equal
{
    const u8 *p = a, *q = b;

    // The original does not look for the end at the first character, so it reads on after two empty strings.
    if (*p != *q) {
        return 0;
    }
    do {
        if (*++p != *++q) {
            return 0;
        }
    } while (*p != 0);
    return 1;
}

s32 fn_8006FC5C(const void* a, const void* b, s32 count)  // the same for the first characters; never for 0 of them
{
    const u8 *p = a, *q = b;

    if (count == 0 || *p != *q) {
        return 0;
    }
    while (--count != 0) {
        if (*++p != *++q) {
            return 0;
        }
        if (*p == 0) {
            break;
        }
    }
    return 1;
}

void mathutil_init(void) {}  // sets the Gekko's quantisation registers
