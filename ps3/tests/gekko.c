#include "gekko.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define RETURN 0xFFFFFFF0u  // the link register of the outermost call

static u32 code_start, code_end;  // of the loaded module

static const char* map(u32 address, size_t size)
{
    void* p = mmap((void*) (uintptr_t) address, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);

    return p == (void*) (uintptr_t) address ? NULL : "cannot map the GameCube's memory";
}

int gekko_load(const char* disc)
{
    const char* error = map(0x80000000u, 24 << 20);
    u32 dol, h[64];
    FILE* f = fopen(disc, "rb");
    int i;

    if (error == NULL) {
        error = map(GEKKO_LC, 0x4000);
    }
    if (error == NULL && (f == NULL || fseek(f, 0x420, SEEK_SET) != 0 || fread(&dol, 4, 1, f) != 1 ||
                          fseek(f, dol, SEEK_SET) != 0 || fread(h, sizeof(h), 1, f) != 1)) {
        error = "cannot read the disc image";
    }
    // 18 sections: file offsets, then addresses, then sizes.
    for (i = 0; error == NULL && i < 18; i++) {
        u32 offset = h[i], address = h[18 + i], size = h[36 + i];

        if (size != 0 && (address < 0x80000000u || address + size > GEKKO_FREE || fseek(f, dol + offset, SEEK_SET) != 0 ||
                          fread((void*) (uintptr_t) address, size, 1, f) != 1)) {
            error = "cannot load main.dol";
        }
    }
    if (f != NULL) {
        fclose(f);
    }
    if (error != NULL) {
        printf("%s\n", error);
        return -1;
    }
    return 0;
}

// Reads a file of the disc, the first with that name in any folder, to an address. Returns its size, or 0.
static u32 read_file(FILE* f, const char* name, u32 address)
{
    static u8 fst[1 << 20];
    u32 place[2], i, count;
    const u32* entry = (const u32*) fst;

    if (fseek(f, 0x424, SEEK_SET) != 0 || fread(place, sizeof(place), 1, f) != 1 || place[1] > sizeof(fst) ||
        fseek(f, place[0], SEEK_SET) != 0 || fread(fst, place[1], 1, f) != 1) {
        return 0;
    }
    count = entry[2];
    for (i = 1; i < count; i++) {
        const u32* e = entry + i * 3;

        if (e[0] >> 24 == 0 && strcmp((const char*) fst + count * 12 + (e[0] & 0xFFFFFF), name) == 0) {
            if (address + e[2] > 0x81800000u || fseek(f, e[1], SEEK_SET) != 0 ||
                fread((void*) (uintptr_t) address, e[2], 1, f) != 1) {
                return 0;
            }
            return e[2];
        }
    }
    return 0;
}

u32 gekko_load_file(const char* disc, const char* name, u32 address)
{
    FILE* f = fopen(disc, "rb");
    u32 size = f != NULL ? read_file(f, name, address) : 0;

    if (f != NULL) {
        fclose(f);
    }
    if (size == 0) {
        printf("cannot load %s\n", name);
    }
    return size;
}

