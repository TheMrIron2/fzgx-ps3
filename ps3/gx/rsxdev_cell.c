// The device layer on the RSX through PSL1GHT. Init, display and flip as DolphinPS3's RSXDevice and RSXPresenter,
// which run on hardware.
#include "rsxdev.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <rsx/nv40.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>

#include "../os/diag.h"
#include "../os/prof.h"
#include "../os/sys.h"
#include "../os/udplog.h"
#include "pool.h"
#include "ranges.h"
#include "rsxcmd.h"
#include "blur.h"
#include "smooth_shared.h"

// Main memory mapped for the RSX: the command buffer, the vertex ring, then what the RSX writes for the PPE. The samples'
// 32 MB wastes RAM.
#define HOST_SIZE (9u << 20)
#define CB_SIZE (1u << 20)
#define READ_SIZE (1u << 20)
#define RING_SIZE (HOST_SIZE - CB_SIZE - READ_SIZE)
#define RING_SEGMENTS 4
// Labels below 64 belong to the system.
#define LABEL_SYNC 200
#define LABEL_RING 201
#define LABEL_SMOOTH 202
#define LABEL_FLIP 203
#define LABEL_BLUR 204
#define WAIT_US 2000000
// Unverified on hardware: the GCM front face whose triangles are clockwise on the screen (window y down).
#define SCREEN_CW_FRONTFACE GCM_FRONTFACE_CW

static gcmContextData* ctx;
static u8* host;
static u8* ring;
static u32 ring_off, ring_pos, ring_seg;
static u32 ring_fence[RING_SEGMENTS], ring_value;
static u32 sync_value;
static u32 target_w, target_h;
static u32 last_depth_offset, last_depth_pitch;
static bool cull_cw_on, cull_ccw_on;
static bool tex_dirty = true; // the RSX's texture cache may hold old data

static u32 disp_w, disp_h, disp_aspect;
static volatile u32 flips_done;
static u32 flips_queued;
static u32 flips_unseen; // flips that another one replaced before the screen showed them
// The pool of dev_surface_take. The game's picture, its two finished ones and three for the screen; one more when the game
// uses more addresses for its finished pictures, and one for each large texture that it draws (backend.c, SWAPS).
// These from the start, as later there may be no place this large between the textures; backend.c lends more. With 4 samples
// a pixel at 1920x1080 it lends none: a finished picture, three for the screen, the one being made and one to spare.
#define SURFACES_FIRST 6
#define SURFACES 11
// gcm's display buffers, and the surface that each is now.
#define DISPLAY_BUFFERS 8
#define NO_SURFACE 0xFF
static u8 display[DISPLAY_BUFFERS] = { [0 ... DISPLAY_BUFFERS - 1] = NO_SURFACE };
static struct {
    void* mem;
    u32 offset;
    u32 flip; // the last flip to it, counted as flips_queued; 0: none
    bool held, overlaid, lent;
} surfaces[SURFACES];
static u32 nsurfaces;
static bool recalled; // the lent ones are not given out
static u32 present_vp[8][4];
static u32 present_vp_n, present_vp_in, present_vp_out;
static u32 present_fp_off, present_fp_regs;
static u16 present_fp_tc;
static bool present_fp_half;

static void (*vblank_fn)(void);
static void (*flush_hook)(void);

// librsx's call of the context callback (rsx_function_macros.h): it loads a 32-bit descriptor and switches r2.
s32 rsxContextCallback(gcmContextData* context, u32 count);

// The system's callback, and ours as the 32-bit descriptor (entry, TOC) rsxContextCallback calls.
static gcmContextCallback sys_callback;
static u32 hook_opd[2];

// The RSX gets its commands in pieces, each at a move of PUT, and notes the time before and after each: the times between
// two pieces are waits for the PPE. A new kind of work (dev_time_kind) starts a piece too. The times are read once the
// picture they belong to is TIME_LATE pictures old, when the RSX has long done it.
#define TIMED 1024 // two reports each, of the RSX's 2048
#define TIME_LATE 3
static bool time_on, time_open;
static u32 time_piece, time_read;
static u64 time_last; // the end of the last piece read
static int time_kind;
static u8 piece_kind[TIMED];
static u32 piece_picture[TIMED];
static u32 piece_at[TIMED]; // where its commands start, for dev_debug_dump_stall
void dev_time(bool on)
{
    time_on = on;
}

static void time_begin(void)
{
    if (time_on) {
        time_open = true;
        piece_kind[time_piece % TIMED] = (u8) time_kind;
        piece_picture[time_piece % TIMED] = flips_queued;
        piece_at[time_piece % TIMED] = (u32) ((u8*) ctx->current - (u8*) host);
        rsxSetTimeStamp(ctx, time_piece % TIMED * 2);
    }
}

// The time of the picture that is being read, and of the last one that all is known of.
static struct {
    u32 picture;
    u64 ticks;
} time_sum, time_whole;

u32 dev_picture_us(u32* picture)
{
    *picture = time_whole.picture;
    return time_on ? (u32) (time_whole.ticks * 1000000 / ps3_sys_timebase_freq()) : 0;
}

// Without room for the command, the piece goes on into the next.
static void time_end(void)
{
    static u32 slow;
    const volatile gcmReportData* report;

    if (!time_open || ctx->current + 2 > ctx->end) {
        return;
    }
    time_open = false;
    rsxSetTimeStamp(ctx, time_piece % TIMED * 2 + 1);
    time_piece++;
    while (time_read != time_piece &&
           (flips_queued - piece_picture[time_read % TIMED] >= TIME_LATE || time_piece - time_read >= TIMED)) {
        report = gcmGetReportDataAddress(time_read % TIMED * 2);
        // Nanoseconds.
        u64 from = report[0].timer, to = report[1].timer;

        // The pieces follow each other. One from before the last one's end has the start of an older piece in its place.
        if (from < to && from >= time_last && to - from < 1000000000) {
            time_last = to;
            to = (to - from) * ps3_sys_timebase_freq() / 1000000000;
            if (piece_picture[time_read % TIMED] != time_sum.picture) {
                time_whole = time_sum;
                time_sum.picture = piece_picture[time_read % TIMED];
                time_sum.ticks = 0;
            }
            time_sum.ticks += to;
            ps3_prof.ticks[PROF_RSX] += to;
            ps3_prof.rsx_kinds[piece_kind[time_read % TIMED]] += to;
        } else if (from < to && from >= time_last && slow < 20) {
            slow++;
            time_last = to;
            ps3_log("rsxdev: %u ms for one piece of kind %u, not counted\n", (u32) ((to - from) / 1000000),
                    piece_kind[time_read % TIMED]);
        }
        time_read++;
    }
}

static void flush(void)
{
    if (flush_hook != NULL) {
        flush_hook();
    }
    time_end();
    rsxFlushBuffer(ctx);
    if (!time_open) {
        time_begin();
    }
}

// At each command buffer segment's end the system's callback moves PUT: the flush hook runs before it.
static s32 segment_callback(gcmContextData* context, u32 count)
{
    s32 r;

    if (flush_hook != NULL) {
        flush_hook();
    }
    context->callback = sys_callback;
    time_end();
    r = rsxContextCallback(context, count);
    if (r == 0 && !time_open) {
        time_begin();
    }
    context->callback = (gcmContextCallback) (uintptr_t) hook_opd;
    return r;
}

static void hook_segments(void)
{
    // An ELFv1 function pointer is its descriptor: entry, then TOC, both below 4 GB.
    const u64* opd = (const u64*) (uintptr_t) segment_callback;

    hook_opd[0] = (u32) opd[0];
    hook_opd[1] = (u32) opd[1];
    sys_callback = ctx->callback;
    ctx->callback = (gcmContextCallback) (uintptr_t) hook_opd;
    ps3_log("rsxdev: segment callback %08x wrapped (entry %08x, TOC %08x); segment %u bytes\n",
            (u32) (uintptr_t) sys_callback, hook_opd[0], hook_opd[1], (u32) (ctx->end - ctx->begin) * 4);
}

// The command buffer is a ring twice as large as the PPE's cache: without this each line of it would come from memory,
// only to be written over. The lines from the next command up to here are cleared in the cache instead. All of them are
// free: the callback waits until the RSX has left a segment before it gives it out, and the RSX reads up to PUT.
#define CLEAR_AHEAD 512
static u32 cmd_cleared;

static __attribute__((noinline)) void cmd_clear(u32 at, u32 bytes)
{
    const u32 end = (u32) ctx->end & ~127u, to = at + bytes + CLEAR_AHEAD;

    // After a librsx call or in a new segment: from the first whole line.
    if (cmd_cleared - at > CLEAR_AHEAD * 2 + bytes) {
        cmd_cleared = (at + 127) & ~127u;
    }
    for (; cmd_cleared < to && cmd_cleared < end; cmd_cleared += 128) {
        __asm__ volatile("dcbz 0,%0" : : "b"((u64) cmd_cleared) : "memory");
    }
}

// Where the next commands go, n words at most; cmd_end takes the end of what was written. NULL when the callback finds no
// space, as librsx's calls then write nothing.
static inline CmdPtr cmd_begin(u32 n)
{
    if (__builtin_expect(ctx->current + n > ctx->end, 0) && rsxContextCallback(ctx, n) != 0) {
        return NULL;
    }
    // Unsigned: also when cmd_cleared lies behind.
    if (__builtin_expect(cmd_cleared - (u32) ctx->current - n * 4 > CLEAR_AHEAD * 2, 0)) {
        cmd_clear((u32) ctx->current, n * 4);
    }
    return ctx->current;
}

static inline void cmd_end(CmdPtr p)
{
    ctx->current = (u32*) p;
}

void dev_time_kind(int kind)
{
    if (kind == time_kind) {
        return;
    }
    time_kind = kind;
    // Room for both times first: a new segment ends the piece by itself.
    if (time_open && cmd_begin(8) != NULL) {
        time_end();
        if (!time_open) {
            time_begin();
        }
    }
}

void dev_set_flush_hook(void (*fn)(void))
{
    flush_hook = fn;
}

uint32_t dev_flips_pending(void)
{
    return *(volatile u32*) &flips_queued - flips_done;
}

static volatile u32 vblanks;

static void on_flip(const u32 head)
{
    static u32 last;
    const u32 since = vblanks - last;

    // More is loading.
    if (since > 1 && since <= 8) {
        ps3_prof.repeats += since - 1;
    }
    last = vblanks;
    flips_done++;
}

// The RSX's own word on what went wrong: called on a thread of the system.
static volatile u32 errors, error_value, error_get;

