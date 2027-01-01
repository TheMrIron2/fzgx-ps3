// The RSX as the GX backend uses it. rsxdev_cell.c drives the RSX through PSL1GHT; tests/rsxdev_soft.c draws the
// same calls in software. stdint types only: PSL1GHT's and the SDK's u64 differ, so their headers never meet.
#ifndef PS3_GX_RSXDEV_H
#define PS3_GX_RSXDEV_H

#include <stdbool.h>
#include <stdint.h>

// GCM values the backend passes through.
#define DEV_PRIM_POINTS 1
#define DEV_PRIM_LINES 2
#define DEV_PRIM_LINE_STRIP 4
#define DEV_PRIM_TRIANGLES 5
#define DEV_PRIM_TRIANGLE_STRIP 6
#define DEV_PRIM_TRIANGLE_FAN 7
#define DEV_PRIM_QUADS 8
#define DEV_FUNC_NEVER 0x0200 // + GX compare function 0-7
#define DEV_ZERO 0
#define DEV_ONE 1
#define DEV_SRC_COLOR 0x0300
#define DEV_ONE_MINUS_SRC_COLOR 0x0301
#define DEV_SRC_ALPHA 0x0302
#define DEV_ONE_MINUS_SRC_ALPHA 0x0303
#define DEV_DST_ALPHA 0x0304
#define DEV_ONE_MINUS_DST_ALPHA 0x0305
#define DEV_DST_COLOR 0x0306
#define DEV_ONE_MINUS_DST_COLOR 0x0307
#define DEV_EQ_ADD 0x8006
#define DEV_EQ_REVERSE_SUBTRACT 0x800B
#define DEV_WRAP_REPEAT 1
#define DEV_WRAP_MIRROR 2
#define DEV_WRAP_CLAMP 3
#define DEV_FILTER_NEAREST 1
#define DEV_FILTER_LINEAR 2
#define DEV_FILTER_NEAREST_MIP_NEAREST 3
#define DEV_FILTER_LINEAR_MIP_NEAREST 4
#define DEV_FILTER_NEAREST_MIP_LINEAR 5
#define DEV_FILTER_LINEAR_MIP_LINEAR 6
// Vertex program slots for the backend; the present pass loads its program into the 8 after them (512 in all).
#define DEV_VP_SLOTS 504
// A vertex or index offset with this bit is in local memory; without it, an IO offset (the vertex ring).
#define DEV_LOCAL 0x80000000u

typedef struct DevTarget {
    uint32_t color_offset, color_pitch;
    uint32_t depth_offset, depth_pitch; // depth_pitch 0: no depth buffer
    uint16_t width, height;
    uint16_t samples; // in each pixel, 0 is 1. 2: side by side in the memory, so a line has twice the bytes; 4: two lines of two
} DevTarget;

// How the RSX keeps a texture: 32 bits a texel; DXT1 blocks; one byte, read as all four channels; a byte of alpha and
// one read as the three colours; 16 bits, opaque.
enum { TEX_ARGB8, TEX_DXT1, TEX_I8, TEX_AI8, TEX_RGB565, TEX_RGB555, TEX_KINDS };

// A texture in local memory, or with main in main memory: linear (pitch bytes per row, one level) or swizzled (power-of-two sides, the levels one
// after the other).
typedef struct DevTexture {
    uint32_t offset, pitch;
    uint16_t width, height;
    uint8_t levels, swizzled, kind, main;
    uint8_t wrap_s, wrap_t, min_filter, mag_filter;
    uint16_t min_lod, max_lod; // 4.8 fixed point
    int16_t lod_bias;         // 4.8 fixed point, signed
    uint8_t aniso;            // samples along a slanted surface: 1 (or 0), 2, 4, 8, 16
} DevTexture;

