// Host test of the game files' other assembly kernels, in C: kernels_test <disc image>. The sound effects (axfx), skinning
// (avdisp.c) the JPEG decoder (THPDec.c) and
// the movie player's colour converters (cftyp422_ppc.c) run on random input beside the original's machine code.
#include <sofdec/cft_argb.h>
#include <thp_decoder.h>

#include "gekko.h"
#include "test_host.h"

static u32 seed = 7;
static Gekko gekko;

static u32 rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    return seed ^= seed << 5;
}

static f32 fraction(void)
{
    return (rnd() >> 8) * 0x1p-24f;
}

static f32 any(f32 size)
{
    return (fraction() * 2 - 1) * size;
}

static s32 any_sample(void)
{
    return rnd() % 64 == 0 ? (s32) rnd() : (s32) rnd() >> 8;
}

// The original's data: words from GEKKO_FREE on, with 4-byte pointers.
#define AT(address) ((void*) (uintptr_t) (u32) (address))
#define WORD(address) (*(u32*) AT(address))
#define FLOAT(address) (*(f32*) AT(address))

static int differ(const char* what, const void* ours, u32 theirs, size_t size, u32 round)
{
    const u32 *a = ours, *b = AT(theirs);
    size_t i;

    for (i = 0; i < size / 4; i++) {
        // -0 and 0 are the same here: MWCC and the kernels disagree on the sign of c - a * b.
        if (a[i] != b[i] && ((a[i] | b[i]) & 0x7FFFFFFF) != 0) {
            printf("%s, round %u: word %u is %08X, not %08X\n", what, round, (u32) i, a[i], b[i]);
            failures++;
            return 1;
        }
    }
    return 0;
}

// Reverb -------------------------------------------------------------------------------------------------------------

typedef struct Line {
    s32 in, out, length;
    f32* inputs;
    f32 last;
} Line;

// The two effects' work areas: per channel n combs and n all-pass filters.
typedef struct WorkHi {
    Line AP[9], C[9];
    f32 allpass, comb[9], last[3], level, damping;
    s32 delay;
    f32 crosstalk;
    f32 *line[3], *ptr[3];
} WorkHi;

typedef struct WorkStd {
    Line AP[6], C[6];
    f32 allpass, comb[6], last[3], level, damping;
    s32 delay;
    f32 *line[3], *ptr[3];
} WorkStd;

extern void HandleReverb_reverb_hi(u32 input, u32 work, u32 channel);
extern void HandleReverb_reverb_std(s32* input, WorkStd* work);
extern void DoCrossTalk(u32 left, u32 right, f32 a, f32 b);

#define WORK GEKKO_FREE
#define SAMPLES (GEKKO_FREE + 0x1000)
#define LINES (GEKKO_FREE + 0x10000)
#define LINE_WORDS 600

static f32 lines[24][LINE_WORDS];
static s32 samples[480];

static void make_line(Line* line, u32 theirs, int k)
{
    int n = 20 + rnd() % 500, i;

    for (i = 0; i < n; i++) {
        lines[k][i] = any(10000);
    }
    line->length = n * 4;
    line->in = rnd() % n * 4;
    line->out = rnd() % n * 4;
    line->inputs = lines[k];
    line->last = any(10000);
    WORD(theirs) = line->in;
    WORD(theirs + 4) = line->out;
    WORD(theirs + 8) = line->length;
    WORD(theirs + 12) = LINES + k * sizeof(lines[0]);
    FLOAT(theirs + 16) = line->last;
}

static int line_differs(const Line* line, u32 theirs, u32 round)
{
    u32 ours[3] = { line->in, line->out, line->length };

    return differ("delay line", ours, theirs, 12, round) || differ("last output", &line->last, theirs + 16, 4, round);
}

