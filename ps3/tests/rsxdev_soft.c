// The device layer in software for the host tests: draws run at once on the ucode interpreters. Big-endian hosts
// only (qemu-ppc64): vertex and texel data are read as the RSX reads them.
#include "../gx/pool.h"
#include "../gx/rsxdev.h"
#include "../gx/blur.h"
#include "../gx/blurspu.h"
#include "../gx/texblock.h"
#include "../gx/texdec.h"

#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rsx_interp.h"

#define LOCAL_SIZE (249u << 20)
#define RING_SIZE (16u << 20)
// As on the PS3, a reservation ends at a segment end.
#define RING_SEGMENT (RING_SIZE / 4)
#define SCREEN_W 640
#define SCREEN_H 448
#define MAX_BLOCKS 8192

static u8* local;
static Pool texture_pool;
// The live allocations by offset; the game's caches free and allocate all the time.
static struct {
    u32 offset, size;
} blocks[MAX_BLOCKS];
static u32 nblocks;
static u8* ring;
static u32 ring_pos;

static DevTarget target;
static float vp_scale[4], vp_offset[4];
static u32 sc_x, sc_y, sc_w, sc_h;
static bool depth_test, depth_write;
static u32 depth_func;
static float depth_bias;
static bool blend_on;
static u16 blend_src, blend_dst, blend_eq;
static bool blend_alpha_over;
static int blend_alpha = -1; // dev_blend_alpha's, or -1
static bool alpha_on;
static u32 alpha_func;
static u8 alpha_ref;
static bool alpha_cover;
static bool mask_rgb = true, mask_alpha = true;
static bool cull_cw, cull_ccw;
static float point_size = 1.0f;
// Point sprites on, and the upper left corner of the point being drawn as one (sprite_x < 0: none).
static bool sprite_on;
static float sprite_x = -1.0f, sprite_y;
static u32 vp_code[512][4];
static u32 vp_start, vp_n;
static float vconst[468][4];
static u32 fp_offset;
static bool fp_depth;
static u32 fp_regs;
static DevTexture tex[16];
static bool tex_on[16];
// The RSX's attribute registers as the commands set them (rsxdev_cell.c): format, and offset with the location in
// bit 31 (1 main memory). The draws read them.
static u32 reg_format[16], reg_offset[16], reg_base;

static u32 screen[SCREEN_W * SCREEN_H];
static u32 presents;
static char dump_prefix[256];
static u32 dump_every = 1;
// No frame before this present is drawn or written.
u32 soft_dump_from;
static void (*vblank_fn)(void);
// As rsxdev_cell.c's PUT moves: before a segment switch, a flush or finish, and each draw this device draws.
static void (*flush_hook)(void);

void dev_set_full_hook(bool (*fn)(u32 size, u32 step)) {}

void dev_set_flush_hook(void (*fn)(void))
{
    flush_hook = fn;
}

static void run_flush_hook(void)
{
    if (flush_hook != NULL) {
        flush_hook();
    }
}

// Draws drawn and pixels written, for the tests.
u32 soft_draws, soft_pixels;
// The size of the last picture presented; the screen here is always SCREEN_W x SCREEN_H.
u32 soft_width, soft_height;
// Draws and clears are counted, not drawn: the host game build runs the backend at speed.
bool soft_drop;
// With soft_drop: the frames before a dump that are drawn. 3 are enough for the picture shown, which is an earlier
// frame's copy; a texture that the game copied from an older frame needs more, or shows unwritten memory. 0: none.
u32 soft_ahead;
// With soft_drop: also draws the frames from the first of these presents up to the second, for textures a game copies
// from the EFB once and keeps.
u32 soft_also[2];

static bool dropping(void)
{
    // Small pictures are always drawn: a shadow's is made once and used for many of the game's.
    return soft_drop && (sc_w > 128 || sc_h > 128) && !(presents >= soft_also[0] && presents < soft_also[1]) &&
           !(dump_prefix[0] != 0 && presents + soft_ahead >= soft_dump_from && dump_every - presents % dump_every <= soft_ahead);
}

// What the RSX would shade: the fragments a drawn picture has for each fragment program, printed at each dump with the
// instructions and registers of the program. The cost is one the RSX's pipelines take at least: half a cycle an
// instruction and fragment, more with more than two registers.
bool soft_fill;
#define FILLS 512
static struct {
    u32 offset, regs, instr, texels, sum;
    bool blend, zwrite;
    u64 pixels, hidden;
} fills[FILLS];
// FZGX_HOST_SKIP: the code (as in the trace) of a program whose draws are left out, to see what they give the picture.
u32 skip_code;
static u32 nfills, fill_at, fill_copies; // display copies, or changes of the EFB's memory: each is a picture drawn
static u32 fill_efb;
// Same: shaded, but the colour in memory stays as it was. Clear: the program's alpha is 0.
static __thread u32 row_shaded, row_hidden, row_same, row_clear, row_full, row_killed, row_level;
static u32 draw_shaded, draw_hidden, draw_same, draw_clear, draw_full, draw_killed, draw_level;
FILE* soft_trace; // a line for each draw that is drawn: what it costs and how it is drawn

// For the trace: the draw that last gave each pixel of the game's picture a solid colour. When another one covers it, the
// first one's work on that pixel was for nothing (a copy of the picture, which has no depths, covers nothing): a line "lost <picture> <draw> <pixels>" for each such draw, at the end of
// the picture. Written by one thread a row.
#define OWNED_W 1920
#define OWNED_H 1296
#define OWNERS 0x10000
static u32 owner[OWNED_W * OWNED_H], lost[OWNERS];

static inline void own(int px, int py, bool solid)
{
    u32* o = &owner[py * OWNED_W + px];

    if (soft_trace == NULL || target.width < 640 || target.depth_pitch == 0 || px >= OWNED_W || py >= OWNED_H || !solid) {
        return;
    }
    if (*o != 0) {
        __atomic_fetch_add(&lost[*o % OWNERS], 1, __ATOMIC_RELAXED);
    }
    *o = soft_draws;
}

static void own_report(void)
{
    u32 i;

    for (i = 0; i < OWNERS; i++) {
        if (lost[i] != 0) {
            fprintf(soft_trace, "lost %u %u %u\n", presents, (soft_draws & ~(OWNERS - 1)) + i -
                    (i > soft_draws % OWNERS ? OWNERS : 0), lost[i]);
        }
    }
    memset(lost, 0, sizeof(lost));
    memset(owner, 0, sizeof(owner));
}

// The lists that the command reader marks as having nothing in the picture (gp.h, the option unseen=2) are drawn anyway:
// none may have a pixel.
extern bool gp_list_unseen __attribute__((weak));
static u32 unseen_draws, unseen_wrong;

static void check_unseen(u32 count)
{
    if (&gp_list_unseen == NULL || !gp_list_unseen) {
        return;
    }
    unseen_draws++;
    if (draw_shaded + draw_hidden != 0 && unseen_wrong++ < 50) {
        fprintf(stderr, "unseen: picture %u draw %u, %u vertices: %u pixels, %u hidden\n", presents, soft_draws, count,
                draw_shaded, draw_hidden);
    }
}