int gekko_load_rel(const char* disc, const char* name, u32 base, u32 sections[32])
{
    FILE* f = fopen(disc, "rb");
    const u32* h = (const u32*) (uintptr_t) base;  // the header: see OSModuleInfo in the SDK
    const u32* info;
    u32 size = f != NULL ? read_file(f, name, base) : 0, bss = (base + size + 31) & ~31u, i, count, imports;

    if (f != NULL) {
        fclose(f);
    }
    if (size == 0 || h[3] > 32) {
        printf("cannot load %s\n", name);
        return -1;
    }
    memset(sections, 0, 32 * 4);
    code_start = base;
    code_end = base + size;
    info = (const u32*) (uintptr_t) (base + h[4]);
    count = h[3];
    for (i = 0; i < count; i++) {
        if (info[i * 2 + 1] != 0) {
            sections[i] = info[i * 2] != 0 ? base + (info[i * 2] & ~1u) : bss;  // bit 0: it has code
        }
    }
    if (bss + h[8] > 0x81800000u) {
        printf("%s does not fit\n", name);
        return -1;
    }
    memset((void*) (uintptr_t) bss, 0, h[8]);
    imports = h[11] / 8;
    for (i = 0; i < imports; i++) {
        const u32* import = (const u32*) (uintptr_t) (base + h[10] + i * 8);
        const u8* r = (const u8*) (uintptr_t) (base + import[1]);
        u32 at = 0, self = import[0] == h[0];

        if (import[0] != 0 && !self) {
            continue;
        }
        for (;; r += 8) {
            u32 type = r[2], value = *(const u32*) (r + 4) + (self ? sections[r[3]] : 0), old;

            if (type == 203) {  // the end
                break;
            }
            if (type == 202) {  // another section
                at = sections[r[3]];
                continue;
            }
            at += *(const u16*) r;
            old = *(u32*) (uintptr_t) (at & ~3u);
            switch (type) {
            case 0:    // nothing
            case 201:  // only a step
                break;
            case 1:
                *(u32*) (uintptr_t) at = value;
                break;
            case 4:
            case 3:
                *(u16*) (uintptr_t) at = value;
                break;
            case 5:
                *(u16*) (uintptr_t) at = value >> 16;
                break;
            case 6:
                *(u16*) (uintptr_t) at = (value + 0x8000) >> 16;
                break;
            case 10:
                *(u32*) (uintptr_t) at = (old & ~0x03FFFFFCu) | ((value - at) & 0x03FFFFFC);
                break;
            case 11:
                *(u32*) (uintptr_t) at = (old & ~0xFFFCu) | ((value - at) & 0xFFFC);
                break;
            default:
                printf("%s: relocation type %u\n", name, type);
                return -1;
            }
        }
    }
    return 0;
}

void gekko_set_float(Gekko* g, int reg, f32 x)
{
    g->fpr[reg][0].f = g->fpr[reg][1].f = x;
}

static void stop(u32 pc, u32 op, const char* why)
{
    printf("FAIL gekko: %s at %08X: %08X\n", why, pc, op);
    fflush(stdout);
    _Exit(4);
}

// Floating point ----------------------------------------------------------------------------------------------------

// The multiplier takes 25 bits of its second factor in single precision.
static f64 factor(f64 x)
{
    FprLane v = { x };

    v.u = (v.u & ~(u64) 0x7FFFFFF) + (v.u & 0x8000000);
    return v.f;
}

// The game turns on the non-IEEE mode, in which a denormal result is 0.
static f64 flush(f64 x)
{
    FprLane v = { x };

    if (x != 0 && __builtin_fabs(x) < 0x1p-126) {
        v.u &= 1ull << 63;
    }
    return v.f;
}

static f64 single(f64 x)
{
    f64 r;

    __asm__("frsp %0,%1" : "=d"(r) : "d"(x));
    return flush(r);
}

#define ARITH2(name, insn)                                         \
    static f64 name(f64 a, f64 b)                                  \
    {                                                              \
        f64 r;                                                     \
        __asm__(insn " %0,%1,%2" : "=d"(r) : "d"(a), "d"(b));      \
        return flush(r);                                           \
    }
#define ARITH3(name, insn)                                                       \
    static f64 name(f64 a, f64 c, f64 b)                                         \
    {                                                                            \
        f64 r;                                                                   \
        __asm__(insn " %0,%1,%2,%3" : "=d"(r) : "d"(a), "d"(factor(c)), "d"(b)); \
        return flush(r);                                                         \
    }
ARITH2(adds, "fadds")
ARITH2(subs, "fsubs")
ARITH2(divs, "fdivs")
ARITH2(muls_, "fmuls")
ARITH3(madds, "fmadds")
ARITH3(msubs, "fmsubs")
ARITH3(nmadds, "fnmadds")
ARITH3(nmsubs, "fnmsubs")

static f64 muls(f64 a, f64 c)
{
    return muls_(a, factor(c));
}