static void reverb(int hi, u32 round)
{
    static WorkHi h;
    static WorkStd s;
    int n = hi ? 9 : 6, i, call, bad = 0;
    Line *AP = hi ? h.AP : s.AP, *C = hi ? h.C : s.C;
    f32 *comb = hi ? h.comb : s.comb, *last = hi ? h.last : s.last;
    u32 floats = WORK + n * 40, tail = floats + 4 + n * 4 + 12;  // allpass, comb, last; level
    s32 delay = rnd() % 3 == 0 ? 0 : 120 + rnd() % 400;

    for (i = 0; i < n; i++) {
        make_line(&AP[i], WORK + i * 20, i);
        make_line(&C[i], WORK + (n + i) * 20, n + i);
        comb[i] = FLOAT(floats + 4 + i * 4) = fraction();
    }
    for (i = 0; i < 3; i++) {
        last[i] = FLOAT(floats + 4 + n * 4 + i * 4) = any(10000);
    }
    h.allpass = s.allpass = FLOAT(floats) = fraction();
    h.level = s.level = FLOAT(tail) = fraction();
    h.damping = s.damping = FLOAT(tail + 4) = fraction();
    h.delay = s.delay = WORD(tail + 8) = delay;
    for (i = 0; i < 3; i++) {
        u32 at = tail + 12 + (hi ? 4 : 0) + i * 4, theirs = LINES + (18 + i) * sizeof(lines[0]);
        int start = !hi && delay ? rnd() % (delay - 1) : 0, j;

        for (j = 0; j < LINE_WORDS; j++) {
            lines[18 + i][j] = any(10000);
        }
        h.line[i] = s.line[i] = lines[18 + i];
        h.ptr[i] = s.ptr[i] = lines[18 + i] + start;
        WORD(at) = theirs;
        WORD(at + 12) = theirs + start * 4;
    }
    memcpy(AT(LINES), lines, sizeof(lines));
    for (call = 0; call < 3 && !bad; call++) {
        for (i = 0; i < 480; i++) {
            samples[i] = any_sample();
        }
        memcpy(AT(SAMPLES), samples, sizeof(samples));
        for (i = 0; i < (hi ? 3 : 1); i++) {
            gekko.r[3] = SAMPLES + i * 640;
            gekko.r[4] = WORK;
            gekko.r[5] = i;
            gekko_call(&gekko, hi ? 0x80023D00 : 0x800248D4);
            if (hi) {
                HandleReverb_reverb_hi((u32) (samples + i * 160), (u32) &h, i);
                if (delay != 0) {
                    // The original's stray store of the pointer, which the port leaves out.
                    WORD(LINES + (18 + i) * sizeof(lines[0]) + 0x1B8) = *(u32*) &lines[18 + i][0x1B8 / 4];
                }
            } else {
                HandleReverb_reverb_std(samples, &s);
            }
        }
        bad = differ(hi ? "reverb hi" : "reverb std", samples, SAMPLES, sizeof(samples), round) ||
              differ("lines", lines, LINES, sizeof(lines), round) ||
              differ("low pass", last, floats + 4 + n * 4, 12, round);
        for (i = 0; i < n && !bad; i++) {
            bad = line_differs(&AP[i], WORK + i * 20, round) || line_differs(&C[i], WORK + (n + i) * 20, round);
        }
        for (i = 0; i < 3 && !bad && !hi; i++) {
            u32 ours = (u32) ((u8*) s.ptr[i] - (u8*) lines), theirs = WORD(tail + 24 + i * 4) - LINES;

            CHECK(ours == theirs);
        }
    }
}

static void crosstalk(u32 round)
{
    f32 a = fraction() * 0.5f;
    int i;

    for (i = 0; i < 320; i++) {
        samples[i] = any_sample();
    }
    memcpy(AT(SAMPLES), samples, sizeof(samples));
    gekko.r[3] = SAMPLES;
    gekko.r[4] = SAMPLES + 640;
    gekko_set_float(&gekko, 1, a);
    gekko_set_float(&gekko, 2, 1.0f - a);
    gekko_call(&gekko, 0x80023B70);
    DoCrossTalk((u32) samples, (u32) (samples + 160), a, 1.0f - a);
    differ("cross talk", samples, SAMPLES, sizeof(samples), round);
}