// A program's words, once: "code <sum> <registers> <words in hex>". The draws name it by the sum.
static void trace_program(u32 sum, const u32* w, u32 words)
{
    static u32 seen[4096], n;
    u32 i;

    for (i = 0; i < n; i++) {
        if (seen[i] == sum) {
            return;
        }
    }
    if (n < 4096) {
        seen[n++] = sum;
    }
    fprintf(soft_trace, "code %08x %u", sum, fp_regs);
    for (i = 0; i < words; i++) {
        fprintf(soft_trace, " %08x", w[i]);
    }
    fprintf(soft_trace, "\n");
}

static int soft_kind; // DEV_KIND_*

static void trace_draw(u32 count)
{
    fprintf(soft_trace, "%u %u %u %u %u same %u clear %u full %u blend %d %04x %04x %04x depth %d %u %d alpha %d mask %d%d fp %x i%u t%u target %x %ux%u",
            presents, soft_draws, count, draw_shaded, draw_hidden, draw_same, draw_clear, draw_full, blend_on, blend_src, blend_dst, blend_eq,
            depth_test, depth_func, depth_write, alpha_on, mask_rgb, mask_alpha, fp_offset, fills[fill_at].instr,
            fills[fill_at].texels, target.color_offset, sc_w, sc_h);
    for (u32 i = 0; i < 8; i++) {
        if (tex_on[i]) {
            fprintf(soft_trace, " tex%u %x %ux%u", i, tex[i].offset, tex[i].width, tex[i].height);
        }
    }
    fprintf(soft_trace, " killed %u level %u kind %d code %08x\n", draw_killed, draw_level, soft_kind, fills[fill_at].sum);
}

// The first word of the instruction at *w, which moves on to the next.
static u32 program_step(const u32** w)
{
    const u32 first = (*w)[0] << 16 | (*w)[0] >> 16;
    bool konst = false;
    u32 i;

    for (i = 1; i < 4; i++) {
        konst |= (((*w)[i] << 16 | (*w)[i] >> 16) & 3) == 2;
    }
    *w += konst ? 8 : 4;
    return first;
}

static void fill_program(void)
{
    const u32* w = (const u32*) (local + fp_offset);
    u32 i;

    for (i = 0; i < nfills; i++) {
        if (fills[i].offset == fp_offset && fills[i].blend == blend_on && fills[i].zwrite == (depth_test && depth_write)) {
            fill_at = i;
            return;
        }
    }
    if (nfills == FILLS) {
        return;
    }
    memset(&fills[nfills], 0, sizeof(fills[0]));
    fills[nfills].offset = fp_offset;
    fills[nfills].regs = fp_regs;
    fills[nfills].blend = blend_on;
    fills[nfills].zwrite = depth_test && depth_write;
    for (;;) {
        const u32 a = program_step(&w), op = (a >> 24) & 0x3F;

        fills[nfills].instr++;
        fills[nfills].texels += op == 0x17 || op == 0x18;
        if (a & 1) {
            break;
        }
    }
    for (const u32* p = (const u32*) (local + fp_offset); p < w; p++) {
        fills[nfills].sum = fills[nfills].sum * 31 + *p;
    }
    if (soft_trace != NULL) {
        trace_program(fills[nfills].sum, (const u32*) (local + fp_offset), (u32) (w - (const u32*) (local + fp_offset)));
    }
    fill_at = nfills++;
}

static void fill_report(void)
{
    double pixels = 0, hidden = 0, blended = 0, instr = 0, regs = 0, cost = 0, n = fill_copies ? fill_copies : 1;
    u32 i, k;

    for (i = 0; i < nfills; i++) {
        double p = (double) fills[i].pixels, r = fills[i].regs > 2 ? fills[i].regs : 2;

        pixels += p;
        hidden += (double) fills[i].hidden;
        blended += fills[i].blend ? p : 0;
        instr += p * fills[i].instr;
        regs += p * r;
        cost += p * fills[i].instr * 0.5 * (r / 2 > 1 ? 1 + (r / 2 - 1) * 0.25 : 1);
    }
    fprintf(stderr, "fill: picture %u: %.0f fragments, %.0f hidden, %.0f blended; %.2f instructions, %.2f registers; "
            "%.2f ms at least\n", presents, pixels / n, hidden / n, blended / n, instr / pixels, regs / pixels,
            cost / n / 24 / 500e6 * 1e3);
    for (k = 0; k < 12; k++) {
        u32 best = 0;

        for (i = 1; i < nfills; i++) {
            if (fills[i].pixels * fills[i].instr > fills[best].pixels * fills[best].instr) {
                best = i;
            }
        }
        if (nfills == 0 || fills[best].pixels == 0) {
            break;
        }
        fprintf(stderr, "fill:   %8llu fragments, %3u instructions, %u texels, %2u registers%s%s (program %x)\n",
                (unsigned long long) (fills[best].pixels / n), fills[best].instr, fills[best].texels, fills[best].regs,
                fills[best].blend ? ", blended" : "", fills[best].zwrite ? ", depth" : "", fills[best].offset);
        fills[best].pixels = 0;
    }
}

void soft_set_dump(const char* prefix)
{
    snprintf(dump_prefix, sizeof(dump_prefix), "%s", prefix);
}

// Only every nth present is written.
void soft_set_dump_every(u32 n)
{
    dump_every = n ? n : 1;
}

const u32* soft_screen(void)
{
    return screen;
}

// A pixel of the current target, for the tests.
u32 soft_presents(void)
{
    return presents;
}

u32 soft_target_pixel(u32 x, u32 y)
{
    return *(u32*) (local + target.color_offset + y * target.color_pitch + x * 4);
}

bool dev_init(void)
{
    local = calloc(1, LOCAL_SIZE);
    ring = calloc(1, RING_SIZE);
    return local != NULL && ring != NULL;
}

// First fit between the live blocks; offset 0 stays unused, as on the RSX.
void* dev_local_alloc(u32 align, u32 size, u32* offset)
{
    u32 prev_end = 0x1000, i;

    if (nblocks == MAX_BLOCKS) {
        return NULL;
    }
    for (i = 0; i <= nblocks; i++) {
        u32 off = (prev_end + align - 1) & ~(align - 1);
        u32 limit = i < nblocks ? blocks[i].offset : LOCAL_SIZE;

        if (off <= limit && size <= limit - off) {
            memmove(&blocks[i + 1], &blocks[i], sizeof(blocks[0]) * (nblocks - i));
            blocks[i].offset = off;
            blocks[i].size = size;
            nblocks++;
            *offset = off;
            return local + off;
        }
        if (i < nblocks) {
            prev_end = blocks[i].offset + blocks[i].size;
        }
    }
    return NULL;
}

void dev_local_free(void* ptr);

void* dev_local_alloc_top(u32 align, u32 size, u32* offset)
{
    return dev_local_alloc(align, size, offset);
}

void* dev_program_alloc(u32 size, u32* offset)
{
    return dev_local_alloc(128, size, offset);
}

void dev_program_free(void* ptr)
{
    dev_local_free(ptr);
}

void dev_local_log(void) {}

u32 dev_local_size(const void* ptr)
{
    return 0;
}

void dev_local_free(void* ptr)
{
    u32 off = (u32) ((u8*) ptr - local), i;

    if (ptr == NULL) {
        return;
    }
    for (i = 0; i < nblocks; i++) {
        if (blocks[i].offset == off) {
            memmove(&blocks[i], &blocks[i + 1], sizeof(blocks[0]) * (nblocks - i - 1));
            nblocks--;
            return;
        }
    }
    fprintf(stderr, "rsxdev_soft: free of %p, which is no allocation\n", ptr);
    abort();
}