static f64 rsqrte(f64 x)
{
    static const struct {
        u32 base, slope;
    } table[32] = {
        { 0x3FFA000, 0x7A4 }, { 0x3C29000, 0x700 }, { 0x38AA000, 0x670 }, { 0x3572000, 0x5F2 },
        { 0x3279000, 0x584 }, { 0x2FB7000, 0x524 }, { 0x2D26000, 0x4CC }, { 0x2AC0000, 0x47E },
        { 0x2881000, 0x43A }, { 0x2665000, 0x3FA }, { 0x2468000, 0x3C2 }, { 0x2287000, 0x38E },
        { 0x20C1000, 0x35E }, { 0x1F12000, 0x332 }, { 0x1D79000, 0x30A }, { 0x1BF4000, 0x2E6 },
        { 0x1A7E800, 0x568 }, { 0x17CB800, 0x4F3 }, { 0x1552800, 0x48D }, { 0x130C000, 0x435 },
        { 0x10F2000, 0x3E7 }, { 0x0EFF000, 0x3A2 }, { 0x0D2E000, 0x365 }, { 0x0B7C000, 0x32E },
        { 0x09E5000, 0x2FC }, { 0x0867000, 0x2D0 }, { 0x06FF000, 0x2A8 }, { 0x05AB800, 0x283 },
        { 0x046A000, 0x261 }, { 0x0339800, 0x243 }, { 0x0218800, 0x226 }, { 0x0105800, 0x20B },
    };
    FprLane v = { x };
    u64 mantissa = v.u & 0xFFFFFFFFFFFFFull, exponent = v.u & 0x7FF0000000000000ull;
    u32 i, part;

    if (x == 0) {
        return __builtin_copysign(__builtin_inf(), x);
    }
    if (x != x) {
        return x;
    }
    if (x < 0) {
        return __builtin_nan("");
    }
    if (exponent == 0x7FF0000000000000ull) {
        return 0;
    }
    if (exponent == 0) {
        do {
            exponent -= 1ull << 52;
            mantissa <<= 1;
        } while (!(mantissa & 1ull << 52));
        mantissa &= 0xFFFFFFFFFFFFFull;
        exponent += 1ull << 52;
    }
    i = mantissa >> 37;
    part = i / 2048 + (exponent & 1ull << 52 ? 0 : 16);
    v.u = ((0x3FFull << 52) - (u64) ((s64) (exponent - (0x3FEull << 52)) / 2)) & 0x7FFull << 52;
    v.u |= (u64) (table[part].base - table[part].slope * (i % 2048)) << 26;
    return v.f;
}

static f64 reciprocal(f64 x)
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
    FprLane v = { x };
    u32 i = v.u >> 37 & 0x7FFF;
    s32 exponent = v.u >> 52 & 0x7FF;

    if (exponent < 1023 - 126 || exponent >= 1023 + 126) {
        return flush((f64) (f32) (1.0 / x));
    }
    v.u = (v.u & 1ull << 63) | (u64) (0x7FD - exponent) << 52;
    v.u |= (u64) (table[i >> 10].base - (table[i >> 10].slope * (i & 0x3FF) + 1) / 2) << 29;
    return v.f;
}

static void classify(Gekko* g, f64 x)
{
    FprLane v = { x };
    int negative = v.u >> 63;

    if (x != x) {
        g->fprf = 0x11;
    } else if (__builtin_isinf(x)) {
        g->fprf = negative ? 0x9 : 0x5;
    } else if (x == 0) {
        g->fprf = negative ? 0x12 : 0x2;
    } else {
        g->fprf = negative ? 0x8 : 0x4;
    }
}

static u64 to_int(f64 x, int truncate)
{
    FprLane v;

    if (truncate) {
        __asm__("fctiwz %0,%1" : "=d"(v.f) : "d"(x));
    } else {
        __asm__("fctiw %0,%1" : "=d"(v.f) : "d"(x));
    }
    return 0xFFF8000000000000ull | (u32) v.u;
}

// Memory ------------------------------------------------------------------------------------------------------------

#define MEM(type, a) (*(type*) (uintptr_t) (u32) (a))

static f64 read_single(u32 a)
{
    return MEM(f32, a);
}

static void write_single(u32 a, f64 x)
{
    MEM(f32, a) = (f32) x;
}

static f64 dequantize(u32 a, u32 gqr, int k)
{
    int type = gqr >> 16 & 7, scale = (s32) (gqr << 2) >> 26;
    f64 x;

    switch (type) {
        case 0: return read_single(a + 4 * k);
        case 4: x = MEM(u8, a + k); break;
        case 5: x = MEM(u16, a + 2 * k); break;
        case 6: x = (s8) MEM(u8, a + k); break;
        case 7: x = MEM(s16, a + 2 * k); break;
        default: stop(a, gqr, "bad quantisation"); return 0;
    }
    return __builtin_ldexp(x, -scale);
}

