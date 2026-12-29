// The GameCube GP behind the SDK's GX library: the GP thread decodes the FIFO the library writes and keeps
// the CP, XF and BP registers; a backend draws from them.
#ifndef PS3_GX_GP_H
#define PS3_GX_GP_H

#include <stdbool.h>

#include <dolphin/types.h>

#include "gx_regs.h"

// Primitive types, from the draw opcodes 0x80-0xB8.
enum {
    GP_QUADS,
    GP_QUADS2,
    GP_TRIANGLES,
    GP_TRIANGLE_STRIP,
    GP_TRIANGLE_FAN,
    GP_LINES,
    GP_LINE_STRIP,
    GP_POINTS,
};

typedef struct GpState {
    u32 matindex_a, matindex_b;
    u32 vcd_lo, vcd_hi;
    u32 vat_a[8], vat_b[8], vat_c[8];
    u32 array_base[16], array_stride[16];
    u32 xf_mem[XF_MEM_SIZE];
    u32 xf_regs[XF_REG_COUNT];
    u32 bp[256];
    // BP 0xE0-0xE7 hold two register sets, chosen by bit 23: the TEV colour registers and the konst colours.
    u32 tev_color[4][2];
    u32 tev_konst[4][2];
    u32 bp_mask;
    // Bytes per vertex for each VAT; 0xFFFF when VCD or VAT changed since.
    u16 vtx_size[8];
    // Set on each write, for the backend to clear: one bit per XF register, per 4 XF memory words.
    u32 xf_reg_dirty[3];
    u32 xf_mem_dirty[XF_MEM_SIZE / 128];
    // CP, XF and BP write commands so far: a draw with none since the draw before has its registers.
    u32 writes;
    // Bumped when a value changes: BP (with the TEV register sets), XF registers but the matrix indices and the
    // projection, VCD and VAT. The backend keeps what it derived while the generations it read stay.
    u32 bp_gen, xf_gen, cp_gen;
    // Bumped when a register changes that the TEV config or its values read, the raster state, or the textures
    // (gp.c's bp_class).
    u32 tev_gen, raster_gen, tex_gen;
    // Whether xf_mem_dirty has a bit set.
    bool xf_mem_any;
} GpState;

typedef struct GpBackend {
    // data holds count vertices of gp_vertex_size(s, vat) bytes each, as the FIFO or display list had them.
    void (*draw)(GpState* s, int prim, int vat, u32 count, const u8* data);
    // BP_EFB_COPY was written; its value is in s->bp.
    void (*efb_copy)(GpState* s);
    // BP_LOAD_TLUT1 was written.
    void (*tlut_load)(GpState* s);
    void (*tex_invalidate)(GpState* s);
    // A draw done or token follows: the work so far must be finished.
    void (*finish)(GpState* s);
    // Show the display copy made to physical address xfb (gp_post_present).
    void (*present)(GpState* s, u32 xfb);
    // The CPU rewrote [paddr, paddr + size) (gp_post_mem_changed).
    void (*mem_changed)(GpState* s, u32 paddr, u32 size);
    // A display list of size bytes at physical paddr (list in memory). True when the backend drew it from its
    // cache, with its GX draws and vertices added to *draws and *vertices; false runs its commands. May be NULL.
    bool (*call_list)(GpState* s, u32 paddr, const u8* list, u32 size, u32* draws, u32* vertices);
    // After the last finish, before the program ends. May be NULL.
    void (*stop)(void);
    // The draws from here on, up to the call with false, are one veil (ps3_gx_veil). May be NULL.
    void (*veil)(GpState* s, bool on);
    // ps3_gx_glow. May be NULL.
    void (*glow)(GpState* s, u32 step, const float bounds[6]);
    // ps3_gx_wipe.
    void (*wipe)(GpState* s, u32 argb);
    // ps3_gx_scene_end; blur: blur_picture's.
    void (*scene_end)(GpState* s, u32 blur);
    // ps3_gx_owner: what the pixels from here on leave in the stencil.
    void (*owner)(GpState* s, u32 who);
} GpBackend;