void* dev_texture_alloc(u32 size, u32* offset)
{
    u32 at;

    if (texture_pool.mem == NULL) {
        pool_init(&texture_pool, memalign(128, DEV_TEXTURE_POOL), DEV_TEXTURE_POOL);
    }
    at = pool_take(&texture_pool, size);
    *offset = at;
    return at != POOL_NONE ? texture_pool.mem + at : NULL;
}

void dev_texture_free(void* ptr)
{
    pool_give(&texture_pool, (u32) ((u8*) ptr - texture_pool.mem));
}

u32 dev_texture_used(void)
{
    return texture_pool.used;
}

void dev_write_local(void* dst, const void* src, u32 size)
{
    memcpy(dst, src, size);
}

void dev_local_written(void)
{
}

void* dev_ring_reserve(u32 min, u32* avail, u32* io_offset)
{
    u32 pos = (ring_pos + 15) & ~15u, end;

    if (min > RING_SEGMENT) {
        return NULL;
    }
    pos = pos >= RING_SIZE ? 0 : pos;
    end = (pos / RING_SEGMENT + 1) * RING_SEGMENT;
    if (pos + min > end) {
        run_flush_hook();
        pos = end % RING_SIZE;
        end = pos + RING_SEGMENT;
    }
    ring_pos = pos;
    *avail = end - pos;
    *io_offset = pos;
    return ring + pos;
}

void dev_ring_commit(u32 size)
{
    ring_pos += size;
}

void* dev_ring_alloc(u32 size, u32* io_offset)
{
    u32 avail;
    void* p = dev_ring_reserve(size, &avail, io_offset);

    if (p != NULL) {
        dev_ring_commit(size);
    }
    return p;
}

void* dev_target_alloc(u32 size, u32 pitch, bool depth, u32 samples, u32* offset)
{
    return dev_local_alloc(128, size, offset);
}

#define SURFACES 11
// As rsxdev_cell.c's pool, where the last two pictures shown are the one on the screen and the one to come.
static struct {
    void* mem;
    u32 offset;
    u32 shown;
    bool held;
} surfaces[SURFACES];
static u32 surface_shown;

static bool surface_busy(int i)
{
    return surfaces[i].shown != 0 && surfaces[i].shown + 2 > surface_shown;
}

// The picture stays as it is: here it only counts that each comes one later.
bool dev_smooth(u32 offset, u32 w, u32 h, u32 limit_us)
{
    return true;
}

void dev_smooth_end(void)
{
}

struct SpuLoad;
bool dev_smooth_load(u32 i, struct SpuLoad* out)
{
    return false;
}

void dev_smooth_wait(void)
{
}

// At once, by the same program.
bool dev_blur(u32 offset, u32 w, u32 h, u32 depth, u32 depth_pitch, u32 across, u32 down, const struct BlurJob* job, u32 limit_us)
{
    static BlurShared shared;
    static BlurJob fit;
    static u8 memory[BLUR_MEMORY] __attribute__((aligned(128)));
    static u32 colors[BLUR_HEIGHT][BLUR_WIDTH] __attribute__((aligned(128))), depths[BLUR_HEIGHT / 2][BLUR_WIDTH / 2] __attribute__((aligned(128)));
    u32 y, x, n = shared.ask.asked + 1;

    if (dropping()) {
        return true;
    }
    for (y = 0; y < h; y++) {
        memcpy(colors[y], local + offset + y * DEV_SURFACE_PITCH, w * 4);
    }
    for (y = 0; y < (h + 1) / 2; y++) {
        for (x = 0; x < (w + 1) / 2; x++) {
            depths[y][x] = *(const u32*) (local + depth + y * 2 * down * depth_pitch + x * 2 * across * 4);
        }
    }
    blur_fit(&fit, job, w, h);
    shared.ask.from = (u32) (uintptr_t) colors;
    shared.ask.pitch = sizeof(colors[0]);
    shared.ask.depth = (u32) (uintptr_t) depths;
    shared.ask.depth_pitch = sizeof(depths[0]);
    shared.ask.to_pitch = DEV_SURFACE_PITCH;
    shared.ask.to[n % 4] = (u32) (uintptr_t) (local + offset);
    shared.ask.job[n % 4] = (u32) (uintptr_t) &fit;
    shared.ask.asked = n;
    blur_spu_step((u32) (uintptr_t) &shared, 0, memory);
    return shared.done == n;
}

void dev_blur_wait(void)
{
}

void* dev_surface_take(u32* offset)
{
    int i, best = -1;

    for (i = 0; i < SURFACES; i++) {
        if (surfaces[i].mem == NULL) {
            surfaces[i].mem = dev_local_alloc(128, DEV_SURFACE_PITCH * DEV_SURFACE_LINES, &surfaces[i].offset);
        }
        if (!surfaces[i].held && !surface_busy(i) && (best < 0 || surfaces[i].shown < surfaces[best].shown)) {
            best = i;
        }
    }
    if (best < 0) {
        fprintf(stderr, "rsxdev: no free surface\n");
        abort();
    }
    surfaces[best].held = true;
    *offset = surfaces[best].offset;
    return surfaces[best].mem;
}

void dev_surface_give(u32 offset)
{
    int i;

    for (i = 0; i < SURFACES; i++) {
        surfaces[i].held &= surfaces[i].offset != offset;
    }
}

void dev_surface_lend(void* mem, u32 offset) {}

void dev_surface_recall_end(void) {}

bool dev_surface_recall(void)
{
    return true;
}

void dev_target_place(u32 offset, u32 size, u32 pitch, bool depth, u32 samples) {}

void dev_target_leave(u32 offset) {}

static void surface_check(u32 offset)
{
    int i;

    for (i = 0; i < SURFACES; i++) {
        if (surfaces[i].mem != NULL && surfaces[i].offset == offset && (!surfaces[i].held || surface_busy(i))) {
            fprintf(stderr, "rsxdev: a draw into a picture on the screen\n");
            abort();
        }
    }
}

u32 dev_target_pitch(u32 bytes)
{
    return bytes;
}

void dev_target_free(void* ptr, u32 offset)
{
    dev_local_free(ptr);
}

void dev_zcull(u32 offset, u32 w, u32 h, u32 samples) {}

void dev_memory_modes(bool tiled, bool zcull) {}

void dev_shutdown(void) {}

// A target with more samples in each pixel is one of more pixels here: each is shaded, not only covered.
static u32 across = 1, down = 1, scissor[4];

static void scissor_scale(void)
{
    sc_x = scissor[0] * across;
    sc_y = scissor[1] * down;
    sc_w = scissor[2] * across;
    sc_h = scissor[3] * down;
}

void dev_target(const DevTarget* t)
{
    surface_check(t->color_offset);
    target = *t;
    across = t->samples > 1 ? 2 : 1;
    down = t->samples > 2 ? 2 : 1;
    target.width *= across;
    target.height = target.height * down;
    scissor_scale();
    if (t->depth_pitch != 0 && t->color_offset != fill_efb) {
        fill_efb = t->color_offset;
        fill_copies += !dropping();
    }
    fill_copies += !dropping() && t->depth_pitch == 0 && t->width >= SCREEN_W;
}

void dev_viewport(const float scale[4], const float offset[4])
{
    memcpy(vp_scale, scale, 16);
    memcpy(vp_offset, offset, 16);
}

