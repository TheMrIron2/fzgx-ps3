// Host test of math/mathutil.c and the game's own maths files: mathutil_test <disc image>. Each function runs on random
// input beside the original's machine code, and every bit it leaves must be the same.
#include <mathutil_lc.h>

#include "gekko.h"
#include "test_host.h"

// Arguments: f a float, a an angle, p a pointer to data. Result: f, i, or v for none.
#define FUNCTIONS(X)                                                                                             \
    X(0x8006D0B4, lbl_8006D0B4, "f", 'f') X(0x8006D0E8, lbl_8006D0E8, "f", 'f')                                  \
    X(0x8006D118, lbl_8006D118, "pf", 'f') X(0x8006D188, lbl_8006D188, "a", 'f')                                 \
    X(0x8006D1B8, lbl_8006D1B8, "ap", 'v') X(0x8006D1BC, lbl_8006D1BC, "app", 'v')                               \
    X(0x8006D21C, lbl_8006D21C, "a", 'f') X(0x8006D24C, lbl_8006D24C, "ff", 'i')                                 \
    X(0x8006D2AC, lbl_8006D2AC, "f", 'i') X(0x8006D3D0, lbl_8006D3D0, "f", 'i')                                  \
    X(0x8006D46C, lbl_8006D46C, "f", 'i') X(0x8006D534, lbl_8006D534, "pp", 'f')                                 \
    X(0x8006D5A4, lbl_8006D5A4, "pppf", 'v') X(0x8006D5F0, lbl_8006D5F0, "ppf", 'v')                             \
    X(0x8006D668, lbl_8006D668, "p", 'f') X(0x8006D6FC, lbl_8006D6FC, "pp", 'f')                                 \
    X(0x8006D758, lbl_8006D758, "", 'v') X(0x8006D784, lbl_8006D784, "p", 'v')                                   \
    X(0x8006D7B0, lbl_8006D7B0, "", 'v') X(0x8006D7DC, lbl_8006D7DC, "p", 'v')                                   \
    X(0x8006D7F4, lbl_8006D7F4, "fff", 'v') X(0x8006D830, fn_8006D830, "p", 'v')                                 \
    X(0x8006D848, lbl_8006D848, "f", 'v') X(0x8006D860, lbl_8006D860, "fff", 'v')                                \
    X(0x8006D890, lbl_8006D890, "a", 'v') X(0x8006D89C, lbl_8006D89C, "ff", 'v')                                 \
    X(0x8006D8D8, lbl_8006D8D8, "a", 'v') X(0x8006D8E4, lbl_8006D8E4, "ff", 'v')                                 \
    X(0x8006D91C, lbl_8006D91C, "a", 'v') X(0x8006D95C, lbl_8006D95C, "a", 'v')                                  \
    X(0x8006D998, lbl_8006D998, "a", 'v') X(0x8006D9D8, lbl_8006D9D8, "p", 'v')                                  \
    X(0x8006D9E8, lbl_8006D9E8, "fff", 'v') X(0x8006DA50, lbl_8006DA50, "", 'v')                                 \
    X(0x8006DAEC, lbl_8006DAEC, "", 'v') X(0x8006DB30, lbl_8006DB30, "", 'v')                                    \
    X(0x8006DB74, lbl_8006DB74, "p", 'v') X(0x8006DBAC, lbl_8006DBAC, "p", 'v')                                  \
    X(0x8006DBE4, lbl_8006DBE4, "", 'v') X(0x8006DC20, lbl_8006DC20, "", 'v')                                    \
    X(0x8006DC34, lbl_8006DC34, "p", 'v') X(0x8006DC6C, lbl_8006DC6C, "p", 'v')                                  \
    X(0x8006DCA4, lbl_8006DCA4, "", 'v') X(0x8006DCDC, lbl_8006DCDC, "", 'v')                                    \
    X(0x8006DD14, lbl_8006DD14, "pp", 'v') X(0x8006DD48, lbl_8006DD48, "pp", 'v')                                \
    X(0x8006DD7C, lbl_8006DD7C, "", 'v') X(0x8006DF44, lbl_8006DF44, "", 'v')                                    \
    X(0x8006DFC4, lbl_8006DFC4, "p", 'v') X(0x8006DFD8, lbl_8006DFD8, "p", 'v')                                  \
    X(0x8006DFE8, lbl_8006DFE8, "p", 'v') X(0x8006DFFC, lbl_8006DFFC, "ppp", 'v')                                \
    X(0x8006E0A4, lbl_8006E0A4, "p", 'v') X(0x8006E0B4, lbl_8006E0B4, "fff", 'v')                                \
    X(0x8006E0C8, lbl_8006E0C8, "p", 'v') X(0x8006E0D8, lbl_8006E0D8, "fff", 'v')                                \
    X(0x8006E13C, lbl_8006E13C, "p", 'v') X(0x8006E14C, lbl_8006E14C, "f", 'v')                                  \
    X(0x8006E15C, lbl_8006E15C, "fff", 'v') X(0x8006E1B0, lbl_8006E1B0, "pp", 'v')                               \
    X(0x8006E1C0, lbl_8006E1C0, "pp", 'v') X(0x8006E1D8, lbl_8006E1D8, "pfff", 'v')                              \
    X(0x8006E1F0, lbl_8006E1F0, "pfff", 'v') X(0x8006E250, fn_8006E250, "pp", 'v')                               \
    X(0x8006E294, fn_8006E294, "p", 'v') X(0x8006E2B0, fn_8006E2B0, "pp", 'v')                                   \
    X(0x8006E2C0, lbl_8006E2C0, "pfff", 'v') X(0x8006E324, mathutil_mtxA_rotate_x, "a", 'v')                     \
    X(0x8006E330, mathutil_mtxA_rotate_x_s_c, "ff", 'v') X(0x8006E398, mathutil_mtxA_rotate_y, "a", 'v')         \
    X(0x8006E424, mathutil_mtxA_rotate_z, "a", 'v') X(0x8006E430, mathutil_mtxA_rotate_z_s_c, "ff", 'v')         \
    X(0x8006E498, mathutil_mtxA_from_quat, "p", 'v') X(0x8006E540, mathutil_quat_mult, "ppp", 'v')               \
    /* The game's own C, as compiled for the PS3. */                                                             \
    X(0x8006E5FC, fn_8006E5FC, "p", 'v') X(0x8006E7E4, fn_8006E7E4, "ppa", 'v')                                  \
    X(0x8006E8DC, fn_8006E8DC, "p", 'v') X(0x8006E978, fn_8006E978, "ppp", 'v')                                  \
    X(0x8006EB4C, fn_8006EB4C, "pppf", 'v') X(0x8006ED0C, fn_8006ED0C, "ppp", 'v')                               \
    X(0x8006EDBC, fn_8006EDBC, "pppp", 'v') X(0x8006EE70, fn_8006EE70, "pp", 'v')                                \
    X(0x8006EF10, fn_8006EF10, "ppp", 'v') X(0x8006EFB4, fn_8006EFB4, "pfp", 'f')                                \
    X(0x8006F038, fn_8006F038, "ppa", 'v') X(0x8006F120, fn_8006F120, "pp", 'v')                                 \
    X(0x8006F1F0, fn_8006F1F0, "ppp", 'v') X(0x8006F3E4, fn_8006F3E4, "ppp", 'v')                                \
    X(0x8006F4E0, fn_8006F4E0, "p", 'v') X(0x8006F5C4, fn_8006F5C4, "ppp", 'v')                                  \
    X(0x8006F6A8, fn_8006F6A8, "p", 'v') X(0x8006F774, fn_8006F774, "ff", 'f')                                   \
    X(0x8006F78C, fn_8006F78C, "ppf", 'v') X(0x8006F828, fn_8006F828, "ppf", 'v')                                \
    X(0x8006F900, fn_8006F900, "ppf", 'v') X(0x80015B24, PSMTXIdentity, "p", 'v')                                \
    X(0x80015B50, PSMTXScale, "pfff", 'v') X(0x80015B78, PSMTXQuat, "pp", 'v')                                   \
    X(0x80015E18, C_MTXPerspective, "pffff", 'v')

