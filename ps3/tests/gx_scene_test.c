// Host test (qemu-ppc64) of the RSX backend: the GX test frame through the GP thread, the backend and the software
// RSX. Writes the presented frames as PPM files and checks a few pixels.
#include <malloc.h>

#include "../gx/backend.h"
#include "../gx/fifo.h"
#include "../gx/gp.h"
#include "../gx/listjob.h"
#include "../gx/rsxdev.h"
#include "../gx/texdec.h"
#include "../gx/texjob.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "gx_api.h"
#include "gx_scene.h"
#include "test_host.h"

#define ARENA_SIZE (24 << 20)
#define FIFO_SIZE 0x40000

void soft_set_dump(const char* prefix);
const u32* soft_screen(void);
extern u32 soft_draws, soft_pixels, soft_width, soft_height;
uint32_t soft_texel(const DevTexture* t, uint32_t x, uint32_t y);

// Expects the screen pixel at (x, y) within tol of rgb.
static void expect(const char* what, u32 x, u32 y, u32 rgb, int tol)
{
    u32 p = soft_screen()[y * 640 + x];
    int k;

    for (k = 0; k < 3; k++) {
        int a = (int) ((p >> (16 - 8 * k)) & 0xFF), b = (int) ((rgb >> (16 - 8 * k)) & 0xFF);

        if (a - b > tol || b - a > tol) {
            printf("FAIL %s: pixel (%u, %u) is %06x, want %06x\n", what, x, y, p & 0xFFFFFF, rgb);
            failures++;
            return;
        }
    }
}

static u32 next_random(void)
{
    static u32 r = 1;

    r = r * 1664525 + 1013904223;
    return r >> 8;
}

static u16 job_cells[16];
static u32 job_parts;

static void part_done(u32 tag, const ListDone* done)
{
    u32 i;

    failures += tag != 7;
    for (i = 0; i < 16; i++) {
        job_cells[i] |= done->sum.cells[i];
    }
    job_parts++;
}

