// The compiler helpers that some game files call by name (src/dol/runtime/runtime.c): the C versions against the
// original's instructions, run here on the emulated CPU.
#include <dolphin/types.h>
#include <stdio.h>
#include <string.h>

u32 __cvt_fp2unsigned(f64 x);
s64 __div2i(s64 value, u32 divisor_hi, u32 divisor_lo);
u64 __shl2i(u32 hi, u32 lo, s32 shift);

static int failures;

// The instructions of __cvt_fp2unsigned; the constants are those of lbl_80094E30.
static u32 original_f2u(f64 x)
{
    static const f64 k[3] = { 0.0, 4294967296.0, 2147483648.0 };
    f64 slot = 0, t;
    u32 r = 0;

    __asm__ volatile("fcmpu 0,%[x],%[zero]\n\t"
                     "fcmpu 6,%[x],%[two32]\n\t"
                     "blt 0,1f\n\t"
                     "addi %[r],%[r],-1\n\t"
                     "bge 6,1f\n\t"
                     "fcmpu 7,%[x],%[two31]\n\t"
                     "fmr %[t],%[x]\n\t"
                     "blt 7,2f\n\t"
                     "fsub %[t],%[x],%[two31]\n"
                     "2:\n\t"
                     "fctiwz %[t],%[t]\n\t"
                     "stfd %[t],0(%[slot])\n\t"
                     "lwz %[r],4(%[slot])\n\t"
                     "blt 7,1f\n\t"
                     "addis %[r],%[r],-0x8000\n"
                     "1:"
                     : [r] "+&b" (r), [t] "=&d" (t)
                     : [x] "d" (x), [zero] "d" (k[0]), [two32] "d" (k[1]), [two31] "d" (k[2]), [slot] "b" (&slot)
                     : "cr0", "cr6", "cr7", "memory");
    return r;
}

// The instructions of __shl2i.
static u64 original_shl(u32 hi, u32 lo, u32 shift)
{
    u32 a, b, t;

    __asm__ volatile("subfic %[a],%[n],0x20\n\t"
                     "subic %[b],%[n],0x20\n\t"
                     "slw %[hi],%[hi],%[n]\n\t"
                     "srw %[t],%[lo],%[a]\n\t"
                     "or %[hi],%[hi],%[t]\n\t"
                     "slw %[t],%[lo],%[b]\n\t"
                     "or %[hi],%[hi],%[t]\n\t"
                     "slw %[lo],%[lo],%[n]"
                     : [hi] "+&r" (hi), [lo] "+&r" (lo), [a] "=&r" (a), [b] "=&r" (b), [t] "=&r" (t)
                     : [n] "r" (shift) : "xer");
    return (u64) hi << 32 | lo;
}

static void check(const char* what, u64 in, u64 got, u64 want)
{
    if (got != want && failures++ < 10) {
        printf("%s(%016llx): %llx, original %llx\n", what, (unsigned long long) in, (unsigned long long) got,
               (unsigned long long) want);
    }
}

int main(void)
{
    static const f64 edge[] = { 0.0, -0.0, 0.5, -0.5, -1.0, 1.0, 0.99999999, 2147483647.0, 2147483647.5, 2147483648.0,
                                4294967295.0, 4294967295.5, 4294967296.0, 1e30, -1e30, __builtin_inf(),
                                -__builtin_inf(), __builtin_nan(""), 4.9e-324 };
    u64 seed = 1;
    int i, n = 0;

    for (i = 0; i < (int) (sizeof(edge) / sizeof(edge[0])); i++, n++) {
        u64 bits;

        memcpy(&bits, &edge[i], 8);
        check("__cvt_fp2unsigned", bits, __cvt_fp2unsigned(edge[i]), original_f2u(edge[i]));
    }
    for (i = 0; i < 1000000; i++, n++) {
        f64 x;
        u64 bits;

        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        // Exponents from 2^-15 to 2^48, both signs.
        bits = (seed & 0x800FFFFFFFFFFFFFull) | (1008 + (seed >> 52 & 63)) << 52;
        memcpy(&x, &bits, 8);
        check("__cvt_fp2unsigned", bits, __cvt_fp2unsigned(x), original_f2u(x));
    }
    for (i = 0; i < 128 * 100; i++, n++) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        check("__shl2i", seed, __shl2i(seed >> 32, (u32) seed, i & 127), original_shl(seed >> 32, (u32) seed, i & 127));
    }
    check("__div2i", 0, __div2i(40500000ll * 86400 * 366 + 7, 0, 40500000), 86400 * 366);
    check("__div2i", 1, __div2i(-7, 0, 2), -3);
    check("__div2i", 2, __div2i(7, 0xFFFFFFFF, 0xFFFFFFFE), -3);
    n += 3;
    printf("%d cases\n%s (%d failures)\n", n, failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