static void quantize(u32 a, u32 gqr, int k, f64 value)
{
    static const s32 low[4] = { 0, 0, -128, -32768 }, high[4] = { 255, 65535, 127, 32767 };
    int type = gqr & 7, scale = (s32) (gqr << 18) >> 26;
    s32 i;

    if (type == 0) {
        write_single(a + 4 * k, value);
        return;
    }
    if (type < 4) {
        stop(a, gqr, "bad quantisation");
    }
    type -= 4;
    value = __builtin_ldexp(value, scale);
    i = value != value ? high[type] : value <= low[type] ? low[type] : value >= high[type] ? high[type] : (s32) value;
    if (type & 1) {
        MEM(u16, a + 2 * k) = i;
    } else {
        MEM(u8, a + k) = i;
    }
}

static void lc_dma(Gekko* g, u32 low)
{
    u32 blocks = (g->dmau & 31) << 2 | (low >> 2 & 3);
    void* mem = (void*) (uintptr_t) ((g->dmau & 0x1FFFFFE0) | 0x80000000u);
    void* lc = (void*) (uintptr_t) (low & ~31u);

    if (low & 2) {
        memcpy(low & 0x10 ? lc : mem, low & 0x10 ? mem : lc, (blocks ? blocks : 128) * 32);
    }
}

// Instructions ------------------------------------------------------------------------------------------------------

static void set_cr(Gekko* g, int field, u32 value)
{
    int shift = 28 - 4 * field;

    g->cr = (g->cr & ~(15u << shift)) | value << shift;
}

static u32 compare(s64 a, s64 b)
{
    return a < b ? 8 : a > b ? 4 : 2;
}

static u32 mask(int mb, int me)
{
    u32 m = (~0u >> mb) ^ (me == 31 ? 0 : ~0u >> (me + 1));

    return mb <= me ? m : ~((~0u >> (me + 1)) ^ (~0u >> mb));
}

static u32 rotate(u32 x, int n)
{
    return n == 0 ? x : x << n | x >> (32 - n);
}

static u32* special(Gekko* g, u32 op, u32 pc)
{
    static u32 zero;
    int n = (op >> 16 & 31) | (op >> 6 & 0x3E0);

    switch (n) {
        case 1: return &g->xer;
        case 8: return &g->lr;
        case 9: return &g->ctr;
        case 912 ... 919: return &g->gqr[n - 912];
        case 920: zero = 0; return &zero;  // HID2: no DMA is waiting
        case 922: return &g->dmau;
        case 952 ... 954: case 956 ... 958: zero = 0; return &zero;  // the performance monitor
    }
    stop(pc, op, "unknown register");
    return NULL;
}

#define CARRY(x) (g->xer = (g->xer & ~0x20000000u) | ((x) ? 0x20000000u : 0))