// Textures as the spare SPUs make them, in parts, against each level made in one go: every texel, the clear cells, and whether it is
// opaque.
static void check_tex_job(void)
{
    static const u16 sizes[][3] = { { 128, 64, 8 }, { 64, 256, 9 }, { 256, 256, 9 }, { 1024, 64, 2 }, { 512, 256, 10 },
                                    { 432, 432, 1 }, { 100, 84, 1 }, { 720, 200, 1 },
                                    { 32, 32, 6 }, { 8, 128, 8 }, { 4, 4, 3 }, { 1, 2, 2 }, { 20, 36, 1 }, { 256, 32, 9 } };
    static const u32 fmts[] = { TF_I4, TF_I8, TF_IA4, TF_IA8, TF_RGB565, TF_RGB5A3, TF_RGBA8, TF_CMPR };
    const u32 most = 1024 * 1024;
    u32 *src = memalign(32, most * 4 / 3 + 64), *out = memalign(128, most * 4 / 3 + 128), *want = memalign(128, most * 4 / 3 + 128);
    static u16 tlut[256];
    static TexPlan p;
    u32 f, z, set, i, k, jobs = 0, bad = 0, clears = 0, opaques = 0, careful = 0;

    for (i = 0; i < 256; i++) {
        tlut[i] = (u16) next_random();
    }
    for (f = 0; f < sizeof(fmts) / sizeof(fmts[0]); f++) {
        for (z = 0; z < sizeof(sizes) / sizeof(sizes[0]); z++) {
            // 0: any data, 1: opaque, 2: none but for a small part.
            for (set = 0; set < 3; set++, jobs++) {
                const u32 w = sizes[z][0], h = sizes[z][1], levels = sizes[z][2];
                const u8* s = (const u8*) src;
                u16 cells_want[16] = { 0 };
                bool opaque = true, opaque_want = true;
                u32 at = 0, parts, level;

                for (i = 0; i < most / 3; i++) {
                    src[i] = set == 2 && i % 4096 > 60 ? 0 : next_random() << 16 | (next_random() & 0xFFFF);
                    if (set == 1) {
                        src[i] = fmts[f] == TF_CMPR ? (i & 1 ? src[i] : (src[i] | 0x80000000) & 0xFFFF7FFF) :
                                 fmts[f] == TF_RGBA8 ? (i / 8 & 1 ? src[i] : src[i] | 0xFF00FF00) : src[i] | 0x80008000;
                    }
                }
                tex_plan(&p, s, fmts[f], w, h, levels, (const u8*) tlut, TL_RGB5A3, 256);
                memset(out, 0xCD, p.bytes + 64);
                memset(job_cells, 0, sizeof(job_cells));
                job_parts = 0;
                opaque = tex_is_opaque(&p, s);
                parts = tex_job(out, jobs & 1, &p, s, true, 7, part_done);
                list_drain();
                bad += parts == 0 || parts != job_parts;
                for (i = (p.bytes + 15) & ~15u; i < p.bytes + 64; i++) {
                    bad += ((u8*) out)[i] != 0xCD;
                }
                for (level = 0; level < levels; level++) {
                    const u32 bytes = tex_level_bytes(&p, level), row = p.pitch != 0 ? p.pitch : bytes;
                    const u32 used = p.pitch != 0 ? w * (p.kind == TEX_ARGB8 ? 4 : p.kind == TEX_I8 ? 1 : 2) : bytes;

                    opaque_want = tex_level(want, &p, s, level, level < 2 && p.kind != TEX_DXT1 ? cells_want : NULL) && opaque_want;
                    for (k = 0; k < bytes; k += row) {
                        bad += memcmp((u8*) out + at + k, (u8*) want + k, used) != 0;
                    }
                    at += bytes;
                    s += tex_size(fmts[f], w >> level ? w >> level : 1, h >> level ? h >> level : 1);
                }
                // It may be careful about the texels that fill the tiles.
                bad += opaque && !opaque_want;
                careful += opaque != opaque_want;
                opaques += opaque;
                if (p.kind == TEX_ARGB8 || p.kind == TEX_I8 || p.kind == TEX_AI8) {
                    bad += memcmp(job_cells, cells_want, sizeof(job_cells)) != 0;
                    for (i = 0; i < 16; i++) {
                        clears += 16 - (u32) __builtin_popcount(job_cells[i]);
                    }
                }
                if (bad != 0) {
                    printf("FAIL texture job: format %u, %ux%u, data %u: %u wrong\n", fmts[f], w, h, set, bad);
                    failures++;
                    bad = 0;
                }
            }
        }
    }
    printf("texture jobs: %u, %u opaque and %u thought not to be, %u clear cells\n", jobs, opaques, careful, clears);
    free(src);
    free(out);
    free(want);
}