// Chorus -------------------------------------------------------------------------------------------------------------

typedef struct Chorus {
    s32 *dst, *src, *old;
    u32 pos_low, pos, pitch_low, pitch, trigger, target;
} Chorus;

extern void do_src1(void* info);
extern void do_src2(void* info);

static void chorus(u32 round)
{
    static s32 src[480], dst[160], old[4];
    Chorus c = { dst, src, old, rnd(), rnd() % 480, rnd() >> rnd() % 16, round & 1, 480, 0 };
    int i;

    for (i = 0; i < 480; i++) {
        src[i] = any_sample();
    }
    for (i = 0; i < 4; i++) {
        old[i] = any_sample();
    }
    WORD(WORK) = SAMPLES;
    WORD(WORK + 4) = SAMPLES + 0x1000;
    WORD(WORK + 8) = SAMPLES + 0x2000;
    memcpy(AT(WORK + 12), &c.pos_low, 24);
    memcpy(AT(SAMPLES + 0x1000), src, sizeof(src));
    memcpy(AT(SAMPLES + 0x2000), old, sizeof(old));
    for (i = 0; i < 3; i++) {
        gekko.r[3] = WORK;
        gekko_call(&gekko, round & 1 ? 0x80025004 : 0x80024E6C);
        (round & 1 ? do_src2 : do_src1)(&c);
        if (differ("chorus", dst, SAMPLES, sizeof(dst), round) || differ("history", old, SAMPLES + 0x2000, 16, round) ||
            differ("position", &c.pos_low, WORK + 12, 24, round)) {
            return;
        }
    }
}

// Skinning -----------------------------------------------------------------------------------------------------------

typedef f32 Matrix[3][4];
extern Matrix** lbl_801A6DA4;
extern void fn_80078538(void* skin);

static void skinning(u32 round)
{
    static Matrix matrices[16];
    static Matrix* table[16];
    static u32 skin[0x4000] __attribute__((aligned(32)));
    u32 vertices = 1 + rnd() % 60, influences = 0, i, j;
    u8* out;

    for (i = 0; i < 16; i++) {
        for (j = 0; j < 12; j++) {
            matrices[i][j / 4][j % 4] = any(j % 4 == 3 ? 1000 : 1);
        }
        table[i] = &matrices[i];
        WORD(SAMPLES + i * 4) = SAMPLES + 0x100 + i * 48;
    }
    memcpy(AT(SAMPLES + 0x100), matrices, sizeof(matrices));
    WORD(0x801A6DA4) = SAMPLES;
    lbl_801A6DA4 = table;
    memset(skin, 0, sizeof(skin));
    out = (u8*) skin + 0x20;
    for (i = 0; i < vertices; i++) {
        out[i * 0x40 + 0x34] = 1 + rnd() % 8;
        influences += out[i * 0x40 + 0x34];
    }
    skin[0] = vertices;
    skin[1] = 0x20 + vertices * 0x40;
    skin[2] = 0x20;
    for (i = 0; i < influences; i++) {
        u32* in = (u32*) ((u8*) skin + skin[1] + i * 0x20);

        for (j = 0; j < 6; j++) {
            ((f32*) in)[j] = any(j < 3 ? 100 : 1);
        }
        in[6] = rnd() % 16 << 16;
        ((f32*) in)[7] = fraction();
    }
    memcpy(AT(LINES), skin, sizeof(skin));
    gekko.r[3] = LINES;
    gekko_call(&gekko, 0x80078538);
    fn_80078538(skin);
    differ("skinning", skin, LINES, sizeof(skin), round);
}

// JPEG ---------------------------------------------------------------------------------------------------------------

