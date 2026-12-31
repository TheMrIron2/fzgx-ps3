// The GP backend on the RSX: GX draws through generated vertex and fragment programs, GX textures, EFB copies and
// a virtual XFB (each display copy is an RSX surface, shown by gx_rsx_present).
#ifndef PS3_GX_BACKEND_H
#define PS3_GX_BACKEND_H

#include "gp.h"
#include "rsxdev.h"

// The EFB as the game sees it. The RSX's may be larger (gx_rsx_set_size).
#define EFB_WIDTH 640
#define EFB_HEIGHT 528

const GpBackend* gx_rsx_backend(void);
// dev_init and the backend's RSX memory. Call before gp_init.
bool gx_rsx_init(void);
// Shows the display copy made to GameCube physical address xfb. The RSX belongs to the GP thread: call it only
// while that thread is idle (after gp_fifo_sync).
void gx_rsx_present(u32 xfb);
// Whether the system draws over the game (the XMB). Any thread; the presents read it.
void gx_rsx_set_overlay(bool on);

// The size the RSX draws the game's 640x448 picture at, by its lines: as wide as the shape is on such a screen.
enum { GX_RSX_640X448, GX_RSX_1280X720, GX_RSX_1920X1080 };
// Any thread. The size changes at the end of the picture being drawn. wide: the pictures ending from now on are made for
// a 16:9 screen, not a 4:3 one.
void gx_rsx_set_size(int size, bool wide);
// The pixels of the picture at that size.
void gx_rsx_size(int size, bool wide, int* w, int* h);
// Ways the RSX works faster, each to be turned off for a comparison; all are on at the start. As gx_rsx_set_size.
enum {
    GX_RSX_SHORT_PROGRAMS = 1, // fragment programs without what does not count, in few and half registers (fpgen.c)
    GX_RSX_TILED = 2,          // tiled targets and compressed depths (dev_target_alloc)
    GX_RSX_ZCULL = 4,          // dev_zcull
    GX_RSX_COVER = 16,         // the look, not the GameCube's exact result: a constant destination alpha that a clear
                               // draw writes is mixed in by the draw's own alpha, in its one pass (DST_TWO_PASSES)
    GX_RSX_SOLID = 8,          // no blend where the program's alpha is 1 at every pixel (solid_blend)
    GX_RSX_MAIN_TEXTURES = 64, // the game's textures in main memory, so that the RSX's own is for the picture
    GX_RSX_CUT = 128,          // quads without the parts where their texture is clear, if those change nothing (cut.h)
    GX_RSX_VEILS = 32,         // the draws of a veil (ps3_gx_veil) joined at a smaller size, then drawn once
    GX_RSX_SMOOTH = 256,       // antialiasing by SPUs, which shows the 3D a picture later (scene_end)
    GX_RSX_AHEAD = 2048,       // the GP thread goes on with a picture while the RSX still draws the last one (finish)
    GX_RSX_MULTI = 512,        // antialiasing by the RSX: two samples in each pixel of the EFB
    GX_RSX_MULTI4 = 4096,      // with it: four
    GX_RSX_ADAPT = 16384, // with GX_RSX_MULTI4: two samples in place of four while the RSX has too much to do
    GX_RSX_SOME = 1024,        // with several samples: no pixel of a layer of light where it adds nothing (adds_some)
    GX_RSX_FAINT = 65536,      // changes the look, by less than can be seen: with GX_RSX_SOME, nor where it adds nearly nothing
    GX_RSX_CALM = 32768,       // changes the look: of two like layers of rippling light, one with the light of both (calm)
    GX_RSX_FOG = 131072,       // the RSX's fog unit makes the fog's curve, not each pixel's program (fog_ratio_of)
    GX_RSX_FRESH = 8192,       // a clear of the whole EFB stays one, whatever is drawn in a corner first (wipes_due)
};
void gx_rsx_set_ways(unsigned ways);
// Textures with smaller levels get at least this many samples along a slanted surface: 1 (the game's own numbers), 2, 4, 8,
// 16. 0: one sample for all. As gx_rsx_set_size.
void gx_rsx_set_aniso(int samples);

// What the presents show besides the game: a picture over it (pixels 0: none).
typedef struct GxRsxScreen {
    DevOverlay overlay;
    unsigned screen_w, screen_h; // the backend fills these in: the TV's pixels
} GxRsxScreen;
// fn fills a GxRsxScreen at each present, on the GP thread.
void gx_rsx_set_screen(void (*fn)(GxRsxScreen* out));

// GXPeekZ: the depth of a pixel at the end of the last picture that the RSX finished. Any thread, no wait. The original
// reads the picture being drawn, but its callers use the value one picture later.
u32 gx_rsx_peek_z(u32 x, u32 y);

typedef struct GxRsxStats {
    u32 draws, vertices, dropped_draws, rsx_draws;
    u32 dst_alpha_draws; // the RSX draws only for a constant destination alpha
    u32 solid_draws; // the draws of a blend that changes nothing, drawn without it
    u32 veils; // GX_RSX_VEILS
    u32 copy_swaps; // texture copies without a copy (copy_by_swap)
    u32 dst_cover_draws; // those of GX_RSX_COVER
    u32 dst_one_draws; // the draws that write one in the same pass as their blended colour
    u32 cut_quads; // the quads of GX_RSX_CUT
    u32 cut_made;  // the shapes made for them that were not kept
    u32 hidden_draws; // draws and lists that show nothing: an empty scissor box, both faces culled
    u32 vertex_programs, fragment_programs, vp_loads;
    u32 textures, texture_uploads, efb_copies, xfb_copies, presents;
    u32 xfb_swaps; // of xfb_copies: the EFB became the picture, without a copy
    u32 peeks, peek_min, peek_max; // gx_rsx_peek_z in the last picture, and the range of its depths
    u32 unsupported; // bit per feature the backend does not draw (see backend.c)
} GxRsxStats;
void gx_rsx_get_stats(GxRsxStats* out);
// Logs which fragment programs in the RSX's memory are not what was written there: something else wrote over them. Slow, as the
// PPE reads that memory; for a hang.
void gx_rsx_check_programs(void);

#endif
