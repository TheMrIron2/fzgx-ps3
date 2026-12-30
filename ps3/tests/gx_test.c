// Host test (qemu-ppc64) of the SDK's GX library over ps3/gx: the GP must see the library's shadow registers,
// the draws as written, display lists, EFB copies, textures, tokens and draw done.
#include <malloc.h>
#include <pthread.h>

#include "../gx/fe_facing.h"
#include "../gx/fe_sort.h"
#include "../gx/pool.h"
#include "../gx/fifo.h"
#include "../gx/gp.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "gx_api.h"
#include "test_host.h"

#define ARENA_SIZE (16 << 20)
// Small, so the stream test wraps it many times and some draws are larger than the ring.
#define RING_SIZE 0x10000
#define TIMEOUT_SECONDS 120

static u8* arena;
static u32 arena_used;

static struct {
    u32 draws, vertices;
    u64 hash;
    int prim, vat;
    u32 count;
    u8 data[4096];
    u32 size;
    u32 efb_copies, tlut_loads, tex_invalidates, finishes;
} rec;

static volatile u32 token_seen;
static volatile int token_calls;
static volatile int draw_done_calls;

static void check(int ok, const char* what, u32 got, u32 want)
{
    if (!ok) {
        failures++;
        printf("FAIL %s: got 0x%08x, want 0x%08x\n", what, got, want);
    }
}

static void check_eq(const char* what, u32 got, u32 want)
{
    check(got == want, what, got, want);
}

static void* arena_alloc(u32 size)
{
    void* p = arena + arena_used;

    arena_used += (size + 31) & ~31u;
    return p;
}

static u64 fnv(u64 h, const u8* p, u32 n)
{
    while (n-- != 0) {
        h = (h ^ *p++) * 0x100000001B3ull;
    }
    return h;
}

static void rec_draw(GpState* s, int prim, int vat, u32 count, const u8* data)
{
    u32 size = count * gp_vertex_size(s, vat);

    rec.draws++;
    rec.vertices += count;
    rec.hash = fnv(rec.hash, data, size);
    rec.prim = prim;
    rec.vat = vat;
    rec.count = count;
    rec.size = size;
    memcpy(rec.data, data, size < sizeof(rec.data) ? size : sizeof(rec.data));
}

static void rec_efb_copy(GpState* s)
{
    rec.efb_copies++;
}

static void rec_tlut_load(GpState* s)
{
    rec.tlut_loads++;
}

static void rec_tex_invalidate(GpState* s)
{
    rec.tex_invalidates++;
}

static void rec_finish(GpState* s)
{
    rec.finishes++;
}

static const GpBackend rec_backend = {
    rec_draw, rec_efb_copy, rec_tlut_load, rec_tex_invalidate, rec_finish,
};

static void* watchdog(void* arg)
{
    sleep(TIMEOUT_SECONDS);
    printf("FAIL: timeout after %d s\n", TIMEOUT_SECONDS);
    fflush(stdout);
    _exit(2);
    return NULL;
}

static u32 f2u(f32 f)
{
    u32 u;
    memcpy(&u, &f, 4);
    return u;
}

// A BP shadow in __GXData holds its register number in the top byte.
static void check_bp_shadow(const char* what, u32 shadow)
{
    GpState* s = gp_get_state();
    u32 reg = shadow >> 24;

    check_eq(what, s->bp[reg], shadow & 0xFFFFFF);
}

static void test_init_state(void)
{
    GpState* s = gp_get_state();
    char name[64];
    int i;

    // GXInit only shadows the VATs; GXBegin sends them (test_direct_draw).
    check_eq("VCD lo", s->vcd_lo, gx->vcdLo);
    check_eq("VCD hi", s->vcd_hi, gx->vcdHi);
    check_bp_shadow("genMode", gx->genMode);
    for (i = 0; i < 16; i++) {
        sprintf(name, "tevc %d", i);
        check_bp_shadow(name, gx->tevc[i]);
        sprintf(name, "teva %d", i);
        check_bp_shadow(name, gx->teva[i]);
    }
    for (i = 0; i < 8; i++) {
        sprintf(name, "tevKsel %d", i);
        check_bp_shadow(name, gx->tevKsel[i]);
        sprintf(name, "tref %d", i);
        check_bp_shadow(name, gx->tref[i]);
        sprintf(name, "suTs0 %d", i);
        check_bp_shadow(name, gx->suTs0[i]);
        sprintf(name, "suTs1 %d", i);
        check_bp_shadow(name, gx->suTs1[i]);
    }
    check_bp_shadow("iref", gx->iref);
    check_bp_shadow("suScis0", gx->suScis0);
    check_bp_shadow("suScis1", gx->suScis1);
    check_bp_shadow("cmode0", gx->cmode0);
    check_bp_shadow("cmode1", gx->cmode1);
    check_bp_shadow("zmode", gx->zmode);
    check_bp_shadow("lpSize", gx->lpSize);
    // XF: GXInit loads identity position, normal and texture matrices, and the viewport.
    check_eq("pos mtx 0 [0][0]", s->xf_mem[0], f2u(1.0f));
    check_eq("pos mtx 0 [1][1]", s->xf_mem[5], f2u(1.0f));
    check_eq("pos mtx 0 [2][3]", s->xf_mem[11], f2u(0.0f));
    check_eq("nrm mtx 0 [1][1]", s->xf_mem[XF_NRM_MTX + 4], f2u(1.0f));
    check_eq("viewport scale x", s->xf_regs[0x1A], f2u(gx->vpWd * 0.5f));
}