// The runtime library's functions of one or two numbers: D for doubles, F for floats.
#define NUMBERS(X)                                                                                               \
    X(0x800883E8, sin, 1, D) X(0x80087E80, fn_80087E80, 1, D) X(0x800884C0, tan, 1, D) X(0x80088538, acos, 1, D)         \
    X(0x80088558, log, 1, D) X(0x80088598, pow, 2, D) X(0x80087F54, floor, 1, D) X(0x800885B8, powf, 2, F)       \
    X(0x800885DC, tanf, 1, F) X(0x80088600, sinf, 1, F) X(0x80088624, cosf, 1, F)

#define DECLARE(address, name, args, result) extern void name();
FUNCTIONS(DECLARE)
extern f64 sin(f64), fn_80087E80(f64), tan(f64), acos(f64), log(f64), pow(f64, f64), floor(f64);
extern f32 powf(f32, f32), tanf(f32), sinf(f32), cosf(f32);
extern s32 fn_8006FC1C(const void* a, const void* b);
extern s32 fn_8006FC5C(const void* a, const void* b, s32 count);
extern f32 lbl_80132820[16392], lbl_80142840[16392], lbl_80152860[8192];

typedef struct Function {
    u32 address;
    void* code;
    const char *name, *args;
    char result;
} Function;