// Every texel of every level that tex_convert makes, read back as the RSX would, against tex_decode's.
static void check_textures(void)
{
    static const struct {
        u32 fmt, set, kind, tol;
    } cases[] = {
        { TF_I4, 0, TEX_I8, 0 },           { TF_I8, 0, TEX_I8, 0 },
        { TF_IA4, 0, TEX_AI8, 0 },         { TF_IA8, 0, TEX_AI8, 0 },
        { TF_RGB565, 0, TEX_RGB565, 0 },   { TF_RGB5A3, 0, TEX_ARGB8, 0 },
        { TF_RGB5A3, 1, TEX_RGB555, 0 },   { TF_RGBA8, 0, TEX_ARGB8, 0 },
        { TF_C4, 0, TEX_ARGB8, 0 },        { TF_C8, 0, TEX_ARGB8, 0 },
        { TF_C14X2, 0, TEX_ARGB8, 0 },     { TF_CMPR, 0, TEX_ARGB8, 0 },
        // Opaque blocks: the in-between colours are 1/24 of the way apart.
        { TF_CMPR, 2, TEX_DXT1, 11 },
    };
    static const u16 sizes[][3] = { { 64, 64, 7 }, { 128, 16, 8 }, { 8, 32, 6 }, { 32, 32, 1 }, { 4, 4, 1 }, { 40, 28, 1 },
                                    { 20, 64, 1 } };
    const u32 most = 128 * 128 * 4 * 2;
    u32 *src = memalign(32, most), *out = memalign(128, most), *want = malloc(most), offset, c, z, i, bad = 0, seen = 0, opaques = 0;
    u8* mem = dev_local_alloc(128, most, &offset);
    static u16 tlut[16384];

    for (i = 0; i < 16384; i++) {
        tlut[i] = (u16) next_random();
    }
    for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (z = 0; z < sizeof(sizes) / sizeof(sizes[0]); z++) {
            bool opaque, all = true;
            u32 w = sizes[z][0], h = sizes[z][1], levels = sizes[z][2], kind, pitch, size, level, x, y, k, at = offset;
            const u8* s = (const u8*) src;
            const bool swizzled = (w & (w - 1)) == 0 && (h & (h - 1)) == 0;

            for (i = 0; i < most / 4; i++) {
                src[i] = next_random() << 16 | (next_random() & 0xFFFF);
                if (cases[c].set == 1) {
                    src[i] |= 0x80008000;
                } else if (cases[c].set == 2 && !(i & 1)) {
                    src[i] |= 0x80000000;
                    src[i] &= 0xFFFF7FFF;
                }
            }
            size = tex_convert(out, &kind, &pitch, &opaque, s, cases[c].fmt, w, h, levels, (const u8*) tlut, TL_RGB5A3, 16384);
            if (kind != (swizzled || cases[c].kind != TEX_DXT1 ? cases[c].kind : TEX_ARGB8) || size > most) {
                printf("FAIL texture format %u, %ux%u: kind %u, %u bytes\n", cases[c].fmt, w, h, kind, size);
                failures++;
                continue;
            }
            dev_write_local(mem, out, size);
            for (level = 0; level < levels; level++) {
                static const u8 bits[TEX_KINDS] = { 32, 4, 8, 16, 16, 16 };
                u32 lw = w >> level ? w >> level : 1, lh = h >> level ? h >> level : 1;
                DevTexture t = { 0 };

                t.offset = at;
                t.pitch = pitch;
                t.width = (u16) lw;
                t.height = (u16) lh;
                t.levels = 1;
                t.swizzled = pitch == 0;
                t.kind = (u8) kind;
                tex_decode(want, lw * 4, s, cases[c].fmt, lw, lh, (const u8*) tlut, TL_RGB5A3, 16384);
                for (y = 0; y < lh; y++) {
                    for (x = 0; x < lw; x++, seen++) {
                        u32 a = soft_texel(&t, x, y), b = want[y * lw + x];

                        all = all && b >> 24 == 0xFF;

                        for (k = 0; k < 32; k += 8) {
                            int d = (int) ((a >> k) & 0xFF) - (int) ((b >> k) & 0xFF);

                            if ((u32) (d < 0 ? -d : d) > cases[c].tol && bad++ < 10) {
                                printf("FAIL texture format %u, %ux%u level %u: (%u, %u) is %08x, want %08x\n",
                                       cases[c].fmt, w, h, level, x, y, a, b);
                                failures++;
                            }
                        }
                    }
                }
                at += kind == TEX_DXT1 ? (lw + 3) / 4 * ((lh + 3) / 4) * 8 : lw * lh * bits[kind] / 8;
                s += tex_size(cases[c].fmt, lw, lh);
            }
            if (opaque && !all) {
                printf("FAIL texture format %u, %ux%u: counts as opaque\n", cases[c].fmt, w, h);
                failures++;
            }
            opaques += opaque;
        }
    }
    printf("textures: %u texels, %u channels differ, %u opaque textures\n", seen, bad, opaques);
    dev_local_free(mem);
    free(src);
    free(out);
    free(want);
}

// The depths of the fog cell's four squares and beside them, one picture after the first peek asked for them.
static void check_peek(void)
{
    static const float depth[4] = { 2.0f, 3.5f, 5.0f, 6.5f };
    int i;

    for (i = 0; i < 4; i++) {
        u32 x = 220 + (u32) (200 * (0.5f + (-0.72f + 0.48f * i) / 2)), want, z = gx_rsx_peek_z(x, 367);

        want = (u32) (16777215.0 * 20.0 / 19.5 * (1.0 - 0.5 / depth[i]));
        if (z + 64 < want || z > want + 64) {
            printf("FAIL peek %d: %06x, want %06x\n", i, z, want);
            failures++;
        }
    }
    if (gx_rsx_peek_z(222, 302) != 0xFFFFFF) {
        printf("FAIL peek: %06x beside the squares\n", gx_rsx_peek_z(222, 302));
        failures++;
    }
}