static void test_matrices_lights(void)
{
    f32 m[3][4], n[3][3];
    GXLightObj light;
    GXColor color = { 0x12, 0x34, 0x56, 0x78 };
    GpState* s;
    int i, j;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 4; j++) {
            m[i][j] = (f32) (i * 4 + j) + 0.5f;
        }
        for (j = 0; j < 3; j++) {
            n[i][j] = (f32) (i * 3 + j) - 7.25f;
        }
    }
    GXLoadPosMtxImm(m, GX_PNMTX3);
    GXLoadNrmMtxImm3x3(n, GX_PNMTX3);
    GXLoadTexMtxImm(m, GX_TEXMTX2, GX_MTX2x4);
    GXInitLightColor(&light, color);
    GXInitLightPos(&light, 1.0f, -2.0f, 3.5f);
    GXInitLightDir(&light, 0.0f, 1.0f, 0.0f);
    GXInitLightAttn(&light, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    GXLoadLightObjImm(&light, GX_LIGHT5);
    GXSetCurrentMtx(GX_PNMTX3);
    gp_fifo_sync();
    s = gp_get_state();
    for (i = 0; i < 12; i++) {
        // A matrix id is its row address: 4 words per row, 3 for normal matrices.
        check_eq("pos mtx 3", s->xf_mem[GX_PNMTX3 * 4 + i], f2u(m[i / 4][i % 4]));
        if (i < 8) {
            check_eq("tex mtx 2", s->xf_mem[GX_TEXMTX2 * 4 + i], f2u(m[i / 4][i % 4]));
        }
        if (i < 9) {
            check_eq("nrm mtx 3", s->xf_mem[XF_NRM_MTX + GX_PNMTX3 * 3 + i], f2u(n[i / 3][i % 3]));
        }
    }
    check_eq("light 5 colour", s->xf_mem[XF_LIGHTS + 5 * 16 + 3], 0x12345678);
    check_eq("light 5 pos y", s->xf_mem[XF_LIGHTS + 5 * 16 + 11], f2u(-2.0f));
    check_eq("light 5 pos z", s->xf_mem[XF_LIGHTS + 5 * 16 + 12], f2u(3.5f));
    check_eq("matindex A (CP)", s->matindex_a & 0x3F, GX_PNMTX3);
    check_eq("matindex A (XF)", s->xf_regs[0x18] & 0x3F, GX_PNMTX3);
}

static void test_direct_draw(void)
{
    static const u8 want[] = {
        0x3F, 0x80, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x40, 0x40, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44,
        0x01, 0x00, 0x00, 0xFF, 0xBF, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x20, 0x00, 0x00,
        0x55, 0x66, 0x77, 0x88, 0x00, 0x80, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x42, 0xC8, 0x00, 0x00,
        0xC0, 0x00, 0x00, 0x00, 0x99, 0xAA, 0xBB, 0xCC, 0x7F, 0xFF, 0x80, 0x00,
    };

    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_S16, 8);
    GXBegin(GX_TRIANGLES, GX_VTXFMT0, 3);
    GXPosition3f32(1.0f, 2.0f, 3.0f);
    GXColor1u32(0x11223344);
    GXTexCoord2s16(0x100, 0xFF);
    GXPosition3f32(-1.0f, 0.0f, 10.0f);
    GXColor1u32(0x55667788);
    GXTexCoord2s16(0x80, 0x40);
    GXPosition3f32(0.0f, 100.0f, -2.0f);
    GXColor1u32(0x99AABBCC);
    GXTexCoord2s16(0x7FFF, -0x8000);
    GXEnd();
    gp_fifo_sync();
    check_eq("direct prim", rec.prim, GP_TRIANGLES);
    check_eq("direct count", rec.count, 3);
    check_eq("direct vertex size", gp_vertex_size(gp_get_state(), 0), 20);
    check_eq("VAT A 0", gp_get_state()->vat_a[0], gx->vatA[0]);
    check_eq("VAT B 0", gp_get_state()->vat_b[0], gx->vatB[0]);
    check_eq("VAT C 0", gp_get_state()->vat_c[0], gx->vatC[0]);
    check(rec.size == sizeof(want) && memcmp(rec.data, want, sizeof(want)) == 0, "direct data", rec.size,
          sizeof(want));
}