static void integer(Gekko* g, u32 op, u32 pc)
{
    u32 *r = g->r, *rd = &r[op >> 21 & 31], *ra = &r[op >> 16 & 31];
    u32 a = *ra, b = r[op >> 11 & 31], s = *rd, ea = (op >> 16 & 31 ? a : 0) + b;
    int crf = op >> 23 & 7, i;
    u64 wide;
    u32* out = rd;

    switch (op >> 1 & 0x3FF) {
        case 0: set_cr(g, crf, compare((s32) a, (s32) b)); return;
        case 32: set_cr(g, crf, compare(a, b)); return;
        case 266: *rd = a + b; break;
        case 10: wide = (u64) a + b; CARRY(wide >> 32); *rd = wide; break;
        case 138: wide = (u64) a + b + (g->xer >> 29 & 1); CARRY(wide >> 32); *rd = wide; break;
        case 202: wide = (u64) a + (g->xer >> 29 & 1); CARRY(wide >> 32); *rd = wide; break;
        case 40: *rd = b - a; break;
        case 8: CARRY(b >= a); *rd = b - a; break;
        case 104: *rd = -a; break;
        case 235: *rd = a * b; break;
        case 75: *rd = (s64) (s32) a * (s32) b >> 32; break;
        case 11: *rd = (u64) a * b >> 32; break;
        case 491: *rd = b == 0 ? 0 : (s32) a / (s32) b; break;
        case 459: *rd = b == 0 ? 0 : a / b; break;
        case 28: *(out = ra) = s & b; break;
        case 60: *(out = ra) = s & ~b; break;
        case 444: *(out = ra) = s | b; break;
        case 124: *(out = ra) = ~(s | b); break;
        case 316: *(out = ra) = s ^ b; break;
        case 24: *(out = ra) = b & 32 ? 0 : s << (b & 31); break;
        case 536: *(out = ra) = b & 32 ? 0 : s >> (b & 31); break;
        case 792: b &= 63;
            CARRY((s32) s < 0 && (b > 31 || (s & ((1u << b) - 1))));
            *(out = ra) = (s32) s >> (b > 31 ? 31 : b);
            break;
        case 824: b = op >> 11 & 31;
            CARRY((s32) s < 0 && (s & ((1u << b) - 1)));
            *(out = ra) = (s32) s >> b;
            break;
        case 922: *(out = ra) = (s16) s; break;
        case 954: *(out = ra) = (s8) s; break;
        case 26: *(out = ra) = s == 0 ? 32 : __builtin_clz(s); break;
        case 23: *rd = MEM(u32, ea); return;
        case 87: *rd = MEM(u8, ea); return;
        case 279: *rd = MEM(u16, ea); return;
        case 343: *rd = MEM(s16, ea); return;
        case 151: MEM(u32, ea) = s; return;
        case 215: MEM(u8, ea) = s; return;
        case 407: MEM(u16, ea) = s; return;
        case 535: gekko_set_float(g, op >> 21 & 31, MEM(f32, ea)); return;
        case 599: g->fpr[op >> 21 & 31][0].f = MEM(f64, ea); return;
        case 727: MEM(f64, ea) = g->fpr[op >> 21 & 31][0].f; return;
        case 663: write_single(ea, g->fpr[op >> 21 & 31][0].f); return;
        case 983: MEM(u32, ea) = g->fpr[op >> 21 & 31][0].u; return;
        case 19: *rd = g->cr; return;
        case 144:
            for (i = 0; i < 8; i++) {
                if (op >> (19 - i) & 1) {
                    set_cr(g, i, s >> (28 - 4 * i) & 15);
                }
            }
            return;
        case 512: set_cr(g, crf, g->xer >> 28); g->xer &= 0x0FFFFFFF; return;
        case 339: *rd = *special(g, op, pc); return;
        case 467:
            if (((op >> 16 & 31) | (op >> 6 & 0x3E0)) == 923) {
                lc_dma(g, s);
            } else {
                *special(g, op, pc) = s;
            }
            return;
        case 278: case 246: case 86: case 54: case 598: return;  // dcbt, dcbtst, dcbf, dcbst, sync
        case 1014: memset((void*) (uintptr_t) (ea & ~31u), 0, 32); return;
        default: stop(pc, op, "unknown instruction");
    }
    if (op & 1) {
        set_cr(g, 0, compare((s32) *out, 0));
    }
}

#define P(reg, lane) (g->fpr[reg][lane].f)

static void store_result(Gekko* g, int d, f64 x, f64 y)
{
    P(d, 0) = x;
    P(d, 1) = y;
    classify(g, x);
}

static void compare_floats(Gekko* g, int field, f64 a, f64 b)
{
    u32 c = a < b ? 8 : a > b ? 4 : a == b ? 2 : 1;

    g->fprf = (g->fprf & 16) | c;
    set_cr(g, field, c);
}