// The last picture shown, in 640x448 pixels at every size.
static void check_cells(void)
{
    // Cell 1: the checker's top-left square is red.
    expect("checker", 228, 28, 0xFF0000, 8);
    // Cell 2: the right of the gradient is green only.
    expect("I8 x konst", 600, 77, 0x00F0C0 & 0x00FF00, 40);
    // Cell 3: the first, middle and last bars of the palette, then the CMPR texture.
    expect("palette red", 25, 222, 0xFF0000, 8);
    expect("palette cyan", 65, 222, 0x00FFFF, 8);
    expect("palette white", 95, 222, 0xFFFFFF, 8);
    expect("CMPR green", 180, 190, 0x00FF00, 8);
    // Cell 4: the lit side of the sphere, its dark side, and beside it.
    expect("sphere, lit", 305, 207, 0xffffff, 12);
    expect("sphere, dark", 345, 250, 0x230202, 12);
    expect("background", 230, 222, 0x181830, 4);
    // Cell 6: red at half alpha over blue.
    expect("blend", 10 + 0.45 * 200, 300 + 0.3 * 135, 0x800080, 6);
    // Cell 8: the clockwise triangle shows, the other is culled.
    expect("cull keeps", 430 + 0.12 * 200, 300 + 0.88 * 135, 0xFFFF00, 8);
    expect("cull drops", 430 + 0.12 * 200, 300 + 0.14 * 135, 0x181830, 8);
}

// The same picture at another size: the size changes at the end of a picture, and a copy to a texture then has it too.
static void check_large(int size, bool wide, u32 w, u32 h)
{
    u32 xfb = 0, n;

    gx_rsx_set_size(size, wide);
    for (n = 0; n < 3; n++) {
        gx_rsx_peek_z(300, 367);
        xfb = gx_scene_frame(10);
        gp_fifo_sync();
        gx_rsx_present(xfb);
    }
    if (soft_width != w || soft_height != h) {
        printf("FAIL large: %ux%u\n", soft_width, soft_height);
        failures++;
    }
    check_cells();
    check_peek();
}

int main(int argc, char** argv)
{
    u8* arena = memalign(32, ARENA_SIZE);
    GxRsxStats st;
    GpStats gs;
    u32 xfb = 0, n;

    if (arena == NULL || !ps3_mem_add_region(arena, ARENA_SIZE)) {
        printf("FAIL: arena\n");
        return 1;
    }
    ps3_intr_init();
    if (!gx_rsx_init()) {
        printf("FAIL: gx_rsx_init\n");
        return 1;
    }
    soft_set_dump(argc > 1 ? argv[1] : "scene_");
    gp_init(gx_rsx_backend(), 1 << 20);
    GXInit(arena, FIFO_SIZE);
    gx_scene_init(arena + FIFO_SIZE, ARENA_SIZE - FIFO_SIZE);
    if (gx_rsx_peek_z(300, 367) != 0xFFFFFF) {
        printf("FAIL peek: not the far plane before the first picture\n");
        failures++;
    }
    for (n = 0; n < 2; n++) {
        xfb = gx_scene_frame(n * 10);
        gp_fifo_sync();
        gx_rsx_present(xfb);
    }
    gx_rsx_get_stats(&st);
    gp_get_stats(&gs);
    printf("GP: %u draws, %u vertices, %u unknown opcodes\n", gs.draws, gs.vertices, gs.unknown_opcodes);
    printf("backend: %u draws (%u dropped), %u VPs, %u FPs, %u textures, %u EFB copies, %u XFB copies, %u presents, "
           "unsupported %#x\n",
           st.draws, st.dropped_draws, st.vertex_programs, st.fragment_programs, st.textures, st.efb_copies,
           st.xfb_copies, st.presents, st.unsupported);
    printf("software RSX: %u draws, %u pixels\n", soft_draws, soft_pixels);
    check_cells();
    if (st.presents != 2 || st.dropped_draws != 0 || gs.unknown_opcodes != 0) {
        printf("FAIL: presents %u, dropped draws %u\n", st.presents, st.dropped_draws);
        failures++;
    }
    check_peek();
    check_large(GX_RSX_640X448, true, 854, 448);
    check_large(GX_RSX_1280X720, true, 1280, 720);
    check_large(GX_RSX_1280X720, false, 960, 720);
    check_large(GX_RSX_1920X1080, true, 1920, 1080);
    check_large(GX_RSX_1920X1080, false, 1440, 1080);
    check_textures();
    check_tex_job();
    printf("%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures != 0;
}