bool dev_init(void);
void* dev_local_alloc(uint32_t align, uint32_t size, uint32_t* offset);
void dev_local_free(void* ptr);
// The same from the end of the memory, for what may stay long: the EFB's copies.
void* dev_local_alloc_top(uint32_t align, uint32_t size, uint32_t* offset);
// For fragment programs, which stay until the game ends: in one place, not between the textures.
void* dev_program_alloc(uint32_t size, uint32_t* offset);
void dev_program_free(void* ptr);
void dev_local_log(void);
// The bytes of a block of dev_local_alloc or dev_local_alloc_top.
uint32_t dev_local_size(const void* ptr);
// Main memory that the RSX reads textures from, 128-byte aligned; its offset is for DevTexture with main. NULL when it
// is full: DEV_TEXTURE_POOL bytes, or as many as are free at the first call. The PPE writes it as any memory.
#define DEV_TEXTURE_POOL (64u << 20)
void* dev_texture_alloc(uint32_t size, uint32_t* offset);
void dev_texture_free(void* ptr);
uint32_t dev_texture_used(void);
// Memory for a render target, or for the depth buffer, whose lines have this pitch: tiled where the RSX has that pitch,
// so that a block of pixels is in one place of the memory, and depths compressed. The RSX reads and writes it as if its
// lines were plain; the PPE must not. With samples 2 or 4 those of a pixel are kept as one where they are the same; there may be one
// such target for colours and one for depths. dev_target_free waits for the RSX.
void* dev_target_alloc(uint32_t size, uint32_t pitch, bool depth, uint32_t samples, uint32_t* offset);
void dev_target_free(void* ptr, uint32_t offset);
// The same for memory that the caller has, at a multiple of 64 KB, and the end of it. dev_target_leave waits for the RSX.
void dev_target_place(uint32_t offset, uint32_t size, uint32_t pitch, bool depth, uint32_t samples);
void dev_target_leave(uint32_t offset);
// The smallest pitch of a tiled target whose lines have these bytes.
uint32_t dev_target_pitch(uint32_t bytes);
// The full-size pictures: what the game draws into, large textures it makes that way, its finished ones, and what the screen shows are all from one pool, so
// that a finished picture goes to the screen as it is.
#define DEV_SURFACE_PITCH 8192
#define DEV_SURFACE_LINES 1280 // the EFB at the largest size (backend.c), to whole blocks of 64 lines: 10 MB in all
// One that nobody holds and that the screen neither shows nor is about to; it may wait for the screen.
void* dev_surface_take(uint32_t* offset);
// The holder is done with it. The screen may still show it.
void dev_surface_give(uint32_t offset);
// One more for the pool, in memory of the caller: DEV_SURFACE_PITCH * DEV_SURFACE_LINES bytes at a multiple of 64 KB.
// dev_surface_recall asks for all of those back: dev_surface_take gives them to nobody from then on, and it is true once nobody
// holds one and the screen shows none. Only then the memory is the caller's again.
void dev_surface_lend(void* mem, uint32_t offset);
bool dev_surface_recall(void);
// Not wanted back after all, while dev_surface_recall was still false.
void dev_surface_recall_end(void);
// Antialiasing by SPUs. dev_smooth: the picture at offset, of w x h pixels, goes to them once the draws so far are in it, and they
// write what changes into it while the RSX goes on with others. False when there is no memory or no SPU for it. Only one is
// worked on, and after limit_us the rest stays as it is: commands from a second call on wait until the first is done, as those after dev_smooth_wait do.
bool dev_smooth(uint32_t offset, uint32_t w, uint32_t h, uint32_t limit_us);
void dev_smooth_wait(void);
// Its SPUs are free for other work again, until the next dev_smooth.
void dev_smooth_end(void);
// The load of its SPU i; false when there is none.
struct SpuLoad;
bool dev_smooth_load(uint32_t i, struct SpuLoad* out);
// The part of the depth buffer at offset that ZCull keeps the farthest depths of, block by block: it throws whole blocks
// of a draw's pixels away before the RSX shades them.
void dev_zcull(uint32_t offset, uint32_t w, uint32_t h, uint32_t samples);
// Turns the two on and off, to compare. Waits for the RSX; what the targets hold is lost when tiled changes.
void dev_memory_modes(bool tiled, bool zcull);
// The RSX's memory as the program found it, before the program ends.
void dev_shutdown(void);
// Sequential stores into local memory (write-combined on the PS3); size a multiple of 4.
void dev_write_local(void* dst, const void* src, uint32_t size);
// After others (SPUs) have written textures.
void dev_local_written(void);
// The vertex ring in main memory the RSX reads. Returns NULL when size does not fit; may wait for the RSX.
void* dev_ring_alloc(uint32_t size, uint32_t* io_offset);
// The free ring space up to the end of its segment, at least min bytes, 16-byte aligned; it may wait for the RSX.
// dev_ring_commit then keeps the first size bytes. No other ring call between the two.
void* dev_ring_reserve(uint32_t min, uint32_t* avail, uint32_t* io_offset);
void dev_ring_commit(uint32_t size);