static void floating(Gekko* g, u32 op, u32 pc)
{
    int d = op >> 21 & 31, a = op >> 16 & 31, b = op >> 11 & 31, c = op >> 6 & 31;
    f64 a0 = P(a, 0), b0 = P(b, 0), c0 = P(c, 0), x;

    if (op & 1) {
        stop(pc, op, "record form");
    }
    if (op >> 26 == 59) {
        switch (op >> 1 & 31) {
            case 18: x = divs(a0, b0); break;
            case 20: x = subs(a0, b0); break;
            case 21: x = adds(a0, b0); break;
            case 24: x = reciprocal(b0); break;
            case 25: x = muls(a0, c0); break;
            case 28: x = msubs(a0, c0, b0); break;
            case 29: x = madds(a0, c0, b0); break;
            case 30: x = nmsubs(a0, c0, b0); break;
            case 31: x = nmadds(a0, c0, b0); break;
            default: stop(pc, op, "unknown instruction"); return;
        }
        store_result(g, d, x, x);
        return;
    }
    // The double precision ones leave lane 1.
    switch (op >> 1 & 31) {
        case 18: P(d, 0) = a0 / b0; classify(g, P(d, 0)); return;
        case 20: P(d, 0) = a0 - b0; classify(g, P(d, 0)); return;
        case 21: P(d, 0) = a0 + b0; classify(g, P(d, 0)); return;
        case 23: P(d, 0) = a0 >= -0.0 ? c0 : b0; return;
        case 25: P(d, 0) = a0 * c0; classify(g, P(d, 0)); return;
        case 26: P(d, 0) = rsqrte(b0); classify(g, P(d, 0)); return;
        case 28: P(d, 0) = __builtin_fma(a0, c0, -b0); classify(g, P(d, 0)); return;
        case 29: P(d, 0) = __builtin_fma(a0, c0, b0); classify(g, P(d, 0)); return;
        case 30: P(d, 0) = -__builtin_fma(a0, c0, -b0); classify(g, P(d, 0)); return;
        case 31: P(d, 0) = -__builtin_fma(a0, c0, b0); classify(g, P(d, 0)); return;
    }
    switch (op >> 1 & 0x3FF) {
        case 0: case 32: compare_floats(g, d >> 2, a0, b0); return;
        case 12: x = single(b0); store_result(g, d, x, x); return;
        case 14: g->fpr[d][0].u = to_int(b0, 0); return;
        case 15: g->fpr[d][0].u = to_int(b0, 1); return;
        case 40: g->fpr[d][0].u = g->fpr[b][0].u ^ 1ull << 63; return;
        case 72: g->fpr[d][0].u = g->fpr[b][0].u; return;
        case 136: g->fpr[d][0].u = g->fpr[b][0].u | 1ull << 63; return;
        case 264: g->fpr[d][0].u = g->fpr[b][0].u & ~(1ull << 63); return;
        case 64:  // mcrfs: only the class of the last result
            switch (a >> 2) {
                case 3: set_cr(g, d >> 2, g->fprf >> 4); return;
                case 4: set_cr(g, d >> 2, g->fprf & 15); return;
            }
    }
    stop(pc, op, "unknown instruction");
}

static void paired(Gekko* g, u32 op, u32 pc)
{
    int d = op >> 21 & 31, a = op >> 16 & 31, b = op >> 11 & 31, c = op >> 6 & 31;
    f64 a0 = P(a, 0), a1 = P(a, 1), b0 = P(b, 0), b1 = P(b, 1), c0 = P(c, 0), c1 = P(c, 1);

    switch (op >> 1 & 31) {
        case 10: store_result(g, d, adds(a0, b1), c1); return;  // ps_sum0
        case 11: store_result(g, d, c0, adds(a0, b1)); return;  // ps_sum1
        case 12: store_result(g, d, muls(a0, c0), muls(a1, c0)); return;
        case 13: store_result(g, d, muls(a0, c1), muls(a1, c1)); return;
        case 14: store_result(g, d, madds(a0, c0, b0), madds(a1, c0, b1)); return;
        case 15: store_result(g, d, madds(a0, c1, b0), madds(a1, c1, b1)); return;
        case 18: store_result(g, d, divs(a0, b0), divs(a1, b1)); return;
        case 20: store_result(g, d, subs(a0, b0), subs(a1, b1)); return;
        case 21: store_result(g, d, adds(a0, b0), adds(a1, b1)); return;
        case 23: P(d, 0) = a0 >= -0.0 ? c0 : b0; P(d, 1) = a1 >= -0.0 ? c1 : b1; return;
        case 25: store_result(g, d, muls(a0, c0), muls(a1, c1)); return;
        case 28: store_result(g, d, msubs(a0, c0, b0), msubs(a1, c1, b1)); return;
        case 29: store_result(g, d, madds(a0, c0, b0), madds(a1, c1, b1)); return;
        case 30: store_result(g, d, nmsubs(a0, c0, b0), nmsubs(a1, c1, b1)); return;
        case 31: store_result(g, d, nmadds(a0, c0, b0), nmadds(a1, c1, b1)); return;
    }
    switch (op >> 1 & 0x3FF) {
        case 40: P(d, 0) = -b0; P(d, 1) = -b1; return;
        case 72: P(d, 0) = b0; P(d, 1) = b1; return;
        case 264: P(d, 0) = __builtin_fabs(b0); P(d, 1) = __builtin_fabs(b1); return;
        case 528: P(d, 0) = a0; P(d, 1) = b0; return;
        case 560: P(d, 0) = a0; P(d, 1) = b1; return;
        case 592: P(d, 0) = a1; P(d, 1) = b0; return;
        case 624: P(d, 0) = a1; P(d, 1) = b1; return;
    }
    stop(pc, op, "unknown instruction");
}