static void test_indexed_draw(void)
{
    s16* pos = arena_alloc(64 * 6);
    u8* colors = arena_alloc(64 * 4);
    u16 i;

    for (i = 0; i < 64 * 3; i++) {
        pos[i] = (s16) (i * 3 - 100);
    }
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_PNMTXIDX, GX_DIRECT);
    GXSetVtxDesc(GX_VA_POS, GX_INDEX16);
    GXSetVtxDesc(GX_VA_NRM, GX_INDEX8);
    GXSetVtxDesc(GX_VA_CLR0, GX_INDEX8);
    GXSetVtxAttrFmt(GX_VTXFMT2, GX_VA_POS, GX_POS_XYZ, GX_S16, 4);
    GXSetVtxAttrFmt(GX_VTXFMT2, GX_VA_NRM, GX_NRM_XYZ, GX_S8, 6);
    GXSetVtxAttrFmt(GX_VTXFMT2, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetArray(GX_VA_POS, pos, 6);
    GXSetArray(GX_VA_CLR0, colors, 4);
    GXBegin(GX_TRIANGLESTRIP, GX_VTXFMT2, 4);
    for (i = 0; i < 4; i++) {
        GXMatrixIndex1u8(i * 3);
        GXPosition1x16(i + 60);
        GXNormal1x8(i);
        GXColor1x8(i * 2);
    }
    GXEnd();
    gp_fifo_sync();
    check_eq("indexed prim", rec.prim, GP_TRIANGLE_STRIP);
    check_eq("indexed vat", rec.vat, 2);
    check_eq("indexed vertex size", gp_vertex_size(gp_get_state(), 2), 5);
    check(rec.data[5] == 3 && rec.data[6] == 0 && rec.data[7] == 61 && rec.data[8] == 1 && rec.data[9] == 2,
          "indexed vertex 1", rec.data[7], 61);
    check(OSPhysicalToCached(gp_get_state()->array_base[0]) == pos, "position array", gp_get_state()->array_base[0], 0);
    check_eq("position stride", gp_get_state()->array_stride[0], 6);
    check(OSPhysicalToCached(gp_get_state()->array_base[2]) == colors, "colour array", gp_get_state()->array_base[2], 0);
}

static void test_display_list(void)
{
    u8* dl = arena_alloc(64);
    GpStats st0, st1;
    u32 n = 0, i;

    // VCD and VAT 0 as in test_direct_draw, with only the position.
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XY, GX_S8, 0);
    memset(dl, 0, 64);
    dl[n++] = 0xA0 | GX_VTXFMT1; // triangle fan
    dl[n++] = 0;
    dl[n++] = 5;
    for (i = 0; i < 10; i++) {
        dl[n++] = (u8) (i * 7);
    }
    // A BP write inside the list: the TEV konst register 3, RA half.
    dl[n++] = 0x61;
    dl[n++] = 0xE6;
    dl[n++] = 0x80;
    dl[n++] = 0x0A;
    dl[n++] = 0xBC;
    gp_get_stats(&st0);
    GXCallDisplayList(dl, 64);
    gp_fifo_sync();
    gp_get_stats(&st1);
    check_eq("display lists run", st1.display_lists - st0.display_lists, 1);
    check_eq("list prim", rec.prim, GP_TRIANGLE_FAN);
    check_eq("list count", rec.count, 5);
    check(rec.size == 10 && rec.data[9] == 63, "list data", rec.data[9], 63);
    check_eq("list konst 3", gp_get_state()->tev_konst[3][0], 0x800ABC);
}

static void test_tev_registers(void)
{
    GXColor c = { 0x10, 0x20, 0x30, 0x40 };
    GXColor k = { 0xA0, 0xB0, 0xC0, 0xD0 };
    GpState* s;

    GXSetTevColor(GX_TEVREG1, c);
    GXSetTevKColor(GX_KCOLOR1, k);
    gp_fifo_sync();
    s = gp_get_state();
    // RA half: alpha in bits 12-19, red in 0-7; BG half: green in 12-19, blue in 0-7.
    check_eq("tev reg 1 RA", s->tev_color[2][0] & 0xFFFFF, 0x40010);
    check_eq("tev reg 1 BG", s->tev_color[2][1] & 0xFFFFF, 0x20030);
    check_eq("konst 1 RA", s->tev_konst[1][0] & 0xFFFFF, 0xD00A0);
    check_eq("konst 1 BG", s->tev_konst[1][1] & 0xFFFFF, 0xB00C0);
}