void dev_target(const DevTarget* t);
void dev_viewport(const float scale[4], const float offset[4]);
void dev_scissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void dev_depth(bool test, uint32_t func, bool write);
// Only pixels whose depth in memory is from min to max, both in 0..1, whatever the depth test.
void dev_depth_bounds(bool on, float min, float max);
// Moves later polygons by units of the smallest depth step (negative: nearer); 0 turns the offset off.
void dev_depth_bias(float units);
void dev_blend(bool enable, uint16_t src, uint16_t dst, uint16_t eq);
// Blends the colours as dev_blend; the alpha written is the program's times alpha / 255, whatever was there. With over,
// the alpha that was there stays by the part the program's leaves: from it to alpha / 255 by the program's.
void dev_blend_alpha(uint16_t src, uint16_t dst, uint16_t eq, uint8_t alpha, bool over);
void dev_alpha_test(bool enable, uint32_t func, uint8_t ref);
// In a target with several samples in each pixel: a pixel's alpha is the part of its samples that is drawn, in place of a test
// for more than a half. Off after a change of the target.
void dev_alpha_cover(bool on);
void dev_color_mask(bool rgb, bool alpha);
// cull_cw: cull the primitives that are clockwise on the screen; cull_ccw the others.
void dev_cull(bool cull_cw, bool cull_ccw);
// All of the raster state at once, but for the sizes of points and lines: what the calls above would be given.
enum { DEV_BLEND_OFF, DEV_BLEND_ON, DEV_BLEND_ALPHA, DEV_BLEND_OVER }; // the last two: dev_blend_alpha, without and with over
typedef struct DevRaster {
    float scale[4], offset[4];
    uint16_t box[4]; // dev_scissor
    uint32_t depth_func, test_func;
    uint16_t src, dst, eq;
    uint8_t alpha, blend;
    uint8_t depth_test, depth_write, test, test_ref, cover, mask_rgb, mask_alpha, cull_cw, cull_ccw;
} DevRaster;
void dev_raster(const DevRaster* r);
void dev_point_size(float size);
// Points as sprites: texcoord 9 is the coordinate across the point, (0, 0) at the upper left.
void dev_point_sprite(bool on);
void dev_line_width(float width);
// Runs the n instructions at program slot start; ucode loads them there first, NULL means they are there.
// regs: temps used.
void dev_vertex_program(const uint32_t (*ucode)[4], uint32_t n, uint32_t start, uint32_t input_mask,
                        uint32_t output_mask, uint32_t regs);
void dev_vp_constants(uint32_t first, uint32_t count, const float* v);
// texcoords4: texcoords read with more than two components. depth: the program writes the depth in R1.z.
void dev_fragment_program(uint32_t offset, uint32_t regs, uint16_t texcoords, uint16_t texcoords4, bool depth, bool half,
                          bool kill);
// What a program finds in the y of its fog input, f being the x that the vertex program gave: with the GameCube's curve FOG_LINEAR
// (tevgen.h) f, FOG_EXP 2^(-8 f), FOG_EXP2 2^(-8 f * f), from 0 to 1. A present ends it.
void dev_fog(uint32_t curve);
// NULL disables the unit.
void dev_texture(int unit, const DevTexture* t);
// An attribute at offset (IO, or local with DEV_LOCAL); count 0 disables it.
void dev_attrib(int slot, uint32_t offset, uint32_t stride, uint32_t count, uint32_t type);
// The RSX's format word of an attribute (NV40 VTXFMT), as dev_attrib's arguments make it.
static inline uint32_t dev_attrib_format(uint32_t stride, uint32_t count, uint32_t type)
{
    return (stride & 0xFF) << 8 | (count & 0xFF) << 4 | (type & 0xFF);
}
// All 16 attributes: slot i of enabled at base + offset[i] with format[i], the others off. Only the slots that
// changed since the last call go to the RSX. A slot that is off has the format of dev_attrib_format(0, 0, VTX_F32) and
// offset 0; dev_attrib and a present make it send all of them again. same: the last call had this format, offset and
// enabled too, and no dev_attrib or present came between.
void dev_attribs(const uint32_t format[16], const uint32_t offset[16], uint32_t base, uint32_t enabled, bool same);