#define ENTRY(address, name, args, result) { address, (void*) name, #name, args, result },
static const Function functions[] = { FUNCTIONS(ENTRY) };

static u32 seed = 1;

static u32 rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    return seed ^= seed << 5;
}

static u32 bits(f32 x)
{
    union {
        f32 f;
        u32 u;
    } v = { x };

    return v.u;
}

static f32 from_bits(u32 x)
{
    union {
        u32 u;
        f32 f;
    } v = { x };

    return v.f;
}

// kind 0: a unit's fraction; 1: of a race track's size; 2: any size whose products are finite; 3: also special values.
static f32 any_float(int kind)
{
    static const u32 special[] = { 0,          0x80000000, 0x3F800000, 0xBF800000, 0x7F800000, 0xFF800000,
                                   0x7FC00000, 0x3F000000, 0x40000000, 0xC0000000 };
    u32 r = rnd();

    if (kind == 3 && rnd() % 4 == 0) {
        return from_bits(special[rnd() % 10]);
    }
    if (kind < 2) {
        return (s32) r * (kind == 0 ? 0x1p-31f : 0x1p-20f);
    }
    return from_bits((r & 0x807FFFFF) | (0x7F - 20 + rnd() % 40) << 23);
}

// The non-IEEE mode makes denormals 0, which the port does not; any NaN is as good as another.
static int same(u32 a, u32 b)
{
    if (a == b) {
        return 1;
    }
    if ((a & 0x7FFFFFFF) > 0x7F800000 && (b & 0x7FFFFFFF) > 0x7F800000) {
        return 1;
    }
    return ((a | b) & 0x7F800000) == 0 && (a ^ b) >> 31 == 0;
}

#define WORDS 16
#define BUFFERS 4
#define STACK 0x1000

typedef struct World {  // what a function can reach
    u32 buffer[BUFFERS][WORDS];
} World;

int game_errno;  // the runtime library's errno
static World ours;
MathutilData* lbl_801A6D00 = (MathutilData*) __LCMemory;  // the game's own pointer to the work area
static World* const theirs = (World*) GEKKO_FREE;
#define OUR_LC ((MathutilData*) __LCMemory)
#define THEIR_LC ((MathutilData*) GEKKO_LC)

static Gekko gekko;
static u32 cases, inexact;

static void fill_lc(int kind)
{
    f32* a = (f32*) OUR_LC;
    int i;

    memset(OUR_LC, 0, 0x2000);
    for (i = 0; i < 24; i++) {
        a[i] = any_float(kind);
    }
    for (i = -24; i < 24; i++) {
        a[STACK / 4 + i] = any_float(kind);
    }
    OUR_LC->unk_198 = 0.0f;
    OUR_LC->unk_19c = 1.0f;
    OUR_LC->unk_1a0 = 0.5f;
    OUR_LC->unk_1a4 = 1.5f;
    OUR_LC->unk_1a8 = -1;
    OUR_LC->unk_1ad = OUR_LC->unk_1ae = 1;
    memcpy(THEIR_LC, OUR_LC, 0x2000);
    OUR_LC->unk_94 = (u32) (u64) __LCMemory + STACK;
    THEIR_LC->unk_94 = GEKKO_LC + STACK;
}