static void test_depth_mode(void)
{
    u32 generation;

    GXSetZCompLoc(GX_TRUE);
    gp_fifo_sync();
    generation = gp_get_state()->tev_gen;
    GXSetZCompLoc(GX_FALSE);
    gp_fifo_sync();
    check_eq("late depth invalidates TEV", gp_get_state()->tev_gen, generation + 1);
    generation = gp_get_state()->tev_gen;
    GXSetZCompLoc(GX_TRUE);
    gp_fifo_sync();
    check_eq("early depth invalidates TEV", gp_get_state()->tev_gen, generation + 1);
    GXSetZCompLoc(GX_TRUE);
    gp_fifo_sync();
    check_eq("same depth keeps TEV", gp_get_state()->tev_gen, generation + 1);
}

static void test_textures_copies(void)
{
    u8* tex = arena_alloc(64 * 64 * 4);
    u8* lut = arena_alloc(256 * 2);
    u8* xfb = arena_alloc(640 * 480 * 2);
    GXTexObj obj;
    GXTlutObj tlut;
    GpState* s;

    GXInitTexObj(&obj, tex, 64, 64, GX_TF_RGBA8, GX_REPEAT, GX_CLAMP, GX_FALSE);
    GXLoadTexObj(&obj, GX_TEXMAP3);
    GXInitTlutObj(&tlut, lut, GX_TL_RGB565, 256);
    GXLoadTlut(&tlut, GX_TLUT2);
    GXInvalidateTexAll();
    GXSetDispCopySrc(0, 0, 640, 480);
    GXSetDispCopyDst(640, 480);
    GXCopyDisp(xfb, GX_TRUE);
    gp_fifo_sync();
    s = gp_get_state();
    check(OSPhysicalToCached((s->bp[0x97] & 0xFFFFFF) << 5) == tex, "texmap 3 image", s->bp[0x97], 0);
    check_eq("texmap 3 size", s->bp[0x8B] & 0xFFFFF, (63 << 10) | 63);
    check(OSPhysicalToCached((s->bp[0x64] & 0xFFFFFF) << 5) == lut, "TLUT address", s->bp[0x64], 0);
    check_eq("TLUT loads", rec.tlut_loads, 1);
    check(rec.tex_invalidates >= 1, "texture invalidates", rec.tex_invalidates, 1);
    check_eq("EFB copies", rec.efb_copies, 1);
    check(OSPhysicalToCached((s->bp[0x4B] & 0xFFFFFF) << 5) == xfb, "XFB address", s->bp[0x4B], 0);
    check_eq("copy size", s->bp[0x4A], (479 << 10) | 639);
}

static void token_callback(u16 token)
{
    token_seen = token;
    token_calls++;
}

static void draw_done_callback(void)
{
    draw_done_calls++;
}

static void test_sync(void)
{
    int i;

    GXSetDrawSyncCallback(token_callback);
    GXSetDrawSync(0x1234);
    for (i = 0; i < 5000 && token_calls == 0; i++) {
        usleep(1000);
    }
    check_eq("token callbacks", token_calls, 1);
    check_eq("token", token_seen, 0x1234);
    check_eq("GXReadDrawSync", GXReadDrawSync(), 0x1234);
    GXSetDrawDoneCallback(draw_done_callback);
    for (i = 0; i < 100; i++) {
        GXDrawDone();
    }
    check_eq("draw done callbacks", draw_done_calls, 100);
    check(rec.finishes >= 101, "backend finishes", rec.finishes, 101);
}

// Random draws through the small ring; the GP's hash of every vertex must match the one written.
static void test_stream(void)
{
    u64 hash = 0xCBF29CE484222325ull;
    u32 seed = 12345, draws = 0, vertices = 0, i, v;
    GpStats st;

    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT4, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT4, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    gp_fifo_sync();
    rec.hash = hash;
    rec.draws = 0;
    rec.vertices = 0;
    for (i = 0; i < 3000; i++) {
        u32 count;

        seed = seed * 1103515245 + 12345;
        // Every 500th draw is larger than the ring.
        count = i % 500 == 499 ? 6000 : 4 * (1 + (seed >> 16) % 100);
        GXBegin(GX_QUADS, GX_VTXFMT4, (u16) count);
        for (v = 0; v < count; v++) {
            u8 bytes[16];
            f32 x = (f32) (i * 1000 + v), y = (f32) seed, z = -0.5f;
            u32 c = seed ^ v;

            GXPosition3f32(x, y, z);
            GXColor1u32(c);
            memcpy(bytes, &x, 4);
            memcpy(bytes + 4, &y, 4);
            memcpy(bytes + 8, &z, 4);
            memcpy(bytes + 12, &c, 4);
            hash = fnv(hash, bytes, 16);
        }
        GXEnd();
        draws++;
        vertices += count;
    }
    gp_fifo_sync();
    gp_get_stats(&st);
    check_eq("stream draws", rec.draws, draws);
    check_eq("stream vertices", rec.vertices, vertices);
    check(rec.hash == hash, "stream hash", (u32) rec.hash, (u32) hash);
    check_eq("unknown opcodes", st.unknown_opcodes, 0);
    check_eq("bad addresses", st.bad_addresses, 0);
}