static void on_error(const u32 value)
{
    if (errors == 0) {
        error_value = value;
        error_get = gcmGetControlRegister()->get;
    }
    errors++;
}

// Where the commands behind the last labels start.
#define MARKS 64
static struct {
    u32 value, at;
} marks[MARKS];

static void mark_note(void)
{
    marks[sync_value % MARKS].value = sync_value;
    marks[sync_value % MARKS].at = (u32) ((u8*) ctx->current - (u8*) host);
}

void dev_debug_state(char* buf, unsigned size)
{
    gcmControlRegister* reg = gcmGetControlRegister();
    u32 get = reg->get, put = reg->put;
    int n = snprintf(buf, size, "flips %u queued, %u done, %u never seen; RSX get %08x put %08x; labels sync %u of %u, ring %u of %u",
                     flips_queued, flips_done, flips_unseen, get, put, *(volatile u32*) gcmGetLabelAddress(LABEL_SYNC), sync_value,
                     *(volatile u32*) gcmGetLabelAddress(LABEL_RING), ring_value);

    // The command buffer is the start of the IO-mapped host region, so GET is an offset into host.
    if (get != put && get >= 16 && get + 16 <= CB_SIZE && n > 0 && (unsigned) n < size) {
        const volatile u32* w = (const volatile u32*) (host + get - 16);

        snprintf(buf + n, size - (unsigned) n, "; commands at get-16: %08x %08x %08x %08x | %08x %08x %08x %08x",
                 w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
}

// The RSX fetches commands some hundred words before it does them, so GET alone does not tell what it hangs at: that lies
// between the last label it wrote and GET. The last piece of dev_time that it began narrows it down.
#define DUMP_WORDS 8192u
static void tiles_log(void);

bool dev_debug_dump_stall(void)
{
    static u32 last_get = ~0u, last_done, still;
    static bool dumped;
    const gcmControlRegister* reg = gcmGetControlRegister();
    const u32 get = reg->get, put = reg->put, done = *(volatile u32*) gcmGetLabelAddress(LABEL_SYNC);
    const volatile u32* w = (const volatile u32*) host;
    const u32 ring_words = CB_SIZE / 4;
    u32 i, k, at, n, from, piece;
    u64 last = time_last;

    still = get != put && get == last_get && done == last_done ? still + 1 : 0;
    last_get = get;
    last_done = done;
    if (still < 2 || dumped || get >= CB_SIZE) {
        return false;
    }
    dumped = true;
    ps3_log("rsxdev: stall: GET %08x, PUT %08x, label %u of %u, flip %u of %u; %u errors, the first %08x at GET %08x\n", get, put,
            done, sync_value, *(volatile u32*) gcmGetLabelAddress(LABEL_FLIP), flips_queued, errors, error_value, error_get);
    // A piece's start is newer than the one before it as far as the RSX came; behind that lie times of an earlier round.
    piece = time_read - 1;
    for (i = time_read; i != time_piece; i++) {
        const volatile gcmReportData* report = gcmGetReportDataAddress(i % TIMED * 2);

        if (report[0].timer <= last) {
            break;
        }
        last = report[0].timer;
        piece = i;
    }
    for (i = piece - 2; (s32) (i - piece) <= 2 && (s32) (i - time_piece) <= 0; i++) {
        ps3_log("rsxdev: stall: piece %d from the last one begun: kind %u, picture %u, commands from %08x\n", (int) (i - piece),
                piece_kind[i % TIMED], piece_picture[i % TIMED], piece_at[i % TIMED]);
    }
    ps3_log("rsxdev: stall: target %ux%u, depths at %08x\n", target_w, target_h, last_depth_offset);
    tiles_log();
    from = marks[done % MARKS].value == done ? marks[done % MARKS].at / 4 : (get / 4 + ring_words - 1024) % ring_words;
    n = (get / 4 + ring_words - from) % ring_words;
    if (n > DUMP_WORDS) {
        from = (get / 4 + ring_words - DUMP_WORDS) % ring_words;
        n = DUMP_WORDS;
    }
    for (i = 0; i < n; i += 16) {
        char line[16 * 9 + 1];

        for (k = 0; k < 16; k++) {
            at = (from + i + k) % ring_words;
            snprintf(line + k * 9, 10, " %08x", w[at]);
        }
        ps3_log("rsxdev: cmd %08x:%s\n", (from + i) % ring_words * 4, line);
        // The log goes out as single packets.
        usleep(500);
    }
    return true;
}

// The picture for the SPUs, and what they share. NULL until the first dev_smooth or dev_blur, of which only one is in use: the picture
// is at the same place, and the blur has the depths behind it.
#define SMOOTH_SIZE (12u << 20)
#define SMOOTH_DEPTHS (9u << 20)
#define SMOOTH_BLUR 32768u // the blur's shared block
#define SMOOTH_PICTURE 65536u // behind the shared block; a tile also reads a row before and behind the picture
#define SMOOTH_THRESHOLD 24
static SmoothShared* smooth;
static u8* smooth_mem;
static BlurShared* blur;
static BlurJob* blur_jobs;
static u32 blur_asked, blur_late;
static u32 smooth_off, smooth_asked, smooth_late;
static bool smooth_runs;
bool smooth_start(SmoothShared* shared);
void smooth_stop(void);

// The screen shows the last flip that the RSX came to before a retrace, and tells of it once: were there two, on_flip counts one
// too few, for good. Then dev_present waits without an end after the second time. LABEL_FLIP says how far the RSX is. What it
// had come to two retraces ago was on the screen a retrace ago, and on_flip was called for it since.
static void flips_check(void)
{
    static u32 before[2];
    const u32 missed = before[1] - flips_done;

    if ((s32) missed > 0) {
        flips_unseen += missed;
        flips_done = before[1];
    }
    before[1] = before[0];
    before[0] = *(volatile u32*) gcmGetLabelAddress(LABEL_FLIP);
}

static void on_vblank(const u32 head)
{
    vblanks++;
    flips_check();
    if (smooth != NULL) {
        volatile u32* label = (volatile u32*) gcmGetLabelAddress(LABEL_SMOOTH);
        static u32 last;
        const u32 done = *(volatile u32*) &smooth->done;

        // The SPU writes the label itself. Were that lost, the RSX would wait for good.
        if (done == last && (s32) (done - *label) > 0) {
            *label = done;
            smooth_late++;
        }
        last = done;
    }
    if (blur != NULL) {
        volatile u32* label = (volatile u32*) gcmGetLabelAddress(LABEL_BLUR);
        static u32 last;
        const u32 done = *(volatile u32*) &blur->done;

        if (done == last && (s32) (done - *label) > 0) {
            *label = done;
            blur_late++;
        }
        last = done;
    }
    if (vblank_fn != NULL) {
        vblank_fn();
    }
}

void dev_set_vblank(void (*fn)(void))
{
    vblank_fn = fn;
    gcmSetVBlankHandler(on_vblank);
}

static bool wait_label(u8 index, u32 value)
{
    volatile u32* label = (volatile u32*) gcmGetLabelAddress(index);
    u32 waited = 0;
    uint64_t t = ps3_prof_now();

    ps3_diag.gp_wait = 3;
    while ((s32) (*label - value) < 0) {
        if (waited > WAIT_US) {
            ps3_diag.gp_wait = 0;
            ps3_log("rsxdev: label %u not at %u after 2 s (it is %u)\n", index, value, *label);
            return false;
        }
        usleep(30);
        waited += 30;
    }
    ps3_diag.gp_wait = 0;
    ps3_prof_lap(PROF_GP_RSX, &t);
    return true;
}

// All of the RSX's memory that librsx has left, as one block of its heap: that heap's lists are in the RSX's memory, and
// slow to read (ranges.h).
#define LOCAL_ALIGN 0x10000u
static Ranges local;
static u8* local_mem;
static u32 local_offset;

static void local_init(void)
{
    gcmConfiguration config;
    u32 size;

    gcmGetConfiguration(&config);
    for (size = config.localSize & ~(LOCAL_ALIGN - 1); local_mem == NULL && size > LOCAL_ALIGN; ) {
        size -= LOCAL_ALIGN;
        local_mem = rsxMemalign(LOCAL_ALIGN, size);
    }
    if (local_mem == NULL) {
        return;
    }
    rsxAddressToOffset(local_mem, &local_offset);
    ranges_init(&local, size);
    ps3_log("rsxdev: %u KB of the RSX's memory from %08x, of %u KB\n", size >> 10, local_offset, config.localSize >> 10);
}

static bool (*full_hook)(u32 size, u32 step);

void dev_set_full_hook(bool (*fn)(u32 size, u32 step))
{
    full_hook = fn;
}

static void* local_take(u32 align, u32 size, u32* offset, u32 (*take)(Ranges* m, u32 size, u32 align))
{
    static u32 logged;
    u32 at, step;

    if (local_mem == NULL) {
        local_init();
    }
    at = local_mem != NULL ? take(&local, size, align) : RANGES_NONE;
    for (step = 0; at == RANGES_NONE && full_hook != NULL && full_hook(size, step); step++) {
        at = take(&local, size, align);
    }
    if (at == RANGES_NONE) {
        if (logged < 50) {
            logged++;
            ps3_log("rsxdev: no local memory for %u bytes; %u KB are taken, %u blocks, the largest free one %u KB\n", size,
                    local.used >> 10, local.count, ranges_largest(&local) >> 10);
        }
        return NULL;
    }
    *offset = local_offset + at;
    return local_mem + at;
}

void dev_local_free(void* ptr)
{
    if (ptr != NULL && !ranges_give(&local, (u32) ((u8*) ptr - local_mem))) {
        ps3_log("rsxdev: %p is not a block of the RSX's memory\n", ptr);
    }
}

u32 dev_local_size(const void* ptr)
{
    const u32 at = (u32) ((const u8*) ptr - local_mem);
    int16_t i;

    for (i = local.hash[ranges_hash(at)]; i >= 0; i = local.r[i].next) {
        if (local.r[i].at == at) {
            return local.r[i].size;
        }
    }
    return 0;
}

void* dev_local_alloc(u32 align, u32 size, u32* offset)
{
    return local_take(align, size, offset, ranges_take);
}

void* dev_local_alloc_top(u32 align, u32 size, u32* offset)
{
    return local_take(align, size, offset, ranges_take_top);
}

#define PROGRAM_BYTES (2u << 20)
static Ranges programs;
static u8* program_mem;
static u32 program_offset;

void* dev_program_alloc(u32 size, u32* offset)
{
    static bool tried;
    u32 at;

    if (!tried) {
        tried = true;
        program_mem = dev_local_alloc(128, PROGRAM_BYTES, &program_offset);
        if (program_mem != NULL) {
            ranges_init(&programs, PROGRAM_BYTES);
        }
    }
    at = program_mem != NULL ? ranges_take(&programs, size, 128) : RANGES_NONE;
    if (at == RANGES_NONE) {
        return dev_local_alloc(128, size, offset);
    }
    *offset = program_offset + at;
    return program_mem + at;
}

void dev_program_free(void* ptr)
{
    if (program_mem != NULL && (u8*) ptr >= program_mem && (u8*) ptr < program_mem + PROGRAM_BYTES) {
        ranges_give(&programs, (u32) ((u8*) ptr - program_mem));
    } else {
        dev_local_free(ptr);
    }
}

void dev_local_log(void)
{
    ps3_log("rsxdev: the RSX's memory: %u KB taken, %u blocks, the largest free one %u KB; %u KB of programs\n", local.used >> 10,
            local.count, ranges_largest(&local) >> 10, programs.used >> 10);
}

static Pool texture_pool;
static u32 texture_pool_off;

void* dev_texture_alloc(u32 size, u32* offset)
{
    static bool tried;
    u32 at;

    if (!tried) {
        void* mem = memalign(1 << 20, DEV_TEXTURE_POOL);
        s32 r = mem != NULL ? gcmMapMainMemory(mem, DEV_TEXTURE_POOL, &texture_pool_off) : -1;

        tried = true;
        ps3_log("rsxdev: %u MB of main memory for textures at %p, IO offset %08x (%d)\n", DEV_TEXTURE_POOL >> 20, mem,
                texture_pool_off, r);
        if (r == 0) {
            pool_init(&texture_pool, mem, DEV_TEXTURE_POOL);
        } else {
            free(mem);
        }
    }
    at = texture_pool.mem != NULL ? pool_take(&texture_pool, size) : POOL_NONE;
    if (at == POOL_NONE) {
        return NULL;
    }
    // A texture may have been at this place before.
    tex_dirty = true;
    *offset = texture_pool_off + at;
    return texture_pool.mem + at;
}

void dev_texture_free(void* ptr)
{
    pool_give(&texture_pool, (u32) ((u8*) ptr - texture_pool.mem));
}

u32 dev_texture_used(void)
{
    return texture_pool.used;
}

// ---- Tiled memory, ZCull and the texture cache. The ways they are set up are those of Dusklight PS3, which runs with them
// on the console.

#define TILE_ALIGN 0x10000u
#define TILES 15 // all that the RSX has. The surfaces, their depths and the two with more samples take 14
static struct {
    u32 offset, size, pitch, samples; // size 0: free
    bool depth, bound;
} tiles[TILES];
static u32 ntiles;
static bool tiles_on = true, zcull_on = true;
static u32 zc_offset, zc_w, zc_h, zc_samples;
// ZCull has a region; it is on for the next draw; the depths it keeps are not those of the buffer any more.
static bool zc_bound, zc_enabled, zc_dirty = true;
// The depth state, as before_draw needs it.
static bool d_test, d_write, d_export;
static u32 d_func;
// Texture memory changed, or a target that may be sampled next: the next draw clears the texture cache first. It was
// cleared for each texture bound, so most draws began with an empty cache.

static void tile_bind(u32 i)
{
    // Colours and depths in different banks of the memory: a pixel's two then do not close each other's page.
    // What is compressed has a tag for each 64 KB, of 2048: the depths from 0, those with more samples from 256, their colours
    // from 1024. The largest takes 640.
    const u32 n = tiles[i].samples;
    const u8 mode = tiles[i].depth ? (n == 4 ? GCM_COMPMODE_Z32_SEPSTENCIL_ROTATED :
                                      n == 2 ? GCM_COMPMODE_Z32_SEPSTENCIL_DIAGONAL : GCM_COMPMODE_Z32_SEPSTENCIL_REGULAR)
                                   : (n == 4 ? GCM_COMPMODE_C32_2X2 : n == 2 ? GCM_COMPMODE_C32_2X1 : GCM_COMPMODE_DISABLED);
    s32 r = gcmSetTileInfo((u8) i, GCM_LOCATION_RSX, tiles[i].offset, tiles[i].size, tiles[i].pitch, mode,
                           n > 1 ? (tiles[i].depth ? 256 : 1024) : 0, tiles[i].depth ? 2 : 0);

    if (r == 0) {
        r = gcmBindTile((u8) i);
    }
    tiles[i].bound = r == 0;
    ps3_log("rsxdev: tile %u at %08x, %u KB, pitch %u%s: %s (%d)\n", i, tiles[i].offset, tiles[i].size >> 10,
            tiles[i].pitch, tiles[i].depth ? ", compressed depths" : "", r == 0 ? "bound" : "failed", r);
}

// Of four, the ones that are not in line across or down: they show more steps of a nearly level edge.
static u8 antialias(u32 samples)
{
    return samples == 4 ? GCM_SURFACE_SQUARE_ROTATED_4 : samples == 2 ? GCM_SURFACE_DIAGONAL_CENTERED_2 : GCM_SURFACE_CENTER_1;
}

static void zcull_unbind(void)
{
    if (zc_bound) {
        gcmUnbindZcull(0);
        zc_bound = false;
    }
}

static void zcull_bind(void)
{
    s32 r;

    zcull_unbind();
    rsxSetZCullEnable(ctx, GCM_FALSE, GCM_FALSE);
    zc_enabled = false;
    zc_dirty = true;
    if (!zcull_on || zc_w == 0) {
        return;
    }
    r = gcmBindZcull(0, zc_offset, (zc_w + 63) & ~63u, (zc_h + 63) & ~63u, 0, GCM_ZCULL_Z24S8,
                     antialias(zc_samples), GCM_ZCULL_LESS, GCM_ZCULL_LONES, GCM_SCULL_SFUNC_ALWAYS, 0, 0);
    zc_bound = r == 0;
    ps3_log("rsxdev: ZCull at %08x, %ux%u: %s (%d)\n", zc_offset, zc_w, zc_h, zc_bound ? "bound" : "failed", r);
}

static void tiles_log(void)
{
    u32 i;

    ps3_log("rsxdev: ZCull at %08x, %ux%u: %s\n", zc_offset, zc_w, zc_h, zc_bound ? "bound" : "off");
    for (i = 0; i < ntiles; i++) {
        if (tiles[i].bound) {
            ps3_log("rsxdev: tile %u at %08x, %u KB, %u samples\n", i, tiles[i].offset, tiles[i].size >> 10, tiles[i].samples);
        }
    }
}

void dev_target_place(u32 offset, u32 size, u32 pitch, bool depth, u32 samples)
{
    u32 i;

    size = (size + TILE_ALIGN - 1) & ~(TILE_ALIGN - 1);
    for (i = 0; i < ntiles && tiles[i].size != 0; i++) {
    }
    if (i == TILES || gcmGetTiledPitchSize(pitch) != pitch) {
        return;
    }
    tiles[i].offset = offset;
    tiles[i].size = size;
    tiles[i].pitch = pitch;
    tiles[i].depth = depth;
    tiles[i].samples = samples;
    ntiles = i == ntiles ? i + 1 : ntiles;
    if (tiles_on) {
        dev_finish();
        tile_bind(i);
    }
}

void* dev_target_alloc(u32 size, u32 pitch, bool depth, u32 samples, u32* offset)
{
    void* p = dev_local_alloc(TILE_ALIGN, (size + TILE_ALIGN - 1) & ~(TILE_ALIGN - 1), offset);

    if (p != NULL) {
        dev_target_place(*offset, size, pitch, depth, samples);
    }
    return p;
}

u32 dev_target_pitch(u32 bytes)
{
    const u32 pitch = gcmGetTiledPitchSize(bytes);

    return pitch < bytes ? bytes : pitch;
}

void dev_target_leave(u32 offset)
{
    u32 i;

    dev_finish();
    for (i = 0; i < ntiles; i++) {
        if (tiles[i].size != 0 && tiles[i].offset == offset) {
            if (tiles[i].bound) {
                gcmUnbindTile((u8) i);
            }
            tiles[i].bound = false;
            tiles[i].size = 0;
        }
    }
}

void dev_target_free(void* ptr, u32 offset)
{
    if (ptr != NULL) {
        dev_target_leave(offset);
        dev_local_free(ptr);
    }
}

static bool surface_add(void)
{
    void* p = NULL;
    u32 offset;

    if (nsurfaces < SURFACES) {
        p = dev_target_alloc(DEV_SURFACE_PITCH * DEV_SURFACE_LINES, DEV_SURFACE_PITCH, false, 1, &offset);
    }
    if (p == NULL) {
        return false;
    }
    surfaces[nsurfaces].mem = p;
    surfaces[nsurfaces].offset = offset;
    surfaces[nsurfaces].flip = 0;
    surfaces[nsurfaces].held = surfaces[nsurfaces].overlaid = surfaces[nsurfaces].lent = false;
    nsurfaces++;
    ps3_log("rsxdev: surface %u, %u KB in %u blocks are taken\n", nsurfaces, local.used >> 10, local.count);
    return true;
}

// The display buffer that surface b is. When it is none, it takes the place of the one shown longest ago: at most three are on
// the screen or wait for it.
static u8 display_buffer(u32 b)
{
    u32 i, oldest = 0;

    for (i = 0; i < DISPLAY_BUFFERS; i++) {
        if (display[i] == b) {
            return (u8) i;
        }
        if (display[oldest] != NO_SURFACE &&
            (display[i] == NO_SURFACE || surfaces[display[i]].flip < surfaces[display[oldest]].flip)) {
            oldest = i;
        }
    }
    display[oldest] = (u8) b;
    gcmSetDisplayBuffer((u8) oldest, surfaces[b].offset, DEV_SURFACE_PITCH, disp_w, disp_h);
    return (u8) oldest;
}

static int surface_at(u32 offset)
{
    u32 i;

    for (i = 0; i < nsurfaces; i++) {
        if (surfaces[i].offset == offset) {
            return (int) i;
        }
    }
    return -1;
}

void* dev_surface_take(u32* offset)
{
    uint64_t t = ps3_prof_now();
    u32 waited = 0, i, best;

    for (;;) {
        u32 done = flips_done;

        best = nsurfaces;
        for (i = 0; i < nsurfaces; i++) {
            if (surfaces[i].held || (recalled && surfaces[i].lent)) {
                continue;
            }
            // The flip that is done last is the one on the screen; later ones are to come. Of the others, the oldest.
            if ((surfaces[i].flip == 0 || (s32) (surfaces[i].flip - done) < 0) &&
                (best == nsurfaces || surfaces[i].flip < surfaces[best].flip)) {
                best = i;
            }
        }
        if (best != nsurfaces) {
            break;
        }
        if (waited > WAIT_US) {
            ps3_log("rsxdev: no free surface after 2 s (%u flips queued, %u done)\n", flips_queued, done);
            for (best = 0; best + 1 < nsurfaces && surfaces[best].held; best++) {
            }
            break;
        }
        if (waited == 0) {
            flush();
        }
        ps3_diag.gp_wait = 2;
        usleep(100);
        waited += 100;
    }
    ps3_diag.gp_wait = 0;
    if (waited != 0) {
        ps3_prof_lap(PROF_GP_FLIP, &t);
    }
    surfaces[best].held = true;
    surfaces[best].overlaid = false;
    *offset = surfaces[best].offset;
    return surfaces[best].mem;
}

void dev_surface_give(u32 offset)
{
    int i = surface_at(offset);

    if (i >= 0) {
        surfaces[i].held = false;
    }
}

void dev_surface_lend(void* mem, u32 offset)
{
    recalled = false;
    if (nsurfaces < SURFACES) {
        memset(&surfaces[nsurfaces], 0, sizeof(surfaces[0]));
        surfaces[nsurfaces].mem = mem;
        surfaces[nsurfaces].offset = offset;
        surfaces[nsurfaces].lent = true;
        nsurfaces++;
        dev_target_place(offset, DEV_SURFACE_PITCH * DEV_SURFACE_LINES, DEV_SURFACE_PITCH, false, 1);
    }
}

void dev_surface_recall_end(void)
{
    recalled = false;
}

bool dev_surface_recall(void)
{
    u32 i, k;

    recalled = true;
    for (i = 0; i < nsurfaces; i++) {
        // The flip that is done last is the one on the screen.
        if (surfaces[i].lent &&
            (surfaces[i].held || (surfaces[i].flip != 0 && (s32) (surfaces[i].flip - flips_done) >= 0))) {
            return false;
        }
    }
    for (i = 0; i < nsurfaces;) {
        if (!surfaces[i].lent) {
            i++;
            continue;
        }
        dev_target_leave(surfaces[i].offset);
        // The last takes its place.
        nsurfaces--;
        surfaces[i] = surfaces[nsurfaces];
        for (k = 0; k < DISPLAY_BUFFERS; k++) {
            if (display[k] == i) {
                display[k] = NO_SURFACE;
            } else if (display[k] == nsurfaces) {
                display[k] = (u8) i;
            }
        }
    }
    return true;
}

void dev_zcull(u32 offset, u32 w, u32 h, u32 samples)
{
    dev_finish();
    zc_offset = offset;
    zc_w = w;
    zc_h = h;
    zc_samples = samples;
    zcull_bind();
}

static void tiles_unbind(void)
{
    u32 i;

    for (i = 0; i < ntiles; i++) {
        if (tiles[i].bound) {
            gcmUnbindTile((u8) i);
            tiles[i].bound = false;
        }
    }
}

void dev_memory_modes(bool tiled, bool zcull)
{
    u32 i;

    if (tiled == tiles_on && zcull == zcull_on) {
        return;
    }
    dev_finish();
    if (tiled != tiles_on) {
        tiles_on = tiled;
        tiles_unbind();
        for (i = 0; i < ntiles && tiled; i++) {
            if (tiles[i].size != 0) {
                tile_bind(i);
            }
        }
    }
    zcull_on = zcull;
    zcull_bind();
}

static void surface_black(u32 i);

void dev_shutdown(void)
{
    u32 i;

    // The screen shows a tiled surface, whose pixels are out of order without the tile. Black is black in any order.
    for (i = 0; i < nsurfaces; i++) {
        surface_black(i);
    }
    dev_finish();
    zcull_unbind();
    tiles_unbind();
}

// Before each draw. ZCull keeps the farthest depth of each block, so it is right for the tests that pass what is nearer. A
// draw that writes depths by another test, or from its program, leaves it wrong: it then starts anew, and throws nothing
// away until the next clear of the depths.
static void before_draw(void)
{
    const bool nearer = d_func == GCM_LESS || d_func == GCM_LEQUAL || d_func == GCM_EQUAL;
    // The one buffer that it knows.
    const bool use = zc_bound && last_depth_offset == zc_offset && d_test && nearer && !d_export;

    if (tex_dirty) {
        rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
        tex_dirty = false;
    }
    if (use && zc_dirty) {
        rsxSetZCullInvalidate(ctx);
        zc_dirty = false;
    }
    if (use != zc_enabled) {
        rsxSetZCullEnable(ctx, use ? GCM_TRUE : GCM_FALSE, GCM_FALSE);
        zc_enabled = use;
    }
    if (d_test && d_write && (!nearer || d_export)) {
        zc_dirty = true;
    }
}

void dev_write_local(void* dst, const void* src, u32 size)
{
    volatile u32* d = dst;
    const u32* s = src;
    u32 i = 0;

    tex_dirty = true;
    // Local memory is not cached: each store is a transfer of its own, so the wide ones first.
    if ((((uintptr_t) dst | (uintptr_t) src) & 7) == 0) {
        volatile u64* d8 = dst;
        const u64* s8 = src;

        for (; i < size / 8; i++) {
            d8[i] = s8[i];
        }
        i *= 2;
    }
    for (; i < size / 4; i++) {
        d[i] = s[i];
    }
}

void dev_local_written(void)
{
    tex_dirty = true;
}

void* dev_ring_reserve(u32 min, u32* avail, u32* io_offset)
{
    const u32 seg = RING_SIZE / RING_SEGMENTS;
    // Vertex streams start 16-byte aligned: a misaligned float attribute wedges the vertex fetch.
    u32 pos = (ring_pos + 15) & ~15u;

    if (min > seg) {
        return NULL;
    }
    if (pos + min > (ring_seg + 1) * seg) {
        u32 next = (ring_seg + 1) % RING_SEGMENTS;

        // A backend label: the RSX writes it once the draws that read this segment have left the pipeline.
        rsxSetWriteBackendLabel(ctx, LABEL_RING, ++ring_value);
        flush();
        ring_fence[ring_seg] = ring_value;
        if (ring_fence[next] != 0) {
            wait_label(LABEL_RING, ring_fence[next]);
        }
        ring_seg = next;
        pos = next * seg;
    }
    ring_pos = pos;
    *avail = (ring_seg + 1) * seg - pos;
    *io_offset = ring_off + pos;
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

static bool more_samples; // the target has more than one in each pixel
static bool alpha_cover;

static void set_surface(u32 format, u32 color_offset, u32 color_pitch, u32 depth_offset, u32 depth_pitch, u32 w,
                        u32 h, u32 samples)
{
    gcmSurface sf;
    int i;

    memset(&sf, 0, sizeof(sf));
    sf.colorFormat = (u8) format;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = GCM_LOCATION_RSX;
    sf.colorOffset[0] = color_offset;
    sf.colorPitch[0] = color_pitch;
    for (i = 1; i < 4; i++) {
        sf.colorLocation[i] = GCM_LOCATION_RSX;
        sf.colorPitch[i] = 64;
    }
    sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset = depth_offset;
    sf.depthPitch = depth_pitch;
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = antialias(samples);
    sf.width = (u16) w;
    sf.height = (u16) h;
    rsxSetSurface(ctx, &sf);
    if ((samples > 1) != more_samples || alpha_cover) {
        more_samples = samples > 1;
        alpha_cover = false;
        rsxSetAntialiasingControl(ctx, more_samples ? GCM_TRUE : GCM_FALSE, GCM_FALSE, GCM_FALSE, 0xFFFF);
    }
    for (i = 0; i < 8; i++) {
        rsxSetViewportClip(ctx, (u8) i, (u16) w, (u16) h);
    }
    target_w = w;
    target_h = h;
    tex_dirty = true;
}

static void surface_black(u32 i)
{
    set_surface(GCM_SURFACE_A8R8G8B8, surfaces[i].offset, DEV_SURFACE_PITCH, last_depth_offset,
                last_depth_pitch != 0 ? last_depth_pitch : DEV_SURFACE_PITCH, disp_w, disp_h, 1);
    rsxSetScissor(ctx, 0, 0, (u16) disp_w, (u16) disp_h);
    rsxSetColorMask(ctx, GCM_COLOR_MASK_B | GCM_COLOR_MASK_G | GCM_COLOR_MASK_R | GCM_COLOR_MASK_A);
    rsxSetClearColor(ctx, 0);
    rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
}

void dev_target(const DevTarget* t)
{
    // A colour-only target still names a depth buffer: the last real one, which is at least as large.
    if (t->depth_pitch != 0) {
        last_depth_offset = t->depth_offset;
        last_depth_pitch = t->depth_pitch;
    }
    set_surface(GCM_SURFACE_A8R8G8B8, t->color_offset, t->color_pitch, last_depth_offset, last_depth_pitch, t->width,
                t->height, t->samples);
    rsxSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
    rsxSetZMinMaxControl(ctx, GCM_FALSE, GCM_TRUE, GCM_FALSE);
    rsxSetUserClipPlaneControl(ctx, GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE,
                               GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE,
                               GCM_USER_CLIP_PLANE_DISABLE);
    rsxSetColorMaskMrt(ctx, 0);
}

void dev_viewport(const float scale[4], const float offset[4])
{
    rsxSetViewport(ctx, 0, 0, (u16) target_w, (u16) target_h, 0.0f, 1.0f, scale, offset);
}

void dev_scissor(u32 x, u32 y, u32 w, u32 h)
{
    CmdPtr p = cmd_begin(3);

    if (p == NULL) {
        return;
    }
    cmd_end(cmd_scissor(p, x & 0xFFFF, y & 0xFFFF, w & 0xFFFF, h & 0xFFFF));
}

void dev_depth(bool test, u32 func, bool write)
{
    CmdPtr p = cmd_begin(CMD_DEPTH_WORDS);

    d_test = test;
    d_func = func;
    d_write = write;
    if (p == NULL) {
        return;
    }
    cmd_end(cmd_depth(p, test, func, write));
}

void dev_owner(int who)
{
    rsxSetStencilTestEnable(ctx, who >= 0 ? GCM_TRUE : GCM_FALSE);
    if (who >= 0) {
        rsxSetStencilMask(ctx, 0xFF);
        rsxSetStencilFunc(ctx, GCM_ALWAYS, (u32) who, 0xFF);
        rsxSetStencilOp(ctx, GCM_KEEP, GCM_KEEP, GCM_REPLACE);
    }
}

void dev_depth_bounds(bool on, float min, float max)
{
    CmdPtr p = cmd_begin(CMD_DEPTH_BOUNDS_WORDS);

    if (p != NULL) {
        cmd_end(cmd_depth_bounds(p, on, min, max));
    }
}

void dev_depth_bias(float units)
{
    if (units == 0.0f) {
        rsxSetPolygonOffsetFillEnable(ctx, GCM_FALSE);
        return;
    }
    rsxSetPolygonOffset(ctx, 0.0f, units);
    rsxSetPolygonOffsetFillEnable(ctx, GCM_TRUE);
}

void dev_blend(bool enable, u16 src, u16 dst, u16 eq)
{
    CmdPtr p = cmd_begin(7);

    if (p == NULL) {
        return;
    }
    p = cmd_1(p, NV40TCL_BLEND_ENABLE, enable);
    if (enable) {
        p = cmd_blend_func(p, src, dst, src, dst);
        p = cmd_blend_equation(p, eq, eq);
    }
    cmd_end(p);
}

void dev_blend_alpha(u16 src, u16 dst, u16 eq, u8 alpha, bool over)
{
    // The two ends need no blend colour, so no rounding of theirs.
    u32 factor = alpha == 255 ? GCM_ONE : alpha == 0 ? GCM_ZERO : GCM_CONSTANT_ALPHA;
    CmdPtr p = cmd_begin(11);

    if (p == NULL) {
        return;
    }
    p = cmd_1(p, NV40TCL_BLEND_ENABLE, GCM_TRUE);
    p = cmd_blend_func(p, src, dst, factor, over ? GCM_ONE_MINUS_SRC_ALPHA : GCM_ZERO);
    p = cmd_blend_equation(p, eq, GCM_FUNC_ADD);
    if (factor == GCM_CONSTANT_ALPHA) {
        p = cmd_blend_color(p, alpha * 0x01010101u, 0);
    }
    cmd_end(p);
}

void dev_alpha_test(bool enable, u32 func, u8 ref)
{
    CmdPtr p = cmd_begin(5);

    if (p == NULL) {
        return;
    }
    p = cmd_1(p, NV40TCL_ALPHA_TEST_ENABLE, enable);
    if (enable) {
        p = cmd_2(p, NV40TCL_ALPHA_TEST_FUNC, func, ref);
    }
    cmd_end(p);
}

void dev_alpha_cover(bool on)
{
    if (on != alpha_cover && more_samples) {
        alpha_cover = on;
        rsxSetAntialiasingControl(ctx, GCM_TRUE, on ? GCM_TRUE : GCM_FALSE, GCM_FALSE, 0xFFFF);
    }
}

void dev_color_mask(bool rgb, bool alpha)
{
    u32 mask = (rgb ? GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B : 0) | (alpha ? GCM_COLOR_MASK_A : 0);
    CmdPtr p = cmd_begin(2);

    if (p == NULL) {
        return;
    }
    cmd_end(cmd_1(p, NV40TCL_COLOR_MASK, mask));
}

void dev_cull(bool cw, bool ccw)
{
    if (cw == cull_cw_on && ccw == cull_ccw_on) {
        return;
    }
    cull_cw_on = cw;
    cull_ccw_on = ccw;
    if (!cw && !ccw) {
        rsxSetCullFaceEnable(ctx, GCM_FALSE);
        return;
    }
    rsxSetFrontFace(ctx, SCREEN_CW_FRONTFACE);
    rsxSetCullFace(ctx, cw && ccw ? GCM_CULL_ALL : cw ? GCM_CULL_FRONT : GCM_CULL_BACK);
    rsxSetCullFaceEnable(ctx, GCM_TRUE);
}

void dev_point_size(float size)
{
    rsxSetPointSize(ctx, size < 1.0f ? 1.0f : size);
}

void dev_point_sprite(bool on)
{
    static int last = -1;

    if (last != (int) on) {
        last = on;
        rsxSetPointSpriteControl(ctx, on ? GCM_TRUE : GCM_FALSE, GCM_POINT_SPRITE_RMODE_ZERO,
                                 on ? GCM_POINT_SPRITE_TEX9 : 0);
    }
}

void dev_line_width(float width)
{
    static u32 last;
    // PSL1GHT has no line width call: the NV40 method, 6.3 fixed point as nouveau writes it.
    u32 w = (u32) (width * 8.0f + 0.5f);
    u32* p;

    w = w < 8 ? 8 : w > 0x1FF ? 0x1FF : w;
    if (w == last || (ctx->current + 2 > ctx->end && rsxContextCallback(ctx, 2) != 0)) {
        return;
    }
    p = ctx->current;
    *p++ = 1u << 18 | NV40TCL_LINE_WIDTH;
    *p++ = w;
    ctx->current = p;
    last = w;
}

void dev_vertex_program(const u32 (*ucode)[4], u32 n, u32 start, u32 input_mask, u32 output_mask, u32 regs)
{
    rsxVertexProgram vp;

    if (ucode == NULL) {
        CmdPtr p = cmd_begin(CMD_VP_WORDS);

        if (p != NULL) {
            cmd_end(cmd_vertex_program(p, start, input_mask, output_mask, regs));
        }
        return;
    }
    memset(&vp, 0, sizeof(vp));
    vp.program.vertex.registerCount = (u8) regs;
    vp.program.vertex.instructionCount = (u16) n;
    vp.program.vertex.instructionSlot = (u16) start;
    vp.program.vertex.inputMask = input_mask;
    vp.program.vertex.outputMask = output_mask;
    rsxLoadVertexProgramBlock(ctx, &vp, ucode);
}

void dev_vp_constants(u32 first, u32 count, const float* v)
{
    CmdPtr p = cmd_begin(cmd_vp_constants_words(count));

    if (p == NULL) {
        return;
    }
    cmd_end(cmd_vp_constants(p, first, count, v));
}

void dev_fragment_program(u32 offset, u32 regs, u16 texcoords, u16 texcoords4, bool depth, bool half, bool kill)
{
    // The colour comes from H0 or R0; the depth, if any, from R1.z.
    CmdPtr p = cmd_begin(CMD_FP_WORDS);

    d_export = depth;
    if (p == NULL) {
        return;
    }
    cmd_end(cmd_fragment_program(p, offset, regs, texcoords, texcoords4, depth, half, kill));
}

void dev_texture(int unit, const DevTexture* t)
{
    // The format, and where each channel comes from. B8 has its byte in B, G8B8 its alpha in G.
#define REMAP(one, r, g, a)                                                                                    \
    (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_B_SHIFT |                                          \
     GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_G_SHIFT |                                          \
     GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_R_SHIFT |                                          \
     GCM_TEXTURE_REMAP_TYPE_##one << GCM_TEXTURE_REMAP_TYPE_A_SHIFT |                                          \
     GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_B_SHIFT |                                            \
     GCM_TEXTURE_REMAP_COLOR_##g << GCM_TEXTURE_REMAP_COLOR_G_SHIFT |                                          \
     GCM_TEXTURE_REMAP_COLOR_##r << GCM_TEXTURE_REMAP_COLOR_R_SHIFT |                                          \
     GCM_TEXTURE_REMAP_COLOR_##a << GCM_TEXTURE_REMAP_COLOR_A_SHIFT)
    static const struct {
        u32 format, remap;
    } kinds[TEX_KINDS] = {
        [TEX_ARGB8] = { GCM_TEXTURE_FORMAT_A8R8G8B8, REMAP(REMAP, R, G, A) },
        [TEX_DXT1] = { GCM_TEXTURE_FORMAT_DXT1, REMAP(REMAP, R, G, A) },
        [TEX_I8] = { GCM_TEXTURE_FORMAT_B8, REMAP(REMAP, B, B, B) },
        [TEX_AI8] = { GCM_TEXTURE_FORMAT_G8B8, REMAP(REMAP, B, B, G) },
        [TEX_RGB565] = { GCM_TEXTURE_FORMAT_R5G6B5, REMAP(ONE, R, G, A) },
        [TEX_RGB555] = { GCM_TEXTURE_FORMAT_A1R5G5B5, REMAP(ONE, R, G, A) },
    };
#undef REMAP
    CmdPtr p = cmd_begin(CMD_TEXTURE_WORDS + 6);
    u32 u = (u32) unit, aniso;

    if (p == NULL) {
        return;
    }
    if (t == NULL) {
        cmd_end(cmd_texture_control(p, u, GCM_FALSE, 0, 0, GCM_TEXTURE_MAX_ANISO_1));
        return;
    }
    aniso = t->aniso >= 16  ? GCM_TEXTURE_MAX_ANISO_16
            : t->aniso >= 8 ? GCM_TEXTURE_MAX_ANISO_8
            : t->aniso >= 4 ? GCM_TEXTURE_MAX_ANISO_4
            : t->aniso >= 2 ? GCM_TEXTURE_MAX_ANISO_2
                            : GCM_TEXTURE_MAX_ANISO_1;
    // A level count, not a flag.
    p = cmd_texture(p, u, t->offset, t->main ? GCM_LOCATION_CELL : GCM_LOCATION_RSX,
                    kinds[t->kind].format | (t->swizzled ? GCM_TEXTURE_FORMAT_SWZ : GCM_TEXTURE_FORMAT_LIN),
                    t->levels ? t->levels : 1, kinds[t->kind].remap, t->width, t->height, t->swizzled ? 0 : t->pitch);
    // LODs in 4.8 fixed point. One level keeps DolphinPS3's 0 to 12, proven on hardware: max_lod 0 can show nothing.
    p = t->levels <= 1 ? cmd_texture_control(p, u, GCM_TRUE, 0, 12 << 8, aniso)
                       : cmd_texture_control(p, u, GCM_TRUE, t->min_lod, t->max_lod, aniso);
    p = cmd_texture_filter(p, u, (u32) t->lod_bias, t->min_filter, t->mag_filter);
    cmd_end(cmd_texture_wrap(p, u, t->wrap_s, t->wrap_t));
}

// Not valid after anything but dev_attribs wrote the registers.
static DevAttribs attribs;

void dev_attrib(int slot, u32 offset, u32 stride, u32 count, u32 type)
{
    if (attribs.valid || attribs.base != 0) {
        CmdPtr p = cmd_begin(2);

        attribs.valid = false;
        attribs.base = 0;
        if (p != NULL) {
            cmd_end(cmd_1(p, CMD_VERTEX_BASE_OFFSET, 0));
        }
    }
    rsxBindVertexArrayAttrib(ctx, (u8) slot, 0, offset & ~DEV_LOCAL, (u8) stride, (u8) count, (u8) type,
                             (offset & DEV_LOCAL) ? GCM_LOCATION_RSX : GCM_LOCATION_CELL);
}

void dev_attribs(const u32 format[16], const u32 offset[16], u32 base, u32 enabled, bool same)
{
    u32 f0, f1, o0, o1, i;
    bool moved = dev_attribs_diff(&attribs, format, offset, base, enabled, same, &f0, &f1, &o0, &o1);
    CmdPtr p;

    if (!moved && f1 <= f0 && o1 <= o0) {
        return;
    }
    p = cmd_begin(2 + 17 + 17);
    if (p == NULL) {
        attribs.valid = false;
        return;
    }
    if (moved) {
        p = cmd_1(p, CMD_VERTEX_BASE_OFFSET, base & ~DEV_LOCAL);
    }
    if (f1 > f0) {
        *p++ = CMD_METHOD(NV40TCL_VTXFMT(f0), f1 - f0);
        for (i = f0; i < f1; i++) {
            *p++ = attribs.format[i];
        }
    }
    if (o1 > o0) {
        *p++ = CMD_METHOD(NV40TCL_VTXBUF_ADDRESS(o0), o1 - o0);
        for (i = o0; i < o1; i++) {
            *p++ = attribs.offset[i];
        }
    }
    cmd_end(p);
}

void dev_draw(u32 prim, u32 count)
{
    before_draw();
    // The ring is reused: the vertex cache must not keep old data at these offsets.
    rsxInvalidateVertexCache(ctx);
    rsxDrawVertexArray(ctx, prim, 0, count);
}

void dev_draw_indexed(u32 prim, u32 offset, u32 count)
{
    u32 location = (offset & DEV_LOCAL) ? GCM_LOCATION_RSX : GCM_LOCATION_CELL;
    CmdPtr p;

    before_draw();
    if (count - 1 >= CMD_DRAW_INDICES) {
        rsxInvalidateVertexCache(ctx);
        rsxDrawIndexArray(ctx, (u8) prim, offset & ~DEV_LOCAL, count, GCM_INDEX_TYPE_16B, location);
        return;
    }
    // The full invalidate (0x1710, then 0x1714 three times) as dev_draw, and the draw's own.
    p = cmd_begin(cmd_draw_indexed_words(count));
    if (p == NULL) {
        return;
    }
    cmd_end(cmd_draw_indexed(p, prim, offset & ~DEV_LOCAL, count, location));
}

void dev_clear(bool color, bool alpha, bool depth, u32 argb, u32 z24)
{
    u32 mask = (color ? GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B : 0) | (alpha ? GCM_CLEAR_A : 0) |
               (depth ? GCM_CLEAR_Z | GCM_CLEAR_S : 0);

    if (mask == 0) {
        return;
    }
    rsxSetClearColor(ctx, argb);
    rsxSetClearDepthStencil(ctx, z24 << 8);
    rsxClearSurface(ctx, mask);
}

void dev_barrier(void)
{
    rsxSetWriteBackendLabel(ctx, LABEL_SYNC, ++sync_value);
    mark_note();
    rsxSetWaitLabel(ctx, LABEL_SYNC, sync_value);
}

static bool smooth_memory(void)
{
    static bool tried;

    if (!tried) {
        tried = true;
        smooth_mem = memalign(1 << 20, SMOOTH_SIZE);
        if (smooth_mem != NULL && gcmMapMainMemory(smooth_mem, SMOOTH_SIZE, &smooth_off) != 0) {
            free(smooth_mem);
            smooth_mem = NULL;
        }
        if (smooth_mem != NULL) {
            memset(smooth_mem, 0, SMOOTH_SIZE);
        }
    }
    return smooth_mem != NULL;
}

static bool smooth_open(void)
{
    static bool tried;
    u8 *mem, *bits;
    const u32 rows = (SMOOTH_DOWN + 2) * SMOOTH_BLOCK, columns = (SMOOTH_DOWN + 4) * SMOOTH_BLOCK;

    if (!smooth_runs && blur_asked != 0) {
        // These SPUs change their program.
        dev_blur_wait();
        dev_finish();
    }
    if (tried) {
        smooth_runs = smooth_runs || (smooth != NULL && smooth_start(smooth));
        return smooth_runs;
    }
    tried = true;
    mem = smooth_memory() ? smooth_mem : NULL;
    bits = memalign(128, rows + columns);
    if (mem == NULL || bits == NULL) {
        ps3_log("rsxdev: no memory for antialiasing\n");
        free(bits);
        return false;
    }
    memset(bits, 0, rows + columns);
    smooth = (SmoothShared*) mem;
    smooth->from = (u32) (uintptr_t) (mem + SMOOTH_PICTURE);
    smooth->to_pitch = DEV_SURFACE_PITCH;
    smooth->rows = (u32) (uintptr_t) bits + SMOOTH_BLOCK;
    smooth->columns = (u32) (uintptr_t) bits + rows + 2 * SMOOTH_BLOCK;
    smooth->threshold = SMOOTH_THRESHOLD;
    smooth->label = (u32) (uintptr_t) gcmGetLabelAddress(LABEL_SMOOTH);
    *(volatile u32*) gcmGetLabelAddress(LABEL_SMOOTH) = 0;
    if (!smooth_start(smooth)) {
        ps3_log("rsxdev: no SPU for antialiasing\n");
        smooth = NULL;
        return false;
    }
    smooth_runs = true;
    ps3_log("rsxdev: antialiasing on %u SPUs, picture at %p, IO offset %08x\n", smooth->workers, mem, smooth_off);
    return true;
}

// Every 5 seconds: how long the pictures took from the RSX's copy to the last tile, and the tiles left.
static void smooth_log(void)
{
    static u32 ticks, pictures, left;
    const double ms = 1000.0 / ps3_sys_timebase_freq();
    const u32 n = smooth->done - pictures, t = smooth->ticks;
    u32 now = 0, i;

    for (i = 0; i < SMOOTH_WORKERS; i++) {
        now += smooth->worker[i].left;
    }
    ps3_log("smooth: %u pictures, %.2f ms each, %.2f the longest so far; %u SPUs; %u half rows of tiles left; label by the PPU %u times\n", n,
            n != 0 ? (t - ticks) * ms / n : 0.0, smooth->most * ms, smooth->workers, now - left, smooth_late);
    ticks = t;
    pictures += n;
    left = now;
}

bool dev_smooth_load(u32 i, SpuLoad* out)
{
    if (!smooth_runs || i >= smooth->workers) {
        return false;
    }
    *out = smooth->worker[i].load;
    return true;
}

void dev_smooth_wait(void)
{
    if (smooth != NULL && smooth_asked != 0) {
        rsxSetWaitLabel(ctx, LABEL_SMOOTH, smooth_asked);
    }
}

void dev_smooth_end(void)
{
    if (smooth_runs) {
        dev_smooth_wait();
        dev_finish();
        smooth_stop();
        smooth_runs = false;
    }
}

bool dev_smooth(u32 offset, u32 w, u32 h, u32 limit_us)
{
    const int i = surface_at(offset);
    u32 *number, at;

    if (i < 0 || w > SMOOTH_WIDTH || h > SMOOTH_HEIGHT || !smooth_open()) {
        return false;
    }
    if (w != smooth->shown || h != smooth->height) {
        dev_smooth_wait();
        dev_finish();
        smooth->shown = w;
        smooth->width = (w + 127) & ~127u;
        smooth->height = h;
        memset((void*) (uintptr_t) (smooth->rows - SMOOTH_BLOCK), 0, (2 * SMOOTH_DOWN + 6) * SMOOTH_BLOCK);
    }
    number = dev_ring_alloc(16, &at);
    if (number == NULL) {
        return false;
    }
    dev_smooth_wait();
    *number = ++smooth_asked;
    smooth->limit = (u32) ((u64) ps3_sys_timebase_freq() * limit_us / 1000000);
    smooth->to[smooth_asked % 4] = (u32) (uintptr_t) surfaces[i].mem;
    __asm__ volatile("sync" ::: "memory");
    dev_barrier();
    // The blit takes 1.0 ms for 1920x1080, the plain copy (rsxSetTransferData) 2.8 and a drawn one 3.6: tools/aabench.
    rsxSetTransferImage(ctx, GCM_TRANSFER_LOCAL_TO_MAIN, smooth_off + SMOOTH_PICTURE, smooth->width * 4, 0, 0, offset, DEV_SURFACE_PITCH,
                        0, 0, w, h, 4);
    dev_barrier();
    rsxSetTransferData(ctx, GCM_TRANSFER_MAIN_TO_MAIN, smooth_off, 16, at, 16, 4, 1);
    flush();
    if (smooth_asked % 300 == 0) {
        smooth_log();
    }
    return true;
}

static bool blur_open(void)
{
    static bool tried;

    if (!tried && smooth_memory()) {
        BlurShared* b = (BlurShared*) (smooth_mem + SMOOTH_BLUR);

        blur_jobs = memalign(128, 4 * sizeof(BlurJob));
        if (blur_jobs != NULL) {
            _Static_assert(sizeof(SmoothShared) <= SMOOTH_BLUR && SMOOTH_BLUR + sizeof(BlurShared) <= SMOOTH_PICTURE &&
                           SMOOTH_PICTURE + BLUR_WIDTH * 4 * BLUR_HEIGHT <= SMOOTH_DEPTHS &&
                           SMOOTH_DEPTHS + BLUR_WIDTH * BLUR_HEIGHT <= SMOOTH_SIZE, "the memory");
            b->ask.from = (u32) (uintptr_t) (smooth_mem + SMOOTH_PICTURE);
            b->ask.pitch = BLUR_WIDTH * 4;
            b->ask.depth = (u32) (uintptr_t) (smooth_mem + SMOOTH_DEPTHS);
            b->ask.depth_pitch = BLUR_WIDTH * 2;
            b->ask.to_pitch = DEV_SURFACE_PITCH;
            b->ask.label = (u32) (uintptr_t) gcmGetLabelAddress(LABEL_BLUR);
            *(volatile u32*) gcmGetLabelAddress(LABEL_BLUR) = 0;
            __asm__ volatile("sync" ::: "memory");
            blur = b;
            ps3_log("rsxdev: motion blur, %s\n", tex_job_blur(b) ? "on the SPUs that convert textures" : "but no SPUs");
        } else {
            ps3_log("rsxdev: no memory for motion blur\n");
        }
    }
    tried = true;
    return blur != NULL && tex_job_blur(blur);
}

static void blur_log(void)
{
    static u32 ticks, pictures, tiles, left, coarse, spent[BLUR_STEPS];
    const double ms = 1000.0 / ps3_sys_timebase_freq();
    const u32 n = blur->done - pictures, t = blur->ticks;
    u32 now = 0, late = 0, rough = 0, i, k;
    double each[BLUR_STEPS];

    for (i = 0; i < BLUR_WORKERS; i++) {
        now += blur->worker[i].blurred;
        late += blur->worker[i].left;
        rough += blur->worker[i].coarse;
    }
    for (k = 0; k < BLUR_STEPS; k++) {
        u32 sum = 0;

        for (i = 0; i < BLUR_WORKERS; i++) {
            sum += blur->worker[i].spent[k];
        }
        each[k] = n != 0 ? (sum - spent[k]) * ms / n : 0.0;
        spent[k] = sum;
    }
    ps3_log("blur: %u pictures, %.2f ms each, %.2f the longest so far; %u tiles each, %u coarser, %u left; label by the PPU %u times\n", n,
            n != 0 ? (t - ticks) * ms / n : 0.0, blur->most * ms, n != 0 ? (now - tiles) / n : 0, rough - coarse, late - left, blur_late);
    ps3_log("blur: the SPUs together, ms a picture: motions %.2f, waiting %.2f, tiles in %.2f, means %.2f, out %.2f\n", each[BLUR_MOTIONS],
            each[BLUR_OTHERS], each[BLUR_READ], each[BLUR_MEAN], each[BLUR_WRITE]);
    ticks = t;
    pictures += n;
    tiles = now;
    left = late;
    coarse = rough;
}

void dev_blur_wait(void)
{
    if (blur_asked != 0) {
        rsxSetWaitLabel(ctx, LABEL_BLUR, blur_asked);
    }
}

static void blit_points(u32 mode, u32 dst_offset, u32 dst_pitch, u32 src_offset, u32 src_pitch, u32 num, u32 den, u32 dy, u32 w, u32 h);

bool dev_blur(u32 offset, u32 w, u32 h, u32 depth, u32 depth_pitch, u32 across, u32 down, const struct BlurJob* job, u32 limit_us)
{
    const int i = surface_at(offset);
    u32 *number, at;

    if (i < 0 || w > BLUR_WIDTH || h > BLUR_HEIGHT || !blur_open()) {
        return false;
    }
    number = dev_ring_alloc(16, &at);
    if (number == NULL) {
        return false;
    }
    dev_blur_wait();
    *number = ++blur_asked;
    // The job of four pictures ago is long done: the GP thread is no more than two ahead of the RSX.
    blur_fit(&blur_jobs[blur_asked % 4], job, w, h);
    blur->ask.limit = (u32) ((u64) ps3_sys_timebase_freq() * limit_us / 1000000);
    blur->ask.job[blur_asked % 4] = (u32) (uintptr_t) &blur_jobs[blur_asked % 4];
    blur->ask.to[blur_asked % 4] = (u32) (uintptr_t) surfaces[i].mem;
    __asm__ volatile("sync" ::: "memory");
    dev_barrier();
    rsxSetTransferImage(ctx, GCM_TRANSFER_LOCAL_TO_MAIN, smooth_off + SMOOTH_PICTURE, BLUR_WIDTH * 4, 0, 0, offset, DEV_SURFACE_PITCH,
                        0, 0, w, h, 4);
    if (across == 1 && down == 1) {
        rsxSetTransferImage(ctx, GCM_TRANSFER_LOCAL_TO_MAIN, smooth_off + SMOOTH_DEPTHS, BLUR_WIDTH * 2, 0, 0, depth, depth_pitch,
                            0, 0, (w + 1) / 2, (h + 1) / 2, 4);
    } else {
        blit_points(GCM_TRANSFER_LOCAL_TO_MAIN, smooth_off + SMOOTH_DEPTHS, BLUR_WIDTH * 2, depth, depth_pitch, across, 1, down,
                    (w + 1) / 2, (h + 1) / 2);
    }
    dev_barrier();
    rsxSetTransferData(ctx, GCM_TRANSFER_MAIN_TO_MAIN, smooth_off + SMOOTH_BLUR, 16, at, 16, 4, 1);
    flush();
    if (blur_asked % 300 == 0) {
        blur_log();
    }
    return true;
}

void* dev_main_alloc(u32 size)
{
    if (size > READ_SIZE) {
        return NULL;
    }
    memset(ring + RING_SIZE, 0, size);
    return ring + RING_SIZE;
}

// One blit reads 1920 lines of 1920 at the most here: the RSX hangs at 2160 lines, with error 0x106. The depths have 3840 across
// with two samples a pixel, and 2546 lines with four. Each part begins at a whole pixel.
#define BLIT_MOST 1920u
static void blit_points(u32 mode, u32 dst_offset, u32 dst_pitch, u32 src_offset, u32 src_pitch, u32 num, u32 den, u32 dy, u32 w, u32 h)
{
    const u32 across = w * num > BLIT_MOST * den ? BLIT_MOST / num * den : w, down = h * dy > BLIT_MOST ? BLIT_MOST / dy : h;
    gcmTransferSurface to = { .format = GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8, .pitch = (u16) dst_pitch, .offset = dst_offset };
    u32 x, y;

    dev_barrier();
    rsxSetTransferScaleMode(ctx, mode, GCM_TRANSFER_SURFACE);
    for (y = 0; y < h; y += down) {
        for (x = 0; x < w; x += across) {
            const u16 n = (u16) (w - x < across ? w - x : across), lines = (u16) (h - y < down ? h - y : down);
            gcmTransferScale s = {
                .conversion = GCM_TRANSFER_CONVERSION_TRUNCATE,
                .format = GCM_TRANSFER_SCALE_FORMAT_A8R8G8B8,
                .operation = GCM_TRANSFER_OPERATION_SRCCOPY,
                .clipX = (s16) x, .clipY = (s16) y, .clipW = n, .clipH = lines,
                .outX = (s16) x, .outY = (s16) y, .outW = n, .outH = lines,
                .ratioX = (s32) ((num << 20) / den), .ratioY = (s32) (dy << 20),
                .inW = (u16) (n * num / den), .inH = (u16) (lines * dy), .pitch = (u16) src_pitch,
                .origin = GCM_TRANSFER_ORIGIN_CORNER, .interp = GCM_TRANSFER_INTERPOLATOR_NEAREST,
                .offset = src_offset + y * dy * src_pitch + x / den * num * 4, .inX = 0, .inY = 0,
            };

            rsxSetTransferScaleSurface(ctx, &s, &to);
        }
    }
}

void dev_read_points(u32* dst, u32 src_offset, u32 src_pitch, u32 num, u32 den, u32 dy, u32 w, u32 h)
{
    blit_points(GCM_TRANSFER_LOCAL_TO_MAIN, ring_off + (u32) ((u8*) dst - ring), w * 4, src_offset, src_pitch, num, den, dy, w, h);
}

void dev_flush(void)
{
    flush();
}

uint32_t dev_mark(void)
{
    rsxSetWriteBackendLabel(ctx, LABEL_SYNC, ++sync_value);
    mark_note();
    flush();
    return sync_value;
}

void dev_wait_mark(uint32_t mark)
{
    wait_label(LABEL_SYNC, mark);
}

void dev_finish(void)
{
    dev_wait_mark(dev_mark());
}

static bool init_display(void)
{
    videoState state;
    videoResolution res;
    videoConfiguration vc;
    int i;

    // The XMB's current mode: forcing another one can leave the TV without a picture.
    if (videoGetState(0, 0, &state) != 0 || videoGetResolution(state.displayMode.resolution, &res) != 0) {
        ps3_log("rsxdev: videoGetState failed\n");
        return false;
    }
    memset(&vc, 0, sizeof(vc));
    vc.resolution = state.displayMode.resolution;
    vc.format = VIDEO_BUFFER_FORMAT_XRGB;
    vc.aspect = state.displayMode.aspect;
    vc.pitch = DEV_SURFACE_PITCH;
    if (videoConfigure(0, &vc, NULL, 0) != 0) {
        ps3_log("rsxdev: videoConfigure failed (resolution %u)\n", (u32) vc.resolution);
        return false;
    }
    disp_w = res.width;
    disp_h = res.height;
    disp_aspect = state.displayMode.aspect;
    ps3_log("rsxdev: video %ux%u, aspect %u\n", disp_w, disp_h, disp_aspect);
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    gcmSetFlipHandler(on_flip);
    gcmSetGraphicsHandler(on_error);
    for (i = 0; i < SURFACES_FIRST; i++) {
        if (!surface_add()) {
            return false;
        }
        surface_black((u32) i);
    }
    *(volatile u32*) gcmGetLabelAddress(LABEL_FLIP) = 0;
    gcmSetFlip(ctx, display_buffer(0));
    flush();
    gcmSetWaitFlip(ctx);
    flips_queued = 1;
    surfaces[0].flip = 1;
    ps3_log("rsxdev: %u surfaces, first flip queued\n", nsurfaces);
    dev_finish();
    ps3_log("rsxdev: init finished on the RSX\n");
    return true;
}

bool dev_init(void)
{
    host = memalign(1 << 20, HOST_SIZE);
    if (host == NULL || rsxInit(&ctx, CB_SIZE, HOST_SIZE, host) != 0 || ctx == NULL) {
        ps3_log("rsxdev: rsxInit failed\n");
        return false;
    }
    ring = host + CB_SIZE;
    rsxAddressToOffset(ring, &ring_off);
    hook_segments();
    ps3_log("rsxdev: rsxInit done, host %p, ring IO offset %08x\n", host, ring_off);
    return init_display();
}

void dev_set_present_programs(const u32 (*vp)[4], u32 vp_n, u32 vp_inputs, u32 vp_outputs, u32 fp_offset,
                              u32 fp_regs, u16 fp_texcoords, bool fp_half)
{
    memcpy(present_vp, vp, 16u * (vp_n < 8 ? vp_n : 8));
    present_vp_n = vp_n < 8 ? vp_n : 8;
    present_vp_in = vp_inputs;
    present_vp_out = vp_outputs;
    present_fp_off = fp_offset;
    present_fp_regs = fp_regs;
    present_fp_tc = fp_texcoords;
    present_fp_half = fp_half;
}

// Draws the quad of pixels x0-x1, y0-y1 of the display with texture t, through the present programs. False when
// the ring has no room.
static bool present_quad(float x0, float x1, float y0, float y1, const DevTexture* t)
{
    typedef struct {
        float pos[4], tc[2];
    } Vertex;
    const float tu[4] = { 0, 1, 1, 0 }, tv[4] = { 0, 0, 1, 1 };
    float px[4], py[4];
    Vertex* v;
    u32 io;
    int i;

    v = dev_ring_alloc(4 * sizeof(Vertex), &io);
    if (v == NULL) {
        return false;
    }
    px[0] = px[3] = x0 / disp_w * 2.0f - 1.0f;
    px[1] = px[2] = x1 / disp_w * 2.0f - 1.0f;
    py[0] = py[1] = 1.0f - y0 / disp_h * 2.0f;
    py[2] = py[3] = 1.0f - y1 / disp_h * 2.0f;
    for (i = 0; i < 4; i++) {
        v[i].pos[0] = px[i];
        v[i].pos[1] = py[i];
        v[i].pos[2] = 0.5f;
        v[i].pos[3] = 1.0f;
        v[i].tc[0] = tu[i];
        v[i].tc[1] = tv[i];
    }
    dev_texture(0, t);
    dev_attrib(0, io, sizeof(Vertex), 4, GCM_VERTEX_DATA_TYPE_F32);
    dev_attrib(8, io + 16, sizeof(Vertex), 2, GCM_VERTEX_DATA_TYPE_F32);
    dev_draw(GCM_TYPE_QUADS, 4);
    return true;
}

// Two copies in main memory, used in turn: the RSX may still read the one the last present drew.
static u8* overlay_mem;
static u32 overlay_off, overlay_serial;
static int overlay_cur;
static bool overlay_failed;

static void present_overlay(const DevOverlay* o)
{
    u32 size, x0, y0;
    DevTexture t;

    if (o == NULL || o->pixels == 0 || overlay_failed) {
        return;
    }
    size = (u32) o->w * o->h * 4;
    if (size > DEV_OVERLAY_BYTES || o->w % 16 != 0 || o->w > disp_w || o->h > disp_h) {
        return;
    }
    if (overlay_mem == NULL) {
        overlay_mem = memalign(1 << 20, 2 * DEV_OVERLAY_BYTES);
        overlay_failed = overlay_mem == NULL || gcmMapMainMemory(overlay_mem, 2 * DEV_OVERLAY_BYTES, &overlay_off) != 0;
        if (overlay_failed) {
            ps3_log("rsxdev: no memory for the menu\n");
            return;
        }
    }
    if (o->serial != overlay_serial) {
        overlay_cur ^= 1;
        memcpy(overlay_mem + overlay_cur * DEV_OVERLAY_BYTES, (const void*) (uintptr_t) o->pixels, size);
        overlay_serial = o->serial;
        tex_dirty = true;
    }
    memset(&t, 0, sizeof(t));
    t.main = 1;
    t.offset = overlay_off + (u32) overlay_cur * DEV_OVERLAY_BYTES;
    t.pitch = (u32) o->w * 4;
    t.width = o->w;
    t.height = o->h;
    t.levels = 1;
    t.wrap_s = t.wrap_t = DEV_WRAP_CLAMP;
    t.min_filter = t.mag_filter = DEV_FILTER_NEAREST;
    // The corner is inside what a TV cuts off.
    x0 = o->corner ? disp_w / 16 : (disp_w - o->w) / 2;
    y0 = o->corner ? disp_h / 16 : (disp_h - o->h) / 2;
    dev_blend(true, DEV_SRC_ALPHA, DEV_ONE_MINUS_SRC_ALPHA, DEV_EQ_ADD);
    present_quad((float) x0, (float) (x0 + o->w), (float) y0, (float) (y0 + o->h), &t);
    dev_blend(false, GCM_ONE, GCM_ZERO, GCM_FUNC_ADD);
}

void dev_screen_size(unsigned* w, unsigned* h)
{
    *w = disp_w;
    *h = disp_h;
}

bool dev_screen_wide(void)
{
    return disp_aspect == VIDEO_ASPECT_16_9;
}

void dev_present(u32 src_offset, u32 src_pitch, u32 w, u32 h, bool wide, const DevOverlay* overlay)
{
    float tv_aspect = disp_aspect == VIDEO_ASPECT_16_9 ? 16.0f / 9.0f : 4.0f / 3.0f;
    float aspect = wide ? 16.0f / 9.0f : 4.0f / 3.0f;
    // A picture wider than the TV keeps the full width and loses height.
    float iw = aspect <= tv_aspect ? (float) disp_w * aspect / tv_aspect : (float) disp_w;
    float ih = aspect <= tv_aspect ? (float) disp_h : (float) disp_h * tv_aspect / aspect;
    float left = (float) (u32) (((float) disp_w - iw) / 2.0f), top = (float) (u32) (((float) disp_h - ih) / 2.0f);
    float scale[4] = { disp_w * 0.5f, disp_h * -0.5f, 0.5f, 0.0f };
    float offset[4] = { disp_w * 0.5f, disp_h * 0.5f, 0.5f, 0.0f };
    DevTexture t;
    // The picture itself, when it is what the screen needs. The menu is over a copy: a game that stands still shows the same
    // picture again, and the menu may be another by then.
    int own = surface_at(src_offset), i;
    const bool direct = own >= 0 && src_pitch == DEV_SURFACE_PITCH && w == disp_w && h == disp_h && left == 0.0f &&
                        top == 0.0f && (overlay == NULL || overlay->pixels == 0 || overlay->corner);
    static int was_direct = -1;
    u32 b, dst;
    uint64_t t0;

    // Wait only while two flips are still pending.
    ps3_diag.gp_wait = 2;
    t0 = ps3_prof_now();
    while ((s32) (flips_queued - flips_done) > 1) {
        usleep(100);
    }
    ps3_prof_lap(PROF_GP_FLIP, &t0);
    ps3_diag.gp_wait = 0;
    if (direct != was_direct) {
        was_direct = direct;
        ps3_log("rsxdev: the screen shows %s (%ux%u)\n", direct ? "the pictures themselves" : "copies of the pictures", w, h);
    }
    dst = src_offset;
    if (!direct) {
        dev_surface_take(&dst);
    }
    b = (u32) surface_at(dst);
    set_surface(GCM_SURFACE_A8R8G8B8, dst, DEV_SURFACE_PITCH, last_depth_offset, last_depth_pitch, disp_w, disp_h, 1);
    rsxSetViewport(ctx, 0, 0, (u16) disp_w, (u16) disp_h, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(ctx, 0, 0, (u16) disp_w, (u16) disp_h);
    rsxSetColorMask(ctx, GCM_COLOR_MASK_B | GCM_COLOR_MASK_G | GCM_COLOR_MASK_R | GCM_COLOR_MASK_A);
    // Only for the bars beside or above the picture.
    if (left > 0.0f || top > 0.0f) {
        rsxSetClearColor(ctx, 0xFF000000);
        rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
    }
    dev_depth(false, GCM_NEVER + 7, false);
    dev_blend(false, GCM_ONE, GCM_ZERO, GCM_FUNC_ADD);
    dev_alpha_test(false, 0, 0);
    dev_cull(false, false);
    memset(&t, 0, sizeof(t));
    t.offset = src_offset;
    t.pitch = src_pitch;
    t.width = (u16) w;
    t.height = (u16) h;
    t.levels = 1;
    t.wrap_s = t.wrap_t = DEV_WRAP_CLAMP;
    t.min_filter = t.mag_filter = DEV_FILTER_LINEAR;
    // PSL1GHT drops draws after a flip unless the program, attributes and textures are bound again.
    for (i = 0; i < 16; i++) {
        dev_attrib(i, 0, 0, 0, GCM_VERTEX_DATA_TYPE_F32);
    }
    dev_vertex_program((const u32(*)[4]) present_vp, present_vp_n, DEV_VP_SLOTS, present_vp_in, present_vp_out,
                       1);
    dev_fragment_program(present_fp_off, present_fp_regs, present_fp_tc, 0, false, present_fp_half, false);
    if (!direct) {
        dev_surface_give(dst);
        if (!present_quad(left, (float) disp_w - left, top, (float) disp_h - top, &t)) {
            return;
        }
    }
    // A picture that is shown again has its overlay already.
    if (!surfaces[b].overlaid) {
        present_overlay(overlay);
        surfaces[b].overlaid = overlay != NULL && overlay->pixels != 0;
    }
    // No gcmSetWaitFlip: it would hold the GX draws until the vblank. A buffer with a flip pending is not drawn.
    // It is not timed either: the RSX may wait there.
    if (cmd_begin(8) != NULL) {
        time_end();
    }
    rsxSetWriteBackendLabel(ctx, LABEL_FLIP, flips_queued + 1);
    gcmSetFlip(ctx, display_buffer(b));
    // The flip runs gcm's state reset.
    attribs.valid = false;
    rsxSetZCullEnable(ctx, GCM_FALSE, GCM_FALSE);
    zc_enabled = false;
    flush();
    surfaces[b].flip = ++flips_queued;
    if (flips_queued <= 4) {
        ps3_log("rsxdev: present %u queued (buffer %u, source %08x %ux%u), %u flips done\n", flips_queued, b,
                src_offset, w, h, flips_done);
    }
#ifdef PS3_DUMP_FRAMES
    if (flips_queued % PS3_DUMP_FRAMES == 0 && flips_queued <= 6 * PS3_DUMP_FRAMES) {
        dev_debug_dump("display", flips_queued, surfaces[b].mem, DEV_SURFACE_PITCH, disp_w, disp_h);
    }
#endif
}

#ifdef PS3_DUMP_FRAMES
void dev_debug_dump(const char* name, u32 n, const void* mem, u32 pitch, u32 w, u32 h)
{
    char path[128];
    FILE* f;
    u32 y;

    dev_finish();
    snprintf(path, sizeof(path), "/dev_hdd0/tmp/fzgx_%s_%u_%ux%u.raw", name, n, w, h);
    f = fopen(path, "wb");
    if (f == NULL) {
        ps3_log("rsxdev: cannot write %s\n", path);
        return;
    }
    for (y = 0; y < h; y++) {
        fwrite((const u8*) mem + y * pitch, 4, w, f);
    }
    fclose(f);
    ps3_log("rsxdev: wrote %s\n", path);
}
#endif