extern u8 fn_8003AB08(THPDecoder* dec);
extern u8 fn_8003B010(THPDecoder* dec);
extern void fn_8003BCE4(u8* out, u8* y, u8* u, u8* v, u8* alpha);
extern void fn_8003BD78(u8* out, u8* y, u8* u, u8* v, u8* alpha);
extern void fn_8003B9AC(void* out, void* y, void* u, void* v, u32 n);
extern void fn_8003BB30(void* out, void* y, void* u, void* v, u32 n);

// The transforms alone: with no blocks to decode (nblocks 0), the functions take the coefficients that are there.
static void idct(u32 round)
{
    static THPDecoder dec;
    static s16 blocks[8][64];
    static u8 picture[3][0x1000] __attribute__((aligned(32)));
    int tiled = round & 1, i, j, size = 1 << rnd() % 12;

    memset(&dec, 0, sizeof(dec));
    memset(picture, 0, sizeof(picture));
    memset(AT(WORK), 0, 0x800);
    for (i = 0; i < 256; i++) {
        dec.quant[i / 64][i % 64] = FLOAT(WORK + i * 4) = fraction() * 20 / 8;
    }
    for (i = 0; i < 8; i++) {
        for (j = 0; j < 64; j++) {
            // Rows that end in 0, 2, 4 or 7 zeros, which take different ways.
            int full = (i * 8 + j / 8 + round) % 4;

            blocks[i][j] = j % 8 < (full == 0 ? 1 : full == 1 ? 2 : full == 2 ? 4 : 8) ? (s32) any(size) : 0;
        }
        dec.blocks[i] = (u8*) blocks[i];
        WORD(WORK + 0x750 + i * 4) = SAMPLES + i * 128;
    }
    memcpy(AT(SAMPLES), blocks, sizeof(blocks));
    memset(AT(LINES), 0, sizeof(picture));
    dec.numComp = *(u8*) AT(WORK + 0x41C) = 3;
    dec.maxV = *(u8*) AT(WORK + 0x41B) = 2;
    dec.mcux = *(u16*) AT(WORK + 0x7A0) = 1;
    dec.mcuy = *(u16*) AT(WORK + 0x7A4) = 2;
    for (i = 0; i < 3; i++) {
        ThpComp* c = &dec.comps[i];
        u32 at = WORK + 0x6C0 + i * 0x30;

        c->v = *(u8*) AT(at + 2) = i == 0 ? 2 : 1;
        c->tq = *(u8*) AT(at + 3) = i;
        c->w8 = WORD(at + 8) = 32;
        c->dest = picture[i];
        WORD(at + 0x14) = LINES + i * sizeof(picture[0]);
        c->hs = c->vs = WORD(at + 0x18) = WORD(at + 0x1C) = i == 0 ? 2 : 1;
        c->hpix = WORD(at + 0x24) = i == 0 ? 16 : 8;
    }
    gekko.r[3] = WORK;
    gekko_call(&gekko, tiled ? 0x8003B010 : 0x8003AB08);
    i = tiled ? fn_8003B010(&dec) : fn_8003AB08(&dec);
    CHECK(i == (gekko.r[3] & 0xFF));
    differ(tiled ? "tiled picture" : "picture", picture, LINES, sizeof(picture), round);
}

// The whole decoder, with the pictures of Mute City's screens.
#define ARCHIVE 0x81600000u
#define PLANES 0x81100000u
static u32 archive_size, archive_at;
extern int fn_8003BE1C(void* data, void* info);
extern int fn_8003C1A4(void* handle, u8* status, void* work, void* data, void* info);
extern void fn_8003CE74(void* handle, u8* out, u8 alpha);

// What the decoder calls besides: the performance monitor and the cache.
void PPCMtmmcr0(u32 value) {}
void PPCMtmmcr1(u32 value) {}
u32 PPCMfpmc1(void) { return 0; }
u32 PPCMfpmc2(void) { return 0; }
u32 PPCMfpmc3(void) { return 0; }
u32 PPCMfpmc4(void) { return 0; }
void DCStoreRange(void* start, u32 size) {}
u32 GXGetTexBufferSize(u16 width, u16 height, u32 format, u8 mipmap, u8 max_lod) { return width * height * 4; }