// Random blocks: each keeps its bytes until it is freed, and when all are freed the pool is one block again.
static void test_pool(void)
{
    enum { SIZE = 1 << 20, LIVE = 500 };
    struct {
        u32 at, size;
    } live[LIVE] = { { 0, 0 } };
    Pool p;
    u32 seed = 1, i, k, taken = 0, full = 0, bad = 0;

    pool_init(&p, memalign(128, SIZE), SIZE);
    for (k = 0; k < 100000; k++) {
        seed = seed * 1664525u + 1013904223u;
        i = (seed >> 8) % LIVE;
        if (live[i].size != 0) {
            for (u32 n = 0; n < live[i].size; n++) {
                bad += p.mem[live[i].at + n] != (u8) i;
            }
            pool_give(&p, live[i].at);
            live[i].size = 0;
            continue;
        }
        live[i].size = 1 + (seed >> 16) % ((seed & 0x40) ? 0x4000 : 0x200);
        live[i].at = pool_take(&p, live[i].size);
        if (live[i].at == POOL_NONE) {
            live[i].size = 0;
            full++;
            continue;
        }
        taken++;
        bad += live[i].at % POOL_ALIGN != 0 || live[i].at + live[i].size > SIZE;
        memset(p.mem + live[i].at, (int) i, live[i].size);
    }
    for (i = 0; i < LIVE; i++) {
        if (live[i].size != 0) {
            pool_give(&p, live[i].at);
        }
    }
    check_eq("pool: wrong bytes", bad, 0);
    check_eq("pool: bytes left", p.used, 0);
    check_eq("pool: one free block", pool_at(&p, p.first_free)->size, SIZE);
    check_eq("pool: it was full at times", full != 0 && taken > 10000, true);
    free(p.mem);
}

static float rndf(u32* seed, float from, float to)
{
    *seed = *seed * 1664525u + 1013904223u;
    return from + (to - from) * (float) ((*seed ^ *seed >> 15) & 0xFFFFFF) / 16777216.0f;
}

// Random boxes and views: no point of a box that is called unseen may be in the scissor's pixels, worked out in doubles.
static void test_unseen(void)
{
    u32 seed = 7, k, i, j, n, unseen = 0, visible = 0, wrong = 0;

    for (k = 0; k < 200000; k++) {
        u32 xf[0x58] = { 0 }, m[12] __attribute__((aligned(16))), c0, c1, out;
        const bool ortho = rndf(&seed, 0, 1) < 0.3f;
        const float far = rndf(&seed, 0, 1) < 0.5f ? 30.0f : 3000.0f;
        const int x0 = 342 + (int) rndf(&seed, 0, 600), y0 = 342 + (int) rndf(&seed, 0, 400);
        const int x1 = x0 + (int) rndf(&seed, 0, 640), y1 = y0 + (int) rndf(&seed, 0, 448);
        float center[4] __attribute__((aligned(16))) = { 0 }, half[4] __attribute__((aligned(16))) = { 0 };
        double mf[12], p[6];
        bool in = false;
        FeView v;

        for (i = 0; i < 12; i++) {
            float f = i % 4 == 3 ? rndf(&seed, -far, far) : rndf(&seed, -2, 2);

            m[i] = f2u(f);
            mf[i] = f;
        }
        for (i = 0; i < 3; i++) {
            center[i] = rndf(&seed, -far, far) * 0.3f;
            half[i] = rndf(&seed, 0, far * 0.2f);
        }
        xf[0x1A] = f2u(rndf(&seed, 10, 400));
        xf[0x1B] = f2u(-rndf(&seed, 10, 300));
        xf[0x1D] = f2u(rndf(&seed, 342, 1100));
        xf[0x1E] = f2u(rndf(&seed, 342, 900));
        for (i = 0; i < 4; i++) {
            xf[0x20 + i] = f2u(ortho ? (i & 1 ? rndf(&seed, -1, 1) : 1.0f / rndf(&seed, 3, far)) :
                                       (i & 1 ? rndf(&seed, -0.2f, 0.2f) : rndf(&seed, 0.5f, 4)));
            p[i] = fe_float(xf[0x20 + i]);
        }
        xf[0x26] = ortho;
        c0 = (u32) x0 << 12 | (u32) y0;
        c1 = (u32) x1 << 12 | (u32) y1;
        fe_view(&v, xf, c0, c1);
        out = fe_outside(&v, center, half, m);
        for (n = 0; n < 64 && !in; n++) {
            double at[3], eye[3], w, x, y;

            for (j = 0; j < 3; j++) {
                at[j] = center[j] + half[j] * (n < 8 ? ((n >> j) & 1 ? 1.0 : -1.0) : (double) rndf(&seed, -1, 1));
            }
            for (i = 0; i < 3; i++) {
                eye[i] = mf[4 * i] * at[0] + mf[4 * i + 1] * at[1] + mf[4 * i + 2] * at[2] + mf[4 * i + 3];
            }
            w = ortho ? 1.0 : -eye[2];
            x = p[0] * eye[0] + p[1] * (ortho ? 1.0 : eye[2]);
            y = p[2] * eye[1] + p[3] * (ortho ? 1.0 : eye[2]);
            if (w > 0) {
                x = x / w * fe_float(xf[0x1A]) + fe_float(xf[0x1D]);
                y = y / w * fe_float(xf[0x1B]) + fe_float(xf[0x1E]);
                in = x >= x0 && x <= x1 + 1 && y >= y0 && y <= y1 + 1;
            }
        }
        unseen += out != 0;
        visible += in;
        wrong += out != 0 && in;
    }
    printf("unseen: of 200000 boxes %u unseen, %u with a point in the picture\n", unseen, visible);
    check_eq("boxes called unseen that are in the picture", wrong, 0);
    check_eq("both kinds of boxes", unseen > 10000 && visible > 10000, true);
}