static int same_words(const char* what, const void* our, const void* their, int n, const Function* f)
{
    const u32 *a = our, *b = their;
    int i;

    for (i = 0; i < n; i++) {
        inexact += a[i] != b[i];
        if (!same(a[i], b[i])) {
            printf("%s: %s word %d is %08X, not %08X\n", f->name, what, i, a[i], b[i]);
            return 0;
        }
    }
    return 1;
}

typedef f32 FloatFunction(u64, u64, u64, u64, u64, u64, u64, u64, f32, f32, f32, f32);
typedef s64 IntFunction(u64, u64, u64, u64, u64, u64, u64, u64, f32, f32, f32, f32);

static int run(const Function* f, int kind)
{
    u64 slot[8] = { 0 };  // The PS3's convention gives a float a register of both kinds; the GameCube's only its own.
    f32 fp[4] = { 0 }, fr = 0;
    int n = 0, nr = 3, nf = 0, i, j, which = 0, result = 1;
    s64 r = 0;
    const char* c;

    for (i = 0; i < BUFFERS; i++) {
        for (j = 0; j < WORDS; j++) {
            ours.buffer[i][j] = bits(any_float(kind));
        }
    }
    *theirs = ours;
    fill_lc(kind);
    for (c = f->args; *c != 0; c++, n++) {
        if (*c == 'f') {
            fp[nf] = any_float(kind);
            gekko_set_float(&gekko, nf + 1, fp[nf]);
            nf++;
        } else if (*c == 'a') {
            slot[n] = (s64) (s16) rnd();
            gekko.r[nr++] = slot[n];
        } else {
            if (rnd() % 8 != 0) {  // sometimes two pointers to one buffer
                which = (which + 1) % BUFFERS;
            }
            slot[n] = (u64) ours.buffer[which];
            gekko.r[nr++] = (u32) (u64) theirs->buffer[which];
        }
    }
    gekko_call(&gekko, f->address);
    if (f->result == 'f') {
        fr = ((FloatFunction*) f->code)(slot[0], slot[1], slot[2], slot[3], slot[4], slot[5], slot[6], slot[7], fp[0],
                                        fp[1], fp[2], fp[3]);
        j = bits((f32) gekko.fpr[1][0].f);
        result = same_words("result", &fr, &j, 1, f);
    } else {
        r = ((IntFunction*) f->code)(slot[0], slot[1], slot[2], slot[3], slot[4], slot[5], slot[6], slot[7], fp[0],
                                     fp[1], fp[2], fp[3]);
        if (f->result == 'i' && (s32) r != (s32) gekko.r[3]) {
            printf("%s: result is %d, not %d\n", f->name, (s32) r, (s32) gekko.r[3]);
            result = 0;
        }
    }
    cases++;
    OUR_LC->unk_94 -= (u32) (u64) __LCMemory;
    THEIR_LC->unk_94 -= GEKKO_LC;
    // Only the scratch space at 0x98 may differ.
    result = result && same_words("data", &ours, theirs, BUFFERS * WORDS, f) &&
             same_words("work area", OUR_LC, THEIR_LC, 0x98 / 4, f) &&
             same_words("stack", OUR_LC->unk_1b0, THEIR_LC->unk_1b0, (0x2000 - 0x1B0) / 4, f);
    if (!result) {
        printf("    kind %d, input %08X %08X %08X\n", kind, bits(fp[0]), bits(fp[1]), bits(fp[2]));
    }
    return result;
}

static void strings(void)
{
    char(*a)[8] = (char(*)[8]) (GEKKO_FREE + 0x1000);
    int i, j, n, bad = 0;

    for (i = 0; i < 40000; i++) {
        for (j = 0; j < 16; j++) {
            a[0][j] = "\0ab\xE9"[rnd() % 16 == 0 ? rnd() % 4 : rnd() % 2 + (j % 8 == 7 ? 0 : 1)];
        }
        if (i % 2) {
            memcpy(a[1], a[0], rnd() % 9);
        }
        a[0][7] = a[1][7] = 0;
        n = rnd() % 10;
        gekko.r[3] = (u32) (u64) a[0];
        gekko.r[4] = (u32) (u64) a[1];
        gekko_call(&gekko, 0x8006FC1C);
        bad += (s32) gekko.r[3] != fn_8006FC1C(a[0], a[1]);
        gekko.r[3] = (u32) (u64) a[0];
        gekko.r[4] = (u32) (u64) a[1];
        gekko.r[5] = n;
        gekko_call(&gekko, 0x8006FC5C);
        bad += (s32) gekko.r[3] != fn_8006FC5C(a[0], a[1], n);
    }
    CHECK(bad == 0);
}