void dev_scissor(u32 x, u32 y, u32 w, u32 h)
{
    scissor[0] = x;
    scissor[1] = y;
    scissor[2] = w;
    scissor[3] = h;
    scissor_scale();
}

void dev_depth(bool test, u32 func, bool write)
{
    depth_test = test;
    depth_func = func & 7;
    depth_write = write;
}

static bool bounds_on;
static float bounds_min, bounds_max;

static int stencil = -1;

void dev_owner(int who)
{
    stencil = who;
}

void dev_depth_bounds(bool on, float min, float max)
{
    bounds_on = on;
    bounds_min = min;
    bounds_max = max;
}

void dev_depth_bias(float units)
{
    depth_bias = units;
}

void dev_blend_alpha(u16 src, u16 dst, u16 eq, u8 alpha, bool over)
{
    dev_blend(true, src, dst, eq);
    blend_alpha = alpha;
    blend_alpha_over = over;
}

void dev_blend(bool enable, u16 src, u16 dst, u16 eq)
{
    blend_alpha = -1;
    blend_alpha_over = false;
    blend_on = enable;
    blend_src = src;
    blend_dst = dst;
    blend_eq = eq;
}

void dev_alpha_test(bool enable, u32 func, u8 ref)
{
    alpha_on = enable;
    alpha_func = func & 7;
    alpha_ref = ref;
}

// Each sample has an alpha of its own here, so the test it stands for does.
void dev_alpha_cover(bool on)
{
    alpha_cover = on;
}

void dev_color_mask(bool rgb, bool alpha)
{
    mask_rgb = rgb;
    mask_alpha = alpha;
}

void dev_cull(bool cw, bool ccw)
{
    cull_cw = cw;
    cull_ccw = ccw;
}

void dev_point_size(float size)
{
    point_size = size < 1.0f ? 1.0f : size;
}

void dev_point_sprite(bool on)
{
    sprite_on = on;
}

void dev_line_width(float width)
{
    (void) width;
}

void dev_vertex_program(const u32 (*ucode)[4], u32 n, u32 start, u32 input_mask, u32 output_mask, u32 regs)
{
    if (start + n > 512) {
        fprintf(stderr, "rsxdev_soft: program of %u instructions at slot %u\n", n, start);
        abort();
    }
    if (ucode != NULL) {
        memcpy(vp_code[start], ucode, 16u * n);
    }
    vp_start = start;
    vp_n = n;
}

void dev_vp_constants(u32 first, u32 count, const float* v)
{
    memcpy(vconst[first], v, 16u * count);
}

void dev_fragment_program(u32 offset, u32 regs, u16 texcoords, u16 texcoords4, bool depth, bool half, bool kill)
{
    fp_offset = offset;
    fp_regs = regs;
    fp_depth = depth;
    // Also those of the pictures that are not drawn.
    if (soft_trace != NULL && dropping()) {
        const u32 *w = (const u32*) (local + offset), *p = w;
        u32 sum = 0;

        while (!(program_step(&w) & 1)) {
        }
        for (; p < w; p++) {
            sum = sum * 31 + *p;
        }
        trace_program(sum, (const u32*) (local + offset), (u32) (w - (const u32*) (local + offset)));
    }
}

void dev_texture(int unit, const DevTexture* t)
{
    tex_on[unit] = t != NULL;
    if (t != NULL) {
        tex[unit] = *t;
    }
}

// The device's shadow of the attribute registers, as rsxdev_cell.c's.
static DevAttribs attribs;

void dev_attrib(int slot, u32 offset, u32 stride, u32 count, u32 type)
{
    // As librsx's rsxBindVertexArrayAttrib encodes it.
    attribs.valid = false;
    attribs.base = 0;
    reg_base = 0;
    reg_format[slot] = (u32) (u8) stride << 8 | (u32) (u8) count << 4 | (u8) type;
    reg_offset[slot] = (offset & ~DEV_LOCAL) | ((offset & DEV_LOCAL) ? 0 : 1u << 31);
}

void dev_attribs(const u32 format[16], const u32 offset[16], u32 base, u32 enabled, bool same)
{
    u32 f0, f1, o0, o1, i;

    // Only what rsxdev_cell.c's commands carry reaches the registers.
    if (dev_attribs_diff(&attribs, format, offset, base, enabled, same, &f0, &f1, &o0, &o1)) {
        reg_base = base & ~DEV_LOCAL;
    }
    for (i = f0; i < f1; i++) {
        reg_format[i] = attribs.format[i];
    }
    for (i = o0; i < o1; i++) {
        reg_offset[i] = attribs.offset[i];
    }
}

// Whether draws reach the picture now: the host game leaves out frames that nobody looks at.
bool dev_debug_drawing(void)
{
    return !dropping();
}

#if defined(GX_ATTRIB_CHECK) || defined(GX_STATE_CHECK)
void dev_debug_attribs(u32 format[16], u32 offset[16])
{
    memcpy(format, reg_format, sizeof(reg_format));
    int i;

    for (i = 0; i < 16; i++) {
        // A slot that is off reads nothing.
        offset[i] = reg_offset[i] + (((reg_format[i] >> 4) & 0xF) != 0 ? reg_base : 0);
    }
}

uint32_t dev_debug_raster(void* out, uint32_t size)
{
    u8* p = out;
    u32 n = 0;

#define RASTER(v)                                                                                                      \
    if (n + sizeof(v) <= size) {                                                                                       \
        memcpy(p + n, &(v), sizeof(v));                                                                                \
        n += sizeof(v);                                                                                                \
    }
    RASTER(target)
    RASTER(vp_scale)
    RASTER(vp_offset)
    RASTER(sc_x)
    RASTER(sc_y)
    RASTER(sc_w)
    RASTER(sc_h)
    RASTER(depth_test)
    RASTER(depth_write)
    RASTER(depth_func)
    RASTER(blend_on)
    RASTER(blend_src)
    RASTER(blend_dst)
    RASTER(blend_eq)
    RASTER(blend_alpha)
    RASTER(blend_alpha_over)
    RASTER(alpha_on)
    RASTER(alpha_func)
    RASTER(alpha_ref) RASTER(alpha_cover)
    RASTER(mask_rgb)
    RASTER(mask_alpha)
    RASTER(cull_cw)
    RASTER(cull_ccw)
    RASTER(point_size)
#undef RASTER
    return n;
}
#endif

static bool compare(u32 func, float a, float b)
{
    switch (func) {
    case 0: return false;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    default: return true;
    }
}

static float wrap(float c, u8 mode)
{
    if (mode == DEV_WRAP_REPEAT) {
        return c - floorf(c);
    }
    if (mode == DEV_WRAP_MIRROR) {
        float f = c - 2.0f * floorf(c / 2.0f);
        return f > 1.0f ? 2.0f - f : f;
    }
    return c < 0.0f ? 0.0f : c > 1.0f ? 1.0f : c;
}

static u32 log2u(u32 v)
{
    u32 n = 0;

    while ((1u << n) < v) {
        n++;
    }
    return n;
}

static u32 rgb16(u32 c, bool six)
{
    u32 r = six ? c >> 11 : (c >> 10) & 31, g = six ? (c >> 5) & 63 : (c >> 5) & 31, b = c & 31;

    g = six ? g << 2 | g >> 4 : g << 3 | g >> 2;
    return 0xFF000000 | (r << 3 | r >> 2) << 16 | g << 8 | (b << 3 | b >> 2);
}