// psq_l and psq_st. One: only lane 0.
static void quantized(Gekko* g, u32 op, u32 ea, int gqr, int one, int store)
{
    int d = op >> 21 & 31;

    if (store) {
        quantize(ea, g->gqr[gqr], 0, P(d, 0));
        if (!one) {
            quantize(ea, g->gqr[gqr], 1, P(d, 1));
        }
    } else {
        P(d, 0) = dequantize(ea, g->gqr[gqr], 0);
        P(d, 1) = one ? 1.0 : dequantize(ea, g->gqr[gqr], 1);
    }
}

static void memory(Gekko* g, u32 op, u32 pc)
{
    int code = op >> 26, d = op >> 21 & 31, a = op >> 16 & 31, i;
    int paired_op = code == 56 || code == 57 || code == 60 || code == 61;
    int offset = paired_op ? (s32) (op << 20) >> 20 : (s16) op;
    u32 ea = (a == 0 ? 0 : g->r[a]) + offset;
    int update = paired_op ? code & 1 : code & 1 && code < 56 && code != 47 && code != 46;

    switch (code) {
        case 32: case 33: g->r[d] = MEM(u32, ea); break;
        case 34: case 35: g->r[d] = MEM(u8, ea); break;
        case 36: case 37: MEM(u32, ea) = g->r[d]; break;
        case 38: case 39: MEM(u8, ea) = g->r[d]; break;
        case 40: case 41: g->r[d] = MEM(u16, ea); break;
        case 42: case 43: g->r[d] = MEM(s16, ea); break;
        case 44: case 45: MEM(u16, ea) = g->r[d]; break;
        case 46:
            for (i = d; i < 32; i++, ea += 4) {
                g->r[i] = MEM(u32, ea);
            }
            break;
        case 47:
            for (i = d; i < 32; i++, ea += 4) {
                MEM(u32, ea) = g->r[i];
            }
            break;
        case 48: case 49: gekko_set_float(g, d, MEM(f32, ea)); break;
        case 50: case 51: P(d, 0) = MEM(f64, ea); break;
        case 52: case 53: write_single(ea, P(d, 0)); break;
        case 54: case 55: MEM(f64, ea) = P(d, 0); break;
        case 56: case 57: quantized(g, op, ea, op >> 12 & 7, op & 0x8000, 0); break;
        case 60: case 61: quantized(g, op, ea, op >> 12 & 7, op & 0x8000, 1); break;
        default: stop(pc, op, "unknown instruction");
    }
    if (update) {
        g->r[a] = ea;
    }
}

static u32 branch(Gekko* g, u32 op, u32 pc, u32 target)
{
    int bo = op >> 21 & 31, bi = op >> 16 & 31;
    int go = bo & 16 || (g->cr >> (31 - bi) & 1) == (bo >> 3 & 1);

    if (!(bo & 4)) {
        g->ctr--;
        go = go && (g->ctr != 0) == !(bo & 2);
    }
    if (op & 1) {
        g->lr = pc + 4;
    }
    return go ? target : pc + 4;
}

static void cr_bits(Gekko* g, u32 op, u32 pc)
{
    u32 d = 31 - (op >> 21 & 31), a = g->cr >> (31 - (op >> 16 & 31)) & 1, b = g->cr >> (31 - (op >> 11 & 31)) & 1, x;

    switch (op >> 1 & 0x3FF) {
        case 0: set_cr(g, op >> 23 & 7, g->cr >> (28 - 4 * (op >> 18 & 7)) & 15); return;
        case 150: return;  // isync
        case 33: x = !(a | b); break;
        case 129: x = a & !b; break;
        case 193: x = a ^ b; break;
        case 225: x = !(a & b); break;
        case 257: x = a & b; break;
        case 289: x = a == b; break;
        case 417: x = a | !b; break;
        case 449: x = a | b; break;
        default: stop(pc, op, "unknown instruction"); return;
    }
    g->cr = (g->cr & ~(1u << d)) | x << d;
}