// One draw of a display list (gp_list_draws).
typedef struct GpListDraw {
    u8 prim, vat;
    u16 count;
    const u8* data;
} GpListDraw;

// Starts the GP thread over a ring of ring_size bytes (a power of two). backend lives until exit.
void gp_init(const GpBackend* backend, u32 ring_size);
u32 gp_vertex_size(GpState* s, int vat);
// The draws of a display list made only of draws and NOPs, at most max: their count. 0 for any other list, one
// with more draws, or one cut short. Draws with no vertex data are left out.
u32 gp_list_draws(GpState* s, const u8* list, u32 size, GpListDraw* out, u32 max);
// Any thread: the GP thread presents xfb between two commands, or while it waits. A later post replaces one
// not yet run.
void gp_post_present(u32 xfb);
// Not on the GP thread: the GP thread lets the RSX finish its work and stops for good, waiting at most 2 s.
// Before the exit, so the process does not end with the RSX busy.
void gp_stop(void);
// The GX thread only: tells the backend, in stream order, that the CPU rewrote memory a texture may come from.
void gp_post_mem_changed(const void* p, u32 size);
// The game thread only, not in a display list. The draws between the two calls lie over the whole picture, whatever their
// depth, and each blends as 1 - (1 - picture) * (1 - draw), so their order does not count: Sand Ocean's clouds of dust.
// Their textures are far larger on the screen than in memory, so the backend may join them at a smaller size first.
void ps3_gx_veil(int on);
// What is drawn from here on is a machine's (its number, from 0), hangs flat among the 3D and stays readable (PS3_GX_FLAT), or neither
// (PS3_GX_COURSE). For motion blur; without it nothing is sent.
enum { PS3_GX_COURSE = -1, PS3_GX_FLAT = 30 };
void ps3_gx_owner(int who);
// The game thread only, not in a display list: a rectangle of one colour at the far plane over the whole viewport, as far as
// the scissor goes, written as the colour and depth modes say but whatever the depth test. Without a draw.
void ps3_gx_wipe(u32 argb);
// The game thread only, not in a display list: the 3D of the picture is done. What follows is flat and lies over it.
void ps3_gx_scene_end(void);
// Additive layers close behind each other, as an engine's flame, for the RSX to add up at a smaller size. The game draws the
// same layers twice: after GLOW_JOIN and again after GLOW_REST, then GLOW_END. The first are added up, and laid over
// the picture in one draw where it is behind all of them; the second only count where it is between them, so that every
// edge stays as the depth has it. Without such a way the first are drawn as they are, and the second not.
// bounds: the eye depth of the nearest and of the farthest layer, then what they cover, as x and y over the eye depth:
// left, bottom, right, top. For GLOW_JOIN only.
enum { GLOW_END, GLOW_JOIN, GLOW_REST };
void ps3_gx_glow(int step, const f32* bounds);
// The GX thread only: in stream order the GP thread copies size bytes of src (the port's memory) to dst, then tells
// the backend dst changed. Returns the copy's number for gp_wait_copy.
u32 gp_post_copy(void* dst, const void* src, u32 size);
// The GX thread only, not in a display list: whether an SPU reads the commands before the GP thread does (fe.h). It waits
// for the work so far. Returns whether it does now: a new reader may need some time to be ready.
bool gp_use_reader(bool on);
// Not on the GP thread: waits until the GP thread has made copy n, so its source may be written again.
void gp_wait_copy(u32 n);
// While the GP thread runs a list that the reader has marked (FE_UNSEEN_MARK).
extern bool gp_list_unseen;
// OP_PS3_ASK's word for the next list; 0: none.
extern u32 gp_list_ask;
// The registers, for tests and logs: read them only while the GP thread is idle (after gp_fifo_sync).
GpState* gp_get_state(void);

// Counters for the tests and the log.
typedef struct GpStats {
    u32 commands, draws, vertices, display_lists, unknown_opcodes, bad_addresses;
} GpStats;
void gp_get_stats(GpStats* out);

#endif