static u32 dxt1(const u8* p, u32 i)
{
    u32 c0 = p[0] | p[1] << 8, c1 = p[2] | p[3] << 8, a = rgb16(c0, true), b = rgb16(c1, true), v = 0xFF, k;
    u32 pick = (p[4 + i / 4] >> (2 * (i & 3))) & 3;

    if (pick < 2) {
        return pick == 0 ? a : b;
    }
    if (c0 <= c1 && pick == 3) {
        return 0;
    }
    for (k = 16; k < 24; k -= 8) {
        u32 x = (a >> k) & 0xFF, y = (b >> k) & 0xFF;

        v = v << 8 | (c0 <= c1 ? (x + y) / 2 : pick == 2 ? (2 * x + y) / 3 : (x + 2 * y) / 3);
    }
    return v;
}

// Texel (x, y) of the texture's first level, as A8R8G8B8.
static u32 read_texel(const DevTexture* t, u32 x, u32 y)
{
    static const u8 bytes[TEX_KINDS] = { 4, 0, 1, 2, 2, 2 };
    const u8* p = (t->main ? texture_pool.mem : local) + t->offset;
    u32 at, v;

    if (t->kind == TEX_DXT1) {
        return dxt1(p + ((y / 4) * ((t->width + 3u) / 4) + x / 4) * 8, (y & 3) * 4 + (x & 3));
    }
    at = t->swizzled ? tex_swizzle(x, y, log2u(t->width), log2u(t->height)) * bytes[t->kind]
                     : y * t->pitch + x * bytes[t->kind];
    p += at;
    switch (t->kind) {
    case TEX_I8:
        return p[0] * 0x01010101u;
    case TEX_AI8:
        return (u32) p[0] << 24 | p[1] * 0x010101u;
    case TEX_RGB565:
    case TEX_RGB555:
        return rgb16((u32) p[0] << 8 | p[1], t->kind == TEX_RGB565);
    default:
        memcpy(&v, p, 4);
        return v;
    }
}

uint32_t soft_texel(const DevTexture* t, uint32_t x, uint32_t y)
{
    return read_texel(t, x, y);
}

static void texel(const DevTexture* t, int x, int y, float out[4])
{
    u32 v;

    x = x < 0 ? 0 : x >= t->width ? t->width - 1 : x;
    y = y < 0 ? 0 : y >= t->height ? t->height - 1 : y;
    v = read_texel(t, (u32) x, (u32) y);
    out[0] = (float) ((v >> 16) & 0xFF) / 255.0f;
    out[1] = (float) ((v >> 8) & 0xFF) / 255.0f;
    out[2] = (float) (v & 0xFF) / 255.0f;
    out[3] = (float) (v >> 24) / 255.0f;
}