static void jpeg(u32 round)
{
    static u8 work[0x4000] __attribute__((aligned(32))), out[0x10000] __attribute__((aligned(32)));
    static u8 theirs[0x10000];
    u32 info[2], handle[2], i, bad = 0, first = 0;
    u8 status = 0, *data;

    if (round >= 6) {
        return;
    }
    while (archive_at + 3 < archive_size && (WORD(ARCHIVE + archive_at) >> 8) != 0xFFD8FF) {
        archive_at += 4;
    }
    data = AT(ARCHIVE + archive_at);
    CHECK(archive_at + 3 < archive_size);
    memset(out, 0, sizeof(out));
    CHECK(fn_8003BE1C(data, info) == 1);
    CHECK(info[0] == 0x00800080);
    CHECK(fn_8003C1A4(handle, &status, work, data, info) == 1);
    fn_8003CE74(handle, out, 0xFF);

    gekko.r[3] = ARCHIVE + archive_at;
    gekko.r[4] = LINES;
    gekko_call(&gekko, 0x8003BE1C);
    CHECK(gekko.r[3] == 1);
    gekko.r[3] = LINES + 0x20;
    gekko.r[4] = LINES + 0x40;
    gekko.r[5] = WORK;
    gekko.r[6] = ARCHIVE + archive_at;
    gekko.r[7] = LINES;
    gekko_call(&gekko, 0x8003C1A4);
    CHECK(gekko.r[3] == 1);
    gekko.r[3] = LINES + 0x20;
    gekko.r[4] = PLANES;
    gekko.r[5] = 0xFF;
    gekko_call(&gekko, 0x8003CE74);
    memcpy(theirs, AT(PLANES), sizeof(theirs));
    for (i = 0; i < sizeof(out); i++) {
        if (out[i] != theirs[i] && bad++ == 0) {
            first = i;
        }
    }
    if (bad != 0) {
        printf("JPEG picture %u: %u bytes differ, the first at %#x: %02X, not %02X\n", round, bad, first, out[first],
               theirs[first]);
        failures++;
    }
    archive_at += 4;
}

static void colours(u32 round)
{
    static u8 in[4][64], out[0x100] __attribute__((aligned(4)));
    int i, n, bad = 0;

    for (i = 0; i < 256; i++) {
        in[i / 64][i % 64] = rnd() >> 24;
    }
    memcpy(AT(SAMPLES), in, sizeof(in));
    for (n = 0; n < 4; n++) {
        memset(out, 0, sizeof(out));
        memset(AT(LINES), 0, sizeof(out));
        gekko.r[3] = LINES + (n < 2 ? 0 : 2);  // The last two add 2 to each pointer first.
        for (i = 0; i < 4; i++) {
            gekko.r[4 + i] = SAMPLES + i * 64;
        }
        if (n < 2) {
            gekko_call(&gekko, n ? 0x8003BD78 : 0x8003BCE4);
            (n ? fn_8003BD78 : fn_8003BCE4)(out, in[0], in[1], in[2], in[3]);
        } else {
            gekko.r[7] = 16;
            gekko_call(&gekko, n == 2 ? 0x8003B9AC : 0x8003BB30);
            (n == 2 ? fn_8003B9AC : fn_8003BB30)(out + 2, in[0], in[1], in[2], 16);
        }
        bad |= differ(n == 0 ? "colours 4:2:0" : n == 1 ? "colours 4:4:4" : n == 2 ? "merge 4" : "merge 2", out, LINES,
                      sizeof(out), round);
    }
}

// The movie player's converters from YCbCr 4:2:0 to a texture. The module's sections: 1 is the code.
#define MODULE 0x81200000u
#define TEXTURE 0x81140000u
#define TABLES 0x81180000u
static u32 module[32];
void CFT_Ycc420plnToArgb8888Init(void);