// The devices' shadow of the attribute registers. The RSX adds its base offset register to each slot's offset, so a draw
// with the last one's layout changes that one alone. base has DEV_LOCAL as dev_attribs' argument has.
typedef struct DevAttribs {
    bool valid;
    uint32_t enabled, base;
    uint32_t format[16], offset[16];
} DevAttribs;

// Slot i's offset word: the location in bit 31 (1 main memory), the inverse of DEV_LOCAL.
static inline uint32_t dev_attribs_offset(const uint32_t offset[16], uint32_t base, uint32_t enabled, uint32_t i)
{
    return ((enabled >> i) & 1) ? offset[i] | (~base & DEV_LOCAL) : DEV_LOCAL;
}

// The slots [*f0, *f1) whose format and [*o0, *o1) whose offset word differ from the shadow (all of them when it is not
// valid), which takes the new words. True when the base register changes. Shared, so the host check covers the console
// device's ranges.
static inline bool dev_attribs_diff(DevAttribs* d, const uint32_t format[16], const uint32_t offset[16], uint32_t base,
                                    uint32_t enabled, bool same, uint32_t* f0, uint32_t* f1, uint32_t* o0, uint32_t* o1)
{
    uint32_t slots;
    bool moved = !d->valid || ((d->base ^ base) & ~DEV_LOCAL) != 0;

    *f0 = *o0 = 16;
    *f1 = *o1 = 0;
    if (same && d->valid && ((d->base ^ base) & DEV_LOCAL) == 0) {
        d->base = base;
        return moved;
    }
    // A slot that is off now and was off has the same words.
    slots = d->valid ? enabled | d->enabled : 0xFFFF;
    d->enabled = enabled;
    d->base = base;
    for (; slots != 0; slots &= slots - 1) {
        uint32_t i = (uint32_t) __builtin_ctz(slots), o = dev_attribs_offset(offset, base, enabled, i);

        if (!d->valid || format[i] != d->format[i]) {
            *f0 = i < *f0 ? i : *f0;
            *f1 = i + 1;
            d->format[i] = format[i];
        }
        if (!d->valid || o != d->offset[i]) {
            *o0 = i < *o0 ? i : *o0;
            *o1 = i + 1;
            d->offset[i] = o;
        }
    }
    d->valid = true;
    return moved;
}

void dev_draw(uint32_t prim, uint32_t count);
// count u16 indices at offset (IO, or local with DEV_LOCAL), into the vertices of the bound attributes.
void dev_draw_indexed(uint32_t prim, uint32_t offset, uint32_t count);
// Clears the scissor rectangle of the target.
void dev_clear(bool color, bool alpha, bool depth, uint32_t argb, uint32_t z24);
// Main memory that the RSX can write, zeroed; one block, for dev_read_points. NULL when it is too large.
void* dev_main_alloc(uint32_t size);
// The RSX copies w x h pixels (4 bytes) from local memory to dst, inside dev_main_alloc's block: one of each num / den across
// (den a divisor of w), of every dy-th line, without gaps, after the draws so far. It does this later: until then the PPE reads what was there before.
void dev_read_points(uint32_t* dst, uint32_t src_offset, uint32_t src_pitch, uint32_t num, uint32_t den, uint32_t dy, uint32_t w,
                     uint32_t h);