static void sample(void* user, int unit, const float coord[4], float out[4])
{
    const DevTexture* t = &tex[unit];
    float u, v;

    if (!tex_on[unit]) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    u = wrap(coord[0], t->wrap_s) * t->width;
    v = wrap(coord[1], t->wrap_t) * t->height;
    if (t->mag_filter == DEV_FILTER_LINEAR) {
        float a[4], b[4], c[4], d[4], fx, fy;
        int x0 = (int) floorf(u - 0.5f), y0 = (int) floorf(v - 0.5f), i;

        fx = u - 0.5f - (float) x0;
        fy = v - 0.5f - (float) y0;
        texel(t, x0, y0, a);
        texel(t, x0 + 1, y0, b);
        texel(t, x0, y0 + 1, c);
        texel(t, x0 + 1, y0 + 1, d);
        for (i = 0; i < 4; i++) {
            out[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
        }
    } else {
        texel(t, (int) floorf(u), (int) floorf(v), out);
    }
}

static float blend_factor(u16 f, const float* src, const float* dst, int ch)
{
    switch (f) {
    case DEV_ZERO: return 0.0f;
    case DEV_ONE: return 1.0f;
    case DEV_SRC_COLOR: return src[ch];
    case DEV_ONE_MINUS_SRC_COLOR: return 1.0f - src[ch];
    case DEV_SRC_ALPHA: return src[3];
    case DEV_ONE_MINUS_SRC_ALPHA: return 1.0f - src[3];
    case DEV_DST_ALPHA: return dst[3];
    case DEV_ONE_MINUS_DST_ALPHA: return 1.0f - dst[3];
    case DEV_DST_COLOR: return dst[ch];
    default: return 1.0f - dst[ch];
    }
}

static float clamp01(float x)
{
    return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
}

typedef struct Vert {
    float out[16][4]; // the vertex program's outputs
    float x, y, z, iw; // window position, 1/w
} Vert;

static u32 shade(const Vert* v0, const Vert* v1, const Vert* v2, float b0, float b1, float b2, int px, int py)
{
    float in[16][4], col[4], dst[4], z, iw;
    bool covers; // blended, but nothing of what was there stays
    u32 old;
    u32* cp = (u32*) (local + target.color_offset + (u32) py * target.color_pitch + (u32) px * 4);
    u32* zp = target.depth_pitch ? (u32*) (local + target.depth_offset + (u32) py * target.depth_pitch + (u32) px * 4)
                                 : NULL;
    int i, k;

    z = clamp01(b0 * v0->z + b1 * v1->z + b2 * v2->z + depth_bias / 16777215.0f);
    if (bounds_on && zp != NULL) {
        float there = (float) (*zp >> 8) / 16777215.0f;

        if (there < bounds_min || there > bounds_max) {
            row_hidden++;
            return 0;
        }
    }
    // With depth export the test waits for the program's depth.
    if (!fp_depth && zp != NULL && depth_test && !compare(depth_func, z, (float) (*zp >> 8) / 16777215.0f)) {
        row_hidden++;
        return 0;
    }
    if (skip_code != 0 && fills[fill_at].sum == skip_code) {
        return 0;
    }
    row_shaded++;
    iw = b0 * v0->iw + b1 * v1->iw + b2 * v2->iw;
    memset(in, 0, sizeof(in));
    for (k = 0; k < 16; k++) {
        int o = k == 1 ? 1 : k == 2 ? 2 : k >= 4 && k < 12 ? 7 + (k - 4) : -1;

        if (o < 0) {
            continue;
        }
        for (i = 0; i < 4; i++) {
            in[k][i] = (b0 * v0->out[o][i] * v0->iw + b1 * v1->out[o][i] * v1->iw + b2 * v2->out[o][i] * v2->iw) / iw;
        }
        if (k == 1 || k == 2) {
            for (i = 0; i < 4; i++) {
                in[k][i] = clamp01(in[k][i]);
            }
        }
    }
    if (sprite_x >= 0.0f) {
        in[13][0] = ((float) px + 0.5f - sprite_x) / point_size;
        in[13][1] = ((float) py + 0.5f - sprite_y) / point_size;
    }
    in[0][0] = (float) px + 0.5f;
    in[0][1] = (float) py + 0.5f;
    in[0][2] = z;
    in[0][3] = iw;
    if (!fp_run((const u32*) (local + fp_offset), 8192, (const float(*)[4]) in, sample, NULL, col, fp_depth ? &z : NULL)) {
        row_killed++;
        return 0;
    }
    if (fp_depth) {
        z = clamp01(z);
        if (zp != NULL && depth_test && !compare(depth_func, z, (float) (*zp >> 8) / 16777215.0f)) {
            return 0;
        }
    }
    for (i = 0; i < 4; i++) {
        col[i] = clamp01(col[i]);
    }
    if (alpha_cover && col[3] <= 0.5f) {
        row_killed++;
        return 0;
    }
    if (alpha_on && !compare(alpha_func, floorf(col[3] * 255.0f + 0.5f), (float) alpha_ref)) {
        row_killed++;
        return 0;
    }
    row_clear += col[3] * 255.0f < 0.5f;
    row_full += col[3] * 255.0f >= 254.5f;
    covers = col[3] * 255.0f >= 254.5f && blend_src == DEV_SRC_ALPHA && blend_dst == DEV_ONE_MINUS_SRC_ALPHA;
    old = *cp;
    dst[0] = (float) ((*cp >> 16) & 0xFF) / 255.0f;
    dst[1] = (float) ((*cp >> 8) & 0xFF) / 255.0f;
    dst[2] = (float) (*cp & 0xFF) / 255.0f;
    dst[3] = (float) (*cp >> 24) / 255.0f;
    if (blend_on) {
        float r[4];

        for (i = 0; i < 4; i++) {
            float s = col[i] * blend_factor(blend_src, col, dst, i), d = dst[i] * blend_factor(blend_dst, col, dst, i);
            r[i] = clamp01(blend_eq == DEV_EQ_REVERSE_SUBTRACT ? d - s : s + d);
        }
        if (blend_alpha >= 0) {
            r[3] = clamp01(col[3] * (float) blend_alpha / 255.0f + (blend_alpha_over ? dst[3] * (1.0f - col[3]) : 0.0f));
        }
        memcpy(col, r, 16);
    }
    if (!mask_rgb) {
        memcpy(col, dst, 12);
    }
    if (!mask_alpha) {
        col[3] = dst[3];
    }
    *cp = (u32) (col[3] * 255.0f + 0.5f) << 24 | (u32) (col[0] * 255.0f + 0.5f) << 16 |
          (u32) (col[1] * 255.0f + 0.5f) << 8 | (u32) (col[2] * 255.0f + 0.5f);
    row_same += *cp == old;
    own(px, py, mask_rgb && (!blend_on || covers));
    if (zp != NULL && depth_test && depth_write) {
        const u32 now = (u32) (z * 16777215.0f), was = *zp >> 8;

        // As deep as what was there, to 1 / 2^18: the same surface, once more.
        row_level += (now > was ? now - was : was - now) < 64;
        *zp = now << 8 | (*zp & 0xFF);
    }
    if (zp != NULL && stencil >= 0) {
        *zp = (*zp & 0xFFFFFF00) | (u32) stencil;
    }
    return 1;
}

// One triangle's rows go to the threads in turn: each pixel belongs to one row, so the picture stays the same.
#define THREADS 8
#define MIN_SHARED 1024 // pixels; a smaller triangle is not worth the wake-up
static struct {
    const Vert *a, *b, *c;
    double area; // double, as a corner clipped at the camera is far outside the window
    int x0, x1, y0, y1;
} job;
static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_start = PTHREAD_COND_INITIALIZER, job_end = PTHREAD_COND_INITIALIZER;
static u32 job_number, job_left, job_pixels;

static u32 rows(int first, int step)
{
    const Vert *a = job.a, *b = job.b, *c = job.c;
    u32 pixels = 0;
    int x, y;

    row_shaded = row_hidden = row_same = row_clear = row_full = row_killed = row_level = 0;
    for (y = job.y0 + first; y < job.y1; y += step) {
        bool inside = false;

        for (x = job.x0; x < job.x1; x++) {
            double px = x + 0.5, py = y + 0.5;
            double w0 = ((b->x - px) * (c->y - py) - (c->x - px) * (b->y - py)) / job.area;
            double w1 = ((c->x - px) * (a->y - py) - (a->x - px) * (c->y - py)) / job.area;
            double w2 = ((a->x - px) * (b->y - py) - (b->x - px) * (a->y - py)) / job.area;

            if (w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0) {
                pixels += shade(a, b, c, (float) w0, (float) w1, (float) w2, x, y);
                inside = true;
            } else if (inside) {
                break; // a row's pixels are in one piece
            }
        }
    }
    if (soft_fill) {
        __atomic_fetch_add(&fills[fill_at].pixels, row_shaded, __ATOMIC_RELAXED);
        __atomic_fetch_add(&fills[fill_at].hidden, row_hidden, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_shaded, row_shaded, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_hidden, row_hidden, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_same, row_same, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_clear, row_clear, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_full, row_full, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_killed, row_killed, __ATOMIC_RELAXED);
        __atomic_fetch_add(&draw_level, row_level, __ATOMIC_RELAXED);
    }
    return pixels;
}

static void* worker(void* arg)
{
    int first = (int) (uintptr_t) arg;
    u32 seen = 0;

    pthread_mutex_lock(&job_lock);
    for (;;) {
        u32 pixels;

        while (job_number == seen) {
            pthread_cond_wait(&job_start, &job_lock);
        }
        seen = job_number;
        pthread_mutex_unlock(&job_lock);
        pixels = rows(first, THREADS);
        pthread_mutex_lock(&job_lock);
        job_pixels += pixels;
        if (--job_left == 0) {
            pthread_cond_signal(&job_end);
        }
    }
    return NULL;
}

static void rasterize(void)
{
    static bool started;
    u32 pixels;
    int i;

    if (job.x1 <= job.x0 || job.y1 <= job.y0) {
        return;
    }
    if ((job.x1 - job.x0) * (job.y1 - job.y0) < MIN_SHARED) {
        soft_pixels += rows(0, 1);
        return;
    }
    for (i = 1; i < THREADS && !started; i++) {
        pthread_t thread;

        pthread_create(&thread, NULL, worker, (void*) (uintptr_t) i);
        pthread_detach(thread);
    }
    started = true;
    pthread_mutex_lock(&job_lock);
    job_left = THREADS - 1;
    job_pixels = 0;
    job_number++;
    pthread_cond_broadcast(&job_start);
    pthread_mutex_unlock(&job_lock);
    pixels = rows(0, THREADS);
    pthread_mutex_lock(&job_lock);
    while (job_left != 0) {
        pthread_cond_wait(&job_end, &job_lock);
    }
    soft_pixels += pixels + job_pixels;
    pthread_mutex_unlock(&job_lock);
}

static void visible_triangle(const Vert* a, const Vert* b, const Vert* c)
{
    double area = ((double) b->x - a->x) * ((double) c->y - a->y) - ((double) c->x - a->x) * ((double) b->y - a->y);
    int x0, x1, y0, y1;

    if (a->iw <= 0.0f || b->iw <= 0.0f || c->iw <= 0.0f || area == 0.0) {
        return;
    }
    // y points down: a positive area is clockwise on the screen.
    if ((area > 0.0 && cull_cw) || (area < 0.0 && cull_ccw)) {
        return;
    }
    x0 = (int) floorf(fminf(a->x, fminf(b->x, c->x)));
    x1 = (int) ceilf(fmaxf(a->x, fmaxf(b->x, c->x)));
    y0 = (int) floorf(fminf(a->y, fminf(b->y, c->y)));
    y1 = (int) ceilf(fmaxf(a->y, fmaxf(b->y, c->y)));
    x0 = x0 < (int) sc_x ? (int) sc_x : x0;
    y0 = y0 < (int) sc_y ? (int) sc_y : y0;
    x1 = x1 > (int) (sc_x + sc_w) ? (int) (sc_x + sc_w) : x1;
    y1 = y1 > (int) (sc_y + sc_h) ? (int) (sc_y + sc_h) : y1;
    x1 = x1 > target.width ? target.width : x1;
    y1 = y1 > target.height ? target.height : y1;
    job.a = a;
    job.b = b;
    job.c = c;
    job.area = area;
    job.x0 = x0;
    job.x1 = x1;
    job.y0 = y0;
    job.y1 = y1;
    rasterize();
}

static void project(Vert* v)
{
    float w = v->out[0][3];

    v->iw = w != 0.0f ? 1.0f / w : 0.0f;
    v->x = (v->out[0][0] * v->iw * vp_scale[0] + vp_offset[0]) * across;
    v->y = (v->out[0][1] * v->iw * vp_scale[1] + vp_offset[1]) * down;
    v->z = v->out[0][2] * v->iw * vp_scale[2] + vp_offset[2];
}

#define MIN_W 1e-5f

// Clips a triangle as the RSX does with rsxdev_cell.c's settings: at w = 0, behind which a vertex has no window position.
// The near and far planes do not clip: the depth is clamped.
static void triangle(const Vert* a, const Vert* b, const Vert* c)
{
    const Vert* from[3] = { a, b, c };
    Vert poly[4];
    int n = 0, i, k;

    if (a->out[0][3] >= MIN_W && b->out[0][3] >= MIN_W && c->out[0][3] >= MIN_W) {
        visible_triangle(a, b, c);
        return;
    }
    for (i = 0; i < 3; i++) {
        const Vert *p = from[i], *q = from[(i + 1) % 3];
        float dp = p->out[0][3] - MIN_W, dq = q->out[0][3] - MIN_W;

        if (dp >= 0.0f) {
            poly[n++] = *p;
        }
        if ((dp >= 0.0f) != (dq >= 0.0f)) {
            float t = dp / (dp - dq);

            for (k = 0; k < 16 * 4; k++) {
                poly[n].out[k / 4][k % 4] = p->out[k / 4][k % 4] + t * (q->out[k / 4][k % 4] - p->out[k / 4][k % 4]);
            }
            poly[n].out[0][3] = MIN_W;
            project(&poly[n++]);
        }
    }
    for (i = 1; i + 1 < n; i++) {
        visible_triangle(&poly[0], &poly[i], &poly[i + 1]);
    }
}

static const u8* vertex_mem(u32 offset)
{
    return (offset & DEV_LOCAL) ? local + (offset & ~DEV_LOCAL) : ring + offset;
}

static void fetch(u32 index, float in[16][4])
{
    int s, k;

    for (s = 0; s < 16; s++) {
        u32 f = reg_format[s];
        const u8* p = vertex_mem((reg_offset[s] ^ DEV_LOCAL) + reg_base) + index * ((f >> 8) & 0xFF);

        in[s][0] = in[s][1] = in[s][2] = 0.0f;
        in[s][3] = 1.0f;
        for (k = 0; k < (int) ((f >> 4) & 0xF); k++) {
            switch (f & 0xF) {
            case 2:
                memcpy(&in[s][k], p + 4 * k, 4);
                break;
            case 4:
                in[s][k] = (float) p[k] / 255.0f;
                break;
            case 5:
                in[s][k] = (float) (s16) (p[2 * k] << 8 | p[2 * k + 1]);
                break;
            default:
                in[s][k] = (float) p[k];
                break;
            }
        }
    }
}

static void transform(u32 index, Vert* v)
{
    float in[16][4];

    fetch(index, in);
    memset(v->out, 0, sizeof(v->out));
    vp_run((const u32(*)[4]) vp_code[vp_start], (int) vp_n, (const float(*)[4]) vconst, (const float(*)[4]) in, v->out);
    project(v);
}

// Points, and lines too: squares of the point size.
static void point(const Vert* v, bool sprite)
{
    float h = point_size * 0.5f;
    Vert q[4];
    int k;

    if (sprite && sprite_on) {
        sprite_x = v->x - h;
        sprite_y = v->y - h;
    }

    for (k = 0; k < 4; k++) {
        q[k] = *v;
        q[k].x += (k == 1 || k == 2) ? h : -h;
        q[k].y += (k >= 2) ? h : -h;
    }
    visible_triangle(&q[0], &q[1], &q[2]);
    visible_triangle(&q[0], &q[2], &q[3]);
    sprite_x = -1.0f;
}

void dev_draw(u32 prim, u32 count)
{
    Vert* v = malloc(sizeof(Vert) * (count ? count : 1));
    u32 i;

    soft_draws++;
    if (dropping()) {
        free(v);
        return;
    }
    run_flush_hook();
    if (soft_fill) {
        fill_program();
        draw_shaded = draw_hidden = draw_same = draw_clear = draw_full = draw_killed = draw_level = 0;
    }
    for (i = 0; i < count; i++) {
        transform(i, &v[i]);
    }
    switch (prim) {
    case DEV_PRIM_TRIANGLES:
        for (i = 0; i + 2 < count; i += 3) {
            triangle(&v[i], &v[i + 1], &v[i + 2]);
        }
        break;
    case DEV_PRIM_TRIANGLE_STRIP:
        for (i = 0; i + 2 < count; i++) {
            if (i & 1) {
                triangle(&v[i + 1], &v[i], &v[i + 2]);
            } else {
                triangle(&v[i], &v[i + 1], &v[i + 2]);
            }
        }
        break;
    case DEV_PRIM_TRIANGLE_FAN:
        for (i = 1; i + 1 < count; i++) {
            triangle(&v[0], &v[i], &v[i + 1]);
        }
        break;
    case DEV_PRIM_QUADS:
        for (i = 0; i + 3 < count; i += 4) {
            triangle(&v[i], &v[i + 1], &v[i + 2]);
            triangle(&v[i], &v[i + 2], &v[i + 3]);
        }
        break;
    default:
        for (i = 0; i < count; i++) {
            point(&v[i], prim == DEV_PRIM_POINTS);
        }
        break;
    }
    free(v);
    check_unseen(count);
    if (soft_trace != NULL) {
        trace_draw(count);
    }
}

void dev_draw_indexed(u32 prim, u32 offset, u32 count)
{
    const u8* p = vertex_mem(offset);
    u32 n = 0, i;
    Vert* v;

    soft_draws++;
    if (dropping()) {
        return;
    }
    run_flush_hook();
    if (soft_fill) {
        fill_program();
        draw_shaded = draw_hidden = draw_same = draw_clear = draw_full = draw_killed = draw_level = 0;
    }
    for (i = 0; i < count; i++) {
        u32 k = (u32) (p[2 * i] << 8 | p[2 * i + 1]);

        n = k + 1 > n ? k + 1 : n;
    }
    v = malloc(sizeof(Vert) * (n ? n : 1));
    for (i = 0; i < n; i++) {
        transform(i, &v[i]);
    }
#define IDX(j) ((u32) (p[2 * (j)] << 8 | p[2 * (j) + 1]))
    if (prim == DEV_PRIM_TRIANGLES) {
        for (i = 0; i + 2 < count; i += 3) {
            triangle(&v[IDX(i)], &v[IDX(i + 1)], &v[IDX(i + 2)]);
        }
    } else {
        for (i = 0; i < count; i++) {
            point(&v[IDX(i)], prim == DEV_PRIM_POINTS);
        }
    }
#undef IDX
    free(v);
    check_unseen(count);
    if (soft_trace != NULL) {
        trace_draw(count);
    }
}

void dev_clear(bool color, bool alpha, bool depth, u32 argb, u32 z24)
{
    u32 x, y;

    if (dropping()) {
        return;
    }
    if (soft_trace != NULL) {
        fprintf(soft_trace, "wipe %u %u,%u %ux%u color %d%d depth %d %08x of %x\n", presents, sc_x, sc_y, sc_w, sc_h, color,
                alpha, depth, argb, target.color_offset);
    }
    for (y = sc_y; y < sc_y + sc_h && y < target.height; y++) {
        for (x = sc_x; x < sc_x + sc_w && x < target.width; x++) {
            u32* cp = (u32*) (local + target.color_offset + y * target.color_pitch + x * 4);

            if (color && x < OWNED_W && y < OWNED_H && target.width >= 640) {
                owner[y * OWNED_W + x] = 0;
            }
            if (color) {
                *cp = (*cp & 0xFF000000) | (argb & 0xFFFFFF);
            }
            if (alpha) {
                *cp = (*cp & 0xFFFFFF) | (argb & 0xFF000000);
            }
            if (depth && target.depth_pitch) {
                *(u32*) (local + target.depth_offset + y * target.depth_pitch + x * 4) = z24 << 8;
            }
        }
    }
}

void dev_barrier(void) {}

void dev_time(bool on) {}

// No RSX: FZGX_HOST_ADAPT=n has every n-th picture of a pair of groups of n take long, to see both numbers of samples.
u32 dev_picture_us(u32* picture)
{
    static int every = -1;

    if (every < 0) {
        every = getenv("FZGX_HOST_ADAPT") != NULL ? atoi(getenv("FZGX_HOST_ADAPT")) : 0;
    }
    *picture = presents;
    return every <= 0 ? 0 : presents / (u32) every % 2 ? 18000 : 5000;
}

void dev_time_kind(int kind)
{
    soft_kind = kind;
}

void* dev_main_alloc(u32 size)
{
    return calloc(1, size);
}

void dev_read_points(u32* dst, u32 src_offset, u32 src_pitch, u32 num, u32 den, u32 dy, u32 w, u32 h)
{
    u32 x, y;

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            *dst++ = *(const u32*) (local + src_offset + y * dy * src_pitch + x * num / den * 4);
        }
    }
}