// Random patches of triangles, flat to very bent, and matrices, some of which mirror: when a patch is called away, none of its
// triangles may show the side that is drawn, worked out in doubles.
static void test_away(void)
{
    u32 seed = 23, k, i, j, t, called = 0, really = 0, wrong = 0;

    for (k = 0; k < 200000; k++) {
        enum { TRIANGLES = 6 };
        const float size = rndf(&seed, 0, 1) < 0.5f ? 1.0f : 300.0f, bent = k % 3 == 0 ? 0.0f : rndf(&seed, 0, 1) * size;
        const float away = size * (k % 2 ? 4.0f : 40.0f), slope[2] = { rndf(&seed, -2, 2), rndf(&seed, -2, 2) };
        const u32 cull = 1 + (k >> 4) % 2;
        float at[3 * TRIANGLES][3], lo[3], hi[3], center[4] __attribute__((aligned(16))) = { 0 };
        double mf[12];
        u32 xf[0x58] = { 0 }, m[12] __attribute__((aligned(16))), shown = 0;
        u16 idx[3 * TRIANGLES];
        FeFacing f;
        bool out;

        for (i = 0; i < 3 * TRIANGLES; i++) {
            const float around = 2.1f * (float) (i % 3) + rndf(&seed, 0, 1);

            // Each goes round the same way.
            if (i % 3 == 0) {
                at[i][0] = rndf(&seed, -size, size);
                at[i][1] = rndf(&seed, -size, size);
            } else {
                at[i][0] = at[i - i % 3][0] + cosf(around) * size;
                at[i][1] = at[i - i % 3][1] + sinf(around) * size;
            }
            at[i][2] = slope[0] * at[i][0] + slope[1] * at[i][1] + rndf(&seed, -bent, bent);
            idx[i] = (u16) i;
            for (j = 0; j < 3; j++) {
                lo[j] = i == 0 || at[i][j] < lo[j] ? at[i][j] : lo[j];
                hi[j] = i == 0 || at[i][j] > hi[j] ? at[i][j] : hi[j];
            }
        }
        for (j = 0; j < 3; j++) {
            center[j] = 0.5f * (lo[j] + hi[j]);
        }
        for (i = 0; i < 12; i++) {
            const float v = i % 4 == 3 ? rndf(&seed, -away, away) : rndf(&seed, -2, 2);

            m[i] = f2u(v);
            mf[i] = v;
        }
        xf[0x1A] = f2u(rndf(&seed, 10, 400));
        xf[0x1B] = f2u(rndf(&seed, 10, 300) * (k % 7 == 0 ? 1.0f : -1.0f));
        xf[0x20] = f2u(rndf(&seed, 0.5f, 4) * (k % 11 == 0 ? -1.0f : 1.0f));
        xf[0x22] = f2u(rndf(&seed, 0.5f, 4));
        out = fe_facing(&f, at[0], idx, 3 * TRIANGLES, center) && fe_away(&f, center, m, xf, cull);
        for (t = 0; t < TRIANGLES; t++) {
            double x[3], y[3], w[3], turn;

            for (j = 0; j < 3; j++) {
                double eye[3];

                for (i = 0; i < 3; i++) {
                    eye[i] = mf[4 * i] * at[3 * t + j][0] + mf[4 * i + 1] * at[3 * t + j][1] + mf[4 * i + 2] * at[3 * t + j][2] + mf[4 * i + 3];
                }
                w[j] = -eye[2];
                x[j] = eye[0] * fe_float(xf[0x20]) * fe_float(xf[0x1A]);
                y[j] = eye[1] * fe_float(xf[0x22]) * fe_float(xf[0x1B]);
            }
            // The screen's y goes down: positive is clockwise. With a w for each corner it holds behind the eye too.
            turn = x[0] * (y[1] * w[2] - y[2] * w[1]) - y[0] * (x[1] * w[2] - x[2] * w[1]) + w[0] * (x[1] * y[2] - x[2] * y[1]);
            shown += cull == 1 ? turn > 0 : turn < 0;
        }
        called += out;
        really += shown == 0;
        wrong += out && shown != 0;
    }
    printf("away: of 200000 patches %u show nothing, %u called away\n", really, called);
    check_eq("patches called away that show a triangle", wrong, 0);
    check_eq("patches called away", called > really / 2, true);
}