typedef f64 DoubleFunction(f64, f64);
typedef f32 SingleFunction(f32, f32);
#define NUMBER_ENTRY(address, name, count, type) { address, (void*) (unsigned long) name, #name, count, #type[0] == 'D' },
static const struct {
    u32 address;
    void* code;
    const char* name;
    int count, wide;
} numbers[] = { NUMBERS(NUMBER_ENTRY) };

static void run_numbers(void)
{
    u32 i, k, wrong;

    for (i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        for (k = wrong = 0; k < 8000 && wrong < 3; k++) {
            // Angles and exponents of the sizes that a game has, and sometimes any size.
            f64 x = any_float(k % 8 == 0 ? 2 : 0) * (k % 3 ? 7 : 1), y = any_float(0) * 4, ours, theirs;

            if (numbers[i].code == (void*) (unsigned long) pow || numbers[i].code == (void*) (unsigned long) powf) {
                x = k % 5 ? __builtin_fabs(x) : x;
            }
            if (!numbers[i].wide) {
                x = (f32) x, y = (f32) y;
            }
            gekko.fpr[1][0].f = gekko.fpr[1][1].f = x;
            gekko.fpr[2][0].f = gekko.fpr[2][1].f = y;
            gekko_call(&gekko, numbers[i].address);
            theirs = gekko.fpr[1][0].f;
            ours = numbers[i].wide ? ((DoubleFunction*) numbers[i].code)(x, y) : ((SingleFunction*) numbers[i].code)(x, y);
            cases++;
            if (memcmp(&ours, &theirs, 8) != 0 && !(ours != ours && theirs != theirs) && !(ours == 0 && theirs == 0)) {
                printf("%s(%a, %a) is %a, not %a\n", numbers[i].name, x, y, ours, theirs);
                wrong++;
            }
        }
        if (wrong != 0) {
            printf("FAIL %s\n", numbers[i].name);
            failures++;
        }
    }
}

int main(int argc, char** argv)
{
    u32 i, k, wrong;
    f64 worst = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 2 || gekko_load(argv[1]) != 0) {
        return 1;
    }
    // The estimates in both programs are from the same tables, so check these against the CPU's documented limits.
    for (k = 0; k < 2; k++) {
        for (i = 0, worst = 0; i < 100000; i++) {
            f32 x = from_bits(0x3F800000 + i * 167);
            f64 error;

            gekko_set_float(&gekko, 1, x);
            *(u32*) 0x80003100ul = k ? 0xEC200830 : 0xFC200834;  // fres or frsqrte f1,f1
            *(u32*) 0x80003104ul = 0x4E800020;                   // blr
            gekko_call(&gekko, 0x80003100u);
            error = __builtin_fabs(gekko.fpr[1][0].f * (k ? x : __builtin_sqrt(x)) - 1);
            worst = error > worst ? error : worst;
        }
        printf("%s: within 1/%.0f\n", k ? "fres" : "frsqrte", 1 / worst);
        CHECK(worst < 1.0 / 4096);
    }

    CHECK(memcmp(lbl_80132820, (void*) 0x80132820ul, sizeof(lbl_80132820)) == 0);
    CHECK(memcmp(lbl_80142840, (void*) 0x80142840ul, sizeof(lbl_80142840)) == 0);
    CHECK(memcmp(lbl_80152860, (void*) 0x80152860ul, sizeof(lbl_80152860)) == 0);

    gekko_call(&gekko, 0x8006CFF8);  // mathutil_init: the quantisation registers
    *(u32*) 0x801A6D00ul = GEKKO_LC;
    strings();
    for (i = 0; i < sizeof(functions) / sizeof(functions[0]); i++) {
        for (k = wrong = 0; k < 4000 && wrong < 3; k++) {
            wrong += !run(&functions[i], k % 4);
        }
        if (wrong != 0) {
            printf("FAIL %s\n", functions[i].name);
            failures++;
        }
    }
    run_numbers();
    printf("%u functions, %u calls; %u words differ by a denormal or a NaN's payload\n",
           i + (u32) (sizeof(numbers) / sizeof(numbers[0])), cases, inexact);
    finish();
    return 0;
}