void dev_flush(void)
{
    run_flush_hook();
}

// Everything is drawn at once.
uint32_t dev_mark(void)
{
    run_flush_hook();
    return 0;
}

void dev_wait_mark(uint32_t mark) {}

void dev_finish(void)
{
    run_flush_hook();
}

void dev_set_present_programs(const u32 (*vp)[4], u32 vp_n, u32 vp_inputs, u32 vp_outputs, u32 fp_offset,
                              u32 fp_regs, u16 fp_texcoords, bool fp_half)
{
}

void dev_screen_size(unsigned* w, unsigned* h)
{
    *w = SCREEN_W;
    *h = SCREEN_H;
}

bool dev_screen_wide(void)
{
    return true;
}

void dev_present(u32 src_offset, u32 src_pitch, u32 w, u32 h, bool wide, const DevOverlay* overlay)
{
    char path[300];
    FILE* f;
    u32 x, y;
    int i;

    // The attributes rsxdev_cell.c's present pass binds (its quad), so the backend binds its own again after it.
    for (i = 0; i < 16; i++) {
        dev_attrib(i, 0, 0, 0, 2);
    }
    dev_attrib(0, 0, 24, 4, 2);
    dev_attrib(8, 16, 24, 2, 2);
    surface_shown++;
    for (i = 0; i < SURFACES; i++) {
        if (surfaces[i].offset == src_offset && surfaces[i].mem != NULL) {
            surfaces[i].shown = surface_shown;
        }
    }
    if (soft_trace != NULL) {
        own_report();
    }
    presents++;
    soft_width = w;
    soft_height = h;
    if (soft_fill && nfills != 0) {
        if (dump_prefix[0] != 0 && presents % dump_every == 0 && presents >= soft_dump_from) {
            fill_report();
            fprintf(stderr, "unseen: %u draws marked so far, %u with pixels\n", unseen_draws, unseen_wrong);
            nfills = fill_copies = 0;
        }
    }
    if (soft_drop && (dump_prefix[0] == 0 || presents % dump_every != 0 || presents < soft_dump_from)) {
        return;
    }
    for (y = 0; y < SCREEN_H; y++) {
        for (x = 0; x < SCREEN_W; x++) {
            u32 sx = x * w / SCREEN_W, sy = y * h / SCREEN_H;
            screen[y * SCREEN_W + x] = *(u32*) (local + src_offset + sy * src_pitch + sx * 4);
        }
    }
    if (overlay != NULL && overlay->pixels != 0) {
        u32 x0 = overlay->corner ? SCREEN_W / 16 : (SCREEN_W - overlay->w) / 2;
        u32 y0 = overlay->corner ? SCREEN_H / 16 : (SCREEN_H - overlay->h) / 2;

        for (y = 0; y < overlay->h; y++) {
            for (x = 0; x < overlay->w; x++) {
                u32 s = ((const u32*) (uintptr_t) overlay->pixels)[y * overlay->w + x], a = s >> 24, out = 0, c;
                u32* d = &screen[(y0 + y) * SCREEN_W + x0 + x];

                for (c = 0; c < 24; c += 8) {
                    out |= (((s >> c) & 0xFF) * a + ((*d >> c) & 0xFF) * (255 - a)) / 255 << c;
                }
                *d = out;
            }
        }
    }
    if (dump_prefix[0] == 0 || presents % dump_every != 0) {
        return;
    }
    snprintf(path, sizeof(path), "%s%03u.ppm", dump_prefix, presents);
    f = fopen(path, "wb");
    if (f == NULL) {
        return;
    }
    // A larger picture whole, without the overlay.
    if (w > SCREEN_W) {
        fprintf(f, "P6\n%u %u\n255\n", w, h);
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                u32 p = *(u32*) (local + src_offset + y * src_pitch + x * 4);
                u8 rgb[3] = { (u8) (p >> 16), (u8) (p >> 8), (u8) p };
                fwrite(rgb, 1, 3, f);
            }
        }
        fclose(f);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (y = 0; y < SCREEN_W * SCREEN_H; y++) {
        u8 rgb[3] = { (u8) (screen[y] >> 16), (u8) (screen[y] >> 8), (u8) screen[y] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

// The vertical blank at 59.94 Hz on a host thread, from absolute times so it does not drift.
static void* vblank_main(void* arg)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    for (;;) {
        t.tv_nsec += 16683350;
        if (t.tv_nsec >= 1000000000) {
            t.tv_nsec -= 1000000000;
            t.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
        vblank_fn();
    }
    return NULL;
}

void dev_set_vblank(void (*fn)(void))
{
    pthread_t thread;

    vblank_fn = fn;
    pthread_create(&thread, NULL, vblank_main, NULL);
    pthread_detach(thread);
}

void dev_debug_state(char* buf, unsigned size)
{
    snprintf(buf, size, "software RSX: %u draws, %u presents, %u local blocks", soft_draws, presents, nblocks);
}

bool dev_debug_dump_stall(void)
{
    return false;
}

// A picture is shown as soon as it is presented.
uint32_t dev_flips_pending(void)
{
    return 0;
}