void gekko_call(Gekko* g, u32 address)
{
    u32 pc = address, op, ra, si, ui, *rd, *r = g->r;
    u64 count = 0;

    r[1] = 0x817FFF00;
    r[2] = 0x801AEE40;  // the small data areas: 0x8000 into .sdata2 and .sdata
    r[13] = 0x801AE3C0;
    g->lr = RETURN;
    while (pc != RETURN) {
        if (pc < 0x80003100u || (pc >= GEKKO_FREE && (pc < code_start || pc >= code_end)) || ++count > 100000000ull) {
            stop(pc, 0, "lost");
        }
        op = MEM(u32, pc);
        rd = &r[op >> 21 & 31];
        ra = r[op >> 16 & 31];
        si = (s16) op;
        ui = (u16) op;
        switch (op >> 26) {
            case 4:
                if ((op >> 1 & 0x3FF) == 0 || (op >> 1 & 0x3FF) == 32) {  // ps_cmpu0, ps_cmpo0
                    compare_floats(g, op >> 23 & 7, P(op >> 16 & 31, 0), P(op >> 11 & 31, 0));
                } else if ((op & 0x1E) == 12 || (op & 0x1E) == 14) {  // psq_lx, psq_stx and their updating forms
                    quantized(g, op, (op >> 16 & 31 ? ra : 0) + r[op >> 11 & 31], op >> 7 & 7, op & 0x400, op & 2);
                    if (op & 0x40) {
                        r[op >> 16 & 31] = ra + r[op >> 11 & 31];
                    }
                } else {
                    paired(g, op, pc);
                }
                break;
            case 7: *rd = ra * si; break;
            case 8: CARRY(si >= ra); *rd = si - ra; break;
            case 10: set_cr(g, op >> 23 & 7, compare(ra, ui)); break;
            case 11: set_cr(g, op >> 23 & 7, compare((s32) ra, (s32) si)); break;
            case 12: case 13:
                CARRY((u64) ra + si >> 32);
                *rd = ra + si;
                if (op >> 26 == 13) {
                    set_cr(g, 0, compare((s32) *rd, 0));
                }
                break;
            case 14: *rd = (op >> 16 & 31 ? ra : 0) + si; break;
            case 15: *rd = (op >> 16 & 31 ? ra : 0) + (ui << 16); break;
            case 16: pc = branch(g, op, pc, (op & 2 ? 0 : pc) + (s16) (op & 0xFFFC)); continue;
            case 17: break;  // sc: the end of a cache flush
            case 18:
                if (op & 1) {
                    g->lr = pc + 4;
                }
                pc = (op & 2 ? 0 : pc) + ((s32) (op << 6) >> 6 & ~3);
                continue;
            case 19:
                if ((op >> 1 & 0x3FF) == 16 || (op >> 1 & 0x3FF) == 528) {
                    pc = branch(g, op, pc, (op >> 1 & 0x3FF) == 16 ? g->lr : g->ctr);
                    continue;
                }
                cr_bits(g, op, pc);
                break;
            case 20: case 21: case 23: {
                u32 m = mask(op >> 6 & 31, op >> 1 & 31), *out = &r[op >> 16 & 31];
                u32 x = rotate(*rd, op >> 26 == 23 ? r[op >> 11 & 31] & 31 : op >> 11 & 31) & m;

                *out = op >> 26 == 20 ? (*out & ~m) | x : x;
                if (op & 1) {
                    set_cr(g, 0, compare((s32) *out, 0));
                }
                break;
            }
            case 24: r[op >> 16 & 31] = *rd | ui; break;
            case 25: r[op >> 16 & 31] = *rd | ui << 16; break;
            case 26: r[op >> 16 & 31] = *rd ^ ui; break;
            case 27: r[op >> 16 & 31] = *rd ^ ui << 16; break;
            case 28: case 29:
                ui = *rd & (op >> 26 == 29 ? ui << 16 : ui);
                r[op >> 16 & 31] = ui;
                set_cr(g, 0, compare((s32) ui, 0));
                break;
            case 31: integer(g, op, pc); break;
            case 59: case 63: floating(g, op, pc); break;
            default: memory(g, op, pc); break;
        }
        pc += 4;
    }
}