// Random boxes, hollow or not, turned and scaled, near the eye or around it: no point of one is outside of its range. And parts that may
// change places are farther apart than the depth buffer rounds.
static void test_ranges(void)
{
    u32 seed = 11, k, i, j, n, wrong = 0, apart = 0, around = 0, order = 0, swaps = 0;

    for (k = 0; k < 100000; k++) {
        const float far = rndf(&seed, 0, 1) < 0.5f ? 50.0f : 20000.0f, turn = rndf(&seed, 0, 6.28f), lean = rndf(&seed, 0, 6.28f);
        const float c = cosf(turn), s = sinf(turn), a = cosf(lean), b = sinf(lean), hollow = rndf(&seed, 0, 1) < 0.5f ? rndf(&seed, 0, 1) : 0.0f;
        const float r[9] = { c, -s * a, s * b, s, c * a, -c * b, 0, b, a };
        const bool bent = rndf(&seed, 0, 1) < 0.1f;
        float center[3], half[3], scale[3], mf[12];
        u32 m[12];
        FePart got;

        for (j = 0; j < 3; j++) {
            scale[j] = (j != 0 && k % 3 != 0 ? scale[0] : rndf(&seed, 0.1f, 3)) * (j == 2 && k % 5 == 0 ? -1.0f : 1.0f);
            center[j] = rndf(&seed, -far, far) * 0.3f;
            half[j] = rndf(&seed, 0, far * 0.4f);
        }
        for (i = 0; i < 12; i++) {
            mf[i] = i % 4 == 3 ? rndf(&seed, -far, far) * (k % 2 ? 0.1f : 2.0f) : r[i / 4 * 3 + i % 4] * scale[i % 4] + (bent ? rndf(&seed, -1, 1) : 0.0f);
        }
        // Often the eye is near the middle.
        for (i = 0; i < 3 && k % 4 == 1; i++) {
            mf[4 * i + 3] = rndf(&seed, -far, far) * 0.02f - mf[4 * i] * center[0] - mf[4 * i + 1] * center[1] - mf[4 * i + 2] * center[2];
        }
        for (i = 0; i < 12; i++) {
            m[i] = f2u(mf[i]);
        }
        fe_part(&got, center, half, hollow * fmaxf(half[0], fmaxf(half[1], half[2])), m);
        for (n = 0; n < 40; n++) {
            double at[3], off = 0, d = 0;

            for (j = 0; j < 3; j++) {
                at[j] = half[j] * (n < 8 ? ((n >> j) & 1 ? 1.0 : -1.0) : (double) rndf(&seed, -1, 1));
                off += at[j] * at[j];
            }
            if (sqrt(off) < hollow * fmaxf(half[0], fmaxf(half[1], half[2]))) {
                continue;
            }
            for (i = 0; i < 3; i++) {
                double e = mf[4 * i + 3];

                for (j = 0; j < 3; j++) {
                    e += (double) mf[4 * i + j] * (center[j] + at[j]);
                }
                d += e * e;
            }
            d = sqrt(d);
            wrong += d < got.near || d > got.far;
        }
        apart += got.near > 0.0f;
        around += got.near > 0.0f && hollow > 0.0f && k % 4 == 1;
    }
    // Two parts that are apart: no two of their points on one line from the eye have the same depth of 24 bits. Such points are found
    // by taking one of each part and moving them onto each other's line where they are near each other.
    for (k = 0; k < 300000; k++) {
        const float zn = rndf(&seed, 0.05f, 2), zf = rndf(&seed, 200, 40000), size = rndf(&seed, 1, 1) * rndf(&seed, 1, zf * 0.3f);
        const double top = 16777215.0, p4 = -zn / ((double) zf - zn), p5 = -(double) zf * zn / ((double) zf - zn);
        u32 xf[0x58] = { 0 };
        float center[2][3], half[2][3], mf[2][12];
        FePart p[2];
        FeDepths d;

        xf[0x24] = f2u((float) p4);
        xf[0x25] = f2u((float) p5);
        xf[0x1C] = f2u((float) top);
        for (i = 0; i < 2; i++) {
            const float turn = rndf(&seed, 0, 6.28f), c = cosf(turn), s = sinf(turn);
            const float r[9] = { c, 0, s, 0, 1, 0, -s, 0, c };
            u32 m[12];

            for (j = 0; j < 12; j++) {
                mf[i][j] = j % 4 == 3 ? (j / 4 == 2 ? -rndf(&seed, 0, zf * 0.5f) : rndf(&seed, -size, size)) : r[j / 4 * 3 + j % 4];
                // The second is near the first.
                mf[i][j] = i == 1 && j % 4 == 3 ? mf[0][j] + rndf(&seed, -size, size) * 1.5f : mf[i][j];
                m[j] = f2u(mf[i][j]);
            }
            for (j = 0; j < 3; j++) {
                center[i][j] = 0.0f;
                half[i][j] = k % 3 == 0 && j == 1 ? 0.0f : rndf(&seed, 0, size);
            }
            fe_part(&p[i], center[i], half[i], 0.0f, m);
        }
        if (!fe_depths(&d, xf) || !fe_apart(&d, &p[0], &p[1])) {
            continue;
        }
        swaps++;
        for (n = 0; n < 16; n++) {
            double at[2][3] = { { 0 } }, z[2], off = 0, reach = 0;

            for (i = 0; i < 2; i++) {
                double b[3];

                for (j = 0; j < 3; j++) {
                    b[j] = half[i][j] * (n < 8 ? ((n >> j) & 1 ? 1.0 : -1.0) : (double) rndf(&seed, -1, 1));
                }
                for (j = 0; j < 3; j++) {
                    at[i][j] = mf[i][4 * j] * b[0] + mf[i][4 * j + 1] * b[1] + mf[i][4 * j + 2] * b[2] + mf[i][4 * j + 3];
                }
                z[i] = -at[i][2];
            }
            if (z[0] <= 0 || z[1] <= 0 || z[0] > zf || z[1] > zf) {
                continue;
            }
            // How far apart points of these two depths would be with the same number: both must be farther apart than that.
            for (j = 0; j < 3; j++) {
                off += (at[0][j] - at[1][j]) * (at[0][j] - at[1][j]);
            }
            reach = 2.0 * z[0] * z[1] / (top * -p5);
            order += sqrt(off) < reach;
        }
    }
    printf("parts: of 100000 boxes %u are apart from the eye, %u around it; of 300000 pairs %u may change places\n", apart, around, swaps);
    check_eq("points outside of their range", wrong, 0);
    check_eq("parts that may change places but can meet", order, 0);
    check_eq("all kinds of ranges", apart > 10000 && around > 500 && swaps > 10000, true);
}

int main(void)
{
    pthread_t dog;
    void* fifo;
    GpStats st;

    pthread_create(&dog, NULL, watchdog, NULL);
    ps3_intr_init();
    arena = memalign(32, ARENA_SIZE);
    if (arena == NULL || !ps3_mem_add_region(arena, ARENA_SIZE)) {
        printf("FAIL: arena\n");
        return 1;
    }
    gp_init(&rec_backend, RING_SIZE);
    fifo = arena_alloc(0x40000);
    GXInit(fifo, 0x40000);
    GXFlush();
    gp_fifo_sync();
    gp_get_stats(&st);
    check_eq("GXInit unknown opcodes", st.unknown_opcodes, 0);
    test_init_state();
    test_matrices_lights();
    test_direct_draw();
    test_indexed_draw();
    test_display_list();
    test_tev_registers();
    test_depth_mode();
    test_textures_copies();
    test_sync();
    test_stream();
    test_pool();
    test_unseen();
    test_away();
    test_ranges();
    gp_get_stats(&st);
    printf("GP: %u commands, %u draws, %u vertices, %u display lists\n", st.commands, st.draws, st.vertices,
           st.display_lists);
    printf("%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