// The RSX's working time on the last picture that it is known of, some three ago, in us; 0: not measured. *picture is its number.
uint32_t dev_picture_us(uint32_t* picture);
// Whether the RSX's working time is measured, for PROF_RSX. The time appears there about a tenth of a second late.
void dev_time(bool on);
// What the RSX works on from here: the measured time goes to that kind as well (ps3_prof.rsx_kinds). The RSX works on
// more than one draw at once, so a kind's time is not exact where kinds follow each other in small draws.
enum {
    DEV_KIND_SOLID,   // draws that cover what is behind them
    DEV_KIND_HAZE,    // clear draws that write a constant alpha: dust, glass (backend.c, DST_TWO_PASSES)
    DEV_KIND_CLEAR,   // other blended draws
    DEV_KIND_LIGHT,   // of those, the ones that only add to the picture
    DEV_KIND_SHIMMER, // draws that bend a texture by another
    DEV_KIND_FLAT,    // draws without a depth test: the 2D
    DEV_KIND_COPY,    // EFB copies and clears
    DEV_KIND_SHOW,    // the picture into the display buffer, with the overlay
    DEV_KIND_DEPTH,   // the depths for the PPE (peek_copy)
    DEV_KINDS
};
void dev_time_kind(int kind);
// Flips that the RSX was told to make and that no retrace has shown yet. Any thread.
uint32_t dev_flips_pending(void);
// Later draws wait until the RSX has finished all earlier work (render to texture, then sample it).
void dev_barrier(void);
// When local memory has no room for size bytes, for anything: fn frees some, more with each step from 0, and returns
// whether to try again.
void dev_set_full_hook(bool (*fn)(uint32_t size, uint32_t step));
// fn runs before each move of the RSX's PUT, the command buffer segments' too, after which the RSX reads what is
// queued (vx_drain). It must not send RSX commands.
void dev_set_flush_hook(void (*fn)(void));
void dev_flush(void);
// Waits until the RSX has run everything queued so far.
void dev_finish(void);
// dev_finish in two parts: a mark after the commands so far, which go to the RSX, and a wait until it has done them.
uint32_t dev_mark(void);
void dev_wait_mark(uint32_t mark);
// The present pass's programs: position and texcoord 0 as they are, the texel as it is (the backend builds them).
void dev_set_present_programs(const uint32_t (*vp)[4], uint32_t vp_n, uint32_t vp_inputs, uint32_t vp_outputs,
                              uint32_t fp_offset, uint32_t fp_regs, uint16_t fp_texcoords, bool fp_half);
// The pixels of the screen that the presents fill.
void dev_screen_size(unsigned* w, unsigned* h);
// Whether the display is 16:9.
bool dev_screen_wide(void);
// A picture over the presented one, centred or in the upper left corner, a pixel of the screen each: A8R8G8B8 in main
// memory, w a multiple of 16, at most DEV_OVERLAY_BYTES. The device copies them when serial changes.
#define DEV_OVERLAY_BYTES (5u << 19)
typedef struct DevOverlay {
    uint32_t pixels;  // their address, or 0: the *_cell.c files have larger pointers (ps3/Makefile)
    uint16_t w, h;
    uint32_t serial;
    bool corner;
} DevOverlay;
// Shows the A8R8G8B8 rectangle at local src (w x h, pitch bytes) on the screen at 4:3 (16:9 when wide), with
// overlay over it (NULL or no pixels: none), and flips. A surface with the screen's size and shape is shown itself, with a
// corner overlay drawn into it; others are drawn into a surface of the screen's size.
void dev_present(uint32_t src_offset, uint32_t src_pitch, uint32_t w, uint32_t h, bool wide,
                 const DevOverlay* overlay);
// fn runs on each vertical blank of the display, on a system thread. Call after dev_init.
void dev_set_vblank(void (*fn)(void));
// The flips, the RSX's GET and PUT and the fence labels, as text (step 3 diagnostics).
void dev_debug_state(char* buf, unsigned size);
// To call each second. Logs what the RSX hangs at once, when neither GET nor the last label moved in two calls and there are
// commands left: its error, the last piece of work it began, the memory in use and all commands since that label. Returns true
// on that call.
bool dev_debug_dump_stall(void);
#ifdef PS3_DUMP_FRAMES
// RPCS3 builds only: waits for the RSX, then writes the w x h pixels at mem to /dev_hdd0/tmp as raw XRGB.
void dev_debug_dump(const char* name, uint32_t n, const void* mem, uint32_t pitch, uint32_t w, uint32_t h);
#endif
#ifdef GX_ONE_CHECK
// Host check build (tests/rsxdev_soft.c): whether draws reach the picture now.
bool dev_debug_drawing(void);
#endif

#if defined(GX_ATTRIB_CHECK) || defined(GX_STATE_CHECK) || defined(GX_SETUP_CHECK)
// Host check builds (tests/rsxdev_soft.c): the attribute format and offset registers as the commands left them
// (the base added, location in bit 31, 1 main memory), and the raster state as bytes (at most size; returns the length).
void dev_debug_attribs(uint32_t format[16], uint32_t offset[16]);
uint32_t dev_debug_raster(void* out, uint32_t size);
#endif

#endif