static void movie(u32 round)
{
    static CFTArgbTable table;
    static u8 texture[0x10000] __attribute__((aligned(32)));
    CFTYcc420Planar src;
    CFTArgb8888Output dst;
    int with_table = round & 1;
    u32 i;

    memset(&src, 0, sizeof(src));
    memset(&dst, 0, sizeof(dst));
    src.y_stride = 8 + rnd() % 56;
    src.cb_stride = src.cr_stride = src.y_stride / 2 + rnd() % 5;
    dst.plane.height = 4 + rnd() % 40;
    dst.plane.pitch = src.y_stride + rnd() % 20;
    dst.plane.width = src.y_stride;
    for (i = 0; i < 0x6000; i += 4) {
        WORD(PLANES + i) = rnd() << 16 | rnd() >> 16;
    }
    src.y = AT(PLANES);
    src.cb = AT(PLANES + 0x2000);
    src.cr = AT(PLANES + 0x4000);
    dst.plane.pixels = (void*) texture;
    if (round == 0) {
        // The original's own tables, then the port's.
        gekko_call(&gekko, module[1] + 0x3D624);
        CFT_Ycc420plnToArgb8888Init();
        for (i = 0; i < 3 * 256 * 4; i++) {
            ((f32*) &table)[i] = FLOAT(TABLES + i * 4) = any(300);
        }
    }
    memset(texture, 0x55, sizeof(texture));
    memset(AT(TEXTURE), 0x55, sizeof(texture));
    WORD(LINES + 0x00) = PLANES;
    WORD(LINES + 0x04) = PLANES + 0x2000;
    WORD(LINES + 0x08) = PLANES + 0x4000;
    WORD(LINES + 0x0C) = src.y_stride;
    WORD(LINES + 0x10) = src.cb_stride;
    WORD(LINES + 0x14) = src.cr_stride;
    WORD(LINES + 0x20) = TEXTURE;
    WORD(LINES + 0x24) = dst.plane.width;
    WORD(LINES + 0x28) = dst.plane.height;
    WORD(LINES + 0x2C) = dst.plane.pitch;
    gekko.r[3] = LINES;
    gekko.r[4] = LINES + 0x20;
    gekko.r[5] = TABLES;
    gekko_call(&gekko, module[1] + (with_table ? 0x3CB74 : 0x3D144));
    if (with_table) {
        fn_12_3CB74(&src, &dst, &table);
    } else {
        fn_12_3D144(&src, &dst);
    }
    differ(with_table ? "movie picture with a table" : "movie picture", texture, TEXTURE, sizeof(texture), round);
}

int main(int argc, char** argv)
{
    static void (*const tests[])(u32) = { crosstalk, chorus, skinning, idct, colours, movie, jpeg };
    u32 i, round;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 2 || gekko_load(argv[1]) != 0 ||
        gekko_load_rel(argv[1], "fze.movie_module.rel", MODULE, module) != 0 ||
        (archive_size = gekko_load_file(argv[1], "compo.arc", ARCHIVE)) == 0) {
        return 1;
    }
    // The registers as the decoder sets them; the other kernels use only the first.
    gekko.gqr[2] = 0x00040004;
    gekko.gqr[5] = 0x00070007;
    gekko.gqr[6] = 0x3D043D04;
    gekko.gqr[7] = 0x01040104;
    for (i = 0; i < 2; i++) {
        int before = failures;

        for (round = 0; round < 40 && failures < before + 3; round++) {
            reverb(i, round);
        }
    }
    for (i = 0; i < 7; i++) {
        int before = failures;

        for (round = 0; round < 400 && failures < before + 4; round++) {
            tests[i](round);
        }
    }
    printf("reverbs, cross talk, chorus, skinning, JPEG transforms, colours and pictures, movie pictures\n");
    finish();
    return 0;
}
