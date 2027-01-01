// The GP backend on the RSX. Register meanings as Dolphin's BPMemory/XFMemory; state mapping after DolphinPS3's
// VertexManager. Runs on the GP thread only.
#include "backend.h"

#include <altivec.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <ps3_dolphin.h>

#include "../os/diag.h"
#include "../os/mem.h"
#include "../os/prof.h"
#include "../os/sys.h"
#include "../os/udplog.h"
#include "cut.h"
#include "fe.h"
#include "fe_facing.h"
#include "fe_sort.h"
#include "fpgen.h"
#include "jets.h"
#include "listjob.h"
#include "rsxdev.h"
#include "tevgen.h"
#include "texdec.h"
#include "texjob.h"
#include "vpgen.h"
#include "vtx.h"
#include "vxjob.h"
#include "xfgen.h"

// The largest size of the RSX's EFB: 640x448 become 1920x1080. Its memory has the same pitch at every size, one the RSX
// has tiles for.
#define EFB_MAX_WIDTH 1920
#define EFB_MAX_HEIGHT 1273
#define EFB_PITCH DEV_SURFACE_PITCH
#define FP_CACHE 2048
#define VP_CACHE 1024
#define LAYOUTS 64
// The starting grid alone needs more than 512: 30 machines and the course.
#define TEX_CACHE 4096
#define TEX_BUCKETS 4096
#define TEX_VERSIONS 4
#define XFBS 4
#define XFB_MAX_HEIGHT EFB_HEIGHT // as only the USA version runs, whose pictures have 448 lines
#define XFB_MAX_LINES DEV_SURFACE_LINES // XFB_MAX_HEIGHT at the largest size
#define MAX_TEX_SIZE 1024
// Texture data hashed in full up to this size, sampled above it.
#define TEX_HASH_FULL 4096

enum {
    U_LOGIC_OP = 1 << 0,
    U_ALPHA_TWO = 1 << 1,
    U_INDIRECT = 1 << 3,
    U_DST_ALPHA = 1 << 5,
    U_DEPTH_COPY = 1 << 6,
    U_COPY_FORMAT = 1 << 7,
    U_TEX_FORMAT = 1 << 8,
    U_BUMP_RAS = 1 << 9,
    U_TEX7_MTXIDX = 1 << 10,
};

typedef struct FpEntry {
    bool used;
    u32 hash;
    TevConfig cfg;
    u32 units; // the texture units it samples
    u32 bent;  // of those, the ones it samples only at bent places, and the ones that bend (config_bent)
    void* mem;
    u32 offset;
    u16 regs, texcoords, texcoords4, words;
    bool depth, half; // exports the depth; its colour is a half register
    bool kill;        // drops pixels
    u32 sum;          // of its words, for gx_rsx_check_programs
} FpEntry;

typedef struct VpEntry {
    bool used;
    s16 slot; // first RSX program slot, -1 when not loaded
    u32 hash;
    XfKey key;
    u32 (*ucode)[4];
    u16 n, regs;
    u32 inputs, outputs;
} VpEntry;

typedef struct TexEntry {
    bool used, efb;
    bool surface; // an EFB copy that is the EFB's old memory itself (copy_by_swap)
    s16 next; // chain of the entries at one address hash (tex_bucket)
    u32 addr, fmt, width, height, levels, tlut_fmt;
    u16 copy_w, copy_h; // efb: the size in memory, which the EFB's size changes
    u32 bytes; // GX texture data read, all levels
    u32 hash, tlut_hash;
    // The ps3_mem_stamp the data was hashed at: hashed again only after a write to it.
    u32 stamp;
    void* mem;
    u32 offset, pitch, kind;
    bool opaque; // every texel of every level has an alpha of 1
    bool main;   // in main memory (dev_texture_alloc)
    bool cut;    // cells has some that are clear; not known while pending
    bool keep;   // an EFB copy that the game makes once and shows much later: it stays until copies_over
    s16 pending; // parts that the SPUs still convert
    u16 cells[CUT_CELLS]; // cut.h
    u32 frame;
} TexEntry;

typedef struct Xfb {
    u32 addr;
    void* mem;
    u32 offset;
    u16 width, height;
    bool wide;
} Xfb;

typedef struct CopyVertex {
    float pos[4];
    float tc[2];
} CopyVertex;

static GxRsxStats stats;
static bool initialized;
// The first draws and copies go to the log, to find a hang on hardware.
static u32 trace_left = 120;

static void* efb_color;
static DevTarget efb_target;
// The RSX state matches the last GX draw; a copy pass clears these.
static bool efb_bound, textures_bound;
// The veil being drawn (ps3_gx_veil): its draws go into a small picture of their own, which starts black. Then one draw
// lays that over the EFB, with the blend that each of them has. On the GameCube, which blends in its chip, each could cover
// the picture for little; the RSX reads and writes its memory for every one.
static struct {
    DevTarget to;     // color_pitch 0: no memory for it
    bool on;
    u32 step;         // the EFB's pixels, across and down, for one of its own
    u32 draws;        // stats.rsx_draws at the start
    int box[4];       // the part of the EFB its draws may touch: left, top, right, bottom
} veil;
// Additive layers (ps3_gx_glow), joined in the veil's picture.
static struct {
    bool joined;
    bool drop;        // the draws are the second ones, and not needed
    bool tested;      // against the depth
    float near, far;  // window depths, with some room
    int box[4];       // what they cover of the EFB: left, top, right, bottom
} glow;
#define VEIL_WIDTH 480
#define VEIL_HEIGHT ((EFB_MAX_HEIGHT + 3) / 4)
#define VEIL_PITCH 2048
static FpEntry plain; // the texel as it is
// Copies made since the last barrier: the first draw that reads one waits for them.
static bool copies_unread;
// What the EFB may hold besides efb_base, the colour it was last cleared to: left, top, right, bottom.
static int efb_box[4];
static u32 efb_base;

static void efb_touch(int x0, int y0, int x1, int y1)
{
    if (efb_box[2] <= efb_box[0]) {
        efb_box[0] = x0;
        efb_box[1] = y0;
        efb_box[2] = x1;
        efb_box[3] = y1;
        return;
    }
    efb_box[0] = x0 < efb_box[0] ? x0 : efb_box[0];
    efb_box[1] = y0 < efb_box[1] ? y0 : efb_box[1];
    efb_box[2] = x1 > efb_box[2] ? x1 : efb_box[2];
    efb_box[3] = y1 > efb_box[3] ? y1 : efb_box[3];
}

static bool efb_only_in(u32 x, u32 y, u32 w, u32 h)
{
    return efb_box[2] <= efb_box[0] || (efb_box[0] >= (int) x && efb_box[1] >= (int) y && efb_box[2] <= (int) (x + w) &&
                                        efb_box[3] <= (int) (y + h));
}

// Cleared to argb in this rectangle.
static void efb_cleared(u32 x, u32 y, u32 w, u32 h, u32 argb, bool all)
{
    if (all) {
        efb_base = argb;
    }
    if (efb_base == argb && efb_only_in(x, y, w, h)) {
        efb_box[2] = efb_box[0];
    } else {
        efb_touch((int) x, (int) y, (int) (x + w), (int) (y + h));
    }
}
static const TexEntry* bound[8];
// The anisotropy that each unit has, 0 with no texture.
static u8 bound_aniso[8]; // and LEAN_SHIFT: quarters of a level that its smaller levels begin sooner

// Clears of the EFB that wait: the colour's and the depth's. The game clears the same pixels two or three times before it
// draws on them (a copy's clear, then a wipe), and clears some that it never draws on; the RSX writes its memory each
// time. So a clear takes its part out of those that wait, and runs when something is about to be drawn or read there.
typedef struct Wipe {
    int x0, y0, x1, y1;
    u32 value; // ARGB, or a 24-bit depth
} Wipe;
#define WIPES 32
enum { WIPE_COLOR, WIPE_DEPTH };
static struct {
    Wipe r[WIPES];
    int n;
} wipes[2];
static unsigned ways; // GX_RSX_*, in effect
static inline u32 efb_line(u32 y);
// With more samples in each pixel: a menu draws its models first, copies each as a texture and clears the EFB. All it draws
// after that is flat: without a depth test, each pixel the same in all its samples. So that part goes into a plain picture,
// where blending costs a part, and which then is what the screen shows, without the mean of the samples (bare_enter). After a
// picture that was flat all through, the next one begins that way.
static struct {
    bool may; // such a copy was made in this picture, or it may be flat all through, and nothing was drawn since
    bool on, deep; // deep: this picture had a draw with depths
    u32 hold; // pictures to go without: one had depths after its flat draws (bare_leave)
    DevTarget samples; // efb_target while it is on, and multi's across and down
    u8 across, down;
    u32 pictures, left; // for the log
} bare;
static void bare_enter(void);
static void bare_leave(void);

static void wipe_run(int kind, int i)
{
    const Wipe w = wipes[kind].r[i];
    bool color = kind == WIPE_COLOR, depth = !color;
    u32 argb = color ? w.value : 0, z = depth ? w.value : 0;
    int k;

    wipes[kind].r[i] = wipes[kind].r[--wipes[kind].n];
    // The depths that wait are not the plain picture's, which has none.
    for (k = 0; k < wipes[!kind].n && !bare.on; k++) {
        const Wipe* o = &wipes[!kind].r[k];

        // The same pixels of both: the RSX does them at once.
        if (o->x0 == w.x0 && o->y0 == w.y0 && o->x1 == w.x1 && o->y1 == w.y1) {
            *(color ? &z : &argb) = o->value;
            color = depth = true;
            wipes[!kind].r[k] = wipes[!kind].r[--wipes[!kind].n];
            break;
        }
    }
    if (!efb_bound) {
        dev_target(&efb_target);
        efb_bound = true;
    }
    dev_time_kind(DEV_KIND_COPY);
    dev_scissor((u32) w.x0, (u32) w.y0, (u32) (w.x1 - w.x0), (u32) (w.y1 - w.y0));
    dev_color_mask(true, true);
    dev_clear(color, color, depth, argb, z);
}

// Takes the rectangle out of wipe i, which leaves at most four in its place.
static void wipe_cut(int kind, int i, int x0, int y0, int x1, int y1)
{
    Wipe* r = wipes[kind].r;
    const Wipe w = r[i];

    r[i] = r[--wipes[kind].n];
    if (w.y0 < y0) {
        r[wipes[kind].n++] = (Wipe) { w.x0, w.y0, w.x1, y0, w.value };
    }
    if (w.y1 > y1) {
        r[wipes[kind].n++] = (Wipe) { w.x0, y1, w.x1, w.y1, w.value };
    }
    if (w.x0 < x0) {
        r[wipes[kind].n++] = (Wipe) { w.x0, w.y0 > y0 ? w.y0 : y0, x0, w.y1 < y1 ? w.y1 : y1, w.value };
    }
    if (w.x1 > x1) {
        r[wipes[kind].n++] = (Wipe) { x1, w.y0 > y0 ? w.y0 : y0, w.x1, w.y1 < y1 ? w.y1 : y1, w.value };
    }
}

// Makes one of two that have a whole side in common and one value, until there are none.
static void wipes_join(int kind)
{
    Wipe* r = wipes[kind].r;
    int i, k;

    for (i = 0; i < wipes[kind].n; i++) {
        for (k = 0; k < wipes[kind].n; k++) {
            const bool beside = r[i].y0 == r[k].y0 && r[i].y1 == r[k].y1 && r[i].x1 == r[k].x0;
            const bool below = r[i].x0 == r[k].x0 && r[i].x1 == r[k].x1 && r[i].y1 == r[k].y0;

            if (r[i].value == r[k].value && (beside || below)) {
                r[i].x1 = r[k].x1;
                r[i].y1 = r[k].y1;
                r[k] = r[--wipes[kind].n];
                i = -1;
                break;
            }
        }
    }
}

// Runs those that touch the rectangle. The scissor and the colour mask are the caller's to set again.
// In a race the game first draws the six portraits of the position list, one after the other in a corner of the EFB. That
// corner alone is taken from a large clear (GX_RSX_FRESH), so that the rest is still one clear of colours and depths when the
// scene begins, as in the demos. With four samples the PS3 has 1.5 ms a picture more of copies in races than in demos, and
// the clears in parts are the one difference found.
static void wipes_due(int x0, int y0, int x1, int y1)
{
    const int kinds = bare.on ? 1 : 2;
    int kind, i;

    for (kind = 0; kind < 2 && (ways & GX_RSX_FRESH); kind++) {
        if (wipes[kind].n > 1) {
            wipes_join(kind);
        }
    }
    for (kind = 0; kind < kinds; kind++) {
        for (i = wipes[kind].n - 1; i >= 0; i--) {
            // Running one can take another of the other kind only, which this loop has not begun or has done.
            const Wipe* w = &wipes[kind].r[i];

            if (w->x0 < x1 && x0 < w->x1 && w->y0 < y1 && y0 < w->y1) {
                const Wipe part = { w->x0 > x0 ? w->x0 : x0, w->y0 > y0 ? w->y0 : y0, w->x1 < x1 ? w->x1 : x1,
                                    w->y1 < y1 ? w->y1 : y1, w->value };

                if ((ways & GX_RSX_FRESH) && wipes[kind].n <= (WIPES - 1) / 4 &&
                    (part.x1 - part.x0) * (part.y1 - part.y0) * 8 <= (w->x1 - w->x0) * (w->y1 - w->y0)) {
                    wipe_cut(kind, i, part.x0, part.y0, part.x1, part.y1);
                    wipes[kind].r[wipes[kind].n] = part;
                    wipe_run(kind, wipes[kind].n++);
                } else {
                    wipe_run(kind, i);
                }
            }
        }
    }
}

static void wipe_put(int kind, int x0, int y0, int x1, int y1, u32 value)
{
    Wipe* r = wipes[kind].r;
    int i, n;

    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    // Each that is cut leaves at most four.
    if (wipes[kind].n > (WIPES - 1) / 4) {
        if (kind == WIPE_DEPTH) {
            bare_leave();
        }
        wipes_due(0, 0, DEV_SURFACE_PITCH, DEV_SURFACE_PITCH);
    }
    n = wipes[kind].n;
    for (i = n - 1; i >= 0; i--) {
        const Wipe w = r[i];

        if (w.x0 >= x1 || x0 >= w.x1 || w.y0 >= y1 || y0 >= w.y1) {
            continue;
        }
        if (w.value == value && w.x0 <= x0 && w.y0 <= y0 && w.x1 >= x1 && w.y1 >= y1) {
            return;
        }
        wipe_cut(kind, i, x0, y0, x1, y1);
    }
    r[wipes[kind].n++] = (Wipe) { x0, y0, x1, y1, value };
}

static void wipe_add(int kind, int x0, int y0, int x1, int y1, u32 value)
{
    const int end = (int) efb_line(448);

    // The portraits' corner goes on below the picture. In two, its upper part fits the rest of the picture's clear.
    if ((ways & GX_RSX_FRESH) && y0 < end && y1 > end) {
        wipe_put(kind, x0, end, x1, y1, value);
        y1 = end;
    }
    wipe_put(kind, x0, y0, x1, y1, value);
}

// The constants as the RSX has them (float bits), and the rows changed since the last upload.
static float vc[C_COUNT][4];
static u32 vc_changed[(C_COUNT + 31) / 32];
static bool vc_valid;

static FpEntry fp_cache[FP_CACHE];
// program_alpha_one's last answer for each, and what it was made from: a program's materials mostly have the same.
// need: a bit for each word of from that the program's alpha is made from (alpha_need), and ALPHA_KNOWN.
#define ALPHA_KNOWN 0x80000000u
#define ALPHA_RAS (0x3Fu << 20)
#define ALPHA_TEX (1u << 26)
static struct {
    u32 need;
    u32 from[27];
    bool known;
} fp_alpha[FP_CACHE];
static FpProg fp_scratch;
static u32 fp_words[FP_MAXI * 8];
static const FpEntry* fp_current;
static u8 fog_curve; // the one that the RSX's fog unit has; FOG_NONE: not known

// The fragment program of each TEV key (tev_key): the register words a TEV config is made from, less the values,
// then those of indirect texturing (ind_words) and of the values in the program's code, if any (tev_key_code).
#define IND_WORDS (4 + 16 + 8 + 8)
#define TEV_KEY_WORDS (54 + IND_WORDS + 21 + 9)
#define TEV_KEY_BITS 10
#define TEV_KEYS (1 << TEV_KEY_BITS)

typedef struct TevKeyEntry {
    bool used;
    u8 n;
    u32 mask;
    // The value rows in the code (build_tev): this entry only says so, the key with their words names the program.
    u16 code;
    u32 hash;
    const FpEntry* f;
    u32 key[TEV_KEY_WORDS];
} TevKeyEntry;

static TevKeyEntry tev_keys[TEV_KEYS];

static VpEntry vp_cache[VP_CACHE];
static VpProg vp_scratch;
static const VpEntry* vp_current;
static VpEntry copy_vp;
// The program starting at each slot. Programs are placed one after the other, so one never overlaps another.
static VpEntry* vp_slots[DEV_VP_SLOTS];
static u32 vp_slot_next;
// The XMB overlay; the presents after it ends still reload the programs, as its last flips may come late.
#define OVERLAY_TAIL 30
static volatile bool overlay_on;
static u32 overlay_presents;
static void (*screen_fn)(GxRsxScreen* out);

// The last four are cut_layout's.
static VtxLayout layouts[LAYOUTS + 4];
// The layout of the RSX's vertex bindings; NULL after a copy or present pass bound its own.
static const VtxLayout* bound_layout;
static int nlayouts, layout_next;
// Each layout's attributes for dev_attribs: format words, and offsets in the vertex.
static struct {
    u32 format[16], offset[16];
} layout_attribs[LAYOUTS + 4];

static TexEntry tex_cache[TEX_CACHE];
// The cache entries by address: the first entry of each chain, -1 when none.
static s16 tex_bucket[TEX_BUCKETS];
// Per GX map: the registers of the last lookup and its entry, kept while no TLUT load or memory write comes.
static struct {
    u32 regs[5], tlut_loads;
    DevTexture d;
    TexEntry* e;
} tex_memo[8];
static u32 tlut_loads;
// The last lookups by register words, for all maps: materials come back in each picture. gen is tex_gen_now's, so an
// entry goes when textures are freed or a copy makes a new one.
#define TEX_LOOKUPS 256
static struct {
    u32 regs[5], tlut_loads, gen;
    TexEntry* e;
    DevTexture d;
} tex_lookups[TEX_LOOKUPS];
static u32 tex_gen_now = 1;
static u32* tex_temp;
static u8 tmem_tlut[0x80000];
static u32 frame;

// The first frame that the RSX may still work on: finish() leaves it the last picture, no more.
static u32 frame_open;

static bool rsx_reads(u32 f)
{
    return (s32) (f - frame_open) >= 0;
}

static Xfb xfbs[XFBS];

// The RSX's EFB has x_num / x_den pixels for each of the game's across, and y_num / y_den down. Lines and points, which have
// one size for both, take their mean.
typedef struct EfbSize {
    u16 width, height, x_num, x_den, y_num, y_den, peek_step, veil_step;
    float x, y, line;
} EfbSize;
#define EFB_SIZE(width, height, xn, xd, yn, yd, peek, veil)                                                                        \
    { width, height, xn, xd, yn, yd, peek, veil, (float) (xn) / (xd), (float) (yn) / (yd), ((float) (xn) / (xd) + (float) (yn) / (yd)) / 2.0f }
// At 4:3 and at 16:9: as many pixels across as that shape has on a screen of those lines, so none is stretched or left out.
// 854 of 640x448: 3/4 of it, to which the game squeezes its 2D in 16:9, is 640 again.
static const EfbSize efb_sizes[][2] = {
    [GX_RSX_640X448] = { EFB_SIZE(EFB_WIDTH, EFB_HEIGHT, 1, 1, 1, 1, 2, 2), EFB_SIZE(854, EFB_HEIGHT, 427, 320, 1, 1, 2, 2) },
    [GX_RSX_1280X720] = { EFB_SIZE(960, 849, 3, 2, 45, 28, 4, 3), EFB_SIZE(1280, 849, 2, 1, 45, 28, 4, 3) },
    [GX_RSX_1920X1080] = { EFB_SIZE(1440, EFB_MAX_HEIGHT, 9, 4, 135, 56, 8, 4),
                           EFB_SIZE(EFB_MAX_WIDTH, EFB_MAX_HEIGHT, 3, 1, 135, 56, 8, 4) },
};
// Memory that is set aside at the start, as later no 80 MB are left in one piece. With more samples in each pixel (multi_change)
// the EFB's colours and depths are at its start, else the depths of the plain EFB. The rest is on loan to the pool of surfaces.
static struct {
    bool on, due; // due: wanted, but the surfaces are still in use
    bool adapt; // GX_RSX_ADAPT: the room for four samples is never on loan, so their number can change between any two pictures
    u8 across, down; // the samples of a pixel as texels, 1 and 1 when off
    u8 samples;
    void* mem;
    u32 offset, size; // size: of the colours, and of the depths behind them
    u32 since; // stats.xfb_copies at the last change
} multi = { .samples = 1, .across = 1, .down = 1 };
static u32 multi_tries;
#define MULTI_BYTES (80u << 20) // two targets of 16384 bytes a line and 2560 lines
#define SURFACE_BYTES ((DEV_SURFACE_PITCH * DEV_SURFACE_LINES + 0xFFFFu) & ~0xFFFFu)
static const EfbSize* volatile efb = &efb_sizes[GX_RSX_640X448][0];
static const EfbSize* volatile efb_wanted = &efb_sizes[GX_RSX_640X448][0];
static volatile bool wide_wanted;
#define WAYS_ALL (GX_RSX_SHORT_PROGRAMS | GX_RSX_TILED | GX_RSX_ZCULL | GX_RSX_SOLID | GX_RSX_COVER | GX_RSX_VEILS | GX_RSX_CUT | GX_RSX_FRESH | GX_RSX_SOME)
static unsigned ways = WAYS_ALL;
static volatile unsigned ways_wanted = WAYS_ALL;
static int aniso = 1; // gx_rsx_set_aniso, in effect
static volatile int aniso_wanted = 1;

// A line of the game's EFB in the RSX's, to the nearest: rectangles that touch still do.
static inline u32 efb_line(u32 y)
{
    return (y * efb->y_num * 2 + efb->y_den) / (efb->y_den * 2);
}

// The same for a pixel across.
static inline u32 efb_column(u32 x)
{
    return (x * efb->x_num * 2 + efb->x_den) / (efb->x_den * 2);
}
static int xfb_next;

// Consecutive GX draws with no register write between them and the same VAT: one indexed RSX draw. The vertices
// and then the indices go into one ring reservation; the indices wait in batch_idx.
#define BATCH_INDICES 0x8000
#define BATCH_VERTICES 0xFFFF

static struct {
    bool open;
    u32 family; // DEV_PRIM_TRIANGLES, DEV_PRIM_LINES or DEV_PRIM_POINTS
    u32 writes;
    int vat;
    const VtxLayout* l;
    u8* base;
    u32 io, avail, verts, nidx;
} batch;
static u16 batch_idx[BATCH_INDICES];

typedef struct AlphaTest {
    bool on;
    u8 ref;
    u32 func; // DEV_FUNC_*
} AlphaTest;

// The constant destination alpha: off, from the program alone, from the program with the blend's source factor worked
// out in it, or in a pass of its own before the draw, as the blend needs the program's alpha for the destination.
enum { DST_OFF, DST_ONE_PASS, DST_BLENDED, DST_TWO_PASSES };
// In dst_word: the program multiplies its colour by its alpha.
#define DST_MUL (1u << 30)
// The program drops the pixels that it would add nothing to (adds_some), or gives twice its colour (calm). With DST_OWN it has no
// constant alpha.
#define DST_SOME (1u << 29)
#define DST_FAINT (1u << 26) // the same for a colour that is nearly 0
#define FAINT 4
#define DST_TWICE (1u << 27)
#define DST_OWN (1u << 28)

// The programs of the constant destination alpha by the program they stand in for.
#define DST_PROGRAMS 256
static struct {
    const FpEntry *f, *with;
    u32 word;
} dst_programs[DST_PROGRAMS];

// The XF registers the fog's ratio needs (fog_xf).
#define FOG_XF 5

// What the last draw derived from the registers, valid while the GpState generations it read stay.
static struct {
    bool layout_ok, tev_ok, vp_ok, state_ok, tex_ok, consts_ok;
    u32 layout_cp;
    int layout_vat;
    VtxLayout* layout;
    u32 tev_gen, tev_tco;
    const FpEntry* f;
    float tev[XF_TEV_CONSTS][4];
    // tev_new: the rows converted since the last upload (update_constants).
    u16 tev_new;
    u32 tev_mask;
    // The register words the TEV value rows were converted from (tev_values): K0-K3, PREV and REG0-REG2, fog.
    u32 tev_raw[8][2], fog_raw[5], fog_xf[FOG_XF], mtx_raw[9];
    // The indirect texturing registers of the TEV config: none while it is off.
    u32 ind[IND_WORDS], nind, ind_mtx[9];
    u16 tev_raw_ok;
    u32 vp_xf;
    u16 vp_attrs;
    u32 vp_tev;
    bool vp_pos3, vp_nospec, vp_olddepth;
    VpEntry* v;
    // The RSX raster state as apply_state left it, its result, and the register words it read (state_same).
    u32 state_gen;
    bool state_pass, state_olddepth;
    u32 state_src[17];
    // The constant destination alpha as apply_state set it up: the value | the alpha test's compare << 8 | its
    // reference << 16, and the depth, blend and mask calls the first of two passes changes (dst_first).
    int dst_mode;
    u32 dst_word;
    const FpEntry* dst_f;
    AlphaTest alpha;
    bool depth_test, color_write;
    // For DST_TWO_PASSES: whether the program's alpha is 1 at every pixel, so one pass will do (issue), or whether one
    // pass is to do all the same (GX_RSX_COVER); and which blend of one pass the RSX has.
    bool dst_one, dst_cover;
    bool dst_drop; // the RSX's alpha test is on for a draw of dst_cover (issue), and not memo.alpha
    // With dst_one: dst_f has the constant as its alpha (put_alpha), so no blend has to write it.
    bool dst_put;
    enum { ONE_NONE, ONE_ALPHA, ONE_SOLID, ONE_COVER } dst_one_set;
    u32 depth_func;
    bool depth_write;
    u16 blend_src, blend_dst, blend_eq;
    // Whether the registers ask for a blend by the program's alpha ("over"), and whether the RSX has it off as the
    // program's alpha is 1 at every pixel (solid_blend).
    bool blend_on, blend_over, blend_off;
    // The textures as bind_textures left them: the units the program samples. tex_memo has their register words.
    u32 tex_gen, tex_stamp, tex_tluts, tex_ab, tex_opaque, tex_used;
} memo;

// The raster state of the draw set up now, as the RSX gets it: for setup_keep.
static DevRaster ras;

// The part of the EFB that it lets draws touch: efb_touch.
static int state_box[4];

static void ras_viewport(const float scale[4], const float offset[4])
{
    memcpy(ras.scale, scale, sizeof(ras.scale));
    memcpy(ras.offset, offset, sizeof(ras.offset));
    dev_viewport(scale, offset);
}

static void ras_scissor(u32 x, u32 y, u32 w, u32 h)
{
    ras.box[0] = (u16) x;
    ras.box[1] = (u16) y;
    ras.box[2] = (u16) w;
    ras.box[3] = (u16) h;
    dev_scissor(x, y, w, h);
}

static void ras_depth(bool test, u32 func, bool write)
{
    ras.depth_test = test;
    ras.depth_func = func;
    ras.depth_write = write;
    dev_depth(test, func, write);
}

static void ras_blend(bool on, u16 src, u16 dst, u16 eq)
{
    ras.blend = on ? DEV_BLEND_ON : DEV_BLEND_OFF;
    ras.src = src;
    ras.dst = dst;
    ras.eq = eq;
    dev_blend(on, src, dst, eq);
}

static void ras_blend_alpha(u16 src, u16 dst, u16 eq, u8 alpha, bool over)
{
    ras.blend = over ? DEV_BLEND_OVER : DEV_BLEND_ALPHA;
    ras.src = src;
    ras.dst = dst;
    ras.eq = eq;
    ras.alpha = alpha;
    dev_blend_alpha(src, dst, eq, alpha, over);
}

static void ras_alpha_test(bool on, u32 func, u8 ref)
{
    ras.test = on;
    ras.test_func = func;
    ras.test_ref = ref;
    dev_alpha_test(on, func, ref);
}

static void ras_alpha_cover(bool on)
{
    ras.cover = on;
    dev_alpha_cover(on);
}

static void ras_color_mask(bool rgb, bool alpha)
{
    ras.mask_rgb = rgb;
    ras.mask_alpha = alpha;
    dev_color_mask(rgb, alpha);
}

static void ras_cull(bool cw, bool ccw)
{
    ras.cull_cw = cw;
    ras.cull_ccw = ccw;
    dev_cull(cw, ccw);
}

// The A/B bits for one draw setup, read once, so the memos and the work they guard see the same modes.
static unsigned draw_ab;

static void unsupported(u32 bit, const char* what)
{
    if (!(stats.unsupported & bit)) {
        stats.unsupported |= bit;
        OSReport("GX RSX: %s is not drawn as on the GameCube\n", what);
    }
}

static u32 hash_bytes(const void* data, u32 size, u32 h)
{
    const u8* p = data;

    while (size-- != 0) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

// As hash_bytes a word at a time, a quarter of the multiplies: data 4-byte aligned, size a multiple of 4.
static u32 hash_words(const void* data, u32 size, u32 h)
{
    const u32* p = data;

    for (size /= 4; size != 0; size--) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

static float u2f(u32 v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

// Programs

static void* local_copy(const void* src, u32 bytes, u32* offset)
{
    void* mem = dev_program_alloc(bytes, offset);

    if (mem != NULL) {
        dev_write_local(mem, src, bytes);
    }
    return mem;
}

// Counts the times that programs went: what setup_keep has of them is then gone.
static u32 setup_epoch = 1;

static void clear_fp_cache(void)
{
    int i;

    setup_epoch++;
    dev_finish();
    for (i = 0; i < FP_CACHE; i++) {
        if (fp_cache[i].used) {
            dev_program_free(fp_cache[i].mem);
            fp_cache[i].used = false;
        }
    }
    memset(tev_keys, 0, sizeof(tev_keys));
    memset(dst_programs, 0, sizeof(dst_programs));
    memset(fp_alpha, 0, sizeof(fp_alpha));
    fp_current = NULL;
    memo.tev_ok = false;
    memo.f = NULL;
}

// The programs that are not of a draw's (fp_cache): of the copies, for example.
static FpEntry* fp_others[24];

static bool fp_whole(const FpEntry* e)
{
    const volatile u32* w = e->mem;
    u32 sum = 0, i;

    for (i = 0; i < e->words; i++) {
        sum = sum * 31 + w[i];
    }
    return sum == e->sum;
}

void gx_rsx_check_programs(void)
{
    u32 checked = 0, bad = 0, i;

    for (i = 0; i < FP_CACHE + 24; i++) {
        const FpEntry* e = i < FP_CACHE ? &fp_cache[i] : fp_others[i - FP_CACHE];

        if (e == NULL || !e->used) {
            continue;
        }
        checked++;
        if (!fp_whole(e) && bad++ < 20) {
            const volatile u32* w = e->mem;

            ps3_log("backend: the program at %08x, %u words%s, was written over: %08x %08x %08x %08x\n", e->offset, e->words,
                    i < FP_CACHE ? "" : " (not a draw's)", w[0], w[1], w[2], w[3]);
        }
    }
    ps3_log("backend: %u fragment programs checked, %u written over\n", checked, bad);
}

static FpEntry* fp_build(FpEntry* e, int slots)
{
    int i, words = slots < 0 ? -1 : fp_ucode(&fp_scratch, fp_words, sizeof(fp_words) / 4);

    if (words <= 0) {
        OSReport("GX RSX: fragment program generation failed (error %d)\n", fp_scratch.err);
        return NULL;
    }
    e->mem = local_copy(fp_words, (u32) words * 4, &e->offset);
    if (e->mem == NULL) {
        return NULL;
    }
    e->regs = (u16) fp_num_regs(&fp_scratch);
    e->words = (u16) words;
    e->sum = 0;
    for (i = 0; i < words; i++) {
        e->sum = e->sum * 31 + ((const u32*) fp_words)[i];
    }
    for (i = 0; (e < fp_cache || e >= fp_cache + FP_CACHE) && i < 24 && fp_others[i] != e; i++) {
        if (fp_others[i] == NULL) {
            fp_others[i] = e;
            break;
        }
    }
    e->texcoords = fp_scratch.texcoords;
    e->texcoords4 = fp_scratch.texcoords4;
    e->depth = fp_scratch.depth;
    e->half = fp_scratch.half_out;
    e->kill = fp_scratch.drop_zero;
    e->used = true;
    stats.fragment_programs++;
    ps3_prof.program_builds++;
    return e;
}

static u32 config_units(const TevConfig* cfg)
{
    u32 mask = 0;
    int i;

    for (i = 0; i < cfg->nstages; i++) {
        if (cfg->st[i].tex >= 0) {
            mask |= 1u << cfg->st[i].tex;
        }
        if (cfg->st[i].ind_mtx != 0) {
            mask |= 1u << cfg->ind[cfg->st[i].ind - 1].tex;
        }
    }
    return mask;
}

// The units for which more anisotropy than the game's own is a waste: the places where a bent texture is read jump from pixel to
// pixel, so the RSX takes the most samples for nearly all of them.
static u32 config_bent(const TevConfig* cfg)
{
    u32 bent = 0, straight = 0;
    int i;

    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];

        if (st->ind_mtx != 0) {
            bent |= 1u << cfg->ind[st->ind - 1].tex;
        }
        if (st->tex >= 0) {
            *(st->ind_mtx != 0 || st->ind_prev ? &bent : &straight) |= 1u << st->tex;
        }
    }
    return bent & ~straight;
}

static const FpEntry* fp_get(const TevConfig* cfg)
{
    u32 h = hash_bytes(cfg, sizeof(*cfg), 2166136261u), i;

    for (i = 0; i < FP_CACHE; i++) {
        FpEntry* e = &fp_cache[(h + i) % FP_CACHE];

        if (!e->used) {
            if (i > FP_CACHE / 2) {
                break;
            }
            e->hash = h;
            e->cfg = *cfg;
            e->units = config_units(cfg);
            e->bent = config_bent(cfg);
            return fp_build(e, tev_gen(cfg, &fp_scratch));
        }
        if (e->hash == h && memcmp(&e->cfg, cfg, sizeof(*cfg)) == 0) {
            return e;
        }
    }
    clear_fp_cache();
    return fp_get(cfg);
}

static void vp_recent_add(VpEntry* recent[4], VpEntry* e)
{
    recent[3] = recent[2];
    recent[2] = recent[1];
    recent[1] = recent[0];
    recent[0] = e;
}

// xf_make_key clears the whole key, padding too, so keys compare and hash as words.
_Static_assert(sizeof(XfKey) % 4 == 0 && _Alignof(XfKey) >= 4, "XfKey compares as words");

static bool xf_key_equal(const XfKey* a, const XfKey* b)
{
    const u32* p = (const u32*) a;
    const u32* q = (const u32*) b;
    u32 i;

    for (i = 0; i < sizeof(XfKey) / 4; i++) {
        if (p[i] != q[i]) {
            return false;
        }
    }
    return true;
}

static VpEntry* vp_get(const XfKey* key)
{
    // The last programs found, newest first: entries are never freed.
    static VpEntry* recent[4];
    u32 h, i;

    for (i = 0; i < 4 && recent[i] != NULL; i++) {
        if (xf_key_equal(&recent[i]->key, key)) {
            VpEntry* e = recent[i];

            for (; i > 0; i--) {
                recent[i] = recent[i - 1];
            }
            recent[0] = e;
            return e;
        }
    }
    h = hash_words(key, sizeof(*key), 2166136261u);
    for (i = 0; i < VP_CACHE; i++) {
        VpEntry* e = &vp_cache[(h + i) % VP_CACHE];

        if (!e->used) {
            if (xf_gen(key, &vp_scratch) < 0) {
                OSReport("GX RSX: vertex program generation failed (error %d)\n", vp_scratch.err);
                return NULL;
            }
            e->ucode = malloc(16u * vp_scratch.n);
            if (e->ucode == NULL) {
                return NULL;
            }
            memcpy(e->ucode, vp_scratch.w, 16u * vp_scratch.n);
            e->n = (u16) vp_scratch.n;
            e->slot = -1;
            e->regs = (u16) (vp_scratch.max_temp + 1);
            e->inputs = vp_scratch.input_mask;
            e->outputs = vp_scratch.output_mask;
            e->hash = h;
            e->key = *key;
            e->used = true;
            stats.vertex_programs++;
            ps3_prof.program_builds++;
            vp_recent_add(recent, e);
            return e;
        }
        if (e->hash == h && xf_key_equal(&e->key, key)) {
            vp_recent_add(recent, e);
            return e;
        }
    }
    OSReport("GX RSX: vertex program cache full\n");
    return NULL;
}

static void use_vp(VpEntry* v)
{
    u32 at = vp_slot_next, i;

    if (v == vp_current) {
        return;
    }
    vp_current = v;
    if (v->slot >= 0 && !(ps3_diag.gx_ab & 2)) {
        dev_vertex_program(NULL, v->n, (u32) v->slot, v->inputs, v->outputs, v->regs);
        return;
    }
    if (at + v->n > DEV_VP_SLOTS) {
        at = 0;
    }
    for (i = at; i < at + v->n && i < DEV_VP_SLOTS; i++) {
        if (vp_slots[i] != NULL) {
            vp_slots[i]->slot = -1;
            vp_slots[i] = NULL;
        }
    }
    // A longer program runs over the present pass's slots, which loads its own each time: it stays unloaded.
    if (v->n <= DEV_VP_SLOTS) {
        v->slot = (s16) at;
        vp_slots[at] = v;
    }
    vp_slot_next = at + v->n;
    if (ps3_diag.gx_ab & 128) {
        dev_barrier();
    }
    dev_vertex_program((const u32(*)[4]) v->ucode, v->n, at, v->inputs, v->outputs, v->regs);
    stats.vp_loads++;
}

// No program stays loaded: each one goes up again at its next use.
static void vp_forget(void)
{
    u32 i;

    for (i = 0; i < DEV_VP_SLOTS; i++) {
        if (vp_slots[i] != NULL) {
            vp_slots[i]->slot = -1;
            vp_slots[i] = NULL;
        }
    }
    vp_slot_next = 0;
}

static void use_fp(const FpEntry* f)
{
    if (f != fp_current) {
        // A/B: the RSX finishes its draws before a fragment program change.
        if (ps3_diag.gx_ab & 16384) {
            dev_barrier();
        }
        dev_fragment_program(f->offset, f->regs, f->texcoords, f->texcoords4, f->depth, f->half, f->kill);
        if (f->cfg.fog_ratio == FOG_UNIT && f->cfg.fog != fog_curve) {
            fog_curve = f->cfg.fog;
            dev_fog(fog_curve);
        }
        fp_current = f;
    }
}

// TEV

// KSEL swap table n as (r, g, b, a) sources.
static void swap_table(const GpState* s, int n, u8 out[4])
{
    u32 a = s->bp[0xF6 + 2 * n], b = s->bp[0xF7 + 2 * n];

    out[0] = (u8) (a & 3);
    out[1] = (u8) ((a >> 2) & 3);
    out[2] = (u8) (b & 3);
    out[3] = (u8) ((b >> 2) & 3);
}

// The bits of n / 255.0f. In words: a float made from an integer goes through memory twice on the PPE, with a wait.
static u32 unorm[256];

static void unorm_init(void)
{
    int i;

    for (i = 0; i < 256; i++) {
        float f = (float) i / 255.0f;

        memcpy(&unorm[i], &f, 4);
    }
}

static u32 s11(u32 v)
{
    s32 x = (s32) (v << 21) >> 21;
    float f;
    u32 u;

    if ((u32) x < 256) {
        return unorm[x];
    }
    f = (float) x / 255.0f;
    memcpy(&u, &f, 4);
    return u;
}

// A TEV colour or konst register as (r, g, b, a).
static void tev_reg(const u32 half[2], bool konst, float to[4])
{
    u32* out = (u32*) to;

    if (konst) {
        out[0] = unorm[half[0] & 0xFF];
        out[3] = unorm[(half[0] >> 12) & 0xFF];
        out[2] = unorm[half[1] & 0xFF];
        out[1] = unorm[(half[1] >> 12) & 0xFF];
    } else {
        out[0] = s11(half[0]);
        out[3] = s11(half[0] >> 12);
        out[2] = s11(half[1]);
        out[1] = s11(half[1] >> 12);
    }
}

static void fog_values(const GpState* s, float param[4], float color[4], bool* ortho)
{
    u32 f0 = s->bp[0xEE], f3 = s->bp[0xF1], fc = s->bp[0xF2];
    float a = u2f((f0 >> 19 & 1) << 31 | ((f0 >> 11) & 0xFF) << 23 | (f0 & 0x7FF) << 12);
    float c = u2f((f3 >> 19 & 1) << 31 | ((f3 >> 11) & 0xFF) << 23 | (f3 & 0x7FF) << 12);

    *ortho = (f3 >> 20) & 1;
    if (*ortho) {
        param[0] = a / 16777216.0f;
        param[1] = 0.0f;
        param[2] = 0.0f;
    } else {
        param[0] = a * 16777216.0f;
        param[1] = (float) (s->bp[0xEF] & 0xFFFFFF);
        param[2] = 1.0f / (float) (1u << (s->bp[0xF0] & 0x1F));
    }
    param[3] = c;
    color[0] = (float) ((fc >> 16) & 0xFF) / 255.0f;
    color[1] = (float) ((fc >> 8) & 0xFF) / 255.0f;
    color[2] = (float) (fc & 0xFF) / 255.0f;
    color[3] = 0.0f;
}

// The viewport's and the projection's depth: 0 without fog.
static void fog_xf(const GpState* s, u32 x[FOG_XF])
{
    if (((s->bp[0xF1] >> 21) & 7) == 0) {
        memset(x, 0, FOG_XF * 4);
        return;
    }
    x[0] = s->xf_regs[0x1C];
    x[1] = s->xf_regs[0x1F];
    x[2] = s->xf_regs[0x24];
    x[3] = s->xf_regs[0x25];
    x[4] = s->xf_regs[0x26];
}

// The GameCube takes the fog from the depth: a / (b - zs * c) - d, with the 24-bit zs = far + range * z / w and z = p * -w + q
// of a perspective projection. That is (r[0] * w + r[1]) / (r[2] * w + r[3]) with w, the eye depth: both sides are lines
// that the vertex program can give, and the pixel only divides. FOG_NO for an orthographic view, and for a texture's depth.
// FOG_UNIT: the vertex program divides too, and the RSX's fog unit makes the curve of it (dev_fog), so the pixel only mixes the
// colours. The registers mean k = 0, which makes the divisor the same everywhere, but they hold it rounded to 24 bits: with the
// game's far plane at 90000 it grows from 1 to 4. Between two vertices the quotient is then not quite a line; it bends so little
// that no triangle of the game shows it. The unit takes what is below 0 as 0, but for the squared curve, which it would mirror:
// that one only where no pixel can be below.
static u8 fog_ratio_of(const GpState* s, const u32 x[FOG_XF], float r[4])
{
    float param[4], color[4];
    u32 zop = (s->bp[0xF5] >> 2) & 3;
    double k, l;
    bool ortho;

    if ((x[4] & 1) || zop == ZT_ADD || zop == ZT_REPLACE) {
        return FOG_NO;
    }
    fog_values(s, param, color, &ortho);
    if (ortho) {
        return FOG_NO;
    }
    // a * w / (k * w + l) - d
    k = (double) param[1] - (double) param[2] * ((double) u2f(x[1]) - (double) u2f(x[0]) * (double) u2f(x[2]));
    l = -(double) param[2] * (double) u2f(x[0]) * (double) u2f(x[3]);
    if (!(l > 0.0)) {
        return FOG_NO;
    }
    // Over l: near 1, so that no size of the registers' floats is lost.
    r[0] = (float) (((double) param[0] - (double) param[3] * k) / l);
    r[1] = -param[3];
    r[2] = (float) (k / l);
    r[3] = 1.0f;
    switch ((s->bp[0xF1] >> 21) & 7) {
    case FOG_LINEAR:
    case FOG_EXP:
        return r[2] >= 0.0f ? FOG_UNIT : FOG_RATIO;
    case FOG_EXP2:
        return r[0] >= 0.0f && r[1] >= 0.0f && r[2] >= 0.0f ? FOG_UNIT : FOG_RATIO;
    default:
        return FOG_RATIO;
    }
}

// Every program key asks, and the fog seldom changes: the last answer. The registers go through memory from the integer to the
// float side, which stalls the PPU, and there are three divisions.
static u8 fog_ratio(const GpState* s, float r[4])
{
    static struct {
        u32 bp[5], xf[FOG_XF], zop;
        float r[4];
        bool holds;
        u8 is;
    } last;
    u32 x[FOG_XF], zop = (s->bp[0xF5] >> 2) & 3, differ;
    int i;

    fog_xf(s, x);
    differ = !last.holds | (last.zop ^ zop);
    for (i = 0; i < 5; i++) {
        differ |= (last.bp[i] ^ s->bp[0xEE + i]) | (last.xf[i] ^ x[i]);
    }
    if (differ) {
        memcpy(last.bp, &s->bp[0xEE], sizeof(last.bp));
        memcpy(last.xf, x, sizeof(x));
        last.zop = zop;
        last.is = fog_ratio_of(s, x, last.r);
        last.holds = true;
    }
    if (last.is != FOG_NO) {
        memcpy(r, last.r, sizeof(last.r));
    }
    return last.is;
}

static u32 tex_reg(const GpState* s, int unit, int k);

// The registers of indirect texturing, only those the stages read, for the program key: none while it is off.
static u32 ind_words(const GpState* s, u32 w[IND_WORDS])
{
    u32 gen = s->bp[0x00], nstages = ((gen >> 10) & 0xF) + 1, nind = (gen >> 16) & 7, coords = 0, maps = 0, any = 0;
    u32 i, n = 4;

    if (nind == 0) {
        return 0;
    }
    for (i = 0; i < nstages; i++) {
        u32 tref = s->bp[0x28 + i / 2] >> ((i & 1) ? 12 : 0), cmd = s->bp[0x10 + i];

        w[n++] = cmd;
        // A stage after this one may add its coordinates (bit 20).
        if (cmd != 0 || (i + 1 < nstages && ((s->bp[0x11 + i] >> 20) & 1))) {
            any = 1;
            coords |= 1u << ((tref >> 3) & 7);
            maps |= 1u << (tref & 7);
        }
    }
    if (!any) {
        return 0;
    }
    for (i = 0; i < nind && i < 4; i++) {
        maps |= 1u << ((s->bp[0x27] >> (6 * i)) & 7);
        coords |= 1u << ((s->bp[0x27] >> (6 * i + 3)) & 7);
    }
    w[0] = s->bp[0x27];
    w[1] = s->bp[0x25];
    w[2] = s->bp[0x26];
    w[3] = 0;
    for (i = 0; i < 8; i++) {
        bool c = (coords >> i) & 1;

        w[n++] = c ? (s->bp[0x30 + 2 * i] & 0xFFFF) | s->bp[0x31 + 2 * i] << 16 : 0;
        w[n++] = (maps >> i) & 1 ? tex_reg(s, (int) i, 2) & 0xFFFFF : 0;
        w[3] |= c ? ((s->xf_regs[0x40 + i] >> 1) & 1) << i : 0;
    }
    return n;
}

static void map_size(const GpState* s, int unit, float size[2])
{
    u32 image = tex_reg(s, unit, 2);

    size[0] = (float) ((image & 0x3FF) + 1);
    size[1] = (float) (((image >> 10) & 0x3FF) + 1);
}

static void coord_size(const GpState* s, int c, float size[2])
{
    size[0] = (float) ((s->bp[0x30 + 2 * c] & 0xFFFF) + 1);
    size[1] = (float) ((s->bp[0x31 + 2 * c] & 0xFFFF) + 1);
}

// Row r of indirect matrix n, in texels for an offset in bytes.
static void ind_row(const GpState* s, int n, int r, float out[4])
{
    const u32* m = &s->bp[0x06 + 3 * n];
    u32 exp = ((m[0] >> 22) & 3) | ((m[1] >> 22) & 3) << 2 | ((m[2] >> 22) & 3) << 4;
    float scale = ldexpf(1.0f, (int) exp - 17 - 10);
    int i;

    for (i = 0; i < 3; i++) {
        out[i] = (float) ((s32) (m[i] << (r ? 10 : 21)) >> 21) * scale;
    }
    out[3] = 0.0f;
}

// The indirect part of cfg. Returns the matrix rows it reads: bits 2 * n and 2 * n + 1 for matrix n.
static u32 build_indirect(const GpState* s, TevConfig* cfg)
{
    u32 nind = (s->bp[0x00] >> 16) & 7, rows = 0;
    float size[2], coord[2];
    int i, k;

    nind = nind > 4 ? 4 : nind;
    for (i = 0; i < (int) nind; i++) {
        TevIndirect* in = &cfg->ind[i];
        u32 ref = s->bp[0x27] >> (6 * i), scale = s->bp[0x25 + i / 2] >> ((i & 1) ? 8 : 0);

        in->tex = (u8) (ref & 7);
        in->texcoord = (u8) ((ref >> 3) & 7);
        in->proj = (s->xf_regs[0x40 + in->texcoord] >> 1) & 1;
        map_size(s, in->tex, size);
        coord_size(s, in->texcoord, coord);
        for (k = 0; k < 2; k++) {
            in->scale[k] = ldexpf(coord[k], -(int) ((scale >> (4 * k)) & 0xF)) / size[k];
        }
    }
    for (i = 0; i < cfg->nstages; i++) {
        TevStage* st = &cfg->st[i];
        u32 cmd = s->bp[0x10 + i], bt = cmd & 3;
        bool next = i + 1 < cfg->nstages && ((s->bp[0x11 + i] >> 20) & 1);

        if ((cmd == 0 && !next) || (bt >= nind && !next)) {
            continue;
        }
        st->ind = 1;
        st->proj = (s->xf_regs[0x40 + st->texcoord] >> 1) & 1;
        coord_size(s, st->texcoord, st->ind_size);
        st->ind_inv[0] = st->ind_inv[1] = 1.0f;
        if (st->tex >= 0) {
            map_size(s, st->tex, size);
            st->ind_inv[0] = 1.0f / size[0];
            st->ind_inv[1] = 1.0f / size[1];
        }
        if (bt >= nind) {
            continue;
        }
        st->ind = (u8) (1 + bt);
        st->ind_fmt = (u8) ((cmd >> 2) & 3);
        st->ind_bias = (u8) ((cmd >> 4) & 7);
        st->ind_mtx = (u8) ((cmd >> 9) & 3);
        st->ind_wrap[0] = (u8) ((cmd >> 13) & 7);
        st->ind_wrap[1] = (u8) ((cmd >> 16) & 7);
        st->ind_prev = i > 0 && ((cmd >> 20) & 1);
        if ((cmd >> 7) & 3) {
            unsupported(U_INDIRECT, "an indirect bump alpha");
        }
        if (st->ind_mtx != 0 && ((cmd >> 11) & 3) != 0) {
            unsupported(U_INDIRECT, "an indirect matrix from the texcoord");
            st->ind_mtx = 0;
        }
        if (st->ind_mtx != 0) {
            rows |= 3u << (2 * (st->ind_mtx - 1));
        }
    }
    return rows;
}

// The TEV config for the current BP registers, with the per-draw values on free texcoord interpolants. Returns the
// value rows with no free interpolant, which went into the config (the rows of mask).
static u16 build_tev(const GpState* s, int numtexgens, u32 tco, TevConfig* cfg, float vals[XF_TEV_CONSTS][4],
                     u32* mask)
{
    u8 tables[4][4];
    float kval[4][4], reg[4][4], fog_param[4], fog_color[4];
    u32 regs_read, konst_read, rows = 0, ind[IND_WORDS];
    int i, slot = numtexgens;
    bool ortho;
    u16 code = 0;

    memset(cfg, 0, sizeof(*cfg));
    *mask = 0;
    cfg->nstages = (u8) (((s->bp[0x00] >> 10) & 0xF) + 1);
    for (i = 0; i < 4; i++) {
        swap_table(s, i, tables[i]);
    }
    for (i = 0; i < cfg->nstages; i++) {
        TevStage* st = &cfg->st[i];
        u32 cc = s->bp[0xC0 + 2 * i], ac = s->bp[0xC1 + 2 * i];
        u32 tref = s->bp[0x28 + i / 2] >> ((i & 1) ? 12 : 0);
        u32 ksel = s->bp[0xF6 + i / 2], chan;

        st->col.d = cc & 0xF;
        st->col.c = (cc >> 4) & 0xF;
        st->col.b = (cc >> 8) & 0xF;
        st->col.a = (cc >> 12) & 0xF;
        st->col.bias = (cc >> 16) & 3;
        st->col.op = (cc >> 18) & 1;
        st->col.clamp = (cc >> 19) & 1;
        st->col.scale = (cc >> 20) & 3;
        st->col.dest = (cc >> 22) & 3;
        st->alp.d = (ac >> 4) & 7;
        st->alp.c = (ac >> 7) & 7;
        st->alp.b = (ac >> 10) & 7;
        st->alp.a = (ac >> 13) & 7;
        st->alp.bias = (ac >> 16) & 3;
        st->alp.op = (ac >> 18) & 1;
        st->alp.clamp = (ac >> 19) & 1;
        st->alp.scale = (ac >> 20) & 3;
        st->alp.dest = (ac >> 22) & 3;
        if (st->col.bias == 3 || st->alp.bias == 3) {
            // A compare: the scale bits are its width.
            if (st->col.bias == 3) {
                st->col.bias = 0;
                st->col.op += TO_GT;
            }
            if (st->alp.bias == 3) {
                st->alp.bias = 0;
                st->alp.op += TO_GT;
            }
        }
        st->tex = (tref >> 6) & 1 ? (s8) (tref & 7) : -1;
        st->texcoord = (u8) ((tref >> 3) & 7);
        st->proj = st->tex >= 0 && ((s->xf_regs[0x40 + st->texcoord] >> 1) & 1);
        chan = (tref >> 7) & 7;
        st->ras = chan == 0 ? RAS_COL0 : chan == 1 ? RAS_COL1 : RAS_ZERO;
        if (chan == 5 || chan == 6) {
            unsupported(U_BUMP_RAS, "the bump alpha colour channel");
        }
        memcpy(st->ras_swap, tables[ac & 3], 4);
        memcpy(st->tex_swap, tables[(ac >> 2) & 3], 4);
        st->kcsel = (u8) ((ksel >> ((i & 1) ? 14 : 4)) & 0x1F);
        st->kasel = (u8) ((ksel >> ((i & 1) ? 19 : 9)) & 0x1F);
    }
    for (i = 0; i < 4; i++) {
        tev_reg(s->tev_konst[i], true, kval[i]);
        tev_reg(s->tev_color[i], false, reg[i]);
        cfg->kin[i] = -1;
        cfg->rin[i] = -1;
    }
    memset(cfg->min, -1, sizeof(cfg->min));
    if (ind_words(s, ind) != 0) {
        rows = build_indirect(s, cfg);
    }
    cfg->fog_pin = -1;
    cfg->fog_cin = -1;
    regs_read = tev_regs_read(cfg);
    konst_read = tev_konst_read(cfg);
    for (i = 0; i < 4; i++) {
        if (!((konst_read >> i) & 1)) {
            continue;
        }
        if (slot < 8) {
            cfg->kin[i] = (s8) (FIN_TC0 + slot++);
            memcpy(vals[i], kval[i], 16);
            *mask |= (u16) (1u << i);
        } else {
            memcpy(cfg->kval[i], kval[i], 16);
            code |= (u16) (1u << i);
        }
    }
    for (i = 0; i < 4; i++) {
        if (!((regs_read >> i) & 1)) {
            continue;
        }
        if (slot < 8) {
            cfg->rin[i] = (s8) (FIN_TC0 + slot++);
            memcpy(vals[4 + i], reg[i], 16);
            *mask |= (u16) (1u << (4 + i));
        } else {
            memcpy(cfg->reg[i], reg[i], 16);
            code |= (u16) (1u << (4 + i));
        }
    }
    // The interpolants go in the order of the mask's bits, as the vertex program writes them: fog before the matrices.
    cfg->fog = (u8) ((s->bp[0xF1] >> 21) & 7);
    if (cfg->fog == 1 || cfg->fog == 3) {
        cfg->fog = FOG_NONE;
    }
    if (cfg->fog != FOG_NONE) {
        fog_values(s, fog_param, fog_color, &ortho);
        cfg->fog_ortho = ortho;
        cfg->fog_ratio = fog_ratio(s, vals[8]);
        if (cfg->fog_ratio == FOG_UNIT) {
            cfg->fog_pin = FIN_FOGC;
            *mask |= XF_TEV_FOG | XF_FOG_RATIO | XF_FOG_UNIT;
        } else if (slot < 8 && cfg->fog_ratio != FOG_NO) {
            cfg->fog_pin = (s8) (FIN_TC0 + slot++);
            *mask |= XF_TEV_FOG | XF_FOG_RATIO;
        } else if (slot < 8) {
            cfg->fog_pin = (s8) (FIN_TC0 + slot++);
            memcpy(vals[8], fog_param, 16);
            *mask |= XF_TEV_FOG;
        } else {
            cfg->fog_ratio = FOG_NO;
            memcpy(cfg->fog_param, fog_param, 16);
            code |= 1u << 8;
        }
        if (slot < 8) {
            cfg->fog_cin = (s8) (FIN_TC0 + slot++);
            memcpy(vals[9], fog_color, 16);
            *mask |= XF_TEV_FOG_COLOR;
        } else {
            memcpy(cfg->fog_color, fog_color, 16);
            code |= 1u << 9;
        }
    }
    for (i = 0; i < 6; i++) {
        if (!((rows >> i) & 1)) {
            continue;
        }
        if (slot < 8) {
            cfg->min[i / 2][i & 1] = (s8) (FIN_TC0 + slot++);
            ind_row(s, i / 2, i & 1, vals[10 + i]);
            *mask |= (u16) (1u << (10 + i));
        } else {
            ind_row(s, i / 2, i & 1, cfg->mval[i / 2][i & 1]);
            code |= (u16) (1u << (10 + i));
        }
    }
    if (((s->bp[0xF5] >> 2) & 3) == ZT_ADD || ((s->bp[0xF5] >> 2) & 3) == ZT_REPLACE) {
        cfg->ztex_op = (u8) ((s->bp[0xF5] >> 2) & 3);
        cfg->ztex_type = (u8) (s->bp[0xF5] & 3);
        cfg->ztex_bias = (float) (s->bp[0xF4] & 0xFFFFFF);
        cfg->early_depth = (u8) ((s->bp[0x43] >> 6) & 1);
    }
    if (tco != 0) {
        cfg->tco_kind = (u8) (tco >> 16);
        cfg->tco_mask = (u8) tco;
        cfg->tco = 1.0f / (float) ((tco >> 8) & 0xFF);
    }
    return code;
}

// The words of the registers build_tev makes a config from, less the TEV values: n words into key, returned. Equal
// keys give equal configs while the values are on interpolants (tev_key_code otherwise).
static u32 tev_key(const GpState* s, u32 numtexgens, u32 tco, u32 key[TEV_KEY_WORDS])
{
    u32 gen = s->bp[0x00], nstages = ((gen >> 10) & 0xF) + 1, n = 6, swaps = 0, proj = 0, ind = 0, i;
    u32 zop = (s->bp[0xF5] >> 2) & 3;

    for (i = 0; i < 8; i++) {
        swaps |= (s->bp[0xF6 + i] & 0xF) << (4 * i);
    }
    for (i = 0; i < nstages; i++) {
        u32 tref = s->bp[0x28 + i / 2] >> ((i & 1) ? 12 : 0);

        key[n++] = s->bp[0xC0 + 2 * i];
        key[n++] = s->bp[0xC1 + 2 * i];
        ind |= s->bp[0x10 + i];
        if ((tref >> 6) & 1) {
            proj |= ((s->xf_regs[0x40 + ((tref >> 3) & 7)] >> 1) & 1) << i;
        }
    }
    // The order and konst selections of each stage pair: one half only for an odd last stage.
    for (i = 0; i < (nstages + 1) / 2; i++) {
        bool both = 2 * i + 1 < nstages;

        key[n++] = s->bp[0x28 + i] & (both ? 0x3FF3FFu : 0x3FFu);
        key[n++] = s->bp[0xF6 + i] & (both ? 0xFFFFF0u : 0x3FF0u);
    }
    key[0] = (gen >> 10 & 0xF) | (gen >> 16 & 7) << 4 | numtexgens << 7 | (s->bp[0xF1] >> 20 & 0xF) << 11 |
             (u32) (ind != 0) << 15 | proj << 16;
    key[1] = swaps;
    // The z texture, as build_tev reads it: nothing while it is off.
    key[2] = zop == ZT_ADD || zop == ZT_REPLACE ? s->bp[0xF5] & 0xF : 0;
    key[3] = key[2] != 0 ? s->bp[0xF4] & 0xFFFFFF : 0;
    key[4] = tco;
    key[5] = key[2] != 0 ? s->bp[0x43] & 0x40 : 0;
    if (((s->bp[0xF1] >> 21) & 7) != 0) {
        float r[4];

        key[5] |= fog_ratio(s, r);
    }
    return n + ind_words(s, key + n);
}

// After the n words of tev_key, the register words of the value rows in code (build_tev's result): the new count.
static u32 tev_key_code(const GpState* s, u16 code, u32 key[TEV_KEY_WORDS], u32 n)
{
    u32 i;

    for (i = 0; i < 8; i++) {
        if ((code >> i) & 1) {
            const u32* half = i < 4 ? s->tev_konst[i] : s->tev_color[i - 4];

            key[n++] = half[0];
            key[n++] = half[1];
        }
    }
    if (code & 0x300) {
        for (i = 0; i < 5; i++) {
            key[n++] = s->bp[0xEE + i];
        }
    }
    if (code & 0xFC00) {
        for (i = 0; i < 9; i++) {
            key[n++] = s->bp[0x06 + i];
        }
    }
    return n;
}

static u32 tev_key_hash(const u32* key, u32 n)
{
    u32 h = 0, i;

    for (i = 0; i < n; i++) {
        h = ((h << 7) | (h >> 25)) ^ key[i];
    }
    return h * 2654435761u;
}

// The entry of key, or a free one to fill; a full table starts again.
static TevKeyEntry* tev_lookup(const u32* key, u32 n, u32 h)
{
    u32 i, k;

    for (i = 0; i < TEV_KEYS / 2; i++) {
        TevKeyEntry* e = &tev_keys[((h >> (32 - TEV_KEY_BITS)) + i) & (TEV_KEYS - 1)];

        if (!e->used) {
            return e;
        }
        if (e->hash != h || e->n != n) {
            continue;
        }
        for (k = 0; k < n && e->key[k] == key[k]; k++) {
        }
        if (k == n) {
            return e;
        }
    }
    OSReport("GX RSX: TEV key table full, cleared\n");
    memset(tev_keys, 0, sizeof(tev_keys));
    return &tev_keys[h >> (32 - TEV_KEY_BITS)];
}

// The TEV value rows of mask from their registers, converted again only when a register word changed; the other
// rows are 0. A changed row sends the constants again.
static void tev_values(const GpState* s, u32 mask)
{
    u32 i;

    if (mask != memo.tev_mask) {
        memset(memo.tev, 0, sizeof(memo.tev));
        memo.tev_mask = mask;
        memo.tev_new = (u16) mask;
        memo.tev_raw_ok = 0;
        memo.consts_ok = false;
    }
    for (i = 0; i < 8; i++) {
        const u32* half = i < 4 ? s->tev_konst[i] : s->tev_color[i - 4];
        u32* raw = memo.tev_raw[i];

        if (!((mask >> i) & 1) || (((memo.tev_raw_ok >> i) & 1) && raw[0] == half[0] && raw[1] == half[1])) {
            continue;
        }
        raw[0] = half[0];
        raw[1] = half[1];
        tev_reg(half, i < 4, memo.tev[i]);
        memo.tev_raw_ok |= (u16) (1u << i);
        memo.tev_new |= (u16) (1u << i);
        memo.consts_ok = false;
    }
    if (mask & 0x300) {
        u32 *raw = memo.fog_raw, x[FOG_XF];

        fog_xf(s, x);
        if (!(memo.tev_raw_ok & 0x100) || memcmp(raw, &s->bp[0xEE], sizeof(memo.fog_raw)) != 0 ||
            ((mask & XF_FOG_RATIO) && memcmp(x, memo.fog_xf, sizeof(x)) != 0)) {
            float param[4], color[4];
            bool ortho;

            memcpy(raw, &s->bp[0xEE], sizeof(memo.fog_raw));
            fog_values(s, param, color, &ortho);
            if (mask & XF_FOG_RATIO) {
                fog_ratio(s, memo.tev[8]);
            } else if (mask & 0x100) {
                memcpy(memo.tev[8], param, 16);
            }
            if (mask & 0x200) {
                memcpy(memo.tev[9], color, 16);
            }
            memo.tev_raw_ok |= 0x100;
            memo.tev_new |= mask & 0x300;
            memo.consts_ok = false;
        }
    }
    if ((mask & 0xFC00) &&
        (!(memo.tev_raw_ok & 0x200) || memcmp(memo.mtx_raw, &s->bp[0x06], sizeof(memo.mtx_raw)) != 0)) {
        memcpy(memo.mtx_raw, &s->bp[0x06], sizeof(memo.mtx_raw));
        for (i = 0; i < 6; i++) {
            if ((mask >> (10 + i)) & 1) {
                ind_row(s, (int) i / 2, i & 1, memo.tev[10 + i]);
            }
        }
        memo.tev_raw_ok |= 0x200;
        memo.tev_new |= mask & 0xFC00;
        memo.consts_ok = false;
    }
}

#ifdef GX_TEV_CHECK
// Host check: each draw setup builds the config as before and compares the program, mask and values.
static void tev_check(const GpState* s, u32 numtexgens, u32 tco)
{
    static TevConfig cfg;
    static float vals[XF_TEV_CONSTS][4];
    static u32 checks, errors;
    u32 mask;

    memset(vals, 0, sizeof(vals));
    build_tev(s, (int) numtexgens, tco, &cfg, vals, &mask);
    checks++;
    // The vertex program writes the rows in the order of the mask's bits: so must the fragment program read them.
    {
        int i, slot = FIN_TC0 + (int) numtexgens;

        for (i = 0; i < 16; i++) {
            if ((mask >> i) & 1) {
                int pin = i < 4 ? cfg.kin[i] : i < 8 ? cfg.rin[i - 4] : i == 8 ? cfg.fog_pin : i == 9 ? cfg.fog_cin :
                          cfg.min[(i - 10) / 2][(i - 10) & 1];

                if (i == 8 && (mask & XF_FOG_UNIT)) {
                    continue;
                }
                if (pin != slot++ && errors++ < 20) {
                    ps3_log("tev check: setup %u has row %d in input %d (mask %#x)\n", checks, i, pin, mask);
                }
            }
        }
    }
    if (fp_get(&cfg) != memo.f || mask != memo.tev_mask || memcmp(vals, memo.tev, sizeof(vals)) != 0) {
        if (errors++ < 20) {
            ps3_log("tev check: setup %u differs: mask %#x against %#x, program %s\n", checks, mask, memo.tev_mask,
                    fp_get(&cfg) == memo.f ? "same" : "differs");
        }
    }
    if (checks % 100000 == 0) {
        ps3_log("tev check: %u setups, %u differ, %u fragment programs\n", checks, errors, stats.fragment_programs);
    }
}
#endif

// The fragment program and TEV values of the current registers. The program is found by a word compare of tev_key,
// with the words of the values in code if the config has some; build_tev and the config hash run for a new key only.
static void tev_setup(const GpState* s, u32 numtexgens, u32 tco)
{
    static TevConfig cfg;
    static float vals[XF_TEV_CONSTS][4];
    u32 key[TEV_KEY_WORDS], n = tev_key(s, numtexgens, tco, key), h = tev_key_hash(key, n);
    TevKeyEntry* e = tev_lookup(key, n, h);
    const FpEntry* f;
    bool with_code = false;
    u32 mask;

    ps3_prof.tev_setups++;
    if ((s->bp[0x00] >> 16) & 7) {
        ps3_prof.indirect_tevs++;
    }
    if (e->used && e->code != 0) {
        n = tev_key_code(s, e->code, key, n);
        h = tev_key_hash(key, n);
        e = tev_lookup(key, n, h);
        with_code = true;
    }
    if (e->used) {
        f = e->f;
        mask = e->mask;
    } else {
        u16 code;

        ps3_prof.tev_builds++;
        code = build_tev(s, (int) numtexgens, tco, &cfg, vals, &mask);
        f = fp_get(&cfg);
        if (f == NULL) {
            memo.tev_ok = false;
            memo.f = NULL;
            return;
        }
        // fp_get may have cleared the key table: e is then a free entry like any other.
        if (code != 0 && !with_code) {
            e->used = true;
            e->code = code;
            e->n = (u8) n;
            e->hash = h;
            memcpy(e->key, key, n * 4);
            n = tev_key_code(s, code, key, n);
            h = tev_key_hash(key, n);
            e = tev_lookup(key, n, h);
        }
        e->used = true;
        e->code = 0;
        e->n = (u8) n;
        e->mask = mask;
        e->hash = h;
        e->f = f;
        memcpy(e->key, key, n * 4);
    }
    // The textures follow the program's config (bind_textures).
    if (f != memo.f) {
        memo.f = f;
        memo.tex_ok = false;
    }
    tev_values(s, mask);
    fog_xf(s, memo.fog_xf);
    memo.nind = ind_words(s, memo.ind);
    memcpy(memo.ind_mtx, &s->bp[0x06], sizeof(memo.ind_mtx));
    memo.tev_gen = s->tev_gen;
    memo.tev_tco = tco;
    memo.tev_ok = true;
}

// The registers of indirect texturing outside tev_gen's as at the last tev_setup: sizes, scales and matrices.
static bool ind_same(const GpState* s)
{
    u32 w[IND_WORDS];

    if (((s->bp[0x00] >> 16) & 7) == 0) {
        return true;
    }
    return ind_words(s, w) == memo.nind &&
           (memo.nind == 0 || (memcmp(w, memo.ind, memo.nind * 4) == 0 &&
                               memcmp(memo.ind_mtx, &s->bp[0x06], sizeof(memo.ind_mtx)) == 0));
}

// The fog's part of the XF registers as at the last tev_setup.
static bool fog_same(const GpState* s)
{
    u32 x[FOG_XF];

    if (((s->bp[0xF1] >> 21) & 7) == 0) {
        return true;
    }
    fog_xf(s, x);
    return memcmp(x, memo.fog_xf, sizeof(x)) == 0;
}

// The program that gives the constant destination alpha for f, in one pass or for the first of two. NULL when it
// cannot be built, or when the program cache started again: f is then gone too (memo.f).
static const FpEntry* dst_program(const FpEntry* f, u32 word, bool first)
{
    static TevConfig cfg;
    u32 func = (word >> 8) & 7, value = word & 0xFF, slot, i;
    const FpEntry* with;

    word |= (u32) first << 31;
    slot = ((u32) (f - fp_cache) * 31 + word * 2654435761u % 251) % DST_PROGRAMS;
    if (dst_programs[slot].f == f && dst_programs[slot].word == word) {
        return dst_programs[slot].with;
    }
    if (first && func == 7 && f->cfg.ztex_op == 0) {
        // Only the alpha counts and no pixel fails the test: the constant alone.
        memset(&cfg, 0, sizeof(cfg));
        cfg.nstages = 1;
        for (i = 0; i < 4; i++) {
            cfg.kin[i] = cfg.rin[i] = -1;
        }
        memset(cfg.min, -1, sizeof(cfg.min));
        cfg.fog_pin = cfg.fog_cin = -1;
        cfg.st[0].tex = -1;
        cfg.st[0].ras = RAS_ZERO;
        cfg.st[0].col.a = cfg.st[0].col.b = cfg.st[0].col.c = cfg.st[0].col.d = CC_ZERO;
        cfg.st[0].alp.a = cfg.st[0].alp.b = cfg.st[0].alp.c = cfg.st[0].alp.d = CA_ZERO;
    } else {
        cfg = f->cfg;
    }
    cfg.dst_on = !(word & DST_OWN);
    cfg.drop_zero = word & DST_FAINT ? FAINT : (word & DST_SOME) != 0;
    if (word & DST_TWICE) {
        // TS_1 to TS_2, TS_2 to TS_4.
        cfg.st[cfg.nstages - 1].col.scale++;
    }
    cfg.dst_func = (u8) func;
    cfg.dst_ref = (u8) (word >> 16);
    cfg.dst_mul = (word & DST_MUL) != 0;
    // As dst_test tells them apart.
    cfg.dst_pass = (float) value / 255.0f;
    cfg.dst_fail = value != 0 ? 0.0f : 1.0f;
    with = fp_get(&cfg);
    if (with != NULL && memo.f != NULL) {
        dst_programs[slot].f = f;
        dst_programs[slot].word = word;
        dst_programs[slot].with = with;
        return with;
    }
    return NULL;
}

// The alpha test of a program from dst_program.
static void dst_test(u32 word)
{
    bool on = ((word >> 8) & 7) != 7;

    if ((word & 0xFF) != 0) {
        ras_alpha_test(on, on ? DEV_FUNC_NEVER + 4 : 0, 0);
    } else {
        ras_alpha_test(on, on ? DEV_FUNC_NEVER + 1 : 0, on ? 255 : 0);
    }
}

// Raster state

static u16 blend_factor(u32 f, bool is_dst, bool efb_alpha)
{
    switch (f) {
    case 0:
        return DEV_ZERO;
    case 1:
        return DEV_ONE;
    case 2:
        return is_dst ? DEV_SRC_COLOR : DEV_DST_COLOR;
    case 3:
        return is_dst ? DEV_ONE_MINUS_SRC_COLOR : DEV_ONE_MINUS_DST_COLOR;
    case 4:
        return DEV_SRC_ALPHA;
    case 5:
        return DEV_ONE_MINUS_SRC_ALPHA;
    case 6:
        return efb_alpha ? DEV_DST_ALPHA : DEV_ONE;
    default:
        return efb_alpha ? DEV_ONE_MINUS_DST_ALPHA : DEV_ZERO;
    }
}

// Marks GX compare c of 8-bit alpha against ref as a constant (*k) of value *v when every alpha gives one result.
static void alpha_const(u32 c, u32 ref, bool* k, bool* v)
{
    if ((c == 6 && ref == 0) || (c == 3 && ref == 255)) {
        *k = *v = true;
    } else if ((c == 1 && ref == 0) || (c == 4 && ref == 255)) {
        *k = true;
        *v = false;
    }
}

static void set_alpha_test(bool on, u32 func, u8 ref)
{
    memo.alpha.on = on;
    memo.alpha.func = func;
    memo.alpha.ref = ref;
    memo.dst_drop = false;
    ras_alpha_test(on, func, ref);
}

// The single-compare forms of the GX alpha test. False when no pixel can pass.
static bool apply_alpha_test(const GpState* s)
{
    u32 at = s->bp[0xF3], ref0 = at & 0xFF, ref1 = (at >> 8) & 0xFF;
    u32 c0 = (at >> 16) & 7, c1 = (at >> 19) & 7, logic = (at >> 22) & 3;
    bool k0 = c0 == 0 || c0 == 7, k1 = c1 == 0 || c1 == 7;
    bool v0 = c0 == 7, v1 = c1 == 7;
    bool old = (draw_ab & 524288) != 0;

    // Not in the old A/B mode: always-true or always-false compares, and two equal halves, reduce too. Melee's
    // translucent materials use alpha > 0 AND alpha > 0 with depth writes: with no test, clear pixels wrote depth.
    if (!old) {
        alpha_const(c0, ref0, &k0, &v0);
        alpha_const(c1, ref1, &k1, &v1);
        if (!k0 && c0 == c1 && ref0 == ref1) {
            if (logic >= 2) {
                set_alpha_test(false, 0, 0);
                return logic == 3;
            }
            // x AND true, x OR false: x.
            k1 = true;
            v1 = logic == 0;
        }
    }
    if (k0 && k1) {
        bool pass = logic == 0 ? v0 && v1 : logic == 1 ? v0 || v1 : logic == 2 ? v0 != v1 : v0 == v1;

        set_alpha_test(false, 0, 0);
        return pass;
    }
    if (logic == 0 && (k0 || k1)) {
        if ((k0 && !v0) || (k1 && !v1)) {
            return false;
        }
        set_alpha_test(true, DEV_FUNC_NEVER + (k0 ? c1 : c0), (u8) (k0 ? ref1 : ref0));
        return true;
    }
    if (logic == 1 && (k0 || k1)) {
        if ((k0 && v0) || (k1 && v1)) {
            set_alpha_test(false, 0, 0);
            return true;
        }
        set_alpha_test(true, DEV_FUNC_NEVER + (k0 ? c1 : c0), (u8) (k0 ? ref1 : ref0));
        return true;
    }
    if (!old && (k0 || k1)) {
        // x XOR false and x XNOR true are x; the other two invert x (7 - c in GX's order).
        bool keep = (logic == 2) != (k0 ? v0 : v1);
        u32 c = k0 ? c1 : c0;

        set_alpha_test(true, DEV_FUNC_NEVER + (keep ? c : 7 - c), (u8) (k0 ? ref1 : ref0));
        return true;
    }
    unsupported(U_ALPHA_TWO, "a two-compare alpha test");
    set_alpha_test(false, 0, 0);
    return true;
}

static bool efb_has_alpha(const GpState* s)
{
    return (s->bp[0x43] & 7) == 1;
}

static void scissor_offset(const GpState* s, int* ox, int* oy)
{
    *ox = (int) (s->bp[0x59] & 0x3FF) * 2;
    *oy = (int) ((s->bp[0x59] >> 10) & 0x3FF) * 2;
}

static void set_blend(bool on, u16 src, u16 dst, u16 eq)
{
    memo.blend_src = src;
    memo.blend_dst = dst;
    memo.blend_eq = eq;
    memo.blend_on = on;
    memo.blend_over = on && (src == DEV_SRC_ALPHA || src == DEV_ONE) && dst == DEV_ONE_MINUS_SRC_ALPHA &&
                      eq == DEV_EQ_ADD;
    memo.blend_off = false;
    ras_blend(on, src, dst, eq);
}

// The game draws solid things, the track and the walls too, with the blend of clear ones and an alpha of 1. The GameCube
// has its picture in the chip, so that costs it nothing. The RSX reads the pixel from memory first: there the blend goes
// off where it changes nothing. Returns whether it is off.
static bool program_alpha_one(const GpState* s, const FpEntry* f);

static bool solid_blend(const GpState* s, const FpEntry* f)
{
    bool off = memo.blend_over && memo.dst_mode == DST_OFF && (ways & GX_RSX_SOLID) && program_alpha_one(s, f);

    if (off != memo.blend_off) {
        memo.blend_off = off;
        ras_blend(!off, memo.blend_src, memo.blend_dst, memo.blend_eq);
    }
    return off;
}

// The same for DST_TWO_PASSES and a constant below 255: whether the program is to give the constant as its alpha. An alpha
// test would see that one, not the program's own.
static bool put_alpha(void)
{
    return memo.blend_over && (memo.dst_word & 0xFF) != 255 && !memo.alpha.on && (ways & GX_RSX_SOLID);
}

static void set_depth(bool test, u32 func, bool write)
{
    memo.depth_test = test;
    memo.depth_func = func;
    memo.depth_write = write;
    ras_depth(test, func, write);
}

// The blend of DST_BLENDED: the program has the source factor in its colour, and its alpha goes in as it is.
static void dst_blended(void)
{
    ras_blend_alpha(DEV_ONE, memo.blend_dst, memo.blend_eq, 255, false);
    dst_test(memo.dst_word);
}

// After the rest of the raster state: how the constant destination alpha is drawn, and what it changes of the state.
static void apply_dst_alpha(const GpState* s)
{
    u32 cm0 = s->bp[0x41], dst = s->bp[0x42];
    // Blending that keeps the program's colour as it is needs no alpha of its own.
    bool blended = (cm0 & (1u << 11)) || ((cm0 & 1) && !(((cm0 >> 8) & 7) == 1 && ((cm0 >> 5) & 7) == 0));

    memo.dst_mode = DST_OFF;
    if (!((dst >> 8) & 1) || !((cm0 >> 4) & 1) || !efb_has_alpha(s)) {
        return;
    }
    memo.dst_word = (dst & 0xFF) | (memo.alpha.on ? memo.alpha.func - DEV_FUNC_NEVER : 7) << 8 |
                    (u32) (memo.alpha.on ? memo.alpha.ref : 0) << 16;
    if (blended && memo.color_write && (memo.blend_src == DEV_SRC_ALPHA || memo.blend_src == DEV_ONE) &&
        (memo.blend_dst == DEV_ONE || memo.blend_dst == DEV_ZERO)) {
        memo.dst_mode = DST_BLENDED;
        if (memo.blend_src == DEV_SRC_ALPHA) {
            memo.dst_word |= DST_MUL;
        }
        dst_blended();
        return;
    }
    if (blended && memo.color_write) {
        memo.dst_mode = DST_TWO_PASSES;
        memo.dst_one_set = ONE_NONE;
        ras_color_mask(true, false);
        // The first pass has changed the alpha by then.
        if (!(cm0 & (1u << 11)) && (((cm0 >> 8) & 7) >= 6 || ((cm0 >> 5) & 7) >= 6)) {
            unsupported(U_DST_ALPHA, "a blend by the alpha a constant replaces");
        }
        return;
    }
    memo.dst_mode = DST_ONE_PASS;
    if (blended) {
        set_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
    }
    dst_test(memo.dst_word);
}

// Skips the viewport and the sizes of lines and points where memo.state_src has their registers.
static bool apply_state(const GpState* s)
{
    const u32 *x = s->xf_regs, *m = memo.state_src;
    u32 zmode = s->bp[0x40], cm0 = s->bp[0x41], cull = (s->bp[0x00] >> 14) & 3;
    float scale[4], offset[4];
    int ox, oy, x0, y0, x1, y1, i;
    bool efb_alpha = efb_has_alpha(s), cover;

    if (!veil.on) {
        // Not tested against the depths, nor written to them.
        const bool even = !(zmode & 1) || (zmode & 0x1E) == 7 << 1;

        bare.deep |= !even;
        if (!even) {
            bare_leave();
        } else if (bare.may) {
            bare_enter();
        }
        bare.may = false;
    }
    if (!efb_bound) {
        dev_target(veil.on ? &veil.to : &efb_target);
        efb_bound = true;
    }
    scissor_offset(s, &ox, &oy);
    if (!memo.state_ok || memo.state_olddepth != memo.vp_olddepth || m[7] != s->bp[0x59] ||
        memcmp(&m[9], &x[0x1A], 6 * 4) != 0) {
        // The XF viewport less the scissor offset. The program gives -z (z + w in the old A/B mode, xfgen.h), so
        // depth is GX's far + range * z / w either way.
        scale[0] = u2f(x[0x1A]) * efb->x;
        scale[1] = u2f(x[0x1B]) * efb->y;
        scale[2] = (memo.vp_olddepth ? 1.0f : -1.0f) * u2f(x[0x1C]) / 16777215.0f;
        scale[3] = 0.0f;
        // GX samples pixels at 7/12 of a pixel, the RSX at 1/2: as Dolphin, the image moves 1/12 pixel up and left.
        offset[0] = (u2f(x[0x1D]) - (float) ox) * efb->x - 1.0f / 12.0f;
        offset[1] = (u2f(x[0x1E]) - (float) oy) * efb->y - 1.0f / 12.0f;
        offset[2] = (u2f(x[0x1F]) - (memo.vp_olddepth ? u2f(x[0x1C]) : 0.0f)) / 16777215.0f;
        offset[3] = 0.0f;
        if (veil.on) {
            for (i = 0; i < 2; i++) {
                scale[i] /= (float) veil.step;
                offset[i] /= (float) veil.step;
            }
        }
        ras_viewport(scale, offset);
    }
    if (!memo.state_ok || m[2] != s->bp[0x22]) {
        dev_line_width((float) (s->bp[0x22] & 0xFF) / 6.0f * efb->line);
        dev_point_size((float) ((s->bp[0x22] >> 8) & 0xFF) / 6.0f * efb->line);
    }
    x0 = (int) ((s->bp[0x20] >> 12) & 0x7FF) - ox;
    y0 = (int) (s->bp[0x20] & 0x7FF) - oy;
    x1 = (int) ((s->bp[0x21] >> 12) & 0x7FF) - ox + 1;
    y1 = (int) (s->bp[0x21] & 0x7FF) - oy + 1;
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > EFB_WIDTH ? EFB_WIDTH : x1;
    y1 = y1 > EFB_HEIGHT ? EFB_HEIGHT : y1;
    if (x1 <= x0 || y1 <= y0 || glow.drop) {
        return false;
    }
    {
        // Four divisions; nearly all draws have the scissor of the one before.
        static struct {
            const EfbSize* efb;
            int from[4], to[4];
        } last;

        if (((last.from[0] ^ x0) | (last.from[1] ^ y0) | (last.from[2] ^ x1) | (last.from[3] ^ y1)) || last.efb != efb) {
            last.efb = efb;
            last.from[0] = x0;
            last.from[1] = y0;
            last.from[2] = x1;
            last.from[3] = y1;
            last.to[0] = (int) efb_column((u32) x0);
            last.to[1] = (int) efb_line((u32) y0);
            last.to[2] = (int) efb_column((u32) x1);
            last.to[3] = (int) efb_line((u32) y1);
        }
        x0 = last.to[0];
        y0 = last.to[1];
        x1 = last.to[2];
        y1 = last.to[3];
    }
    if (veil.on) {
        const int n = (int) veil.step;

        veil.box[0] = x0 < veil.box[0] ? x0 : veil.box[0];
        veil.box[1] = y0 < veil.box[1] ? y0 : veil.box[1];
        veil.box[2] = x1 > veil.box[2] ? x1 : veil.box[2];
        veil.box[3] = y1 > veil.box[3] ? y1 : veil.box[3];
        // One pixel more on each side: the EFB's pixels at the edge are a mix with it.
        x0 = x0 / n - (x0 >= n);
        y0 = y0 / n - (y0 >= n);
        x1 = (x1 + n - 1) / n + 1;
        y1 = (y1 + n - 1) / n + 1;
        x1 = x1 > veil.to.width ? veil.to.width : x1;
        y1 = y1 > veil.to.height ? veil.to.height : y1;
    } else {
        state_box[0] = x0;
        state_box[1] = y0;
        state_box[2] = x1;
        state_box[3] = y1;
        efb_touch(x0, y0, x1, y1);
        wipes_due(x0, y0, x1, y1);
    }
    ras_scissor((u32) x0, (u32) y0, (u32) (x1 - x0), (u32) (y1 - y0));
    if ((zmode & 1) && !veil.on && !bare.on) {
        set_depth(true, DEV_FUNC_NEVER + ((zmode >> 1) & 7), (zmode >> 4) & 1);
    } else {
        // As Dolphin: no depth writes without the depth test.
        set_depth(false, DEV_FUNC_NEVER + 7, false);
    }
    if (cm0 & (1u << 11)) {
        set_blend(true, DEV_ONE, DEV_ONE, DEV_EQ_REVERSE_SUBTRACT);
    } else if (cm0 & 1) {
        set_blend(true, blend_factor((cm0 >> 8) & 7, false, efb_alpha), blend_factor((cm0 >> 5) & 7, true, efb_alpha),
                  DEV_EQ_ADD);
    } else {
        set_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
    }
    if ((cm0 & 2) && !(cm0 & 1) && ((cm0 >> 12) & 0xF) != 3) {
        unsupported(U_LOGIC_OP, "a logic op");
    }
    memo.color_write = (cm0 >> 3) & 1;
    ras_color_mask((cm0 >> 3) & 1, ((cm0 >> 4) & 1) && efb_alpha);
    // Hardware cull values: 1 culls back faces, 2 front faces. GX front faces are clockwise on the screen.
    ras_cull(cull == 2 || cull == 3, cull == 1 || cull == 3);
    if (!apply_alpha_test(s)) {
        return false;
    }
    apply_dst_alpha(s);
    // A pixel with an alpha of 0 changes nothing, but the RSX would still read and write it: the test drops it. Not where the
    // depth is written: that counts, and the RSX's early depth test goes with it.
    if (!memo.alpha.on && memo.dst_mode == DST_OFF && memo.blend_on && !memo.depth_write && memo.blend_src == DEV_SRC_ALPHA &&
        memo.blend_eq == DEV_EQ_ADD && (memo.blend_dst == DEV_ONE || memo.blend_dst == DEV_ONE_MINUS_SRC_ALPHA) &&
        (ways & GX_RSX_SOLID)) {
        set_alpha_test(true, DEV_FUNC_NEVER + 4, 0);
    }
    // The one hard edge in a texture that the game has: a machine's shadow (shadowmap.c), whose blend has no use for its alpha.
    cover = multi.on && !bare.on && !veil.on && memo.alpha.on && memo.alpha.func == DEV_FUNC_NEVER + 4 && memo.alpha.ref == 0x7F &&
            memo.dst_mode == DST_OFF && memo.blend_on && memo.blend_src != DEV_SRC_ALPHA && memo.blend_dst != DEV_ONE_MINUS_SRC_ALPHA;
    if (cover) {
        set_alpha_test(true, DEV_FUNC_NEVER + 4, 0);
    }
    ras_alpha_cover(cover);
    return true;
}

// What apply_state reads besides the viewport depth mode: these BP registers, the XF viewport (0x1A-0x1F), the cull
// bits of genmode and the alpha test A/B bit. memo.state_src holds them in this order.
static const u8 state_bps[9] = { 0x20, 0x21, 0x22, 0x40, 0x41, 0x42, 0x43, 0x59, 0xF3 };

static bool state_same(const GpState* s)
{
    const u32* m = memo.state_src;
    int i;

    for (i = 0; i < 9; i++) {
        if (m[i] != s->bp[state_bps[i]]) {
            return false;
        }
    }
    for (i = 0; i < 6; i++) {
        if (m[9 + i] != s->xf_regs[0x1A + i]) {
            return false;
        }
    }
    return m[15] == (s->bp[0x00] & 0xC000) && m[16] == (draw_ab & 524288);
}

static void state_save(const GpState* s)
{
    u32* m = memo.state_src;
    int i;

    for (i = 0; i < 9; i++) {
        m[i] = s->bp[state_bps[i]];
    }
    for (i = 0; i < 6; i++) {
        m[9 + i] = s->xf_regs[0x1A + i];
    }
    m[15] = s->bp[0x00] & 0xC000;
    m[16] = draw_ab & 524288;
}

#ifdef GX_STATE_CHECK
// Check build (host): a draw that keeps the raster state runs apply_state again, which must change nothing.
static void state_check(const GpState* s)
{
    static u8 before[256], after[256];
    static u32 checks, errors;
    u32 n;
    bool pass;

    if (memo.dst_one_set && memo.dst_mode == DST_TWO_PASSES) {
        // The last draw's one pass (issue) follows its program, not the registers.
        dev_blend(true, memo.blend_src, memo.blend_dst, memo.blend_eq);
        dev_color_mask(true, false);
        dev_alpha_test(memo.alpha.on, memo.alpha.func, memo.alpha.ref);
    }
    if (memo.blend_off) {
        // So does solid_blend's.
        dev_blend(true, memo.blend_src, memo.blend_dst, memo.blend_eq);
    }
    n = dev_debug_raster(before, sizeof(before));
    memo.state_ok = false;
    pass = apply_state(s);
    memo.state_ok = true;

    checks++;
    if (dev_debug_raster(after, sizeof(after)) != n || memcmp(before, after, n) != 0 || pass != memo.state_pass) {
        if (errors++ < 20) {
            ps3_log("state check: kept state %u differs (pass %d against %d)\n", checks, pass, memo.state_pass);
        }
    }
    if (checks % 100000 == 0) {
        ps3_log("state check: %u kept states, %u differ\n", checks, errors);
    }
}
#endif

// Constants

// Words, not floats: a float load of a value just stored as an integer waits for the store (load-hit-store).
// Returns 1 when the row changed; the caller gathers the bits, as vc_changed's would wait for the store too.
static inline u64 set_row(int r, u32 x, u32 y, u32 z, u32 w)
{
    u32* d = (u32*) vc[r];

    if (d[0] != x || d[1] != y || d[2] != z || d[3] != w) {
        d[0] = x;
        d[1] = y;
        d[2] = z;
        d[3] = w;
        return 1;
    }
    return 0;
}

// The DQ and TEV rows' bits in update_constants: rows 192 to 255, one u64.
#define C_HI 192
_Static_assert(C_DQ >= C_HI && C_COUNT <= C_HI + 64 && C_HI % 32 == 0, "the DQ and TEV rows fit one u64");

// Each run of changed rows in one upload, in row order; hi adds bits for rows C_HI and up. Runs go on across words.
static void upload_changed(u64 hi)
{
    int run = -1;
    u32 w;
    bool barrier = (ps3_diag.gx_ab & 64) != 0;

    for (w = 0; w < (C_COUNT + 31) / 32; w++) {
        u32 x = vc_changed[w], pos = 0, m;

        if (w >= C_HI / 32) {
            x |= (u32) (hi >> (32 * (w - C_HI / 32)));
        }
        while (pos < 32) {
            if (run < 0) {
                m = x >> pos;
                if (m == 0) {
                    break;
                }
                pos += (u32) __builtin_ctz(m);
                run = (int) (w * 32 + pos);
            }
            m = ~x >> pos;
            if (m == 0) {
                break;
            }
            pos += (u32) __builtin_ctz(m);
            if (barrier) {
                dev_barrier();
                barrier = false;
            }
            dev_vp_constants((u32) run, w * 32 + pos - (u32) run, vc[run]);
            run = -1;
        }
    }
    if (run >= 0) {
        if (barrier) {
            dev_barrier();
        }
        dev_vp_constants((u32) run, (u32) (C_COUNT - run), vc[run]);
    }
    memset(vc_changed, 0, sizeof(vc_changed));
}

static void update_constants(GpState* s, const VtxLayout* l, float tev[XF_TEV_CONSTS][4], u32 tev_mask)
{
    const u32* q = (const u32*) l->dq;
    u32 rows, i;
    u64 hi;
    bool xf_dirty;

    if (ps3_diag.gx_ab & 4) {
        vc_valid = false;
    }
    rows = (vc_valid ? memo.tev_new : 0xFFFF) & tev_mask;
    xf_dirty = !vc_valid || s->xf_mem_any || (s->xf_reg_dirty[0] & XF_CONST_REGS_0) ||
               (s->xf_reg_dirty[1] & XF_CONST_REGS_1);
    // The same layout and TEV values as the last upload: the DQ and TEV rows are on the RSX.
    if (!xf_dirty && memo.consts_ok) {
        return;
    }
    if (!vc_valid) {
        // The shadow starts unlike every value, so all of it goes up once.
        memset(vc, 0xFF, sizeof(vc));
        xf_constants(s, NULL, NULL, vc, vc_changed);
        vc_valid = true;
    } else if (xf_dirty) {
        ps3_prof.xf_reloads++;
        xf_constants(s, s->xf_mem_dirty, s->xf_reg_dirty, vc, vc_changed);
    }
    if (s->xf_mem_any) {
        memset(s->xf_mem_dirty, 0, sizeof(s->xf_mem_dirty));
        s->xf_mem_any = false;
    }
    memset(s->xf_reg_dirty, 0, sizeof(s->xf_reg_dirty));
    hi = set_row(C_DQ, q[0], q[1], q[2], q[3]) << (C_DQ - C_HI);
    hi |= set_row(C_DQ + 1, q[4], q[5], q[6], q[7]) << (C_DQ + 1 - C_HI);
    hi |= set_row(C_DQ + 2, q[8], q[9], 0, 0) << (C_DQ + 2 - C_HI);
    for (; rows != 0; rows &= rows - 1) {
        const u32* t;

        i = (u32) __builtin_ctz(rows);
        t = (const u32*) tev[i];
        hi |= set_row(C_TEV + (int) i, t[0], t[1], t[2], t[3]) << (C_TEV + i - C_HI);
    }
    memo.tev_new = 0;
    upload_changed(hi);
    memo.consts_ok = true;
}

// Vertex layouts

static void layout_formats(int i)
{
    const VtxLayout* l = &layouts[i];
    int k;

    for (k = 0; k < 16; k++) {
        const bool on = (l->attrs >> k) & 1;

        layout_attribs[i].format[k] = on ? dev_attrib_format(l->out_size, l->attr[k].count, l->attr[k].type)
                                         : dev_attrib_format(0, 0, VTX_F32);
        layout_attribs[i].offset[k] = on ? l->attr[k].offset : 0;
    }
}

static VtxLayout* get_layout(const GpState* s, int vat)
{
    int i;

    for (i = 0; i < nlayouts; i++) {
        VtxLayout* l = &layouts[i];

        if (l->vcd_lo == s->vcd_lo && l->vcd_hi == s->vcd_hi && l->vat_a == s->vat_a[vat] &&
            l->vat_b == s->vat_b[vat] && l->vat_c == s->vat_c[vat]) {
            return l;
        }
    }
    if (nlayouts < LAYOUTS) {
        i = nlayouts++;
    } else {
        i = layout_next;
        layout_next = (layout_next + 1) % LAYOUTS;
    }
    vtx_layout(s, vat, &layouts[i]);
    if (bound_layout == &layouts[i]) {
        bound_layout = NULL;
    }
    layout_formats(i);
    if ((s->vcd_lo >> 8) & 1) {
        unsupported(U_TEX7_MTXIDX, "a texcoord 7 matrix index in the vertex");
    }
    return &layouts[i];
}

// Textures

// GX texture data is 32-byte aligned and sized, so it hashes by words.
static u32 tex_hash(const u8* p, u32 size)
{
    u32 h = 2166136261u, i, step;

    if (size <= TEX_HASH_FULL) {
        return hash_words(p, size, h);
    }
    h = hash_words(p, 256, h);
    h = hash_words(p + size - 256, 256, h);
    step = ((size - 512) / 64) & ~3u;
    for (i = 0; i < 64; i++) {
        h = hash_words(p + 256 + i * step, 8, h);
    }
    return h;
}

// Bumped each time cached textures are freed, so a texture loop that freed some starts again.
static u32 tex_frees;
// Every entry before tex_hint is in use, and none from tex_top on.
static int tex_hint, tex_top;
static u32 tex_surfaces;

static u32 tex_bucket_of(u32 addr)
{
    return ((addr >> 5) * 2654435761u) >> 20;
}

static void tex_link(TexEntry* e)
{
    u32 b = tex_bucket_of(e->addr);

    e->next = tex_bucket[b];
    tex_bucket[b] = (s16) (e - tex_cache);
    tex_top = e - tex_cache >= tex_top ? (int) (e - tex_cache) + 1 : tex_top;
}

static void tex_free(TexEntry* e)
{
    s16 idx = (s16) (e - tex_cache);
    s16* p = &tex_bucket[tex_bucket_of(e->addr)];

    if (e->pending != 0) {
        list_drain();
    }
    while (*p != idx) {
        p = &tex_cache[*p].next;
    }
    *p = e->next;
    if (e->surface) {
        dev_surface_give(e->offset);
        tex_surfaces--;
    } else if (e->main) {
        dev_texture_free(e->mem);
    } else {
        dev_local_free(e->mem);
    }
    e->used = false;
    tex_hint = idx < tex_hint ? idx : tex_hint;
}

// The bindings and lookups that may name a freed entry go; the textures they bound count as used in this frame.
static void tex_forget(void)
{
    int i;

    for (i = 0; i < 8; i++) {
        if (bound[i] != NULL) {
            ((TexEntry*) bound[i])->frame = frame;
        }
    }
    memset(bound, 0, sizeof(bound));
    memset(tex_memo, 0, sizeof(tex_memo));
    textures_bound = false;
    memo.tex_ok = false;
    tex_frees++;
    tex_gen_now++;
}

// The RSX may still sample e: bound now, or a short time ago.
static bool tex_in_use(const TexEntry* e)
{
    int i;

    if (rsx_reads(e->frame)) {
        return true;
    }
    for (i = 0; i < 8; i++) {
        if (bound[i] == e) {
            return true;
        }
    }
    return false;
}

// A unit's binding changes: its old texture counts as used in this frame.
static void tex_bind(int unit, const TexEntry* e)
{
    if (bound[unit] != NULL && bound[unit] != e) {
        ((TexEntry*) bound[unit])->frame = frame;
    }
    bound[unit] = e;
}

// Frees e, waiting for the RSX only when it may still sample e.
static void tex_evict(TexEntry* e)
{
    if (tex_in_use(e)) {
        dev_finish();
        ps3_prof.tex_waits++;
    }
    tex_free(e);
    tex_forget();
    ps3_prof.tex_evictions++;
}

static void free_textures(bool keep_efb)
{
    int i;

    dev_finish();
    for (i = 0; i < tex_top; i++) {
        if (tex_cache[i].used && !(keep_efb && tex_cache[i].efb)) {
            tex_free(&tex_cache[i]);
        }
    }
    tex_forget();
}

// Frees the textures that no draw used in the last age pictures.
static void free_unused(u32 age)
{
    u32 n = 0;
    int i;

    for (i = 0; i < tex_top; i++) {
        TexEntry* e = &tex_cache[i];

        if (e->used && !e->efb && frame - e->frame > age && !tex_in_use(e)) {
            tex_free(e);
            n++;
        }
    }
    ps3_log("backend: %u textures freed that were not used for %u pictures\n", n, age);
    ps3_prof.tex_evictions += n;
    if (n != 0) {
        tex_forget();
    }
}

// An EFB copy cannot be made again from memory. One goes when nothing has read it for long and the game has put other data in
// its place, as when a scene is over; and when there is no other way (all), one that nothing has read for 15 seconds (four frames
// here are a picture). Never one to keep: the machines' shadows are made once for a whole cup.
static void free_old_copies(bool all)
{
    u32 n = 0;
    int i;

    for (i = 0; i < tex_top; i++) {
        TexEntry* e = &tex_cache[i];

        if (e->used && e->efb && !e->keep && !tex_in_use(e) &&
            ((all && frame - e->frame > 3600) || (frame - e->frame > 120 && ps3_mem_written_since(e->addr, e->bytes, e->stamp)))) {
            tex_free(e);
            n++;
        }
    }
    if (n != 0) {
        ps3_log("backend: %u old EFB copies freed\n", n);
        ps3_prof.tex_evictions += n;
        tex_forget();
    }
}

static bool local_full;

// The size that did not fit without any texture either, and when.
static u32 full_size, full_at;

static bool full_still(u32 size)
{
    return full_size != 0 && size >= full_size && frame - full_at < 120;
}

// The full hook: textures that are not drawn now make room, for a program as well as for a texture.
static bool make_room(u32 size, u32 step)
{
    static const u16 ages[] = { 600, 60, 2 };

    // It did not fit a moment ago: the textures would all be sent again for each picture.
    if (full_still(size)) {
        return false;
    }
    if (step < 3) {
        free_old_copies(step == 2);
        free_unused(ages[step]);
        return true;
    }
    return false;
}

static void* tex_alloc(u32 size, u32* offset, bool copy)
{
    void* (*const alloc)(u32 align, u32 size, u32* offset) = copy ? dev_local_alloc_top : dev_local_alloc;
    void* mem = alloc(128, size, offset);

    if (mem == NULL && !full_still(size)) {
        // What is drawn with now does not fit: from here on textures go to main memory, and this place is for the copies.
        ps3_log("backend: the RSX's memory is full, %u KB more wanted: textures go to main memory\n", size >> 10);
        local_full = true;
        free_textures(true);
        mem = alloc(128, size, offset);
        full_size = mem == NULL ? size : 0;
        full_at = frame;
    }
    return mem;
}

// A free entry, not linked; the least recently bound one goes when none is free.
static TexEntry* tex_slot(void)
{
    TexEntry* pick = NULL;
    int i;

    // The caller may not use the entry after all, so the hint stays on it.
    for (; tex_hint < TEX_CACHE; tex_hint++) {
        if (!tex_cache[tex_hint].used) {
            return &tex_cache[tex_hint];
        }
    }
    for (i = 0; i < TEX_CACHE; i++) {
        TexEntry* e = &tex_cache[i];

        // An EFB copy cannot be decoded again from memory: it goes last.
        if (pick == NULL || (pick->efb && !e->efb) || (pick->efb == e->efb && e->frame < pick->frame)) {
            pick = e;
        }
    }
    tex_evict(pick);
    return pick;
}

// False when the texture's data was written since it was hashed.
static bool tex_current(TexEntry* e)
{
    u32 now = ps3_mem_stamp();

    if (e->efb || now == e->stamp) {
        return true;
    }
    if (ps3_mem_written_since(e->addr, e->bytes, e->stamp)) {
        return false;
    }
    e->stamp = now;
    return true;
}

// The hash of n TMEM TLUT entries at byte off, kept until the next TLUT load.
static u32 tlut_hash_at(u32 off, u32 n)
{
    static struct {
        bool ok;
        u32 off, n, loads, hash;
    } memo_tlut[8];
    static int next;
    int i;

    for (i = 0; i < 8; i++) {
        if (memo_tlut[i].ok && memo_tlut[i].off == off && memo_tlut[i].n == n && memo_tlut[i].loads == tlut_loads) {
            return memo_tlut[i].hash;
        }
    }
    i = next;
    next = (next + 1) % 8;
    memo_tlut[i].ok = true;
    memo_tlut[i].off = off;
    memo_tlut[i].n = n;
    memo_tlut[i].loads = tlut_loads;
    memo_tlut[i].hash = hash_words(tmem_tlut + off, n * 2, 2166136261u);
    return memo_tlut[i].hash;
}

static u32 log2u(u32 v)
{
    return v <= 1 ? 0 : 32 - (u32) __builtin_clz(v - 1);
}

// The bytes of a texture's levels, as tex_size gives them; image0 has its format and size.
static u32 tex_levels_size(u32 image0, u32 levels)
{
    static struct {
        u32 image0, levels, size;
    } known[64];
    u32 w = (image0 & 0x3FF) + 1, h = ((image0 >> 10) & 0x3FF) + 1, fmt = (image0 >> 20) & 0xF, i;
    u32 k = (image0 ^ image0 >> 7 ^ image0 >> 17 ^ levels << 3) % 64;

    image0 &= 0xFFFFFF;
    if (known[k].levels != levels || known[k].image0 != image0) {
        known[k].image0 = image0;
        known[k].levels = levels;
        known[k].size = 0;
        for (i = 0; i < levels; i++) {
            known[k].size += tex_size(fmt, w >> i ? w >> i : 1, h >> i ? h >> i : 1);
        }
    }
    return known[k].size;
}

static bool main_full;

#ifdef TEX_CHECK
// Check build (host): the PPU makes each texture too.
static void tex_compare(const TexEntry* e)
{
    static u32 count, bad, kinds;
    static TexPlan p;
    const u8 *src = OSPhysicalToCached(e->addr), *made = e->mem;
    u16 cells[CUT_CELLS] = { 0 };
    u32 level, k;
    bool opaque = true;

    if (tex_is_ci(e->fmt)) {
        return;
    }
    tex_plan(&p, src, e->fmt, e->width, e->height, e->levels, NULL, 0, 0);
    for (level = 0; level < e->levels; level++) {
        const u32 bytes = tex_level_bytes(&p, level), row = p.pitch != 0 ? p.pitch : bytes;
        const u32 used = p.pitch != 0 ? e->width * tex_kind_bytes[p.kind] : bytes;

        opaque = tex_level(tex_temp, &p, src, level, level < 2 && (p.kind == TEX_ARGB8 || p.kind == TEX_I8 || p.kind == TEX_AI8) ? cells : NULL) && opaque;
        for (k = 0; k < bytes; k += row) {
            bad += memcmp(made + k, (u8*) tex_temp + k, used) != 0;
        }
        made += bytes;
        src += tex_size(e->fmt, e->width >> level ? e->width >> level : 1, e->height >> level ? e->height >> level : 1);
    }
    bad += p.kind != e->kind || p.pitch != e->pitch || opaque != e->opaque || memcmp(cells, e->cells, sizeof(cells)) != 0;
    kinds |= 1u << p.kind;
    if (++count % 100 == 0 || (bad != 0 && bad < 20)) {
        ps3_log("texture check: %u textures, kinds %x, %u rows or facts wrong\n", count, kinds, bad);
    }
}
#endif

static void tex_settled(TexEntry* e)
{
    e->cut = e->pending == 0 && !e->opaque && cut_any(e->cells);
#ifdef TEX_CHECK
    if (e->pending == 0) {
        tex_compare(e);
    }
#endif
}

static void tex_part_done(u32 tag, const ListDone* done)
{
    TexEntry* e = &tex_cache[tag];
    u32 i;

    for (i = 0; i < CUT_CELLS; i++) {
        e->cells[i] |= done->sum.cells[i];
    }
    if (--e->pending == 0) {
        tex_settled(e);
    }
}

// Has a texture converted to a form the RSX reads, in local memory or in main (GX_RSX_MAIN_TEXTURES).
static bool tex_upload(TexEntry* e, const u8* src, const u8* tlut, u32 tlut_entries)
{
    static TexPlan plan;
    u32 size, level, parts;
    bool cells;

    tex_plan(&plan, src, e->fmt, e->width, e->height, e->levels, tlut, e->tlut_fmt, tlut_entries);
    size = plan.bytes;
    e->kind = plan.kind;
    e->pitch = plan.pitch;
    // Only these have an alpha of 8 bits.
    cells = e->kind == TEX_ARGB8 || e->kind == TEX_I8 || e->kind == TEX_AI8;
    memset(e->cells, 0, sizeof(e->cells));
    e->mem = (ways & GX_RSX_MAIN_TEXTURES) || local_full ? dev_texture_alloc(size, &e->offset) : NULL;
    e->main = e->mem != NULL;
    if (!e->main) {
        e->mem = tex_alloc(size, &e->offset, false);
        if (e->mem == NULL) {
            return false;
        }
        if ((ways & GX_RSX_MAIN_TEXTURES) && !main_full) {
            main_full = true;
            ps3_log("backend: the main memory for textures is full at %u KB; the rest go to the RSX's\n",
                    dev_texture_used() >> 10);
        }
    }
    stats.texture_uploads++;
    ps3_prof.upload_bytes += size;
    // The draw needs to know now; the clear cells only spare work.
    e->opaque = tex_is_opaque(&plan, src);
    parts = tex_job(e->mem, !e->main, &plan, src, cells, (u32) (e - tex_cache), tex_part_done);
    if (parts == 0) {
        u32 at = 0;

        e->opaque = true;
        for (level = 0; level < e->levels; level++) {
            e->opaque = tex_level((u8*) tex_temp + at, &plan, src, level, level < 2 && cells ? e->cells : NULL) && e->opaque;
            at += tex_level_bytes(&plan, level);
            src += tex_size(e->fmt, e->width >> level ? e->width >> level : 1, e->height >> level ? e->height >> level : 1);
        }
        if (e->main) {
            memcpy(e->mem, tex_temp, size);
        } else {
            dev_write_local(e->mem, tex_temp, size);
        }
    }
    // Some may be done already.
    e->pending = (s16) (e->pending + (s16) parts);
    if (e->pending == 0) {
        tex_settled(e);
    }
    return true;
}

static TexEntry* find_efb_texture(u32 addr, u32 w, u32 h)
{
    s16 i;

    for (i = tex_bucket[tex_bucket_of(addr)]; i >= 0; i = tex_cache[i].next) {
        TexEntry* e = &tex_cache[i];

        if (e->efb && e->addr == addr && e->width == w && e->height == h) {
            return e;
        }
    }
    return NULL;
}

// The entry for this data at addr; with check, only one whose data is unwritten since, else one of that hash.
static TexEntry* find_texture(u32 addr, u32 fmt, u32 w, u32 h, u32 levels, u32 tlut_fmt, u32 tlut_hash, bool check,
                              u32 hash)
{
    s16 i;

    for (i = tex_bucket[tex_bucket_of(addr)]; i >= 0; i = tex_cache[i].next) {
        TexEntry* t = &tex_cache[i];

        if (!t->efb && t->addr == addr && t->fmt == fmt && t->width == w && t->height == h && t->levels == levels &&
            t->tlut_hash == tlut_hash && t->tlut_fmt == tlut_fmt && (check ? tex_current(t) : t->hash == hash)) {
            return t;
        }
    }
    return NULL;
}

// Data rewritten in place (animated textures) leaves a version per content: past TEX_VERSIONS the oldest goes.
static void tex_limit_versions(u32 addr, u32 fmt, u32 w, u32 h, u32 levels, u32 tlut_fmt)
{
    TexEntry* oldest = NULL;
    int n = 0;
    s16 i;

    for (i = tex_bucket[tex_bucket_of(addr)]; i >= 0; i = tex_cache[i].next) {
        TexEntry* t = &tex_cache[i];

        if (!t->efb && t->addr == addr && t->fmt == fmt && t->width == w && t->height == h && t->levels == levels &&
            t->tlut_fmt == tlut_fmt)
        {
            n++;
            oldest = oldest == NULL || t->frame < oldest->frame ? t : oldest;
        }
    }
    if (n >= TEX_VERSIONS) {
        tex_evict(oldest);
    }
}

// The texture on GX map unit, from its BP registers; NULL when it cannot be read.
static TexEntry* tex_get(const GpState* s, int unit, DevTexture* d)
{
    static const u8 ids[5][8] = {
        { 0x80, 0x81, 0x82, 0x83, 0xA0, 0xA1, 0xA2, 0xA3 }, { 0x84, 0x85, 0x86, 0x87, 0xA4, 0xA5, 0xA6, 0xA7 },
        { 0x88, 0x89, 0x8A, 0x8B, 0xA8, 0xA9, 0xAA, 0xAB }, { 0x94, 0x95, 0x96, 0x97, 0xB4, 0xB5, 0xB6, 0xB7 },
        { 0x98, 0x99, 0x9A, 0x9B, 0xB8, 0xB9, 0xBA, 0xBB },
    };
    static const u8 wrap[4] = { DEV_WRAP_CLAMP, DEV_WRAP_REPEAT, DEV_WRAP_MIRROR, DEV_WRAP_CLAMP };
    u32 mode0 = s->bp[ids[0][unit]], mode1 = s->bp[ids[1][unit]], image0 = s->bp[ids[2][unit]];
    u32 addr = (s->bp[ids[3][unit]] & 0xFFFFFF) << 5, tlut_reg = s->bp[ids[4][unit]];
    u32 w = (image0 & 0x3FF) + 1, h = ((image0 >> 10) & 0x3FF) + 1, fmt = (image0 >> 20) & 0xF;
    u32 minf = (mode0 >> 5) & 7, maxlod = (mode1 >> 8) & 0xFF, levels = 1, hash = 0, tlut_hash = 0, tlut_fmt = 0;
    u32 tlut_entries = 0, stamp = 0;
    const u8* tlut = NULL;
    const u8* src;
    TexEntry* e;
    bool mip = (minf & 3) != 0 && maxlod > 0;

    e = find_efb_texture(addr, w, h);
    if (e == NULL) {
        u32 size, maxlevels;

        if (tex_levels_size(image0, 1) == 0 || w > MAX_TEX_SIZE || h > MAX_TEX_SIZE) {
            unsupported(U_TEX_FORMAT, "a texture format");
            return NULL;
        }
        maxlevels = log2u(w > h ? w : h) + 1;
        if (mip && (w & (w - 1)) == 0 && (h & (h - 1)) == 0) {
            levels = maxlod / 16 + 1;
            levels = levels > maxlevels ? maxlevels : levels;
        }
        size = tex_levels_size(image0, levels);
        src = OSPhysicalToCached(addr);
        if (src == NULL) {
            return NULL;
        }
        if (tex_is_ci(fmt)) {
            u32 off = (tlut_reg & 0x3FF) << 9;

            tlut_fmt = (tlut_reg >> 10) & 3;
            tlut_entries = fmt == TF_C4 ? 16 : fmt == TF_C8 ? 256 : 16384;
            if (off + tlut_entries * 2 > sizeof(tmem_tlut)) {
                tlut_entries = (sizeof(tmem_tlut) - off) / 2;
            }
            tlut = tmem_tlut + off;
            tlut_hash = tlut_hash_at(off, tlut_entries);
        }
        e = find_texture(addr, fmt, w, h, levels, tlut_fmt, tlut_hash, true, 0);
        if (e == NULL) {
            // Written since, or new: the data is hashed, and an entry with that hash is current again.
            stamp = ps3_mem_stamp();
            hash = tex_hash(src, size);
            e = find_texture(addr, fmt, w, h, levels, tlut_fmt, tlut_hash, false, hash);
            if (e != NULL) {
                e->stamp = stamp;
            }
            ps3_prof.tex_hashes++;
        }
        if (e == NULL) {
            tex_limit_versions(addr, fmt, w, h, levels, tlut_fmt);
            e = tex_slot();
            memset(e, 0, sizeof(*e));
            e->addr = addr;
            e->fmt = fmt;
            e->width = w;
            e->height = h;
            e->levels = levels;
            e->bytes = size;
            e->hash = hash;
            e->stamp = stamp;
            e->tlut_hash = tlut_hash;
            e->tlut_fmt = tlut_fmt;
            if (!tex_upload(e, src, tlut, tlut_entries)) {
                return NULL;
            }
            e->used = true;
            tex_link(e);
            stats.textures++;
        }
    }
    if (e->efb && copies_unread) {
        // The RSX must have made the copy.
        dev_barrier();
        copies_unread = false;
    }
    e->frame = frame;
    memset(d, 0, sizeof(*d));
    d->offset = e->offset;
    d->pitch = e->pitch;
    d->width = e->efb ? e->copy_w : (u16) e->width;
    d->height = e->efb ? e->copy_h : (u16) e->height;
    d->levels = (u8) e->levels;
    d->swizzled = e->pitch == 0;
    d->main = e->main;
    d->kind = (u8) e->kind;
    d->wrap_s = wrap[mode0 & 3];
    d->wrap_t = wrap[(mode0 >> 2) & 3];
    d->mag_filter = (mode0 >> 4) & 1 ? DEV_FILTER_LINEAR : DEV_FILTER_NEAREST;
    if (e->levels > 1) {
        static const u8 mins[8] = { DEV_FILTER_NEAREST, DEV_FILTER_NEAREST_MIP_NEAREST, DEV_FILTER_NEAREST_MIP_LINEAR,
                                    DEV_FILTER_NEAREST, DEV_FILTER_LINEAR, DEV_FILTER_LINEAR_MIP_NEAREST,
                                    DEV_FILTER_LINEAR_MIP_LINEAR, DEV_FILTER_LINEAR };
        d->min_filter = mins[minf];
    } else {
        d->min_filter = (minf & 4) ? DEV_FILTER_LINEAR : DEV_FILTER_NEAREST;
    }
    // GX LODs are in 1/16, the bias in 1/32: both to 4.8.
    d->min_lod = (u16) ((mode1 & 0xFF) << 4);
    d->max_lod = (u16) ((e->levels - 1) << 8);
    if (((mode1 >> 8) & 0xFF) << 4 < d->max_lod) {
        d->max_lod = (u16) (((mode1 >> 8) & 0xFF) << 4);
    }
    d->lod_bias = (s16) ((s8) ((mode0 >> 9) & 0xFF) * 8);
    // The game's own: 1, 2 or 4. Without smaller levels there is nothing to gain.
    d->aniso = (u8) (e->levels > 1 ? 1 << ((mode0 >> 19) & 3) : 1);
    return e;
}

#ifdef GX_TCACHE_CHECK
// Check build (host): textures bind at each draw, and each one's data must still have the hash it was cached with.
static void tex_check(const TexEntry* e)
{
    static u32 checks, errors, logged, last;
    const u8* src = OSPhysicalToCached(e->addr);

    if (e->efb || src == NULL) {
        return;
    }
    if (tex_hash(src, e->bytes) != e->hash && ++errors != 0 && e->addr != last && logged++ < 200) {
        last = e->addr;
        ps3_log("tcache check: texture %08x (%ux%u format %u) drawn with changed data\n", e->addr, e->width,
                e->height, e->fmt);
    }
    if (++checks % 1000000 == 0) {
        ps3_log("tcache check: %u textures drawn, %u with changed data\n", checks, errors);
    }
}
#endif

// A/B: a white 16x16 texture with d's sampling, in place of a fighter's shadow copy; made at the first use.
static const DevTexture* white_for(const DevTexture* d)
{
    static DevTexture w;
    static u32 texels[16 * 16], off;
    static bool made;

    if (!made) {
        void* mem = dev_local_alloc(128, sizeof(texels), &off);

        if (mem == NULL) {
            return d;
        }
        memset(texels, 0xFF, sizeof(texels));
        dev_write_local(mem, texels, sizeof(texels));
        made = true;
    }
    w = *d;
    w.offset = off;
    w.pitch = 64;
    w.width = w.height = 16;
    w.levels = 1;
    w.swizzled = 0;
    w.kind = TEX_ARGB8;
    return &w;
}

// GX map unit's BP register k: mode 0, mode 1, image 0, image 3, TLUT.
static u32 tex_reg(const GpState* s, int unit, int k)
{
    static const u8 base[2] = { 0x80, 0xA0 };
    static const u8 off[5] = { 0x00, 0x04, 0x08, 0x14, 0x18 };

    return s->bp[base[unit >> 2] + off[k] + (unit & 3)];
}

#ifdef GX_TCACHE_CHECK
// dev_texture calls by bind_textures.
static u32 tex_binds;
#endif

// Whether two sets of texture registers are the same. By words: memcmp may read wider than the last stores.
static inline bool tex_words_same(const u32* a, const u32* b)
{
    return ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3]) | (a[4] ^ b[4])) == 0;
}

// tex_get, or its last answer for the same registers while that texture is still in the cache and its data current.
static TexEntry* tex_lookup(const GpState* s, int unit, const u32* regs, DevTexture* d)
{
    u32 k = ((regs[2] ^ regs[3] * 5 ^ regs[0] << 3) * 2654435761u) >> 24;
    TexEntry* e = tex_lookups[k].e;

    // Only colour-index formats read the TLUTs.
    if (tex_lookups[k].gen == tex_gen_now && tex_words_same(tex_lookups[k].regs, regs) &&
        (tex_lookups[k].tlut_loads == tlut_loads || !tex_is_ci((regs[2] >> 20) & 0xF)) && tex_current(e)) {
#ifdef GX_TCACHE_CHECK
        static u32 kept, errors;
        DevTexture now;

        if (tex_get(s, unit, &now) != e || memcmp(&now, &tex_lookups[k].d, sizeof(now)) != 0) {
            errors++;
        }
        if (++kept % 100000 == 0) {
            ps3_log("tcache check: %u kept lookups, %u differ\n", kept, errors);
        }
#endif
        *d = tex_lookups[k].d;
        return e;
    }
    e = tex_get(s, unit, d);
    if (e != NULL) {
        memcpy(tex_lookups[k].regs, regs, sizeof(tex_lookups[k].regs));
        tex_lookups[k].tlut_loads = tlut_loads;
        tex_lookups[k].gen = tex_gen_now;
        tex_lookups[k].e = e;
        tex_lookups[k].d = *d;
    }
    return e;
}

// What one sees through reads smaller levels of its textures while the RSX is busy and Auto has already taken samples away: Green
// Plant's leaves. On the PS3 a whole level took a heavy view there from 12.9 ms to 12.2. It comes and goes by a quarter of a level
// a picture, so nothing jumps.
#define LEAN_SHIFT 5 // above an anisotropy of up to 16
#define LEAN_MOST 4
#define LEAN_BUSY 14500 // us, as jets.c
#define LEAN_FREE 12300
#define LEAN_CALM 60 // pictures in a row with that much time
static u32 lean;

static bool seen_through(const GpState* s);

static u32 lean_for(const GpState* s)
{
    return lean != 0 && multi.adapt && multi.samples == 2 && seen_through(s) ? lean : 0;
}

// Once a picture. us: the RSX's time on the last one that is known, or 0.
static void lean_step(u32 us)
{
    static u32 calm, pictures, leaned;

    if (!multi.adapt || multi.samples != 2) {
        lean = calm = 0;
    } else if (us > LEAN_BUSY) {
        lean += lean < LEAN_MOST;
        calm = 0;
    } else if (us != 0) {
        calm = us < LEAN_FREE ? calm + 1 : 0;
        lean -= calm > LEAN_CALM && lean != 0;
    }
    leaned += lean != 0;
    if (++pictures % 1800 == 0) {
        ps3_log("backend: smaller levels by load: %u of %u pictures\n", leaned, pictures);
    }
}

// The RSX's texture unit: d with the anisotropy and the levels of samples (bound_aniso).
static void texture_as(int unit, const DevTexture* d, u8 samples)
{
    const u8 most = samples & ((1 << LEAN_SHIFT) - 1);
    const int sooner = samples >> LEAN_SHIFT;

    if (d != NULL && (d->aniso != most || sooner != 0)) {
        DevTexture other = *d;

        other.aniso = most;
        other.lod_bias = (s16) (other.lod_bias + sooner * 64); // 256 are a level
        dev_texture(unit, &other);
    } else {
        dev_texture(unit, d);
    }
}

// most: the anisotropy goes no higher, unless the game's own does. bent: units that get the game's own.
static void bind_textures(const GpState* s, u32 units, u32 bent, int most)
{
    const u32 sooner = lean_for(s);
    u32 frees = tex_frees, restarts = 0, left;

    for (left = units; left != 0;) {
        int i = __builtin_ctz(left), k;
        u32 regs[5];
        bool same;

        left &= left - 1;
        for (k = 0; k < 5; k++) {
            regs[k] = tex_reg(s, i, k);
        }
        same = tex_memo[i].e != NULL && tex_memo[i].tlut_loads == tlut_loads &&
               tex_words_same(tex_memo[i].regs, regs) && tex_current(tex_memo[i].e);
        if (!same) {
            tex_memo[i].e = tex_lookup(s, i, regs, &tex_memo[i].d);
            if (tex_memo[i].e == NULL) {
                // The unit is off: it samples black.
                ps3_prof.tex_failures++;
            }
            memcpy(tex_memo[i].regs, regs, sizeof(regs));
            tex_memo[i].tlut_loads = tlut_loads;
            if (tex_frees != frees && restarts++ < 4) {
                // The lookup freed textures, maybe ones bound for earlier units: all of them again.
                frees = tex_frees;
                left = units;
                continue;
            }
        }
        if (tex_memo[i].e != NULL) {
            tex_memo[i].e->frame = frame;
#ifdef GX_TCACHE_CHECK
            tex_check(tex_memo[i].e);
#endif
        }
        {
            const TexEntry* e = tex_memo[i].e;
            const DevTexture* d = e != NULL ? &tex_memo[i].d : NULL;
            u8 samples = d != NULL ? d->aniso : 0;

            if (d != NULL && d->levels > 1) {
                const int wanted = (bent >> i) & 1 ? 1 : aniso < most ? aniso : most;

                samples = aniso == 0 ? 1 : samples < wanted ? (u8) wanted : samples;
                samples |= (u8) (sooner << LEAN_SHIFT);
            }
            if (same && textures_bound && bound[i] == e && bound_aniso[i] == samples) {
                continue;
            }
            bound_aniso[i] = samples;

            if (draw_ab & 256) {
                dev_barrier();
            }
            // A/B: the fighters' shadows (lbshadow.c's 256x256 EFB copies) sample white.
            if ((draw_ab & 262144) && e != NULL && e->efb && e->width == 256 && e->height == 256) {
                d = white_for(d);
            }
#ifdef GX_TCACHE_CHECK
            tex_binds++;
#endif
            texture_as(i, d, samples);
            tex_bind(i, e);
        }
    }
    // Past the last restart, a free emptied bound[]: the units count as unbound.
    textures_bound = tex_frees == frees;
}

// The most anisotropy for draws that only add light, and while Auto has taken samples away for all that one sees through: Big Blue's
// water, one texture on 0.8 million pixels, takes 4.6 million samples more at 16X, twice as many as all solid draws there. Sprites
// take next to none: they face the camera.
#define SOFT_ANISO 4

static bool seen_through(const GpState* s)
{
    return (s->bp[0x41] & 1) && !((s->bp[0x40] >> 4) & 1);
}

// Whether the draw only adds to the picture: blend by one, or by its alpha, and one, without depth writes.
static bool adds_light(const GpState* s)
{
    const u32 cm0 = s->bp[0x41], src = (cm0 >> 8) & 7;

    return (cm0 & 1) && !((cm0 >> 11) & 1) && ((cm0 >> 5) & 7) == 1 && (src == 1 || src == 4) && !((s->bp[0x40] >> 4) & 1);
}

// The used units' texture registers as at the last bind_textures.
static bool tex_regs_same(const GpState* s)
{
    u32 used = memo.tex_used;
    int i, k;

    for (i = 0; used != 0; i++, used >>= 1) {
        if (used & 1) {
            for (k = 0; k < 5; k++) {
                if (tex_memo[i].regs[k] != tex_reg(s, i, k)) {
                    return false;
                }
            }
        }
    }
    return true;
}

// Draws

static u32 prim_type(int prim)
{
    static const u8 types[8] = { DEV_PRIM_QUADS, DEV_PRIM_QUADS, DEV_PRIM_TRIANGLES, DEV_PRIM_TRIANGLE_STRIP,
                                 DEV_PRIM_TRIANGLE_FAN, DEV_PRIM_LINES, DEV_PRIM_LINE_STRIP, DEV_PRIM_POINTS };
    return types[prim & 7];
}

// The RSX family of GX primitive prim: batches draw triangles, lines or points.
static u32 prim_family(int prim)
{
    return prim <= GP_TRIANGLE_FAN ? DEV_PRIM_TRIANGLES : prim == GP_POINTS ? DEV_PRIM_POINTS : DEV_PRIM_LINES;
}

#ifdef GX_ATTRIB_CHECK
// Check build (host): after each bind the device's registers must hold what the old per-slot dev_attrib calls set.
static void attrib_check(const VtxLayout* l, u32 io)
{
    static u32 checks, errors;
    u32 format[16], offset[16], i;

    dev_debug_attribs(format, offset);
    checks++;
    for (i = 0; i < 16; i++) {
        bool on = (l->attrs >> i) & 1;
        u32 a = on ? io + l->attr[i].offset : 0, f = VTX_F32, o;

        // As librsx's rsxBindVertexArrayAttrib encodes dev_attrib's arguments.
        if (on) {
            f = (u32) (u8) l->out_size << 8 | (u32) (u8) l->attr[i].count << 4 | (u8) l->attr[i].type;
        }
        o = (a & ~DEV_LOCAL) | ((a & DEV_LOCAL) ? 0 : 1u << 31);
        if (format[i] != f || offset[i] != o) {
            if (errors++ < 20) {
                ps3_log("attrib check: bind %u slot %u: %08x %08x against %08x %08x\n", checks, i, format[i],
                        offset[i], f, o);
            }
            break;
        }
    }
    if (checks % 100000 == 0) {
        ps3_log("attrib check: %u binds, %u differ\n", checks, errors);
    }
}
#endif

static void bind_attribs(const VtxLayout* l, u32 io)
{
    u32 i;
    bool same = l == bound_layout;

    // A/B: the RSX finishes its draws before the vertex format changes (offsets change at nearly every draw).
    if ((ps3_diag.gx_ab & 32768) && !same) {
        dev_barrier();
    }
    bound_layout = l;
    if (!(ps3_diag.gx_ab & 67108864)) {
        dev_attribs(layout_attribs[l - layouts].format, layout_attribs[l - layouts].offset, io, l->attrs, same);
    } else {
        // A/B: a librsx call per slot.
        for (i = 0; i < 16; i++) {
            if ((l->attrs >> i) & 1) {
                dev_attrib((int) i, io + l->attr[i].offset, l->out_size, l->attr[i].count, l->attr[i].type);
            } else {
                dev_attrib((int) i, 0, 0, 0, VTX_F32);
            }
        }
    }
#ifdef GX_ATTRIB_CHECK
    attrib_check(l, io);
#endif
}

// A/B after an RSX draw (diag.h): the PPE waits for it (8); the RSX waits for its own backend after every draw (16),
// after cached list draws (4096) or after ring draws (8192); or the commands go to the RSX at once (32).
static void after_rsx_draw(bool cached)
{
    unsigned ab = ps3_diag.gx_ab;

    if (ab & 8) {
        dev_finish();
    } else if ((ab & 16) || (ab & (cached ? 4096u : 8192u))) {
        dev_barrier();
    } else if (ab & 32) {
        dev_flush();
    }
}

// RSX draws since the last display copy, and the display copies so far (GX frames).
static u32 frame_draws, gx_frame;
// Draws in perspective in this GX frame: without any, the picture is flat. The logos at the start have a depth test.
static u32 deep_draws;

// A/B: each RSX draw of a frame lies 2 depth steps nearer than the one before, so a later draw wins a near tie, as
// GX's equal depths with "less or equal" do. Called before each RSX draw of the GX draws.
static void before_rsx_draw(void)
{
    static bool on;

    if (ps3_diag.gx_ab & 1048576) {
        dev_depth_bias(-2.0f * (float) frame_draws);
        on = true;
    } else if (on) {
        dev_depth_bias(0.0f);
        on = false;
    }
    frame_draws++;
}

#ifdef GX_ONE_CHECK
// Host check: some of the draws that need one pass are first drawn with two into the same EFB. Every pixel's colour, alpha
// and depth must come out the same.
static void issue(bool indexed, u32 prim, u32 at, u32 count);

static bool one_check(bool indexed, u32 prim, u32 at, u32 count)
{
    enum { BYTES = EFB_PITCH * EFB_MAX_HEIGHT };
    static u8 before[2][BYTES], two[2][BYTES];
    static u32 seen, checks, touched, errors;
    static bool inside;
    void* efb[2] = { efb_color, multi.mem };
    const FpEntry* dst_f = memo.dst_f;
    const bool put = memo.dst_put;
    int mode = memo.dst_mode;
    u32 i, n = 0;

    if (inside || !dev_debug_drawing() || seen++ % 3 != 0) {
        return false;
    }
    inside = true;
    memo.dst_mode = DST_TWO_PASSES;
    dev_finish();
    memcpy(before[0], efb[0], BYTES);
    memcpy(before[1], efb[1], BYTES);
    memo.dst_one = memo.dst_cover = memo.dst_put = false;
    memo.dst_f = dst_program(memo.f, memo.dst_word & ~DST_MUL, true);
    issue(indexed, prim, at, count);
    dev_finish();
    memcpy(two[0], efb[0], BYTES);
    memcpy(two[1], efb[1], BYTES);
    memcpy(efb[0], before[0], BYTES);
    memcpy(efb[1], before[1], BYTES);
    memo.dst_one = mode == DST_TWO_PASSES;
    memo.dst_put = put;
    memo.dst_f = dst_f;
    if (put) {
        use_fp(dst_f);
    }
    memo.dst_mode = mode;
    if (mode == DST_BLENDED) {
        use_fp(dst_f);
        dev_color_mask(true, true);
        dst_blended();
    }
    issue(indexed, prim, at, count);
    dev_finish();
    checks++;
    touched += memcmp(before[0], two[0], BYTES) != 0;
    for (i = 0; i < BYTES / 4; i++) {
        n += ((u32*) efb[0])[i] != ((u32*) two[0])[i] || ((u32*) efb[1])[i] != ((u32*) two[1])[i];
    }
    if (n != 0 && errors++ < 20) {
        ps3_log("one pass check: draw %u, alpha %u: %u pixels differ\n", stats.draws, memo.dst_word & 0xFF, n);
    }
    if (checks % 20 == 0) {
        ps3_log("one pass check: %u draws, %u changed the picture, %u wrong\n", checks, touched, errors);
    }
    inside = false;
    return true;
}
#endif

// For the RSX's times.
static int draw_kind(void)
{
    return memo.nind != 0 ? DEV_KIND_SHIMMER :
           veil.on ? DEV_KIND_CLEAR :
           !memo.depth_test ? DEV_KIND_FLAT :
           !memo.blend_on || memo.blend_off || (memo.dst_mode == DST_TWO_PASSES && memo.dst_one) ? DEV_KIND_SOLID :
           memo.dst_mode == DST_TWO_PASSES ? DEV_KIND_HAZE :
           memo.blend_dst == DEV_ONE && memo.blend_eq == DEV_EQ_ADD && !memo.depth_write ? DEV_KIND_LIGHT : DEV_KIND_CLEAR;
}

// Whether issue turns on the alpha test that drops the pixels of an alpha of 0, in place of one that the game set. As apply_state has
// it for a blend without a constant alpha: they change nothing here either, as that alpha mixes the constant in too.
static bool cover_drops(void)
{
    return memo.dst_mode == DST_TWO_PASSES && memo.dst_cover && !memo.alpha.on && !memo.depth_write &&
           memo.blend_src == DEV_SRC_ALPHA && (ways & GX_RSX_SOLID);
}

static void send(bool indexed, u32 prim, u32 at, u32 count)
{
    if (indexed) {
        dev_draw_indexed(prim, at, count);
    } else {
        dev_draw(prim, count);
    }
    stats.rsx_draws++;
}

// One RSX draw of a GX draw under the state of draw_setup, or two for a constant destination alpha: first the alpha
// alone, against the depths the draw itself finds, then the colours. One will do where the program's alpha is always 1.
static void issue(bool indexed, u32 prim, u32 at, u32 count)
{
#ifdef GX_ONE_CHECK
    if (((memo.dst_mode == DST_TWO_PASSES && memo.dst_one) || memo.dst_mode == DST_BLENDED) &&
        one_check(indexed, prim, at, count)) {
        return;
    }
#endif
    dev_time_kind(draw_kind());
    before_rsx_draw();
    if (memo.dst_mode == DST_TWO_PASSES && (memo.dst_one || memo.dst_cover)) {
        // The program's own alpha of 1 is the constant 255, or the program has the constant instead: no blend at all.
        int set = !memo.dst_one ? ONE_COVER : memo.dst_put ||
                  (memo.blend_over && (memo.dst_word & 0xFF) == 255 && (ways & GX_RSX_SOLID)) ? ONE_SOLID : ONE_ALPHA;

        if (memo.dst_one_set != set) {
            const bool drop = set == ONE_COVER && cover_drops();

            if (drop != memo.dst_drop) {
                memo.dst_drop = drop;
                dev_alpha_test(drop || memo.alpha.on, drop ? DEV_FUNC_NEVER + 4 : memo.alpha.func, drop ? 0 : memo.alpha.ref);
            }
            memo.dst_one_set = set;
            if (set == ONE_SOLID) {
                dev_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
            } else {
                dev_blend_alpha(memo.blend_src, memo.blend_dst, memo.blend_eq, (u8) memo.dst_word, set == ONE_COVER);
            }
            dev_color_mask(true, true);
        }
        stats.dst_one_draws += memo.dst_one;
        stats.dst_cover_draws += !memo.dst_one;
        stats.solid_draws += set == ONE_SOLID;
    } else if (memo.dst_mode == DST_TWO_PASSES) {
        memo.dst_one_set = ONE_NONE;
        memo.dst_drop = false;
        use_fp(memo.dst_f);
        dst_test(memo.dst_word);
        dev_depth(memo.depth_test, memo.depth_func, false);
        dev_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
        dev_color_mask(false, true);
        send(indexed, prim, at, count);
        stats.dst_alpha_draws++;
        use_fp(memo.f);
        dev_alpha_test(memo.alpha.on, memo.alpha.func, memo.alpha.ref);
        dev_depth(memo.depth_test, memo.depth_func, memo.depth_write);
        dev_blend(true, memo.blend_src, memo.blend_dst, memo.blend_eq);
        dev_color_mask(true, false);
    }
    send(indexed, prim, at, count);
}

// Before a write of all of these bytes of the ring, which are not in the cache: the whole lines are cleared there, not read
// from memory.
static void ring_clear(u8* dst, u32 size)
{
    uintptr_t line = ((uintptr_t) dst + 127) & ~(uintptr_t) 127;

    for (; line + 128 <= (uintptr_t) dst + size; line += 128) {
        __asm__ volatile("dcbz 0,%0" : : "b"((u64) line) : "memory");
    }
}

static void ring_copy(u8* dst, const void* src, u32 size)
{
    ring_clear(dst, size);
    memcpy(dst, src, size);
}

// Sends the open batch. Each backend call that sends other RSX commands, or waits for the RSX, calls it first.
static void batch_flush(void)
{
    const bool marked = gp_list_unseen;
    u32 at;

    if (!batch.open) {
        return;
    }
    batch.open = false;
    at = (batch.verts * batch.l->out_size + 15) & ~15u;
    if (batch.nidx == 0) {
        dev_ring_commit(0);
        return;
    }
    ring_copy(batch.base + at, batch_idx, batch.nidx * 2);
    dev_ring_commit(at + batch.nidx * 2);
    bind_attribs(batch.l, batch.io);
    // These came before the list that the mark is for.
    gp_list_unseen = false;
    issue(true, batch.family, batch.io + at, batch.nidx);
    after_rsx_draw(false);
    gp_list_unseen = marked;
}

// Quads with clear parts, for the state of the draw: see cut_setup.
#define CUT_COUNT 16
// The words of a normal and two colours.
#define CUT_MORE 5
#define CUT_QUADS (CUT_COUNT / 4)
#define CUT_VERTS (CUT_QUADS * CUT_MESH_VERTS)
static struct {
    bool on;
    const VtxLayout *from, *to; // of the GX draw's vertices, and of those of cut_write
    const TexEntry* e;
    u8 wrap[2];
    float scale[2], add[2]; // the vertices' texcoords to those of the texture
    bool square;            // x and y stay along the screen's, and one z is one depth
    float at[3][4];         // the vertices' positions to the pixels of the EFB, times w, and w
    // What cut_plan found: the parts of each quad, NULL: it stays whole.
    const struct CutMesh* parts[CUT_QUADS];
    u32 nverts, nidx;
} cut;

// The corners of a quad, one after the other around it, as its vertices have them.
typedef struct CutQuad {
    float pos[4][3], st[4][2];
    u32 more[4][CUT_MORE]; // the other attributes, in the order of cut_more
    // A parallelogram with one value of each of those, but for rounding. Its texcoord k changes only from corner 0 to corner 1 (axis[k] 0) or only from 0 to 3.
    bool flat, level; // level: each side is along x or y, and all at one z
    u8 axis[2];
} CutQuad;

// The attributes that cut_write leaves as they are.
static const u8 cut_more[3] = { VA_NRM, VA_COL0, VA_COL1 };

static u32 cut_more_size(const VtxLayout* l, u32 slot)
{
    const u32 count = l->attr[slot].count;

    return !((l->attrs >> slot) & 1) ? 0 : l->attr[slot].type == VTX_F32 ? 4 * count : l->attr[slot].type == VTX_S16 ? 2 * count : 4;
}

// The vertices of cut_write for a draw with those of l: the position and the first texcoord as floats, then the others. Each
// begins on a 16-byte line.
static const VtxLayout* cut_layout(const VtxLayout* from)
{
    static int next;
    VtxLayout l;
    int i;

    memset(&l, 0, sizeof(l));
    l.attrs = from->attrs;
    l.pos3 = 1;
    l.attr[VA_POS].type = l.attr[VA_TEX0].type = VTX_F32;
    l.attr[VA_POS].count = 3;
    l.attr[VA_TEX0].offset = 12;
    l.attr[VA_TEX0].count = 2;
    l.out_size = 20;
    for (i = 0; i < 3; i++) {
        const u32 size = cut_more_size(from, cut_more[i]);

        if (size != 0) {
            l.attr[cut_more[i]] = from->attr[cut_more[i]];
            l.attr[cut_more[i]].offset = (u8) l.out_size;
            l.out_size = (u16) (l.out_size + ((size + 3) & ~3u));
        }
    }
    l.out_size = (l.out_size + 15) & ~15;
    for (i = LAYOUTS; i < LAYOUTS + 4; i++) {
        if (memcmp(&layouts[i], &l, sizeof(l)) == 0) {
            return &layouts[i];
        }
    }
    // The open batch, which may have one of these, went before this draw's state was set up.
    i = LAYOUTS + next;
    next = (next + 1) & 3;
    layouts[i] = l;
    layout_formats(i);
    if (bound_layout == &layouts[i]) {
        bound_layout = NULL;
    }
    return &layouts[i];
}

// Whether cut_quad_get can read the vertices of l.
static bool cut_reads(const VtxLayout* l)
{
    const u32 allowed = 1u << VA_POS | 1u << VA_NRM | 1u << VA_COL0 | 1u << VA_COL1 | 1u << VA_TEX0;
    const u32 pos = l->attr[VA_POS].type, tex = l->attr[VA_TEX0].type;

    return cut_more_size(l, VA_NRM) <= 12 && (l->attrs & ~allowed) == 0 && (l->attrs & (1u << VA_POS)) && (l->attrs & (1u << VA_TEX0)) && l->out_size <= 64 &&
           (pos == VTX_F32 || pos == VTX_S16) && (tex == VTX_F32 || tex == VTX_S16) && l->attr[VA_TEX0].count >= 2;
}

static bool cut_takes(int prim, u32 count)
{
    return prim <= GP_QUADS2 ? count <= CUT_COUNT && (count & 3) == 0
                             : count == 4 && (prim == GP_TRIANGLE_STRIP || prim == GP_TRIANGLE_FAN);
}

// The quad of four converted vertices of l, in the order of prim.
static void cut_quad_get(const VtxLayout* l, int prim, const u8* verts, CutQuad* q)
{
    static const u8 orders[2][4] = { { 0, 1, 2, 3 }, { 0, 1, 3, 2 } };
    const u32 npos = l->pos3 ? 3 : 2;
    float most = 0.0f;
    u32 i, k, at;

    memset(q, 0, sizeof(*q));
    for (i = 0; i < 4; i++) {
        const u8* v = verts + orders[prim == GP_TRIANGLE_STRIP][i] * l->out_size;
        const u8 *p = v + l->attr[VA_POS].offset, *t = v + l->attr[VA_TEX0].offset;

        for (k = 0; k < npos; k++) {
            q->pos[i][k] = l->attr[VA_POS].type == VTX_F32 ? ((const float*) p)[k] : (float) ((const s16*) p)[k];
        }
        for (k = 0; k < 2; k++) {
            q->st[i][k] = l->attr[VA_TEX0].type == VTX_F32 ? ((const float*) t)[k] : (float) ((const s16*) t)[k];
        }
        for (k = 0, at = 0; k < 3; k++) {
            const u32 size = cut_more_size(l, cut_more[k]);

            if (size != 0) {
                memcpy(&q->more[i][at], v + l->attr[cut_more[k]].offset, size);
                at += (size + 3) / 4;
            }
        }
    }
    q->flat = q->level = true;
    for (k = 0; k < 3; k++) {
        const float a = q->pos[1][k] - q->pos[0][k], b = q->pos[3][k] - q->pos[0][k];
        const float off = fabsf(q->pos[2][k] - (q->pos[0][k] + a + b));

        most = fabsf(a) + fabsf(b);
        q->flat = q->flat && off <= most * 1e-6f;
        q->level = q->level && off == 0.0f && (a == 0.0f || b == 0.0f) && (k < 2 || most == 0.0f);
    }
    for (k = 0; k < 2; k++) {
        const float *t0 = q->st[0], *t1 = q->st[1], *t2 = q->st[2], *t3 = q->st[3];

        const float along = fabsf(t1[k] - t0[k]), down = fabsf(t3[k] - t0[k]), room = (along + down) * 1e-6f;

        q->axis[k] = along < down;
        q->flat = q->flat && (q->axis[k] ? along <= room && fabsf(t2[k] - t3[k]) <= room
                                         : down <= room && fabsf(t2[k] - t1[k]) <= room);
    }
    for (i = 1; i < 4; i++) {
        q->flat = q->flat && memcmp(q->more[i], q->more[0], sizeof(q->more[0])) == 0;
    }
    q->flat = q->flat && q->axis[0] != q->axis[1];
}

// What cut_quad and cut_mesh made, by what they made it from.
typedef struct CutKey {
    u16 cells[CUT_CELLS];
    float map[2][2];
    s16 size;
    u8 wrap[2];
    bool joined;
} CutKey;
// By the hash of the key, each in one of the CUT_WAYS places from there; the one that was drawn the longest ago makes room. The
// menus have more than 100 at each picture: with fewer places than that in one row, each was made again every time.
#define CUT_KEPT 512
#define CUT_WAYS 4
typedef struct CutKept {
    CutKey key;
    float saved; // the part of the quad left out
    u16 nverts, nidx; // of its mesh
    u32 used;    // a count that goes up with each quad, 0: free
} CutKept;
static CutKept cut_kept[CUT_KEPT] __attribute__((aligned(128)));
static CutMesh cut_meshes[CUT_KEPT];
static u32 cut_count;

// The parts of the quad to draw, or NULL when it is better whole: they would save less than 1/512 of the picture, or the RSX
// may read a level of the texture that the map does not have.
static const CutMesh* cut_parts(const CutQuad* q)
{
    const float picture = (float) efb->width * (float) efb->height;
    float at[4][2], w[4], lo[2], hi[2], area = 0.0f, whole = 1.0f, map[2][2], most = 0.0f, near, far;
    const CutMesh* m;
    CutKept* kept;
    CutKey key;
    int i, k, n;
    u32 set;

    // New vertices give the depths of the old ones only where all of those are the same.
    if (!q->flat || (memo.depth_test && !(q->level && cut.square))) {
        return NULL;
    }
    for (i = 0; i < 4; i++) {
        const float* p = q->pos[i];

        w[i] = cut.at[2][0] * p[0] + cut.at[2][1] * p[1] + cut.at[2][2] * p[2] + cut.at[2][3];
        // Behind the camera, or almost.
        if (!(w[i] > 1e-3f)) {
            return NULL;
        }
        for (k = 0; k < 2; k++) {
            at[i][k] = (cut.at[k][0] * p[0] + cut.at[k][1] * p[1] + cut.at[k][2] * p[2] + cut.at[k][3]) / w[i];
        }
    }
    near = far = w[0];
    lo[0] = hi[0] = at[0][0];
    lo[1] = hi[1] = at[0][1];
    for (i = 0; i < 4; i++) {
        const int j = (i + 1) & 3;

        area += at[i][0] * at[j][1] - at[j][0] * at[i][1];
        near = w[i] < near ? w[i] : near;
        far = w[i] > far ? w[i] : far;
        for (k = 0; k < 2; k++) {
            lo[k] = at[i][k] < lo[k] ? at[i][k] : lo[k];
            hi[k] = at[i][k] > hi[k] ? at[i][k] : hi[k];
        }
    }
    // As much of it is in the picture as of its box.
    area = fabsf(area) * 0.5f;
    for (k = 0; k < 2; k++) {
        const float size = (float) (k ? efb->height : efb->width), from = lo[k] > 0.0f ? lo[k] : 0.0f;
        const float to = hi[k] < size ? hi[k] : size;

        whole *= to > from ? (to - from) / (hi[k] - lo[k]) : 0.0f;
    }
    area *= whole;
    if (!(area * 512.0f > picture)) {
        return NULL;
    }
    for (k = 0; k < 2; k++) {
        map[k][0] = q->st[0][k] * cut.scale[k] + cut.add[k];
        map[k][1] = q->st[q->axis[k] ? 3 : 1][k] * cut.scale[k] + cut.add[k];
    }
    if (cut.e->levels > 1) {
        // The texels to a pixel along each side, and at its far end: below 2 the RSX reads the first two levels.
        for (i = 0; i < 4; i++) {
            const int j = (i + 1) & 3;
            const float dx = at[j][0] - at[i][0], dy = at[j][1] - at[i][1], pixels = dx * dx + dy * dy;

            k = q->axis[0] == (i & 1) ? 0 : 1;
            {
                const float texels = (map[k][1] - map[k][0]) * (float) (k ? cut.e->height : cut.e->width);

                most = texels * texels > most * pixels ? texels * texels / pixels : most;
            }
        }
        // Not for a quad seen from its edge, whose sides say little.
        if (!(most * (far / near) * (far / near) < 3.0f) ||
            area < 0.25f * whole * (hi[0] - lo[0]) * (hi[1] - lo[1])) {
            return NULL;
        }
    }
    // The same few are drawn at every picture. The size counts by its power of two only.
    memset(&key, 0, sizeof(key));
    memcpy(key.cells, cut.e->cells, sizeof(key.cells));
    memcpy(key.map, map, sizeof(key.map));
    memcpy(key.wrap, cut.wrap, sizeof(key.wrap));
    key.joined = !(q->level && cut.square);
    frexpf(area / whole, &n);
    key.size = (s16) n;
    set = hash_words((const u32*) &key, sizeof(key), 2166136261u);
    set = (set ^ set >> 16) % (CUT_KEPT / CUT_WAYS) * CUT_WAYS;
    for (kept = NULL, i = 0; i < CUT_WAYS; i++) {
        CutKept* c = &cut_kept[set + (u32) i];

        if (c->used != 0 && memcmp(&c->key, &key, sizeof(key)) == 0) {
            kept = c;
            break;
        }
    }
    if (kept == NULL) {
        CutRect r[CUT_RECTS];
        float share;

        kept = &cut_kept[set];
        for (i = 1; i < CUT_WAYS; i++) {
            kept = cut_kept[set + (u32) i].used < kept->used ? &cut_kept[set + (u32) i] : kept;
        }
        kept->key = key;
        n = cut_quad(key.cells, key.wrap, map[0], map[1], ldexpf(1.0f, key.size - 1), r, &share);
        m = &cut_meshes[kept - cut_kept];
        kept->saved = n < 0 || !cut_mesh(r, n, key.joined, (CutMesh*) m) ? 0.0f : 1.0f - share;
        kept->nverts = (u16) m->nverts;
        kept->nidx = (u16) m->nidx;
        stats.cut_made++;
    }
    kept->used = ++cut_count;
    if (!(area * kept->saved * 512.0f > picture && area * kept->saved > (float) kept->nverts * CUT_VERTEX)) {
        return NULL;
    }
    // Not in the cache, most often: cut_write needs all of it soon.
    m = &cut_meshes[kept - cut_kept];
    for (i = 0; i < kept->nverts; i += 16) {
        __builtin_prefetch(m->at[i]);
    }
    for (i = 0; i < kept->nidx; i += 64) {
        __builtin_prefetch(&m->idx[i]);
    }
    cut.nverts += kept->nverts;
    cut.nidx += kept->nidx;
    return m;
}

// The parts of n quads: how many of them are better without their clear ones.
static u32 cut_plan(const CutQuad* q, u32 n)
{
    u32 i, parts = 0;

    cut.nverts = cut.nidx = 0;
    // No more quads than cut_kept has ways: none takes the place of another.
    _Static_assert(CUT_QUADS <= CUT_WAYS, "the ways");
    for (i = 0; i < n; i++) {
        cut.parts[i] = cut_parts(&q[i]);
        if (cut.parts[i] != NULL) {
            parts++;
        } else {
            cut.nverts += 4;
            cut.nidx += 6;
        }
    }
    return parts;
}

typedef __vector float VecF;

// One half of a quad's vertices at the places (a, b), a from corner 0 to 1 and b from 0 to 3: exact at the corners, and alike
// wherever a value does not change along one of them.
static inline VecF cut_place(const VecF v[4], VecF a, VecF b)
{
    const VecF one = (VecF) vec_ctf(vec_splat_u32(1), 0);
    const __vector unsigned a_end = (__vector unsigned) vec_cmpeq(a, one), b_end = (__vector unsigned) vec_cmpeq(b, one);
    const VecF from = vec_sel(vec_madd(b, vec_sub(v[3], v[0]), v[0]), v[3], b_end);
    const VecF to = vec_sel(vec_madd(b, vec_sub(v[2], v[1]), v[1]), v[2], b_end);
    const VecF along = vec_sel(vec_sub(v[1], v[0]), vec_sub(v[2], v[3]), b_end);

    return vec_sel(vec_madd(a, along, from), to, a_end);
}

// Writes the quads of the last cut_plan, all its vertices and indices: out begins on a 16-byte line, and the first vertex there is number
// first of the draw.
static void cut_write(const CutQuad* q, u32 n, u8* out, u16* idx, u32 first)
{
    const u32 step = cut.to->out_size;
    const __vector unsigned moves = { 0xFFFFFFFF, 0, 0, 0 };
    u32 i, j, k;

    for (j = 0; j < n; j++, q++) {
        const CutMesh* m = cut.parts[j];
        float corner[4][12] __attribute__((aligned(16)));
        VecF v[3][4];

        for (i = 0; i < 4; i++) {
            float* to = corner[i];

            to[0] = q->pos[i][0];
            to[1] = q->pos[i][1];
            to[2] = q->pos[i][2];
            to[3] = q->st[i][0];
            to[4] = q->st[i][1];
            memcpy(to + 5, q->more[i], sizeof(q->more[i]));
            to[10] = to[11] = 0.0f;
        }
        for (i = 0; i < 4; i++) {
            for (k = 0; k < 3; k++) {
                v[k][i] = vec_ld(0, corner[i] + 4 * k);
            }
        }
        if (m == NULL) {
            static const u8 order[6] = { 0, 1, 2, 0, 2, 3 };

            for (i = 0; i < 4; i++, out += step) {
                for (k = 0; k < step / 16; k++) {
                    vec_st(v[k][i], 0, (float*) out + 4 * k);
                }
            }
            for (i = 0; i < 6; i++) {
                *idx++ = (u16) (first + order[i]);
            }
            first += 4;
        } else {
            // The mesh is laid along s and t; where s changes from corner 0 to 3 its triangles turn the other way.
            const bool turned = q->axis[0];
            const u32 second = turned ? 2 : 1, third = turned ? 1 : 2;

            for (i = 0; i < m->nverts; i++, out += step) {
                const VecF two = vec_ld(0, m->at[i & ~1u]), at = i & 1 ? vec_mergel(two, two) : vec_mergeh(two, two);
                const VecF x = vec_mergeh(at, at), y = vec_mergel(at, at);

                vec_st(cut_place(v[0], turned ? y : x, turned ? x : y), 0, (float*) out);
                // The rest is one value all over the quad, but for t.
                vec_st(vec_sel(v[1][0], cut_place(v[1], turned ? y : x, turned ? x : y), moves), 16, (float*) out);
                if (step > 32) {
                    vec_st(v[2][0], 32, (float*) out);
                }
            }
            for (i = 0; i < m->nidx; i += 3, idx += 3) {
                idx[0] = (u16) (first + m->idx[i]);
                idx[1] = (u16) (first + m->idx[i + second]);
                idx[2] = (u16) (first + m->idx[i + third]);
            }
            first += m->nverts;
        }
    }
}

static bool batch_open(const GpState* s, const VtxLayout* l, int vat, u32 count, u32 family, u32 nidx)
{
    const u32 room = count + (cut.on ? CUT_VERTS : 0);

    batch.base = dev_ring_reserve(room * l->out_size + 16 + (nidx + (cut.on ? room * 3 : 0)) * 2, &batch.avail, &batch.io);
    if (batch.base == NULL) {
        return false;
    }
    batch.open = true;
    batch.family = family;
    batch.writes = s->writes;
    batch.vat = vat;
    batch.l = l;
    batch.verts = 0;
    batch.nidx = 0;
    return true;
}

// Adds the quads of the last cut_plan to the open batch. False when they do not fit.
static bool batch_put(const CutQuad* q, u32 n, u32 first)
{
    const u32 size = batch.l->out_size, verts = first + cut.nverts, total = batch.nidx + cut.nidx;

    if (verts > BATCH_VERTICES || total > BATCH_INDICES || verts * size + total * 2 > batch.avail) {
        return false;
    }
    if (cut.nidx != 0) {
        ring_clear(batch.base + first * size, cut.nverts * size);
        cut_write(q, n, batch.base + first * size, batch_idx + batch.nidx, first);
        batch.verts = verts;
        batch.nidx = total;
    }
    return true;
}

// False when the draw does not fit in the open batch.
static bool batch_add(const GpState* s, int prim, u32 count, const u8* data, u32 nidx)
{
    // The SPU writes whole 16-byte lines: each draw's vertices start on one, the vertices between go unused.
    u32 first = vx_align(batch.verts, batch.l->out_size), verts = first + count, total = batch.nidx + nidx;
    u8* out = batch.base + first * batch.l->out_size;

    if (cut.on) {
        static u8 in[CUT_COUNT * 64];
        CutQuad q[CUT_QUADS];
        u32 i;

        if (!vtx_convert(cut.from, s, data, count, in)) {
            stats.dropped_draws++;
            return true;
        }
        for (i = 0; i < count; i += 4) {
            cut_quad_get(cut.from, prim, in + i * cut.from->out_size, &q[i / 4]);
        }
        i = cut_plan(q, count / 4);
        if (!batch_put(q, count / 4, first)) {
            return false;
        }
        stats.cut_quads += i;
        return true;
    }
    if (verts > BATCH_VERTICES || total > BATCH_INDICES ||
        ((verts * batch.l->out_size + 15) & ~15u) + total * 2 > batch.avail) {
        return false;
    }
    if (!vx_submit(batch.l, s, data, count, out) && !vtx_convert(batch.l, s, data, count, out)) {
        stats.dropped_draws++;
        return true;
    }
    list_put_indices(batch_idx + batch.nidx, prim, first, count);
    batch.verts = verts;
    batch.nidx = total;
    return true;
}

// A draw too large for a batch, as it is.
static void draw_direct(const GpState* s, const VtxLayout* l, int prim, u32 count, const u8* data)
{
    u32 io;
    u8* out = dev_ring_alloc(count * l->out_size, &io);

    if (out == NULL || !vtx_convert(l, s, data, count, out)) {
        stats.dropped_draws++;
        return;
    }
    bind_attribs(l, io);
    issue(false, prim_type(prim), 0, count);
    after_rsx_draw(false);
}


// The time of the draws' phases, from one draw in DRAW_SAMPLE: reading the time base in each costs more than it tells.
// The time is 0 in the others.
#define DRAW_SAMPLE 7

static inline uint64_t draw_timed(void)
{
    static u32 next;

    if (next-- != 0) {
        return 0;
    }
    next = DRAW_SAMPLE - 1;
    return ps3_prof_now();
}

static inline void draw_lap(int p, uint64_t* t)
{
    if (*t != 0) {
        uint64_t now = ps3_prof_now();

        ps3_prof.ticks[p] += (now - *t) * DRAW_SAMPLE;
        *t = now;
    }
}

// The layout of VAT vat under the current VCD, kept while VCD and VAT stay.
static VtxLayout* current_layout(const GpState* s, int vat)
{
    if (!memo.layout_ok || memo.layout_cp != s->cp_gen || memo.layout_vat != vat) {
        memo.layout = get_layout(s, vat);
        memo.layout_cp = s->cp_gen;
        memo.layout_vat = vat;
        memo.layout_ok = true;
        memo.consts_ok = false;
    }
    return memo.layout;
}

// The RSX state of a draw that does not join the open batch: programs, raster state, constants, textures. Its
// layout, or NULL when the draw is not drawn (the caller counts it as dropped).
// The texcoord offsets of a point or line draw, for the TEV config: TCO_* << 16 | the divisor << 8 | the texcoords
// that take it (SU_SSIZE point and line offset bits). 0 when none.
static u32 tex_offsets(const GpState* s, int prim)
{
    static const u8 divisor[8] = { 0, 16, 8, 4, 2, 1, 1, 1 };
    u32 lp = s->bp[0x22], kind, d, mask = 0, bit, i;

    if (prim == GP_POINTS) {
        kind = TCO_POINT;
        d = divisor[(lp >> 19) & 7];
        bit = 19;
    } else if (prim == GP_LINES || prim == GP_LINE_STRIP) {
        kind = TCO_LINE;
        d = divisor[(lp >> 16) & 7];
        bit = 18;
    } else {
        return 0;
    }
    for (i = 0; i < 8; i++) {
        mask |= ((s->bp[0x30 + 2 * i] >> bit) & 1) << i;
    }
    return d == 0 || mask == 0 ? 0 : kind << 16 | d << 8 | mask;
}

// The col_one (VcEntry) of the vertices the next draw_setup is for: 0 where they are not known beforehand.
static u32 draw_col_one;

// The words of fp_alpha's from that tev_alpha_one reads for cfg: 0 to 15 the constants, 16 to 19 the registers' alpha.
// Values the config has itself go with the program.
static u32 alpha_need(const TevConfig* cfg)
{
    u32 need = ALPHA_KNOWN;
    int i, k;

    for (i = 0; i < 4; i++) {
        if (cfg->rin[i] >= 0) {
            need |= 1u << (16 + i);
        }
    }
    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];
        const u8 sel[4] = { st->alp.a, st->alp.b, st->alp.c, st->alp.d };

        for (k = 0; k < 4; k++) {
            if (sel[k] == CA_RASA) {
                need |= ALPHA_RAS;
            } else if (sel[k] == CA_TEXA) {
                need |= ALPHA_TEX;
            } else if (sel[k] == CA_KONST && st->kasel >= 0x10 && cfg->kin[st->kasel & 3] >= 0) {
                need |= 1u << (4 * (st->kasel & 3) + ((st->kasel - 0x10) >> 2));
            }
        }
    }
    return need;
}

// The alphas a program starts from, for tev_alpha_one and tev_alpha_zero.
static void alpha_inputs(const GpState* s, const TevConfig* cfg, float konst[4][4], float reg[4], float ras[2])
{
    const u32* x = s->xf_regs;
    int i;

    for (i = 0; i < 4; i++) {
        memcpy(konst[i], cfg->kin[i] >= 0 ? memo.tev[i] : cfg->kval[i], sizeof(konst[i]));
        reg[i] = cfg->rin[i] >= 0 ? memo.tev[4 + i][3] : cfg->reg[i][3];
    }
    for (i = 0; i < 2; i++) {
        ras[i] = TEV_VARIES;
        if ((u32) i < (x[0x09] & 3) && !(x[0x10 + i] & 2)) {
            if (!(x[0x10 + i] & 1)) {
                ras[i] = (float) (x[0x0C + i] & 0xFF) / 255.0f;
            } else if ((draw_col_one >> i) & 1) {
                ras[i] = 1.0f;
            }
        }
    }
}

// Whether the draw's program gives an alpha of 1 at every pixel. The colour channels count only without lights.
// Whether this draw_setup asked program_alpha_one.
static bool alpha_asked;

static bool program_alpha_one(const GpState* s, const FpEntry* f)
{
    const u32* x = s->xf_regs;
    const TevConfig* cfg = &f->cfg;
    float konst[4][4], reg[4], ras[2];
    u32 need = fp_alpha[f - fp_cache].need, differs = 0, left, *was = fp_alpha[f - fp_cache].from;
    bool one;
    int i;

    alpha_asked = true;
    if (need == 0) {
        need = alpha_need(cfg);
        fp_alpha[f - fp_cache].need = need;
        differs = 1;
    }
    // As words, in place: a word just stored is not read again.
    for (left = need & 0xFFFFF; left != 0; left &= left - 1) {
        u32 v;

        i = __builtin_ctz(left);
        v = ((const u32*) (i < 16 ? memo.tev[i >> 2] : memo.tev[i - 12]))[i < 16 ? i & 3 : 3];
        differs |= v ^ was[i];
        was[i] = v;
    }
    if (need & ALPHA_RAS) {
        const u32 v[6] = { x[0x09] & 3, x[0x0C] & 0xFF, x[0x0D] & 0xFF, x[0x10] & 3, x[0x11] & 3, draw_col_one };

        for (i = 0; i < 6; i++) {
            differs |= v[i] ^ was[20 + i];
            was[20 + i] = v[i];
        }
    }
    if (need & ALPHA_TEX) {
        differs |= memo.tex_opaque ^ was[26];
        was[26] = memo.tex_opaque;
    }
#ifndef GX_ALPHA_CHECK
    if (differs == 0) {
        return fp_alpha[f - fp_cache].known;
    }
#endif
    ps3_prof.alphas++;
    alpha_inputs(s, cfg, konst, reg, ras);
    one = tev_alpha_one(cfg, konst, reg, ras, memo.tex_opaque);
#ifdef GX_ALPHA_CHECK
    {
        // Check build: the kept answer is the one the config gives.
        static u32 kept, errors;

        if (differs == 0) {
            errors += fp_alpha[f - fp_cache].known != one;
            if (++kept % 50000 == 0) {
                ps3_log("alpha check: %u kept, %u differ\n", kept, errors);
            }
        }
    }
#endif
    fp_alpha[f - fp_cache].known = one;
    return one;
}

// Whether draw_setup gave no layout as the draw's own state lets nothing show, not for a fault.
static bool draw_hidden;

static void not_drawn(u32 draws)
{
    if (draw_hidden) {
        stats.hidden_draws += draws;
    } else {
        stats.dropped_draws += draws;
    }
}

static void pass_quad(const DevTarget* dst, const DevTexture* src, float u0, float v0, float u1, float v1, const FpEntry* fp,
                      u32 x, u32 y, u32 w, u32 h, u32 func, float z);

// GX_RSX_CALM. Big Blue draws the light that ripples on its water twice, over nearly the same pixels: behind the scenery
// without depths, then in front of it with depths. With four samples that is up to 4 ms of the RSX's time. The first is left out
// where the picture before had the second, a draw of as many vertices, and that has twice its light (DST_TWICE) if one was.
#define RIPPLES 8
static struct {
    u16 count[2][RIPPLES]; // vertices of the second draws, in the picture before and in this one
    u16 out[RIPPLES]; // and of the first ones left out in this one
    u32 n[2], nout, frame;
} ripples;
enum { CALM_NO, CALM_OUT, CALM_TWICE };

static int calm(u32 count)
{
    u32 i;

    const TevComb* last = &memo.f->cfg.st[memo.f->cfg.nstages - 1].col;

    if (!(ways & GX_RSX_CALM) || memo.nind == 0 || memo.dst_mode == DST_TWO_PASSES || memo.dst_mode == DST_ONE_PASS || last->dest != 0 ||
        last->op >= TO_GT || last->scale > TS_2 || !memo.blend_on || (memo.blend_src != DEV_ONE && memo.blend_src != DEV_SRC_ALPHA) || memo.blend_dst != DEV_ONE ||
        memo.blend_eq != DEV_EQ_ADD || !memo.depth_test) {
        return CALM_NO;
    }
    if (ripples.frame != gx_frame) {
        ripples.frame = gx_frame;
        memcpy(ripples.count[0], ripples.count[1], sizeof(ripples.count[0]));
        ripples.n[0] = ripples.n[1];
        ripples.n[1] = 0;
        ripples.nout = 0;
    }
    if (memo.depth_write) {
        if (ripples.n[1] < RIPPLES) {
            ripples.count[1][ripples.n[1]++] = (u16) count;
        }
        for (i = 0; i < ripples.nout; i++) {
            if (ripples.out[i] == count) {
                ripples.out[i] = ripples.out[--ripples.nout];
                return CALM_TWICE;
            }
        }
        return CALM_NO;
    }
    for (i = 0; i < ripples.n[0] && ripples.nout < RIPPLES; i++) {
        if (ripples.count[0][i] == count) {
            ripples.out[ripples.nout++] = (u16) count;
            return CALM_OUT;
        }
    }
    return CALM_NO;
}

// Whether the draw only adds its colour to the picture, as it is. Where that is 0, a third of Fire Field's layers of flame,
// the RSX would read and write the picture for nothing, with several samples in all of them: the program drops such pixels.
// The look, not the GameCube's exact result: there such a pixel can still add an alpha, and the machines' shadows leave out
// what has a full one, so a flame's black corners took them away.
// Not for one sample: there two more instructions for each pixel cost more. Nor for ripples, which are nowhere black. set_alpha_test does it for layers by their alpha.
static bool adds_some(const FpEntry* f)
{
    return multi.on && !veil.on && memo.nind == 0 && (ways & GX_RSX_SOME) && memo.blend_on && !memo.depth_write && memo.blend_dst == DEV_ONE &&
           (memo.dst_mode == DST_BLENDED || (memo.dst_mode == DST_OFF && memo.blend_src == DEV_ONE)) &&
           !f->depth && f->cfg.st[f->cfg.nstages - 1].col.clamp;
}

// Vertex work, of which part: PROF_VTX_*.
static inline void draw_lap_vtx(int part, uint64_t* t)
{
    const uint64_t began = *t;

    draw_lap(PROF_DRAW_VTX, t);
    ps3_prof.ticks[part] += (*t - began) * DRAW_SAMPLE;
}

// Setups that were seen before. The command reader's SPU adds up a hash of all registers that a draw's programs, values, textures
// and raster state come from (fespu.c, OP_PS3_SETUP), and sends it before each display list. Nineteen lists in twenty have the
// registers of an earlier one: what draw_setup made of them is here, and goes to the RSX without reading them. Matrices and lights
// are not in the hash; update_constants sends those. Nor are the TEV's colours, which change too often: setup_replay reads them.
#define SETUP_SETS 2048 // of two
#define MEMO_DRAW_AT __builtin_offsetof(__typeof__(memo), dst_mode)
#define MEMO_DRAW_WORDS ((__builtin_offsetof(__typeof__(memo), tex_gen) - MEMO_DRAW_AT) / 4)
#define MEMO_DRAW ((u32*) ((u8*) &memo + MEMO_DRAW_AT))

// What else a setup depends on.
typedef struct SetupMode {
    const EfbSize* efb;
    u32 ways, rest, ab, epoch;
} SetupMode;

typedef struct Setup {
    u32 key[2]; // 0: none
    const VtxLayout* l;
    u32 col_one;
    SetupMode mode;
    const FpEntry *f, *use;
    VpEntry* v;
    u32 mask, opaque;
    u32 tex_gen, tluts; // what the textures were found with
    int most; // bind_textures
    int box[4]; // of the EFB, for efb_touch
    bool even, solid;
    bool one_known, one; // program_alpha_one was asked, and its answer
    u8 ntex;
    DevRaster ras;
    u32 draw[MEMO_DRAW_WORDS];
    u32 fog_xf[FOG_XF];
    float fog[2][4]; // the rows 8 and 9 of the TEV's values
    struct {
        TexEntry* e;
        DevTexture d;
        u8 unit, samples;
    } tex[8];
} __attribute__((aligned(128))) Setup;

static Setup setups[SETUP_SETS][2];
// The hash's first words, apart: a look at both of a set is one at one line.
static u32 setup_tags[SETUP_SETS][2];
static u8 setup_old[SETUP_SETS]; // which one goes next
static void setup_mode(SetupMode* m)
{
    m->efb = efb;
    m->ways = ways;
    m->rest = (u32) aniso | (u32) multi.on << 8 | (u32) multi.adapt << 9 | (u32) multi.samples << 12 | (u32) multi.across << 16 |
              (u32) multi.down << 20;
    m->ab = draw_ab;
    m->epoch = setup_epoch;
}

static inline bool setup_mode_same(const SetupMode* a, const SetupMode* b)
{
    return a->efb == b->efb && ((a->ways ^ b->ways) | (a->rest ^ b->rest) | (a->ab ^ b->ab) | (a->epoch ^ b->epoch)) == 0;
}

// Where it is, or is to be.
static inline Setup* setup_at(const u32 key[2])
{
    const u32 set = key[1] % SETUP_SETS;

    return &setups[set][setup_tags[set][0] == key[0] ? 0 : setup_tags[set][1] == key[0] ? 1 : setup_old[set]];
}

// Whether a program has some of the TEV's colours in its code: then they say which program it is.
static bool setup_colors_inside(const TevConfig* cfg)
{
    const u32 konst = tev_konst_read(cfg), regs = tev_regs_read(cfg);
    int i;

    for (i = 0; i < 4; i++) {
        if ((((konst >> i) & 1) && cfg->kin[i] < 0) || (((regs >> i) & 1) && cfg->rin[i] < 0)) {
            return true;
        }
    }
    return false;
}

static inline bool tex_same(const DevTexture* a, const DevTexture* b)
{
    const u32 *p = (const u32*) a, *q = (const u32*) b;
    u32 i, differs = 0;

    _Static_assert(sizeof(DevTexture) % 4 == 0, "whole words");
    for (i = 0; i < sizeof(DevTexture) / 4; i++) {
        differs |= p[i] ^ q[i];
    }
    return differs == 0;
}

static void setup_textures(Setup* e)
{
    u32 left;

    e->ntex = 0;
    for (left = e->f->units; left != 0; left &= left - 1) {
        const int i = __builtin_ctz(left);

        e->tex[e->ntex].e = tex_memo[i].e;
        e->tex[e->ntex].d = tex_memo[i].d;
        e->tex[e->ntex].unit = (u8) i;
        e->tex[e->ntex].samples = bound_aniso[i];
        e->ntex++;
    }
    e->tex_gen = tex_gen_now;
    e->tluts = tlut_loads;
}

// After a whole draw_setup, before the draw.
static void setup_keep(const GpState* s, const u32 key[2], const SetupMode* mode, const VtxLayout* l, const FpEntry* use, int most)
{
    const u32 set = key[1] % SETUP_SETS;
    Setup* e = setup_at(key);
    u32 left;

    // Indirect texturing counts its draws (calm), and its registers are not in the hash.
    if (memo.nind != 0 || !textures_bound || mode->epoch != setup_epoch || setup_colors_inside(&memo.f->cfg)) {
        return;
    }
    for (left = memo.f->units; left != 0; left &= left - 1) {
        if (tex_memo[__builtin_ctz(left)].e == NULL) {
            return;
        }
    }
    e->l = l;
    e->col_one = draw_col_one;
    e->mode = *mode;
    e->f = memo.f;
    e->use = use;
    e->v = memo.v;
    e->mask = memo.tev_mask;
    e->opaque = memo.tex_opaque;
    e->most = most;
    memcpy(e->box, state_box, sizeof(e->box));
    e->even = !(s->bp[0x40] & 1) || (s->bp[0x40] & 0x1E) == 7 << 1;
    e->solid = memo.blend_off;
    e->ras = ras;
    memcpy(e->draw, MEMO_DRAW, sizeof(e->draw));
    memcpy(e->fog_xf, memo.fog_xf, sizeof(e->fog_xf));
    memcpy(e->fog, memo.tev[8], sizeof(e->fog));
    e->one_known = alpha_asked;
    e->one = alpha_asked && fp_alpha[memo.f - fp_cache].known;
    setup_textures(e);
    setup_tags[set][e - setups[set]] = key[0];
    setup_old[set] = (u8) (e == &setups[set][0]);
    e->key[0] = key[0];
    e->key[1] = key[1];
    ps3_prof.setups_kept++;
}

// Whether the textures of e are still those of its registers, after another look where something may have changed.
static bool setup_textures_hold(const GpState* s, Setup* e)
{
    bool hold = e->tex_gen == tex_gen_now && e->tluts == tlut_loads;
    u32 opaque = 0, i;

    for (i = 0; i < e->ntex && hold; i++) {
        hold = tex_current(e->tex[i].e);
    }
    if (!hold) {
        bind_textures(s, e->f->units, e->f->bent, e->most);
        memo.tex_ok = false;
        if (!textures_bound || e->mode.epoch != setup_epoch) {
            return false;
        }
        for (i = 0; i < e->ntex; i++) {
            if (tex_memo[e->tex[i].unit].e == NULL) {
                return false;
            }
        }
        setup_textures(e);
    }
    for (i = 0; i < e->ntex; i++) {
        opaque |= (u32) e->tex[i].e->opaque << e->tex[i].unit;
    }
    return opaque == e->opaque;
}

// The draw's setup from e. False: nothing but textures was done, and draw_setup has to do it all.
static bool setup_replay(GpState* s, Setup* e, const VtxLayout* l)
{
    const u32 sizes = memo.state_ok ? memo.state_src[2] : ~0u;
    const bool all = !textures_bound;
    const u32 sooner = lean_for(s);
    u32 i;

    if (!setup_textures_hold(s, e)) {
        return false;
    }
    // The TEV's values: the fog's from before, the colours from the registers.
    if (memo.tev_mask != e->mask) {
        memset(memo.tev, 0, sizeof(memo.tev));
        memo.tev_mask = e->mask;
        memo.tev_raw_ok = 0;
        memo.tev_new = (u16) e->mask;
    }
    if (e->mask & 0x300) {
        memcpy(memo.tev[8], e->fog, sizeof(e->fog));
        memcpy(memo.fog_raw, &s->bp[0xEE], sizeof(memo.fog_raw));
        memo.tev_raw_ok |= 0x100;
        memo.tev_new |= e->mask & 0x300;
    }
    memcpy(memo.fog_xf, e->fog_xf, sizeof(memo.fog_xf));
    tev_values(s, e->mask);
    memo.consts_ok = false;
    memo.tex_opaque = e->opaque;
    if (e->one_known && (fp_alpha[e->f - fp_cache].need & 0xFFFFF) != 0 && program_alpha_one(s, e->f) != e->one) {
        memo.tev_ok = memo.tex_ok = false;
        return false;
    }
    // The textures.
    for (i = 0; i < e->ntex; i++) {
        const int unit = e->tex[i].unit;
        TexEntry* const te = e->tex[i].e;
        const DevTexture* const d = &e->tex[i].d;
        const u8 samples = (u8) ((e->tex[i].samples & ((1 << LEAN_SHIFT) - 1)) | (d->levels > 1 ? sooner << LEAN_SHIFT : 0));

        te->frame = frame;
        if (!all && bound[unit] == te && bound_aniso[unit] == samples && tex_memo[unit].e == te && tex_same(&tex_memo[unit].d, d)) {
            continue;
        }
        if (te->efb && copies_unread) {
            dev_barrier();
            copies_unread = false;
        }
        texture_as(unit, d, samples);
        tex_bind(unit, te);
        bound_aniso[unit] = samples;
        tex_memo[unit].d = *d;
        tex_memo[unit].e = te;
        tex_memo[unit].tlut_loads = tlut_loads;
        {
            int k;

            for (k = 0; k < 5; k++) {
                tex_memo[unit].regs[k] = tex_reg(s, unit, k);
            }
        }
    }
    textures_bound = true;
    memo.tex_used = e->f->units;
    memo.tex_ok = false;
    memo.f = e->f;
    memo.nind = 0;
    memo.tev_gen = s->tev_gen;
    memo.tev_tco = 0;
    memo.tev_ok = true;
    memo.v = e->v;
    memo.vp_ok = true;
    memo.vp_xf = s->xf_gen;
    memo.vp_attrs = l->attrs;
    memo.vp_pos3 = l->pos3;
    memo.vp_tev = e->mask;
    memo.vp_nospec = (draw_ab & 2048) != 0;
    memo.vp_olddepth = (draw_ab & 4194304) != 0;
    // The raster state, as apply_state has it.
    bare.deep |= !e->even;
    if (!efb_bound) {
        dev_target(&efb_target);
        efb_bound = true;
    }
    efb_touch(e->box[0], e->box[1], e->box[2], e->box[3]);
    wipes_due(e->box[0], e->box[1], e->box[2], e->box[3]);
    dev_raster(&e->ras);
    ras = e->ras;
    for (i = 0; i < MEMO_DRAW_WORDS; i++) {
        MEMO_DRAW[i] = e->draw[i];
    }
    state_save(s);
    // The sizes of lines and points did not go out.
    memo.state_src[2] = sizes;
    memo.state_gen = s->raster_gen;
    memo.state_pass = true;
    memo.state_olddepth = memo.vp_olddepth;
    memo.state_ok = sizes == s->bp[0x22];
    return true;
}

#ifdef GX_SETUP_CHECK
// Check build (host): after a setup from setup_replay, draw_setup does it all again, which must give the same.
static struct {
    bool on;
    const FpEntry *f, *use;
    const VpEntry* v;
    u32 draw[MEMO_DRAW_WORDS], mask, opaque, used;
    float tev[XF_TEV_CONSTS][4], vc[C_COUNT][4];
    u8 raster[256];
    const TexEntry* tex[8];
    u8 samples[8];
    DevTexture d[8];
} seen;

static void setup_check_take(void)
{
    u32 left;

    seen.on = true;
    seen.f = memo.f;
    seen.use = fp_current;
    seen.v = vp_current;
    seen.mask = memo.tev_mask;
    seen.opaque = memo.tex_opaque;
    seen.used = memo.tex_used;
    memcpy(seen.draw, MEMO_DRAW, sizeof(seen.draw));
    memcpy(seen.tev, memo.tev, sizeof(seen.tev));
    memcpy(seen.vc, vc, sizeof(seen.vc));
    memset(seen.raster, 0, sizeof(seen.raster));
    dev_debug_raster(seen.raster, sizeof(seen.raster));
    for (left = memo.tex_used; left != 0; left &= left - 1) {
        const int i = __builtin_ctz(left);

        seen.tex[i] = bound[i];
        seen.samples[i] = bound_aniso[i];
        seen.d[i] = tex_memo[i].d;
    }
    memo.tev_ok = memo.vp_ok = memo.state_ok = memo.tex_ok = memo.consts_ok = textures_bound = false;
    memo.tev_raw_ok = 0;
}

static void setup_check_same(void)
{
    static u32 checks, errors;
    u8 raster[256] = { 0 };
    u32 left, wrong = 0;

    seen.on = false;
    dev_debug_raster(raster, sizeof(raster));
    wrong |= (u32) (seen.f != memo.f) | (u32) (seen.use != fp_current) << 1 | (u32) (seen.v != vp_current) << 2 |
             (u32) (seen.mask != memo.tev_mask) << 3 | (u32) (seen.opaque != memo.tex_opaque) << 4 |
             (u32) (seen.used != memo.tex_used) << 5 | (u32) (memcmp(seen.draw, MEMO_DRAW, sizeof(seen.draw)) != 0) << 6 |
             (u32) (memcmp(seen.tev, memo.tev, sizeof(seen.tev)) != 0) << 7 | (u32) (memcmp(seen.vc, vc, sizeof(seen.vc)) != 0) << 8 |
             (u32) (memcmp(seen.raster, raster, sizeof(raster)) != 0) << 9;
    for (left = memo.tex_used; left != 0; left &= left - 1) {
        const int i = __builtin_ctz(left);

        wrong |= (u32) (seen.tex[i] != bound[i] || seen.samples[i] != bound_aniso[i] || !tex_same(&seen.d[i], &tex_memo[i].d)) << 10;
    }
    checks++;
    if (wrong != 0 && errors++ < 40) {
        u32 i;

        ps3_log("setup check: draw %u differs: %#x\n", stats.draws, wrong);
        for (i = 0; i < MEMO_DRAW_WORDS; i++) {
            if (seen.draw[i] != MEMO_DRAW[i]) {
                ps3_log("setup check:   word %u of the state: %08x against %08x\n", i, seen.draw[i], MEMO_DRAW[i]);
            }
        }
        for (i = 0; i < sizeof(raster); i++) {
            if (seen.raster[i] != raster[i]) {
                ps3_log("setup check:   byte %u of the raster state: %02x against %02x\n", i, seen.raster[i], raster[i]);
            }
        }
    }
    if (checks % 20000 == 0) {
        ps3_log("setup check: %u setups, %u differ; %u kept\n", checks, errors, ps3_prof.setups_kept);
    }
}
#endif

// The hash for the next draw_setup, 0: none (OP_PS3_SETUP).
static u32 draw_key[2];

static const VtxLayout* draw_setup(GpState* s, int prim, int vat, u32 count, uint64_t* t)
{
    const u32 known[2] = { draw_key[0], draw_key[1] };
    bool keep = false;
    SetupMode mode;
    VtxLayout* l;
    const FpEntry* f;
    VpEntry* v;
    XfKey key;
    bool some;
    int still;
    u32 numtexgens = s->xf_regs[0x3F] & 0xF, stamp, tex_ab, tco;
    bool tev_hit, tex_hit, reused = true, nospec, olddepth, soft;
    int i;

    draw_ab = ps3_diag.gx_ab;
    draw_hidden = false;
    deep_draws += !(s->xf_regs[0x26] & 1);

    l = current_layout(s, vat);
    if (!(l->attrs & (1u << VA_POS))) {
        return NULL;
    }
    if (((s->bp[0x00] >> 14) & 3) == 3 && prim <= 4) {
        draw_hidden = true;
        return NULL;
    }
    if ((known[0] | known[1]) != 0 && prim <= GP_TRIANGLE_FAN && !veil.on && !bare.on && !bare.may && !glow.drop) {
        Setup* const e = setup_at(known);

        setup_mode(&mode);
        keep = true;
        if (e->key[0] == known[0] && e->key[1] == known[1] && e->l == l && e->col_one == draw_col_one && setup_mode_same(&e->mode, &mode) &&
            setup_replay(s, e, l)) {
            ps3_prof.setups_known++;
            draw_lap(PROF_DRAW_STATE, t);
            ps3_diag_at.gp_site = "draw: constants";
            update_constants(s, l, memo.tev, memo.tev_mask);
            draw_lap(PROF_DRAW_CONST, t);
            stats.solid_draws += e->solid;
            use_vp(e->v);
            use_fp(e->use);
            dev_point_sprite(false);
            draw_lap_vtx(PROF_VTX_PROG, t);
#ifdef GX_SETUP_CHECK
            setup_check_take();
            keep = false;
#else
            return l;
#endif
        } else {
            // All of the raster state, for setup_keep.
            memo.state_ok = false;
            alpha_asked = false;
        }
    }
    numtexgens = numtexgens > 8 ? 8 : numtexgens;
    ps3_diag_at.gp_site = "draw: TEV";
    tco = tex_offsets(s, prim);
    tev_hit = memo.tev_ok && memo.tev_gen == s->tev_gen && memo.tev_tco == tco && ind_same(s) && fog_same(s);
    if (!tev_hit) {
        reused = false;
        tev_setup(s, numtexgens, tco);
    }
#ifdef GX_TEV_CHECK
    if (memo.tev_ok) {
        tev_check(s, numtexgens, tco);
    }
#endif
    f = memo.f;
    draw_lap(PROF_DRAW_TEV, t);
    ps3_diag_at.gp_site = "draw: XF";
    nospec = (draw_ab & 2048) != 0;
    olddepth = (draw_ab & 4194304) != 0;
    if (!memo.vp_ok || memo.vp_xf != s->xf_gen || memo.vp_attrs != l->attrs || memo.vp_pos3 != l->pos3 ||
        memo.vp_tev != memo.tev_mask || memo.vp_nospec != nospec || memo.vp_olddepth != olddepth) {
        reused = false;
        xf_make_key(s, l->attrs, l->pos3, memo.tev_mask, &key);
        key.old_depth = olddepth;
        if (nospec) {
            // A/B: specular channels (attenuation on, spot off) light nothing and give their ambient colour.
            for (i = 0; i < 4; i++) {
                if (((key.chan[i] >> 9) & 3) == 1) {
                    key.chan[i] &= ~0x783Cu;
                }
            }
        }
        memo.v = vp_get(&key);
        memo.vp_ok = memo.v != NULL;
        memo.vp_xf = s->xf_gen;
        memo.vp_attrs = l->attrs;
        memo.vp_pos3 = l->pos3;
        memo.vp_tev = memo.tev_mask;
        memo.vp_nospec = nospec;
        memo.vp_olddepth = olddepth;
    }
    v = memo.v;
    draw_lap(PROF_DRAW_XF, t);
    ps3_diag_at.gp_site = "draw: state";
    if (f == NULL || v == NULL) {
        return NULL;
    }
    // The viewport's depth follows the program's depth output (apply_state). Other BP or XF writes keep the state.
    if (!memo.state_ok || memo.state_olddepth != olddepth ||
        ((memo.state_gen != s->raster_gen || memo.state_src[16] != (draw_ab & 524288)) && !state_same(s))) {
        reused = false;
        memo.state_pass = apply_state(s);
        state_save(s);
        memo.state_olddepth = olddepth;
        memo.state_ok = true;
    }
#ifdef GX_STATE_CHECK
    else {
        state_check(s);
    }
#endif
    memo.state_gen = s->raster_gen;
    still = calm(count);
    if (!memo.state_pass || still == CALM_OUT) {
        draw_hidden = true;
        return NULL;
    }
    if (reused) {
        ps3_prof.state_reuses++;
    }
    draw_lap(PROF_DRAW_STATE, t);
    ps3_diag_at.gp_site = "draw: constants";
    update_constants(s, l, memo.tev, memo.tev_mask);
    draw_lap(PROF_DRAW_CONST, t);
    ps3_diag_at.gp_site = "draw: programs and textures";
    // The textures are checked again after a write to their registers, a TLUT load or a memory write
    // (bind_textures).
    stamp = ps3_mem_stamp();
    tex_ab = draw_ab & (256 | 262144);
    // Layers that only add light, as Fire Field's falls of lava: soft, often many deep and seen from the side, where 16X
    // costs the RSX the most and shows the least.
    soft = aniso > SOFT_ANISO && (adds_light(s) || (multi.adapt && multi.samples == 2 && seen_through(s)));
    tex_ab |= (soft ? 1u << 31 : 0) | lean_for(s) << 24;
    tex_hit = memo.tex_ok && textures_bound && memo.tex_stamp == stamp && memo.tex_tluts == tlut_loads &&
              memo.tex_ab == tex_ab && (memo.tex_gen == s->tex_gen || tex_regs_same(s));
#ifdef GX_TCACHE_CHECK
    {
        // Check build: the textures bind at each draw; where the memo keeps them, nothing may change.
        static u32 kept, errors;
        const TexEntry* was[8];
        u32 binds = tex_binds;

        memcpy(was, bound, sizeof(was));
        bind_textures(s, f->units, f->bent, soft ? SOFT_ANISO : 16);
        memo.tex_used = f->units;
        if (tex_hit && (tex_binds != binds || memcmp(was, bound, sizeof(was)) != 0) && errors++ < 20) {
            ps3_log("tcache check: kept bindings %u changed\n", kept);
        }
        if (tex_hit && ++kept % 100000 == 0) {
            ps3_log("tcache check: %u kept bindings, %u changed\n", kept, errors);
        }
        tex_hit = false;
    }
#endif
    if (!tex_hit) {
        u32 left;

#ifndef GX_TCACHE_CHECK
        bind_textures(s, f->units, f->bent, soft ? SOFT_ANISO : 16);
        memo.tex_used = f->units;
#endif
        memo.tex_opaque = 0;
        for (left = f->units; left != 0; left &= left - 1) {
            i = __builtin_ctz(left);
            memo.tex_opaque |= (u32) (tex_memo[i].e != NULL && tex_memo[i].e->opaque) << i;
        }
        memo.tex_stamp = stamp;
        memo.tex_tluts = tlut_loads;
        memo.tex_ab = tex_ab;
        // A free after bind_textures' last pass cleared bound[]: bind again at the next draw.
        memo.tex_ok = textures_bound;
    }
    memo.tex_gen = s->tex_gen;
    draw_lap(PROF_DRAW_TEX, t);
    use_vp(v);
    memo.dst_f = f;
    memo.dst_one = memo.dst_mode == DST_TWO_PASSES && program_alpha_one(s, f);
    draw_lap_vtx(PROF_VTX_ALPHA, t);
    memo.dst_cover = memo.dst_mode == DST_TWO_PASSES && !memo.dst_one && memo.blend_over && (ways & GX_RSX_COVER);
    memo.dst_put = memo.dst_one && put_alpha();
    some = adds_some(f);
    if (some || still == CALM_TWICE || (memo.dst_mode != DST_OFF && (memo.dst_put || !memo.dst_one) && !memo.dst_cover)) {
        const bool first = memo.dst_mode == DST_TWO_PASSES && !memo.dst_put;
        const u32 own = memo.dst_mode == DST_OFF ? DST_OWN | 7 << 8 : memo.dst_word;
        const u32 word = own | (some ? (ways & GX_RSX_FAINT ? DST_FAINT : DST_SOME) : 0) | (still == CALM_TWICE ? DST_TWICE : 0);

        memo.dst_f = dst_program(f, word, first);
        if (memo.f == NULL) {
            // The program cache started again for it: both programs anew.
            tev_setup(s, numtexgens, tco);
            f = memo.f;
            memo.dst_f = f != NULL ? dst_program(f, word, first) : NULL;
        }
        if (memo.dst_f == NULL) {
            return NULL;
        }
    }
    if (memo.dst_mode == DST_OFF && memo.blend_over) {
        stats.solid_draws += solid_blend(s, f);
    }
    f = memo.dst_mode == DST_ONE_PASS || memo.dst_mode == DST_BLENDED || memo.dst_put || some || still == CALM_TWICE ? memo.dst_f : f;
    use_fp(f);
    dev_point_sprite(prim == GP_POINTS && (tco >> 16) == TCO_POINT);
#ifdef GX_SETUP_CHECK
    if (seen.on) {
        setup_check_same();
    }
#endif
    if (keep) {
        setup_keep(s, known, &mode, l, f, soft ? SOFT_ANISO : 16);
    }
    if (trace_left != 0) {
        trace_left--;
        ps3_log("backend: draw %u prim %d vat %d count %u attrs %#x size %u vp %u fp %u\n", stats.draws, prim,
                vat, count, l->attrs, l->out_size, v->n, f->offset);
    }
    draw_lap_vtx(PROF_VTX_PROG, t);
    return l;
}

// Whether a pixel of an alpha of 0 is dropped by the alpha test that the RSX has.
static bool alpha_zero_drops(void)
{
    if (!memo.alpha.on || memo.dst_mode != DST_OFF) {
        return false;
    }
    switch (memo.alpha.func - DEV_FUNC_NEVER) {
    case 0: // never
    case 4: // greater
        return true;
    case 2: // equal
    case 6: // greater or equal
        return memo.alpha.ref != 0;
    case 5: // not equal
        return memo.alpha.ref == 0;
    default:
        return false;
    }
}

// The quads of l's draws in the state set up now: whether they can go without the parts where a texture is clear (cut_write).
// The alpha must be 0 where that texture's is, and the test drop such pixels.
static void cut_setup(const GpState* s, const VtxLayout* l)
{
    const u32 *x = s->xf_regs, row = x[0x18] & 0x3F;
    const bool ortho = x[0x26] & 1;
    const TevConfig* cfg = &memo.f->cfg;
    float konst[4][4], reg[4], ras[2], m[3][4], size[2], middle[2];
    u32 left;
    int i, k;

    cut.on = false;
    if (!(ways & GX_RSX_CUT) || !alpha_zero_drops() || !cut_reads(l) || row > 61) {
        return;
    }
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 4; k++) {
            m[i][k] = u2f(s->xf_mem[4 * (row + (u32) i) + (u32) k]) * (k < 3 ? l->dq[0] : 1.0f);
        }
    }
    cut.square = ortho && m[0][1] == 0.0f && m[1][0] == 0.0f && m[2][0] == 0.0f && m[2][1] == 0.0f;
    if (memo.depth_test && !cut.square) {
        return;
    }
    size[0] = u2f(x[0x1A]) * efb->x;
    size[1] = u2f(x[0x1B]) * efb->y;
    {
        int ox, oy;

        scissor_offset(s, &ox, &oy);
        middle[0] = (u2f(x[0x1D]) - (float) ox) * efb->x;
        middle[1] = (u2f(x[0x1E]) - (float) oy) * efb->y;
    }
    for (k = 0; k < 4; k++) {
        const float one = k == 3 ? 1.0f : 0.0f, w = ortho ? one : -m[2][k];

        for (i = 0; i < 2; i++) {
            cut.at[i][k] = (u2f(x[0x20 + 2 * i]) * m[i][k] + u2f(x[0x21 + 2 * i]) * (ortho ? one : m[2][k])) * size[i] +
                           middle[i] * w;
        }
        cut.at[2][k] = w;
    }
    for (left = memo.f->units; left != 0; left &= left - 1) {
        const u32 unit = (u32) __builtin_ctz(left);
        const TexEntry* e = tex_memo[unit].e;
        const DevTexture* d = &tex_memo[unit].d;
        int coord = -1;
        bool plain = true;
        u32 at;

        if (e == NULL || !e->cut || d->mag_filter != DEV_FILTER_LINEAR ||
            (d->min_filter != DEV_FILTER_LINEAR && d->min_filter != DEV_FILTER_LINEAR_MIP_NEAREST &&
             d->min_filter != DEV_FILTER_LINEAR_MIP_LINEAR) ||
            (e->levels > 1 && (d->lod_bias > 0 || d->min_lod > 0x100))) {
            continue;
        }
        for (i = 0; i < cfg->nstages; i++) {
            const TevStage* st = &cfg->st[i];

            if (st->tex == (int) unit) {
                plain = plain && !st->proj && !st->ind && (coord < 0 || coord == st->texcoord);
                coord = st->texcoord;
            }
        }
        // The first texcoord, through a matrix that only moves and scales it.
        if (!plain || coord < 0 || coord > 7 || (u32) coord >= (x[0x3F] & 0xF) || (x[0x40 + coord] & 0xFFE) != 0x280) {
            continue;
        }
        at = 4 * (coord < 4 ? (x[0x18] >> (6 + 6 * coord)) & 0x3F : (x[0x19] >> (6 * (coord - 4))) & 0x3F);
        for (i = 0; i < 2; i++, at += 4) {
            cut.scale[i] = u2f(s->xf_mem[at + (u32) i]) * l->dq[2];
            cut.add[i] = u2f(s->xf_mem[at + 2]) + u2f(s->xf_mem[at + 3]);
            plain = plain && u2f(s->xf_mem[at + 1 - (u32) i]) == 0.0f;
        }
        if (x[0x12] & 1) {
            const u32 post = x[0x50 + coord];

            at = 0x500 + 4 * (post & 0x3F);
            plain = plain && !((post >> 8) & 1) && (post & 0x3F) < 63;
            for (i = 0; i < 2 && plain; i++, at += 4) {
                const float by = u2f(s->xf_mem[at + (u32) i]);

                cut.scale[i] *= by;
                cut.add[i] = cut.add[i] * by + u2f(s->xf_mem[at + 2]) + u2f(s->xf_mem[at + 3]);
                plain = u2f(s->xf_mem[at + 1 - (u32) i]) == 0.0f;
            }
        }
        if (!plain) {
            continue;
        }
        alpha_inputs(s, cfg, konst, reg, ras);
        if (tev_alpha_zero(cfg, (const float(*)[4]) konst, reg, ras, memo.tex_opaque, 1u << unit)) {
            cut.on = true;
            cut.e = e;
            cut.wrap[0] = d->wrap_s;
            cut.wrap[1] = d->wrap_t;
            cut.from = l;
            cut.to = cut_layout(l);
            return;
        }
    }
}

static void draw(GpState* s, int prim, int vat, u32 count, const u8* data)
{
    const VtxLayout* l;
    u32 family = prim_family(prim), nidx = list_index_count(prim, count);
    uint64_t t0 = draw_timed(), t = t0;

    stats.draws++;
    stats.vertices += count;
    if (nidx == 0) {
        return;
    }
    ps3_diag.gp_draw = stats.draws;
    if (batch.open && batch.writes == s->writes && batch.vat == vat && batch.family == family &&
        !(ps3_diag.gx_ab & 1) && (!cut.on || cut_takes(prim, count))) {
        ps3_diag_at.gp_site = "draw: batch";
        ps3_prof.batched++;
        if (!batch_add(s, prim, count, data, nidx)) {
            // The reservation is full: the batch so far goes, the state stays for the next one.
            const VtxLayout* bl = batch.l;

            batch_flush();
            if (!batch_open(s, bl, vat, count, family, nidx) || !batch_add(s, prim, count, data, nidx)) {
                stats.dropped_draws++;
            }
        }
        draw_lap(PROF_DRAW_VTX, &t);
        ps3_prof.ticks[PROF_DRAW] += (t - t0) * DRAW_SAMPLE;
        return;
    }
    batch_flush();
    draw_col_one = 0;
    l = draw_setup(s, prim, vat, count, &t);
    if (l == NULL) {
        not_drawn(1);
        return;
    }
    cut.on = false;
    if (cut_takes(prim, count)) {
        cut_setup(s, l);
        l = cut.on ? cut.to : l;
    }
    ps3_diag_at.gp_site = "draw: vertices";
    if (count > BATCH_VERTICES || nidx > BATCH_INDICES || (ps3_diag.gx_ab & 1)) {
        draw_direct(s, l, prim, count, data);
    } else if (!batch_open(s, l, vat, count, family, nidx) || !batch_add(s, prim, count, data, nidx)) {
        stats.dropped_draws++;
    }
    if (cut.on) {
        draw_lap_vtx(PROF_VTX_CUT, &t);
    }
    draw_lap(PROF_DRAW_VTX, &t);
    ps3_prof.ticks[PROF_DRAW] += (t - t0) * DRAW_SAMPLE;
}

// Display list cache

// The vertices and indices of a display list made only of draws, converted once into local memory and drawn from
// there while the list, its arrays and the state they were read with stay. The memory is a ring: the oldest go.
#define VC_HEAP (16u << 20)
#define VC_ENTRIES 4096
#define VC_BUCKETS 4096
// Fountain of Dreams' star field is one list of 1,852 point draws.
#define VC_MAX_DRAWS 4096
// The largest entry: vertices, then indices.
#define VC_STAGE (1u << 20)

// What a draw of a cached list reads comes first, in one cache line; the ranges of its arrays are in the next.
typedef struct VcEntry {
    u32 paddr, size;
    // used: the slot is taken; linked: in its hash chain. A stale cached entry keeps its slot until its heap
    // space goes.
    bool used, linked;
    // false: a list run as commands (other commands, several VATs or families, too large)
    bool cached;
    u8 vat, prim;
    u8 quads; // how many vc_quads has of the list
    bool pending; // the SPUs still convert it
    // The arrays the vertices were converted with (the rest of that state is in its VcKey).
    u16 arrays;
    u32 base[VTX_ARRAYS];
    u32 family;
    u32 stamp; // the ps3_mem_stamp the list and the arrays were read at
    // Local memory: off from the heap start, the indices at off + idx_at.
    u32 off, bytes, idx_at;
    u32 nidx, ndraws, nverts;
    // Bit j: the vertices give colour channel j an alpha of 1, all of them.
    u32 col_one;
    u32 frame; // last drawn in this frame
    // The flicker detector's GX frame and draw count of this list in it.
    u32 watch_frame;
    u16 watch_occ;
    // The entry drawn after this one the last time: vc_find's first guess, fetched ahead.
    u16 after;
    // The physical bytes read from each array.
    u32 read_at[VTX_ARRAYS] __attribute__((aligned(128)));
    u32 read_len[VTX_ARRAYS];
} VcEntry;
_Static_assert(offsetof(VcEntry, read_at) == 128 && sizeof(VcEntry) == 256, "a cached draw reads one line of these");

static VcEntry vc_entries[VC_ENTRIES];
// The quads of a list with one or two of them, for cut_write. Read only where VcEntry.quads says so: each draw that looked
// here would wait for memory.
static CutQuad vc_quads[VC_ENTRIES][2];
// What vc_find compares of each entry, apart, so a chain walk reads a few lines. The VAT words and default matrix
// indices only as far as the conversion read them (vc_masks).
typedef struct VcKey {
    u32 paddr, size, vcd_lo, vcd_hi;
    u32 vat_a, vat_b, vat_c, mtx_a, mtx_b;
    s32 next; // hash chain
    bool cached;
    u8 vat;
    u8 stride[VTX_ARRAYS];
} __attribute__((aligned(64))) VcKey;
static VcKey vc_keys[VC_ENTRIES];
static s32 vc_bucket[VC_BUCKETS];
static s32 vc_free[VC_ENTRIES];
static u32 vc_nfree;
// The entries in use that are not cached: lists run as commands, and one that vc_build works on.
static u32 vc_nuncached;
// The entries in the heap, oldest first.
static s32 vc_order[VC_ENTRIES];
static u32 vc_order_first, vc_order_count;
// The entry of the last cached list drawn.
static u32 vc_last;
static void* vc_mem;
static u32 vc_mem_off, vc_head;
static u8* vc_stage;
static GpListDraw vc_draws[VC_MAX_DRAWS];

static u32 vc_hash(u32 paddr, u32 size)
{
    return ((paddr >> 5) ^ (size * 2654435761u)) % VC_BUCKETS;
}

static void vc_reset(void)
{
    u32 i;

    for (i = 0; i < VC_BUCKETS; i++) {
        vc_bucket[i] = -1;
    }
    for (i = 0; i < VC_ENTRIES; i++) {
        vc_entries[i].used = false;
        vc_free[i] = (s32) (VC_ENTRIES - 1 - i);
    }
    vc_nfree = VC_ENTRIES;
    vc_nuncached = 0;
    vc_order_first = vc_order_count = 0;
    vc_head = 0;
}

static void vc_unlink(VcEntry* e)
{
    s32 idx = (s32) (e - vc_entries);
    s32* p = &vc_bucket[vc_hash(e->paddr, e->size)];

    while (*p != idx) {
        p = &vc_keys[*p].next;
    }
    *p = vc_keys[idx].next;
    e->linked = false;
}

static void vc_release(VcEntry* e)
{
    if (e->linked) {
        vc_unlink(e);
    }
    vc_nuncached -= !e->cached;
    e->used = false;
    vc_free[vc_nfree++] = (s32) (e - vc_entries);
}

// A list that no longer matches its memory: a cached one keeps its heap space until vc_evict_oldest.
static void vc_drop(VcEntry* e)
{
    if (e->cached) {
        vc_unlink(e);
    } else {
        vc_release(e);
    }
}

// The oldest entry in the heap goes. True when the RSX may still read it.
static bool vc_evict_oldest(void)
{
    VcEntry* e = &vc_entries[vc_order[vc_order_first]];
    const bool busy = rsx_reads(e->frame);

    if (e->pending) {
        list_drain();
    }
    vc_order_first = (vc_order_first + 1) % VC_ENTRIES;
    vc_order_count--;
    vc_release(e);
    ps3_prof.list_evictions++;
    return busy;
}

// A free slot for a list, linked into its chain.
static VcEntry* vc_new(u32 paddr, u32 size)
{
    u32 h = vc_hash(paddr, size), i;
    VcEntry* e;
    VcKey* k;

    // Not without a reason: the table is 1 MB, and a full one stays full.
    if (vc_nfree == 0 && vc_nuncached != 0) {
        // The lists run as commands go first: they are found again with one parse each.
        for (i = 0; i < VC_ENTRIES; i++) {
            if (vc_entries[i].used && !vc_entries[i].cached) {
                vc_release(&vc_entries[i]);
            }
        }
    }
    if (vc_nfree == 0 && vc_evict_oldest()) {
        // Its heap space leaves the order, so no later allocation waits for it.
        dev_finish();
    }
    e = &vc_entries[vc_free[--vc_nfree]];
    k = &vc_keys[e - vc_entries];
    memset(e, 0, sizeof(*e));
    memset(k, 0, sizeof(*k));
    e->paddr = k->paddr = paddr;
    e->size = k->size = size;
    e->used = true;
    vc_nuncached++;
    e->linked = true;
    k->next = vc_bucket[h];
    vc_bucket[h] = (s32) (e - vc_entries);
    return e;
}

// size bytes of heap at *off, 16-byte aligned; the entries there go.
static bool vc_alloc(u32 size, u32* off)
{
    u32 at = vc_head;
    bool busy = false;

    if (size > VC_HEAP) {
        return false;
    }
    if (at + size > VC_HEAP) {
        // The tail is too short: its entries, the oldest, go, and the heap starts again at 0.
        while (vc_order_count != 0 && vc_entries[vc_order[vc_order_first]].off >= at) {
            busy |= vc_evict_oldest();
        }
        at = 0;
    }
    // The oldest entry is the first one at or after at; there are none ahead before the first wrap.
    while (vc_order_count != 0) {
        const VcEntry* o = &vc_entries[vc_order[vc_order_first]];

        if (o->off < at || o->off >= at + size) {
            break;
        }
        busy |= vc_evict_oldest();
    }
    if (busy) {
        dev_finish();
    }
    *off = at;
    vc_head = (at + size + 15) & ~15u;
    return true;
}

// The VAT A, B and C bits and the default matrix indices (XF 0x18, 0x19) that converting vertices under this VCD
// reads: the counts and formats of the attributes present. Fractions only scale, in the constants (vtx.c dq).
static const u32* vc_masks(u32 lo, u32 hi)
{
    static const u8 word[8] = { 0, 1, 1, 1, 1, 2, 2, 2 };
    static const u8 shift[8] = { 21, 0, 9, 18, 27, 5, 14, 23 };
    static u32 last_lo, last_hi, m[5];
    static bool ok;
    u32 i;

    if (ok && lo == last_lo && hi == last_hi) {
        return m;
    }
    ok = true;
    last_lo = lo;
    last_hi = hi;
    memset(m, 0, sizeof(m));
    m[0] |= ((lo >> 9) & 3) ? 0xFu : 0;
    // Normal: NBT and format; NBT3 only with indices.
    m[0] |= ((lo >> 11) & 3) ? 0x1E00u : 0;
    m[0] |= ((lo >> 11) & 3) >= 2 ? 0x80000000u : 0;
    m[0] |= ((lo >> 13) & 3) ? 0x1C000u : 0;
    m[0] |= ((lo >> 15) & 3) ? 0x1C0000u : 0;
    for (i = 0; i < 8; i++) {
        if ((hi >> (2 * i)) & 3) {
            m[word[i]] |= 0xFu << shift[i];
        }
    }
    // As vtx_layout: MIDX_A (position, texcoords 0-2) goes out when any index is in the vertex, MIDX_B (texcoords
    // 3-6) when one of its own is; a missing index takes its default.
    for (i = 0; i < 8; i++) {
        if (!((lo >> i) & 1) && (lo & (i < 4 ? 0xFFu : 0xF0u)) != 0) {
            if (i < 5) {
                m[3] |= 0x3Fu << (6 * i);
            } else {
                m[4] |= 0x3Fu << (6 * (i - 5));
            }
        }
    }
    return m;
}

// Whether entry i is the list's under the current state; m from vc_masks.
static inline bool vc_matches(const GpState* s, u32 i, u32 paddr, u32 size, const u32* m)
{
    const VcKey* c = &vc_keys[i];
    const VcEntry* e = &vc_entries[i];
    u32 left;

    if (c->paddr != paddr || c->size != size || c->vcd_lo != s->vcd_lo || c->vcd_hi != s->vcd_hi) {
        return false;
    }
    if (!c->cached) {
        return true;
    }
    if (c->vat_a != (s->vat_a[c->vat] & m[0]) || c->vat_b != (s->vat_b[c->vat] & m[1]) ||
        c->vat_c != (s->vat_c[c->vat] & m[2]) || c->mtx_a != (s->xf_regs[0x18] & m[3]) ||
        c->mtx_b != (s->xf_regs[0x19] & m[4])) {
        return false;
    }
    for (left = e->arrays; left != 0; left &= left - 1) {
        u32 k = (u32) __builtin_ctz(left);

        if (e->base[k] != s->array_base[k] || c->stride[k] != s->array_stride[k]) {
            return false;
        }
    }
    return true;
}

// The entry for the list under the current state: its VCD, the VAT, arrays and default matrix indices it read.
static VcEntry* vc_find(const GpState* s, u32 paddr, u32 size)
{
    const u32* m = vc_masks(s->vcd_lo, s->vcd_hi);
    s32 i = vc_entries[vc_last].after;

    // Pictures mostly draw their lists in the order of the last one.
    if (vc_entries[i].linked && vc_keys[i].cached && vc_matches(s, (u32) i, paddr, size, m)) {
        return &vc_entries[i];
    }
    for (i = vc_bucket[vc_hash(paddr, size)]; i >= 0; i = vc_keys[i].next) {
        if (vc_matches(s, (u32) i, paddr, size, m)) {
            return &vc_entries[i];
        }
    }
    return NULL;
}

// e is drawn: it comes after the last one, and the lines that the one after it needs are fetched meanwhile.
static inline void vc_follow(VcEntry* e)
{
    u32 i = (u32) (e - vc_entries);

    if (vc_entries[vc_last].after != i) {
        vc_entries[vc_last].after = (u16) i;
    }
    vc_last = i;
    __builtin_prefetch(&vc_keys[e->after]);
    __builtin_prefetch(&vc_entries[e->after]);
    __builtin_prefetch(vc_entries[e->after].read_at);
}

// False when the list or the array bytes it read were written since it was converted.
static bool vc_current(VcEntry* e)
{
    u32 now = ps3_mem_stamp(), left;

    if (now == e->stamp) {
        return true;
    }
    if (ps3_mem_written_since(e->paddr, e->size, e->stamp)) {
        return false;
    }
    for (left = e->arrays; left != 0; left &= left - 1) {
        u32 k = (u32) __builtin_ctz(left);

        if (ps3_mem_written_since(e->read_at[k], e->read_len[k], e->stamp)) {
            return false;
        }
    }
    e->stamp = now;
    return true;
}

// The sizes of the n list draws in vc_draws as converted: the vertices, then at *idx_at the indices. False: too large.
static bool vc_measure(const VtxLayout* l, u32 n, u32* nverts, u32* nidx, u32* idx_at, u32* bytes)
{
    u32 v = 0, x = 0, i, at;

    for (i = 0; i < n; i++) {
        v += vc_draws[i].count;
        x += list_index_count(vc_draws[i].prim, vc_draws[i].count);
    }
    at = (v * l->out_size + 15) & ~15u;
    *nverts = v;
    *nidx = x;
    *idx_at = at;
    *bytes = at + ((x * 2 + 15) & ~15u);
    return v <= BATCH_VERTICES && *bytes <= VC_STAGE;
}

// Converts them into vc_stage. False when an array maps to nothing.
static bool vc_convert(GpState* s, const VtxLayout* l, u32 n, u32 at, u32 bytes)
{
    u32 v = 0, x = 0, i;

    // The padding too, so a check build compares equal bytes.
    memset(vc_stage, 0, bytes);
    for (i = 0; i < n; i++) {
        const GpListDraw* d = &vc_draws[i];

        if (!vtx_convert(l, s, d->data, d->count, vc_stage + v * l->out_size)) {
            return false;
        }
        list_put_indices((u16*) (vc_stage + at) + x, d->prim, v, d->count);
        v += d->count;
        x += list_index_count(d->prim, d->count);
    }
    return true;
}

// VcEntry's col_one of the n list draws in vc_draws, whose vertices may not be converted yet. A channel without a colour of its
// own takes the first, or else white, as the vertex programs do (xfgen.c).
static u32 colours_one(const GpState* s, const VtxLayout* l, u32 n)
{
    u32 one[2] = { 1, 1 }, i, j, v;

    for (j = 0; j < 2; j++) {
        const VtxStep* st = NULL;

        if (!((l->attrs >> (VA_COL0 + j)) & 1)) {
            one[j] = j == 0 || one[0];
            continue;
        }
        for (i = 0; i < l->nsteps; i++) {
            if (l->step[i].op >= VTX_OP_RGB565 && l->step[i].op <= VTX_OP_RGBA8 && l->step[i].dst == l->attr[VA_COL0 + j].offset) {
                st = &l->step[i];
            }
        }
        // The others have no alpha.
        if (st == NULL || st->op < VTX_OP_RGBA4) {
            continue;
        }
        for (i = 0; i < n && one[j]; i++) {
            const u8* p = vc_draws[i].data + st->src;

            for (v = 0; v < vc_draws[i].count && one[j]; v++, p += l->in_size) {
                const u8* c = p;

                if (st->array != 0xFF) {
                    c = (const u8*) OSPhysicalToCached(s->array_base[st->array]) +
                        (st->idx16 ? vtx_be16(p) : p[0]) * s->array_stride[st->array] + st->elem_off;
                }
                one[j] = st->op == VTX_OP_RGBA4   ? (c[1] & 0xF) == 0xF :
                         st->op == VTX_OP_RGBA6 ? (c[2] & 0x3F) == 0x3F : c[3] == 0xFF;
            }
        }
    }
    return one[0] | one[1] << 1;
}

// The box of e's positions, for the command reader: with it, a list with nothing in the picture does not come here.
static void vc_put_box(FeBox* b, const ListLook* look)
{
    u32 k;

    if (!(look->has & LIST_HAS_BOX)) {
        return;
    }
    b->matrices = look->matrices;
    for (k = 0; k < 3; k++) {
        b->center[k] = look->center[k];
        b->half[k] = look->half[k];
    }
    fe_put_box(b, (look->has & LIST_HAS_FACING) ? &look->facing : NULL);
}

// The box of e but for its place. False when it gets none.
static bool vc_begin_box(const GpState* s, const VcEntry* e, FeBox* b)
{
    memset(b, 0, sizeof(*b));
    b->paddr = e->paddr;
    b->size = e->size;
    b->format = fe_format(s->vcd_lo, s->vcd_hi, s->vat_a[e->vat], s->vat_b[e->vat], s->vat_c[e->vat]);
    b->stride_vat = e->vat;
    if (e->arrays & 1) {
        b->base = e->base[0];
        b->stride_vat |= s->array_stride[0] << 3;
        b->read_at = e->read_at[0];
        b->read_size = e->read_len[0];
    }
    b->stamp = e->stamp;
    // Lines and points are wider than their positions.
    return e->family == DEV_PRIM_TRIANGLES && (!(e->arrays & 1) || e->base[0] != 0);
}

// The lists that the SPUs convert, in the order they were asked for: more than can be unfinished at one time.
static struct {
    FeBox box;
    u32 entry;
} vc_asked[2 * LIST_JOBS];
static u32 vc_nasked;

static void vc_finished(u32 tag, const ListDone* done)
{
    VcEntry* e = &vc_entries[vc_asked[tag].entry];

    e->pending = false;
    if (done != NULL) {
        vc_put_box(&vc_asked[tag].box, &done->look);
    } else if (e->linked) {
        // The game wrote to it meanwhile.
        vc_drop(e);
    }
}

// Before the RSX goes on.
static void vc_drain(void)
{
    list_drain();
    vx_drain();
}

// A new entry for the list: cached when it holds only draws of one VAT and family that fit; NULL when its arrays
// map to nothing or no slot is free.
static VcEntry* vc_build(GpState* s, u32 paddr, const u8* list, u32 size)
{
    u32 n, i, k, nverts, nidx, idx_at, bytes, off;
    u32 lo[VTX_ARRAYS], hi[VTX_ARRAYS];
    const VtxLayout* l;
    const u32* m;
    VcEntry* e = vc_new(paddr, size);
    VcKey* c;
    ListShape shape;
    FeBox box;
    bool spu, looks;

    if (e == NULL) {
        return NULL;
    }
    c = &vc_keys[e - vc_entries];
    c->vcd_lo = s->vcd_lo;
    c->vcd_hi = s->vcd_hi;
    // Read before the memory, so a write during the conversion makes the entry stale.
    e->stamp = ps3_mem_stamp();
    n = gp_list_draws(s, list, size, vc_draws, VC_MAX_DRAWS);
    for (i = 1; i < n; i++) {
        if (vc_draws[i].vat != vc_draws[0].vat || prim_family(vc_draws[i].prim) != prim_family(vc_draws[0].prim)) {
            break;
        }
    }
    if (n == 0 || i < n) {
        return e;
    }
    l = current_layout(s, vc_draws[0].vat);
    if (!(l->attrs & (1u << VA_POS))) {
        return e;
    }
    if (!vc_measure(l, n, &nverts, &nidx, &idx_at, &bytes) || nidx == 0) {
        return e;
    }
    // The smallest are done sooner than asked for, and cut_write wants their quads now.
    spu = nverts > 8 && list_job_takes(l, size, nverts, bytes);
    if (!spu && !vc_convert(s, l, n, idx_at, bytes)) {
        vc_release(e);
        return NULL;
    }
    if (!vc_alloc(bytes, &off)) {
        return e;
    }
    for (k = 0; k < VTX_ARRAYS; k++) {
        lo[k] = ~0u;
        hi[k] = 0;
    }
    for (i = 0; i < n; i++) {
        vtx_index_range(l, vc_draws[i].data, vc_draws[i].count, lo, hi);
    }
    for (k = 0; k < VTX_ARRAYS; k++) {
        if (l->extent[k] != 0 && lo[k] <= hi[k]) {
            e->arrays |= (u16) (1u << k);
            e->base[k] = s->array_base[k];
            c->stride[k] = (u8) s->array_stride[k];
            e->read_at[k] = s->array_base[k] + lo[k] * s->array_stride[k];
            e->read_len[k] = (hi[k] - lo[k]) * s->array_stride[k] + l->extent[k];
        }
    }
    e->col_one = colours_one(s, l, n);
    e->cached = true;
    vc_nuncached--;
    e->vat = vc_draws[0].vat;
    e->prim = vc_draws[0].prim;
    e->family = prim_family(e->prim);
    m = vc_masks(s->vcd_lo, s->vcd_hi);
    c->cached = true;
    c->vat = e->vat;
    c->vat_a = s->vat_a[e->vat] & m[0];
    c->vat_b = s->vat_b[e->vat] & m[1];
    c->vat_c = s->vat_c[e->vat] & m[2];
    c->mtx_a = s->xf_regs[0x18] & m[3];
    c->mtx_b = s->xf_regs[0x19] & m[4];
    e->off = off;
    e->bytes = bytes;
    e->idx_at = idx_at;
    e->nidx = nidx;
    e->ndraws = n;
    e->nverts = nverts;
    vc_order[(vc_order_first + vc_order_count++) % VC_ENTRIES] = (s32) (e - vc_entries);
    if (spu) {
        const u32 tag = vc_nasked++ % (2 * LIST_JOBS);

        looks = vc_begin_box(s, e, &vc_asked[tag].box);
        vc_asked[tag].entry = (u32) (e - vc_entries);
        e->pending = true;
        list_job(l, s, list, size, (u8*) vc_mem + off, bytes, idx_at, nverts, nidx, looks, tag, vc_finished);
        return e;
    }
    dev_write_local((u8*) vc_mem + off, vc_stage, bytes);
    if (vc_begin_box(s, e, &box) && list_shape(l, &shape)) {
        vc_put_box(&box, list_look_here(&shape, vc_stage, nverts, (const u16*) (vc_stage + idx_at), nidx));
    }
    k = 0;
    if (nverts <= 8 && cut_reads(l)) {
        bool flat = false;

        for (i = 0; i < n && cut_takes(vc_draws[i].prim, vc_draws[i].count); i++) {
            for (lo[0] = 0; lo[0] < vc_draws[i].count; lo[0] += 4, k++) {
                CutQuad* q = &vc_quads[e - vc_entries][k];

                cut_quad_get(l, vc_draws[i].prim, vc_stage + 4 * k * l->out_size, q);
                flat = flat || q->flat;
            }
        }
        k = i == n && flat ? k : 0;
    }
    e->quads = (u8) k;
    return e;
}

#ifdef GX_VCACHE_CHECK
// Check build (host): each cached draw converts its list again and compares the bytes with the cached ones.
static void vc_check(GpState* s, const VcEntry* e, const u8* list, u32 size)
{
    static u32 hits, errors;
    // (The SPUs have it first.)
    u32 n = (list_drain(), gp_list_draws(s, list, size, vc_draws, VC_MAX_DRAWS)), nverts = 0, nidx = 0, idx_at = 0, bytes = 0;
    bool same = n == e->ndraws && vc_measure(current_layout(s, e->vat), n, &nverts, &nidx, &idx_at, &bytes) &&
                vc_convert(s, current_layout(s, e->vat), n, idx_at, bytes) && bytes == e->bytes && nidx == e->nidx && memcmp(vc_stage, (u8*) vc_mem + e->off, bytes) == 0;

    hits++;
    if (!same && ++errors <= 20) {
        ps3_log("vcache check: list %08x size %u differs (%u draws, %u bytes; cached %u, %u)\n", e->paddr, e->size, n,
                bytes, e->ndraws, e->bytes);
    }
    if (hits % 100000 == 0) {
        ps3_log("vcache check: %u cached draws, %u differ\n", hits, errors);
    }
}
#endif

// A/B, the black flicker detector: each cached list draw's setup, less the matrices, keyed by list and its count in
// the GX frame. A setup that changes for one frame and then comes back goes to the log with what changed.
#define WATCH_SLOTS 8192
enum { W_DRAWN, W_VP, W_FP, W_TEX, W_ZMODE, W_CMODE, W_ALPHA, W_CULL, W_VIEW, W_CHAN, W_LIGHT, W_TEV, W_COUNT };

typedef struct WatchEntry {
    u32 paddr, size, occ, frame;
    u32 s[2][W_COUNT]; // two frames back, then the last frame
    float tev[2][XF_TEV_CONSTS][4];
    u8 n; // setups held
} WatchEntry;

static WatchEntry watch[WATCH_SLOTS];

static void watch_setup(const GpState* s, bool drawn, u32* w)
{
    u32 h = 2166136261u;
    int i;

    memset(w, 0, sizeof(u32) * W_COUNT);
    w[W_DRAWN] = drawn;
    if (!drawn) {
        return;
    }
    w[W_VP] = (u32) (uintptr_t) memo.v;
    w[W_FP] = (u32) (uintptr_t) memo.f;
    w[W_TEX] = hash_words(bound, sizeof(bound), h);
    w[W_ZMODE] = s->bp[0x40] & 0xFFFFFF;
    w[W_CMODE] = s->bp[0x41] & 0xFFFFFF;
    w[W_ALPHA] = s->bp[0xF3] & 0xFFFFFF;
    w[W_CULL] = (s->bp[0x00] >> 14) & 3;
    w[W_VIEW] = hash_words(&s->xf_regs[0x1A], 24, hash_words(&s->bp[0x20], 8, h ^ s->bp[0x59]));
    w[W_CHAN] = hash_words(vc[C_CHAN], 64, h);
    for (i = 0; i < 8; i++) {
        h = hash_words(vc[C_LIGHT + LIGHT_STRIDE * i], 16, h);
    }
    w[W_LIGHT] = h;
    w[W_TEV] = hash_words(memo.tev, sizeof(memo.tev), 2166136261u ^ memo.tev_mask);
}

static void watch_draw(const GpState* s, VcEntry* e, bool drawn)
{
    static const char* const names[W_COUNT] = { "drawn", "VP",   "FP",   "textures", "zmode",  "cmode0",
                                                "alpha", "cull", "view", "channels", "lights", "TEV values" };
    static u32 found, lines, last;
    u32 cur[W_COUNT], occ, h, i, k;
    WatchEntry* w = NULL;

    if (!(ps3_diag.gx_ab & 2097152)) {
        return;
    }
    if (e->watch_frame != gx_frame) {
        e->watch_frame = gx_frame;
        e->watch_occ = 0;
    }
    occ = e->watch_occ++;
    h = (e->paddr >> 5) * 2654435761u ^ e->size * 40503u ^ occ * 2246822519u;
    for (i = 0; i < 64; i++) {
        WatchEntry* c = &watch[(h + i) % WATCH_SLOTS];

        if (c->n == 0 && c->frame == 0) {
            c->paddr = e->paddr;
            c->size = e->size;
            c->occ = occ;
            w = c;
            break;
        }
        if (c->paddr == e->paddr && c->size == e->size && c->occ == occ) {
            w = c;
            break;
        }
    }
    if (w == NULL || w->frame == gx_frame) {
        return;
    }
    watch_setup(s, drawn, cur);
    if (w->n > 0 && w->frame + 1 != gx_frame) {
        w->n = 0;
    }
    if (w->n == 2) {
        if (memcmp(cur, w->s[0], sizeof(cur)) == 0 && memcmp(w->s[1], w->s[0], sizeof(cur)) != 0) {
            char buf[400];
            int len;

            found++;
            // Fighters' colour animations alone give about 20 lines a second (host).
            if (lines < 60) {
                lines++;
                len = snprintf(buf, sizeof(buf), "watch: frame %u list %08x (at %p) size %u #%u, for one frame:",
                               gx_frame - 1, e->paddr, OSPhysicalToCached(e->paddr), e->size, occ);
                for (k = 0; k < W_COUNT && len < (int) sizeof(buf) - 40; k++) {
                    if (w->s[1][k] != w->s[0][k]) {
                        len += snprintf(buf + len, sizeof(buf) - len, " %s %x->%x", names[k], w->s[0][k], w->s[1][k]);
                    }
                }
                ps3_log("%s\n", buf);
                // The TEV value rows that changed (K0-K3, PREV and REG0-REG2 start values, fog), in 1/255 steps.
                for (k = 0; k < XF_TEV_CONSTS; k++) {
                    const float* a = w->tev[0][k];
                    const float* b = w->tev[1][k];

                    if (memcmp(a, b, 16) != 0) {
                        ps3_log("watch:   TEV row %u: %d %d %d %d -> %d %d %d %d\n", k, (int) (a[0] * 255.0f),
                                (int) (a[1] * 255.0f), (int) (a[2] * 255.0f), (int) (a[3] * 255.0f),
                                (int) (b[0] * 255.0f), (int) (b[1] * 255.0f), (int) (b[2] * 255.0f),
                                (int) (b[3] * 255.0f));
                    }
                }
            }
        }
        memcpy(w->s[0], w->s[1], sizeof(cur));
        memcpy(w->s[1], cur, sizeof(cur));
        memcpy(w->tev[0], w->tev[1], sizeof(w->tev[0]));
        memcpy(w->tev[1], memo.tev, sizeof(w->tev[1]));
    } else {
        memcpy(w->tev[w->n], memo.tev, sizeof(w->tev[0]));
        memcpy(w->s[w->n++], cur, sizeof(cur));
    }
    w->frame = gx_frame;
    if (gx_frame - last >= 60) {
        ps3_log("watch: %u one-frame setup changes in the last %u frames\n", found, gx_frame - last);
        found = lines = 0;
        last = gx_frame;
    }
}

// Draws a list's quads without their clear parts. False when they are better as they are.
static bool vc_draw_cut(const GpState* s, const VcEntry* e)
{
    const CutQuad* q = vc_quads[e - vc_entries];
    const u32 parts = cut_plan(q, e->quads);

    if (parts == 0) {
        return false;
    }
    if (cut.nidx != 0) {
        if (!batch_open(s, cut.to, e->vat, 0, e->family, 0)) {
            return false;
        }
        batch_put(q, e->quads, 0);
        batch_flush();
    }
    stats.cut_quads += parts;
    return true;
}

// Big Blue: Ordeal draws the ripples on its water twice: over the whole picture before anything else, without writing depths, and
// once more, moved on and stronger, after the track and the buildings. Most of the first layer is then covered: up to a screen
// of a program of 19 instructions and 5 textures. So that one waits for the second, where the depths of what covers it are
// known, and the RSX leaves out the hidden pixels. Both are one list with one program and the same textures; what differs is in the
// vertex program's constants, which are kept. Not the same: what the game blends over the water between the two, as glows, now
// has both layers over it in place of one. The first layer waits only where the picture before had the second.
#define WAITING 4
#define SECONDS 16 // other bent materials that write depths are among them
static struct {
    struct {
        const VcEntry* e; // NULL: drawn
        const VpEntry* v;
        const FpEntry* f;
        const TexEntry* tex[8];
        u32 dst_word;
        float vc[C_COUNT][4];
    } first[WAITING];
    const VcEntry* second[2][SECONDS]; // in the picture before, and in this one
    const VcEntry* never[8]; // lists whose two draws were not alike after all
    u32 n, nsecond[2], nnever, frame;
} waiting;

// Sends the rows in which a and b differ, as a has them.
static void send_rows(const float a[C_COUNT][4], const float b[C_COUNT][4])
{
    u32 r, from;

    for (r = 0; r < C_COUNT; r++) {
        if (memcmp(a[r], b[r], 16) != 0) {
            for (from = r++; r < C_COUNT && memcmp(a[r], b[r], 16) != 0; r++) {
            }
            dev_vp_constants(from, r - from, a[from]);
        }
    }
}

// Whether two programs of the cache are one. What made them can differ where the program does not show it.
static bool same_program(const FpEntry* a, const FpEntry* b)
{
    return a == b || (a->units == b->units && a->words == b->words && a->sum == b->sum);
}

// After draw_setup, with the list's vertices bound. True: this is a first layer, which is not drawn now. Draws the one that
// waited for this list.
static bool layer_waits(const VcEntry* e, u32 at)
{
    u32 i;

    if (memo.nind == 0 || !memo.blend_on || !memo.blend_over || memo.blend_off || !memo.depth_test ||
        memo.depth_func != DEV_FUNC_NEVER + 3 || veil.on || bare.on) {
        return false;
    }
    for (i = 0; i < 8; i++) {
        if (waiting.never[i] == e) {
            return false;
        }
    }
    if (waiting.frame != gx_frame) {
        waiting.frame = gx_frame;
        for (i = 0; i < waiting.n; i++) {
            // The second did not come.
            ps3_prof.layers_lost += waiting.first[i].e != NULL;
        }
        memcpy(waiting.second[0], waiting.second[1], sizeof(waiting.second[0]));
        waiting.nsecond[0] = waiting.nsecond[1];
        waiting.n = waiting.nsecond[1] = 0;
    }
    if (!memo.depth_write) {
        for (i = 0; i < waiting.nsecond[0] && waiting.second[0][i] != e; i++) {
        }
        if (i == waiting.nsecond[0] || waiting.n == WAITING) {
            return false;
        }
        i = waiting.n++;
        waiting.first[i].e = e;
        waiting.first[i].v = memo.v;
        waiting.first[i].f = memo.f;
        waiting.first[i].dst_word = memo.dst_mode == DST_OFF ? ~0u : memo.dst_word;
        memcpy(waiting.first[i].tex, bound, sizeof(bound));
        memcpy(waiting.first[i].vc, vc, sizeof(vc));
        ps3_prof.layers_waited++;
        return true;
    }
    if (waiting.nsecond[1] < SECONDS) {
        waiting.second[1][waiting.nsecond[1]++] = e;
    }
    for (i = 0; i < waiting.n; i++) {
        if (waiting.first[i].e == e) {
            u32 left;
            bool same = waiting.first[i].v == memo.v && same_program(waiting.first[i].f, memo.f) &&
                        waiting.first[i].dst_word == (memo.dst_mode == DST_OFF ? ~0u : memo.dst_word);

            for (left = memo.f->units; left != 0; left &= left - 1) {
                same &= waiting.first[i].tex[__builtin_ctz(left)] == bound[__builtin_ctz(left)];
            }
            waiting.first[i].e = NULL;
            if (!same) {
                // It is missing in this picture, and drawn in its place from the next on.
                waiting.never[waiting.nnever++ % 8] = e;
                ps3_prof.layers_lost++;
                ps3_log("backend: two layers of a list of %u are not alike: program %d, of the vertices %d, alpha %x and %x\n", e->nverts,
                        same_program(waiting.first[i].f, memo.f), waiting.first[i].v == memo.v, waiting.first[i].dst_word, memo.dst_word);
                break;
            }
            send_rows(waiting.first[i].vc, vc);
            issue(true, e->family, at, e->nidx);
            send_rows(vc, waiting.first[i].vc);
            break;
        }
    }
    return false;
}

static bool call_list(GpState* s, u32 paddr, const u8* list, u32 size, u32* draws, u32* vertices)
{
    const VtxLayout* l;
    VcEntry* e;
    uint64_t t0, t;

    if (vc_mem == NULL || (ps3_diag.gx_ab & (1 | 1024))) {
        return false;
    }
    t0 = t = draw_timed();
    if ((gp_list_setup[0] | gp_list_setup[1]) != 0) {
        const u8* at = (const u8*) setup_at(gp_list_setup);
        u32 i;

        for (i = 0; i < sizeof(Setup) / 128; i++) {
            __builtin_prefetch(at + 128 * i);
        }
    }
    e = vc_find(s, paddr, size);
    if (e != NULL && !vc_current(e)) {
        vc_drop(e);
        e = NULL;
    }
    if (e == NULL) {
        // A heap eviction may wait for the RSX: the open batch goes first.
        batch_flush();
        e = vc_build(s, paddr, list, size);
        ps3_prof.list_builds++;
    }
    if (e == NULL || !e->cached) {
        ps3_prof.list_runs++;
        return false;
    }
#ifdef GX_VCACHE_CHECK
    vc_check(s, e, list, size);
#endif
    vc_follow(e);
    batch_flush();
    stats.draws += e->ndraws;
    stats.vertices += e->nverts;
    *draws += e->ndraws;
    *vertices += e->nverts;
    ps3_diag.gp_draw = stats.draws;
    ps3_prof.list_hits++;
    // The lookup and any conversion count as vertex work.
    draw_lap_vtx(PROF_VTX_FIND, &t);
    draw_col_one = e->col_one;
    draw_key[0] = gp_list_setup[0];
    draw_key[1] = gp_list_setup[1];
    l = draw_setup(s, e->prim, e->vat, e->nverts, &t);
    draw_key[0] = draw_key[1] = 0;
    watch_draw(s, e, l != NULL);
    if (gp_list_ask != 0) {
        fe_tell(gp_list_ask, l != NULL && (!memo.blend_on || memo.blend_off ||
                                           (memo.dst_mode == DST_TWO_PASSES && memo.dst_one && memo.blend_over)));
    }
    if (l == NULL) {
        not_drawn(e->ndraws);
        return true;
    }
    ps3_diag_at.gp_site = "draw: cached list";
    if (e->quads != 0) {
        cut_setup(s, l);
        if (cut.on && vc_draw_cut(s, e)) {
            e->frame = frame;
            draw_lap_vtx(PROF_VTX_CUT, &t);
            ps3_prof.ticks[PROF_DRAW] += (t - t0) * DRAW_SAMPLE;
            return true;
        }
        draw_lap_vtx(PROF_VTX_CUT, &t);
    }
    bind_attribs(l, (vc_mem_off + e->off) | DEV_LOCAL);
    draw_lap_vtx(PROF_VTX_BIND, &t);
    if (layer_waits(e, (vc_mem_off + e->off + e->idx_at) | DEV_LOCAL)) {
        e->frame = frame;
        return true;
    }
    issue(true, e->family, (vc_mem_off + e->off + e->idx_at) | DEV_LOCAL, e->nidx);
    e->frame = frame;
    after_rsx_draw(true);
    draw_lap(PROF_DRAW_VTX, &t);
    ps3_prof.ticks[PROF_DRAW] += (t - t0) * DRAW_SAMPLE;
    return true;
}

// EFB copies

// The colour matrix of a copy to texture format fmt (copy_gen): columns per output channel, then add, mask, 1/mask.
static bool copy_colmat(u32 fmt, bool intensity, float m[28])
{
    static const float ky[3] = { 0.257f, 0.504f, 0.098f };
    float bits = 255.0f;
    int ch, k;

    memset(m, 0, 28 * sizeof(float));
    if (intensity && fmt <= 3) {
        bits = (fmt == 0 || fmt == 2) ? 15.0f : 255.0f;
        for (ch = 0; ch < 4; ch++) {
            if (ch == 3 && fmt >= 2) {
                m[12 + 3] = 1.0f;
                continue;
            }
            for (k = 0; k < 3; k++) {
                m[4 * ch + k] = ky[k];
            }
            m[16 + ch] = 16.0f / 255.0f;
        }
    } else {
        switch (fmt) {
        case 6: // RGBA8
        case 5: // RGB5A3
            for (ch = 0; ch < 4; ch++) {
                m[5 * ch] = 1.0f;
            }
            bits = fmt == 5 ? 31.0f : 255.0f;
            break;
        case 4: // RGB565
            for (ch = 0; ch < 3; ch++) {
                m[5 * ch] = 1.0f;
            }
            m[19] = 1.0f;
            bits = 31.0f;
            break;
        case 0: // R4
        case 1: // R8
        case 8:
            for (ch = 0; ch < 4; ch++) {
                m[4 * ch] = 1.0f;
            }
            bits = fmt == 0 ? 15.0f : 255.0f;
            break;
        case 2: // RA4
        case 3: // RA8
            for (ch = 0; ch < 3; ch++) {
                m[4 * ch] = 1.0f;
            }
            m[15] = 1.0f;
            bits = fmt == 2 ? 15.0f : 255.0f;
            break;
        case 7: // A8
        case 9: // G8
        case 10: // B8
            for (ch = 0; ch < 4; ch++) {
                m[4 * ch + (fmt == 7 ? 3 : fmt == 9 ? 1 : 2)] = 1.0f;
            }
            break;
        case 11: // RG8
        case 12: // GB8
            for (ch = 0; ch < 3; ch++) {
                m[4 * ch + fmt - 11] = 1.0f;
            }
            m[12 + fmt - 10] = 1.0f;
            break;
        default:
            return false;
        }
    }
    for (ch = 0; ch < 4; ch++) {
        m[20 + ch] = bits;
        m[24 + ch] = 1.0f / bits;
    }
    if (fmt == 4 && !intensity) {
        m[21] = 63.0f;
        m[25] = 1.0f / 63.0f;
    }
    return true;
}

static const FpEntry* copy_program(const float colmat[28], bool depth)
{
    static struct {
        float m[28];
        bool depth;
        FpEntry e;
        bool used;
    } cache[16];
    static int next;
    int i;

    for (i = 0; i < 16; i++) {
        if (cache[i].used && cache[i].depth == depth && memcmp(cache[i].m, colmat, sizeof(cache[i].m)) == 0) {
            return &cache[i].e;
        }
    }
    i = next;
    next = (next + 1) % 16;
    if (cache[i].used) {
        dev_finish();
        dev_program_free(cache[i].e.mem);
        cache[i].used = false;
    }
    memcpy(cache[i].m, colmat, sizeof(cache[i].m));
    cache[i].depth = depth;
    if (fp_build(&cache[i].e, copy_gen(colmat, depth, &fp_scratch)) == NULL) {
        return NULL;
    }
    cache[i].used = true;
    return &cache[i].e;
}

// Draws a rectangle of the linear picture src, from (u0, v0) to (u1, v1), over the whole of dst, with the blend that is set.
// Only the box at (x, y) of w x h changes.
static void pass_quad(const DevTarget* dst, const DevTexture* src, float u0, float v0, float u1, float v1, const FpEntry* fp,
                      u32 x, u32 y, u32 w, u32 h, u32 func, float z)
{
    static const float clip[4][2] = { { -1, 1 }, { 1, 1 }, { 1, -1 }, { -1, -1 } };
    float scale[4] = { dst->width * 0.5f, dst->height * -0.5f, 1.0f, 0.0f };
    float offset[4] = { dst->width * 0.5f, dst->height * 0.5f, 0.0f, 0.0f };
    const float tc[4][2] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
    CopyVertex* q;
    u32 io;
    int i;

    q = dev_ring_alloc(4 * sizeof(CopyVertex), &io);
    if (q == NULL) {
        return;
    }
    for (i = 0; i < 4; i++) {
        q[i].pos[0] = clip[i][0];
        q[i].pos[1] = clip[i][1];
        q[i].pos[2] = z;
        q[i].pos[3] = 1.0f;
        q[i].tc[0] = tc[i][0];
        q[i].tc[1] = tc[i][1];
    }
    dev_target(dst);
    dev_viewport(scale, offset);
    dev_scissor(x, y, w, h);
    dev_depth(func != 7 || fp->depth, DEV_FUNC_NEVER + func, fp->depth);
    dev_alpha_test(false, 0, 0);
    dev_alpha_cover(false);
    dev_color_mask(true, true);
    dev_cull(false, false);
    dev_texture(0, src);
    tex_bind(0, NULL);
    use_vp(&copy_vp);
    use_fp(fp);
    for (i = 0; i < 16; i++) {
        dev_attrib(i, 0, 0, 0, VTX_F32);
    }
    dev_attrib(VA_POS, io, sizeof(CopyVertex), 4, VTX_F32);
    dev_attrib(VA_TEX0, io + 16, sizeof(CopyVertex), 2, VTX_F32);
    bound_layout = NULL;
    dev_draw(DEV_PRIM_QUADS, 4);
}

// Draws the src rectangle (the RSX's pixels) of the EFB's colour, or of its depth buffer, into all of dst (dw x dh). Two
// samples of a pixel are two texels side by side, four are 2x2: the middle of the pixel is between them, and the filter gives
// their mean.
static void copy_pass(const DevTarget* dst, u32 sx, u32 sy, u32 sw, u32 sh, const FpEntry* fp, bool linear,
                      bool depth)
{
    // Of a pixel's depths, the first.
    const float left = depth && multi.across == 2 ? (float) sx - 0.25f : (float) sx;
    const float top = depth && multi.down == 2 ? (float) sy - 0.25f : (float) sy;
    DevTexture t;
    int i;

    wipes_due((int) sx, (int) sy, (int) (sx + sw), (int) (sy + sh));
    dev_time_kind(DEV_KIND_COPY);
    memset(&t, 0, sizeof(t));
    t.offset = depth ? efb_target.depth_offset : efb_target.color_offset;
    t.pitch = efb_target.color_pitch;
    t.width = (u16) (efb->width * multi.across);
    t.height = (u16) (efb->height * multi.down);
    t.levels = 1;
    t.wrap_s = t.wrap_t = DEV_WRAP_CLAMP;
    // Depth bytes cannot be filtered.
    t.min_filter = t.mag_filter = (linear || multi.on) && !depth ? DEV_FILTER_LINEAR : DEV_FILTER_NEAREST;
    // The EFB is read as a texture: the draws into it must be done.
    dev_barrier();
    copies_unread = false;
    // A/B: no texture unit holds the destination while the copy renders into it, as Dolphin's PR 1689 (D3D).
    if (ps3_diag.gx_ab & 65536) {
        for (i = 1; i < 8; i++) {
            dev_texture(i, NULL);
        }
    }
    dev_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
    pass_quad(dst, &t, left / efb->width, top / efb->height, (left + (float) sw) / efb->width,
              (top + (float) sh) / efb->height, fp, 0, 0, dst->width, dst->height, 7, 0.5f);
    efb_bound = false;
    copies_unread = true;
}

static Xfb* xfb_for(u32 addr)
{
    Xfb* x;
    int i;

    for (i = 0; i < XFBS; i++) {
        if (xfbs[i].mem != NULL && xfbs[i].addr == addr) {
            return &xfbs[i];
        }
    }
    x = &xfbs[xfb_next];
    xfb_next = (xfb_next + 1) % XFBS;
    x->addr = addr;
    return x;
}

// A/B: reads a fighter's shadow copy back once the RSX wrote it, as the black floor's suspect. Its 2-pixel border is
// always white on the GameCube; the inside is white but for the fighter. The PPE waits for the RSX at each one.
static void check_shadow(const TexEntry* e)
{
    static u32 copies, dark, dark_edge, lines, last;
    const volatile u8* m = e->mem;
    u32 x, y, in = 0, in_dark = 0, edge = 0, edge_dark = 0, sum = 0;

    dev_finish();
    for (y = 8; y < 248; y += 8) {
        for (x = 8; x < 248; x += 8) {
            u32 r = (*(const volatile u32*) (m + y * e->pitch + x * 4) >> 16) & 0xFF;

            in++;
            in_dark += r < 64;
            sum += r;
        }
    }
    for (x = 0; x < 256; x += 8) {
        u32 r[4] = { *(const volatile u32*) (m + x * 4), *(const volatile u32*) (m + 255 * e->pitch + x * 4),
                     *(const volatile u32*) (m + x * e->pitch), *(const volatile u32*) (m + x * e->pitch + 255 * 4) };
        int k;

        for (k = 0; k < 4; k++) {
            edge++;
            edge_dark += ((r[k] >> 16) & 0xFF) < 64;
        }
    }
    copies++;
    dark += in_dark * 2 > in;
    dark_edge += edge_dark * 10 > edge;
    if ((in_dark * 2 > in || edge_dark * 10 > edge) && lines < 30) {
        lines++;
        ps3_log("shadow check: present %u copy to %08x dark: inside %u of %u (mean %u), border %u of %u\n",
                stats.presents, e->addr, in_dark, in, sum / in, edge_dark, edge);
    }
    if (stats.presents - last >= 60) {
        ps3_log("shadow check: %u copies, %u mostly dark inside, %u with a dark border\n", copies, dark, dark_edge);
        copies = dark = dark_edge = lines = 0;
        last = stats.presents;
    }
}

// The depth buffer in main memory for gx_rsx_peek_z: one depth for each of the game's pixels across, of every second line,
// every fourth at 1280x720 and every eighth at 1920x1080. That is 400 to 670 KB. One copy is enough: when the RSX writes it during a read, the reader gets this picture's depth or the last one's.
#define PEEK_BYTES (1u << 20)
#define PEEK_PICTURES 3 // the pictures copied after a peek: the GP thread may be two behind the game
static const volatile u32* peek_mem;
static volatile u32 peek_left;
static volatile bool peek_ready;
static u32 peek_count, peek_range[2]; // for the log

static void peek_copy(u32 lines)
{
    const int rows = (int) lines;
    const u32 step = efb->peek_step;

    stats.peeks = peek_count;
    stats.peek_min = peek_range[0];
    stats.peek_max = peek_range[1];
    peek_count = 0;
    if (peek_left == 0 || peek_mem == NULL) {
        peek_ready = false;
        return;
    }
    peek_left--;
    lines = (lines + step - 1) / step;
    lines = lines > PEEK_BYTES / 4 / EFB_WIDTH ? PEEK_BYTES / 4 / EFB_WIDTH : lines;
    wipes_due(0, 0, efb->width, rows);
    dev_time_kind(DEV_KIND_DEPTH);
    // Of more samples, the first.
    dev_read_points((u32*) peek_mem, efb_target.depth_offset, efb_target.depth_pitch, (u32) efb->x_num * multi.across, efb->x_den, step * multi.down,
                    EFB_WIDTH, lines);
    dev_time_kind(DEV_KIND_COPY);
    peek_ready = true;
}

u32 gx_rsx_peek_z(u32 x, u32 y)
{
    const EfbSize* size = efb;
    u32 z, at;

    peek_left = PEEK_PICTURES;
    // Nothing read yet: the far plane.
    if (!peek_ready || x >= EFB_WIDTH || y >= EFB_HEIGHT) {
        return 0xFFFFFF;
    }
    at = y * size->y_num / size->y_den / size->peek_step * EFB_WIDTH + x;
    if (at >= PEEK_BYTES / 4) {
        return 0xFFFFFF;
    }
    z = peek_mem[at] >> 8;
    if (peek_count++ == 0) {
        peek_range[0] = peek_range[1] = z;
    }
    peek_range[0] = z < peek_range[0] ? z : peek_range[0];
    peek_range[1] = z > peek_range[1] ? z : peek_range[1];
    return z;
}

// The EFB has one colour everywhere: from here on it is a plain picture without depths, and the memory with samples waits.
static void bare_enter(void)
{
    u32 offset;
    void* mem;

    if (efb_box[2] > efb_box[0] || (mem = dev_surface_take(&offset)) == NULL) {
        return;
    }
    bare.samples = efb_target;
    bare.across = multi.across;
    bare.down = multi.down;
    bare.on = true;
    multi.on = false;
    multi.across = multi.down = 1;
    efb_color = mem;
    efb_target.color_offset = offset;
    efb_target.color_pitch = EFB_PITCH;
    efb_target.depth_offset = efb_target.depth_pitch = 0;
    efb_target.samples = 1;
    wipes[WIPE_COLOR].n = 0;
    wipe_add(WIPE_COLOR, 0, 0, efb->width, efb->height, efb_base);
    // Earlier draws may still read this memory, and the first ones here read the copies.
    dev_barrier();
    copies_unread = false;
    efb_bound = false;
    memo.state_ok = false;
}

// The EFB is the memory with samples again. Its colours are those of the last clear, where others wait too.
static void bare_end(void)
{
    dev_surface_give(efb_target.color_offset);
    efb_target = bare.samples;
    efb_color = multi.mem;
    multi.on = true;
    multi.across = bare.across;
    multi.down = bare.down;
    bare.on = false;
    efb_bound = false;
    memo.state_ok = false;
    wipes[WIPE_COLOR].n = 0;
}

// The same, with all that the plain picture has: something with depths is drawn over it.
static void bare_leave(void)
{
    const u32 offset = efb_target.color_offset;
    DevTexture src;

    if (!bare.on) {
        return;
    }
    wipes_due(0, 0, efb->width, efb->height);
    bare_end();
    bare.left++;
    bare.hold = 600;
    memset(&src, 0, sizeof(src));
    src.offset = offset;
    src.pitch = EFB_PITCH;
    src.width = efb->width;
    src.height = efb->height;
    src.levels = 1;
    src.wrap_s = src.wrap_t = DEV_WRAP_CLAMP;
    src.min_filter = src.mag_filter = DEV_FILTER_NEAREST;
    dev_time_kind(DEV_KIND_COPY);
    dev_barrier();
    dev_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
    pass_quad(&efb_target, &src, 0.0f, 0.0f, 1.0f, 1.0f, &plain, 0, 0, efb->width, efb->height, 7, 0.5f);
    dev_barrier();
    efb_touch(0, 0, efb->width, efb->height);
    efb_bound = false;
    fp_current = NULL;
    tex_forget();
}

// GX_RSX_SMOOTH. Where the 3D of a picture ends (ps3_gx_scene_end), it goes to the SPUs, and the EFB takes the 3D of the picture
// before, which they have done by now. The flat part of the new picture is drawn over that one: it is as early as without
// antialiasing, the 3D is one picture later, and the RSX need not wait.
static struct {
    void* mem; // NULL: none
    u32 offset;
    u16 width, height;
    u32 at; // stats.xfb_copies when it was made
} scene;

// How long the SPUs may take: nearly a picture while the RSX goes on, and less where it waits for them.
enum { SMOOTH_US = 13000 };

static void scene_drop(void)
{
    if (scene.mem != NULL) {
        // The SPUs may be writing to it still.
        dev_smooth_wait();
        dev_surface_give(scene.offset);
        scene.mem = NULL;
    }
}

static void scene_end(GpState* s)
{
    void* next;
    u32 offset;
    // The lines that are shown: the EFB has more.
    const u16 height = (u16) efb_line(448);

    (void) s;
    batch_flush();
    if (!(ways & GX_RSX_SMOOTH)) {
        dev_smooth_end();
    }
    // A flat picture has nothing to smooth, and need not come later.
    if (!(ways & GX_RSX_SMOOTH) || veil.on || efb_box[2] <= efb_box[0] || deep_draws == 0) {
        scene_drop();
        return;
    }
    // A scene of some pictures ago would flash up.
    if (scene.mem != NULL && (scene.width != efb->width || scene.height != height || scene.at + 1 != stats.xfb_copies)) {
        scene_drop();
    }
    wipes_due(0, 0, efb->width, height);
    dev_time_kind(DEV_KIND_COPY);
    if (!dev_smooth(efb_target.color_offset, efb->width, height, SMOOTH_US)) {
        scene_drop();
        return;
    }
    if (scene.mem != NULL) {
        next = scene.mem;
        offset = scene.offset;
        dev_barrier();
    } else {
        // The first: this scene is shown twice, and the RSX waits for it this once.
        DevTexture src;

        next = dev_surface_take(&offset);
        memset(&src, 0, sizeof(src));
        src.offset = efb_target.color_offset;
        src.pitch = EFB_PITCH;
        src.width = efb->width;
        src.height = height;
        src.levels = 1;
        src.wrap_s = src.wrap_t = DEV_WRAP_CLAMP;
        src.min_filter = src.mag_filter = DEV_FILTER_NEAREST;
        dev_smooth_wait();
        dev_barrier();
        dev_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
        {
            DevTarget dst = { offset, EFB_PITCH, 0, 0, efb->width, height };

            pass_quad(&dst, &src, 0.0f, 0.0f, 1.0f, 1.0f, &plain, 0, 0, dst.width, dst.height, 7, 0.5f);
        }
        dev_barrier();
        fp_current = NULL;
        tex_forget();
    }
    scene.mem = efb_color;
    scene.offset = efb_target.color_offset;
    scene.width = efb->width;
    scene.height = height;
    scene.at = stats.xfb_copies;
    efb_color = next;
    efb_target.color_offset = offset;
    copies_unread = false;
    efb_bound = false;
    memo.state_ok = false;
    efb_touch(0, 0, efb->width, height);
}

// GX_RSX_MULTI: the EFB is memory of its own, with two or four samples in each pixel, colours and depths; every copy of it takes
// the mean. All of the picture is drawn there, the flat part too: where the samples are the same, the mean is what was drawn.
static bool surface_settle(bool all);

// The memory from there on goes to the pool, as far as that takes it.
static void multi_lend(u32 used)
{
    for (used = (used + SURFACE_BYTES - 1) / SURFACE_BYTES * SURFACE_BYTES; used + SURFACE_BYTES <= MULTI_BYTES; used += SURFACE_BYTES) {
        dev_surface_lend((u8*) multi.mem + used, multi.offset + used);
    }
}

// The bytes of a line, and of all colours, of an EFB with these samples in each pixel.
static u32 multi_size(const EfbSize* e, u32 samples, u32* pitch)
{
    // The RSX clears whole blocks of lines: a clear of 1273 went at least 3 lines past the end, over the copies' fragment
    // program, and each copy took 3.6 s. The size of a block is not known; ZCull's areas are 64 lines.
    *pitch = dev_target_pitch(e->width * 8u);
    return *pitch * ((e->height + 63u) & ~63u) * (samples / 2);
}

// GX_RSX_ADAPT: how many samples the next picture gets. Four take the RSX a third more than two in the benchmark at 1920x1080, and 1.14 times
// as much without the mean of the samples, which is 4.1 and 1.9 ms there. Fewer at once when a picture was near the limit, and
// more only after two seconds in which each would have had time for them.
// One sample is not a third step: on the PS3 it saves only 1 ms more, and what two samples take has had no late picture.
#define ADAPT_MOST 16200 // us, of 16,683
#define ADAPT_AHEAD 3     // pictures: a change shows this much later than the load that asked for it
#define ADAPT_BACK 14500
#define ADAPT_CALM 120

// Two samples when a scene opens: a calm menu before it had four, with which its first pictures took the RSX twice 17 ms and more.
static volatile u32 scenes;
void gx_rsx_scene(void)
{
    scenes++;
}

// The load that is coming: as it has risen over the last two known pictures. A rise in one picture alone counts for a third.
static u32 load_ahead(u32 us)
{
    static u32 before[2];
    const u32 low = before[0] < before[1] ? before[0] : before[1];
    const u32 high = before[0] < before[1] ? before[1] : before[0];
    u32 rise = 0;

    if (low != 0 && us > high) {
        rise = us - high < (us - low) / 2 ? us - high : (us - low) / 2;
        rise = rise * ADAPT_AHEAD + (us - high) / 3;
    }
    before[0] = before[1];
    before[1] = us;
    return us + rise;
}

static u32 multi_adapt(u32 us)
{
    static u32 calm, changes, low_pictures, pictures, scenes_seen;
    // The mean of four samples and of two, us: by the pixels of the picture.
    const u32 kpixels = efb->width * efb_line(448) / 1000;
    const u32 mean4 = 4100 * kpixels / 2073, mean2 = 1900 * kpixels / 2073;
    u32 four;

    pictures++;
    low_pictures += multi.samples == 2;
    if (pictures % 1800 == 0) {
        ps3_log("backend: samples by load: %u changes, %u of %u pictures with two\n", changes, low_pictures, pictures);
    }
    if (scenes_seen != scenes) {
        scenes_seen = scenes;
        calm = 0;
        changes += multi.samples != 2;
        return 2;
    }
    if (us == 0) {
        return multi.samples == 2 ? 2 : 4;
    }
    if (multi.samples != 2) {
        const bool much = load_ahead(us) > ADAPT_MOST;

        calm = 0;
        changes += much;
        return much ? 2 : 4;
    }
    // Four samples with half of the jets' sprites come before two with all of them.
    four = (us > mean2 ? us - mean2 : 0) * 5 / 4 + mean4;
    calm = four < ADAPT_BACK + jets_to_save(4, kpixels) ? calm + 1 : 0;
    if (calm < ADAPT_CALM) {
        return 2;
    }
    calm = 0;
    changes++;
    if (four >= ADAPT_BACK) {
        jets_halve();
    }
    return 4;
}

// The RSX's time on a picture that was not known before, or 0. The first ones known after a change of the samples are from before it.
static u32 load_new(void)
{
    static u32 last;
    u32 picture, us = dev_picture_us(&picture);

    if (picture == last || stats.xfb_copies - multi.since < 6) {
        return 0;
    }
    last = picture;
    return us;
}

// Nothing is on loan (multi_ready), or the samples change by load.
static void multi_change(u32 samples)
{
    u32 pitch;

    dev_target_leave(multi.offset);
    if (multi.on) {
        dev_target_leave(multi.offset + multi.size);
    } else {
        dev_surface_give(efb_target.color_offset);
    }
    local_full = false;
    multi.on = samples > 1;
    multi.samples = (u8) samples;
    multi.across = multi.on ? 2 : 1;
    multi.down = samples == 4 ? 2 : 1;
    if (multi.on) {
        multi.size = multi_size(efb, samples, &pitch);
        efb_color = multi.mem;
        efb_target.color_offset = multi.offset;
        efb_target.depth_offset = multi.offset + multi.size;
        dev_target_place(efb_target.color_offset, multi.size, pitch, false, samples);
        dev_target_place(efb_target.depth_offset, multi.size, pitch, true, samples);
        efb_target.color_pitch = efb_target.depth_pitch = pitch;
        if (!multi.adapt) {
            multi_lend(multi.size * 2);
        }
    } else {
        dev_target_place(multi.offset, SURFACE_BYTES, EFB_PITCH, true, 1);
        multi_lend(SURFACE_BYTES);
        efb_color = dev_surface_take(&efb_target.color_offset);
        efb_target.depth_offset = multi.offset;
        efb_target.color_pitch = efb_target.depth_pitch = EFB_PITCH;
    }
    efb_target.samples = (u16) samples;
    multi.since = stats.xfb_copies;
    ps3_log("backend: samples a pixel: %u, after %u pictures\n", samples, multi_tries);
}

// Whether the memory for other samples is free. The surfaces on loan leave the EFB, the finished pictures and the screen by
// themselves in the next pictures, as nobody gets them anew. Textures that keep one get memory of their own.
static bool multi_ready(void)
{
    int i;

    if (!multi.due) {
        multi.due = true;
        multi_tries = 0;
    }
    scene_drop();
    while (surface_settle(true)) {
        memo.state_ok = false;
    }
    if (dev_surface_recall()) {
        multi.due = false;
        return true;
    }
    if (++multi_tries == 8) {
        // One that found no memory of its own.
        free_textures(true);
        textures_bound = false;
        // And an address that the game has left keeps its picture. If it does show it again, one picture is missing.
        for (i = 0; i < XFBS; i++) {
            if (xfbs[i].mem != NULL) {
                dev_surface_give(xfbs[i].offset);
                xfbs[i].mem = NULL;
            }
        }
    }
    return false;
}

// Between two pictures: a new size or other ways, with an EFB as gx_rsx_init leaves it.
static void efb_change(void)
{
    unsigned w = ways_wanted;
    const bool resized = efb != efb_wanted;
    const u32 us = load_new();
    const bool adapt = (w & GX_RSX_ADAPT) && (w & GX_RSX_MULTI4) && (w & GX_RSX_MULTI);
    const u32 samples = !(w & GX_RSX_MULTI) ? 1 : adapt && multi.adapt && !resized ? multi_adapt(us) : (w & GX_RSX_MULTI4) ? 4 : 2;
    const bool multi_new = samples != multi.samples || (resized && samples > 1) || adapt != multi.adapt;

    jets_step(us, multi.samples, efb->width * efb_line(448) / 1000);
    lean_step(us);
    if (aniso != aniso_wanted) {
        aniso = aniso_wanted;
        textures_bound = false;
    }
    if (adapt && multi.adapt && !resized && ways == w) {
        if (multi_new) {
            // The memory is all here, and the clears that wait stay: the game's last one is the ground of the next picture.
            multi_change(samples);
            dev_zcull(efb_target.depth_offset, efb->width, efb->height, samples);
            dev_target(&efb_target);
            efb_bound = true;
            memo.state_ok = false;
            dev_scissor(0, 0, efb->width, efb->height);
            dev_color_mask(true, true);
            dev_clear(true, true, true, efb_base, 0xFFFFFF);
        }
        return;
    }
    if (multi_new && !multi_ready()) {
        // All of it in one of the next pictures.
        return;
    }
    if (!multi_new && multi.due) {
        // Not wanted any more. What is recalled goes to the pool again.
        multi.due = false;
        dev_surface_recall_end();
    }
    if (!resized && ways == w) {
        return;
    }
    if ((ways ^ w) & GX_RSX_SHORT_PROGRAMS) {
        const bool on = (w & GX_RSX_SHORT_PROGRAMS) != 0;

        tev_set_simplify(on);
        fp_set_propagation(on);
        fp_set_peephole(on);
        fp_set_compaction(on);
        clear_fp_cache();
    }
    if ((ways ^ w) & GX_RSX_MAIN_TEXTURES) {
        // Each goes to the other memory when it is next drawn with.
        free_textures(true);
        textures_bound = false;
        main_full = false;
        ps3_log("backend: textures go to %s memory\n", (w & GX_RSX_MAIN_TEXTURES) ? "main" : "the RSX's");
    }
    ways = w;
    dev_memory_modes((w & GX_RSX_TILED) != 0, (w & GX_RSX_ZCULL) != 0);
    efb = efb_wanted;
    if (multi_new) {
        multi.adapt = adapt;
        multi_change(samples);
        if (adapt) {
            u32 pitch;

            // What four samples do not need.
            multi_lend(multi_size(efb, 4, &pitch) * 2);
        }
    }
    if (resized || multi_new) {
        dev_zcull(efb_target.depth_offset, efb->width, efb->height, efb_target.samples);
    }
    peek_ready = false;
    efb_target.width = efb->width;
    efb_target.height = efb->height;
    wipes[WIPE_COLOR].n = wipes[WIPE_DEPTH].n = 0;
    dev_target(&efb_target);
    efb_bound = true;
    dev_scissor(0, 0, efb->width, efb->height);
    dev_color_mask(true, true);
    dev_clear(true, true, true, 0xFF000000, 0xFFFFFF);
    efb_box[2] = efb_box[0];
    efb_base = 0xFF000000;
    ps3_log("backend: the EFB is %ux%u\n", efb->width, efb->height);
}

void gx_rsx_set_size(int size, bool wide)
{
    efb_wanted = &efb_sizes[size][wide];
    wide_wanted = wide;
}

void gx_rsx_size(int size, bool wide, int* w, int* h)
{
    const EfbSize* e = &efb_sizes[size][wide];

    *w = e->width;
    *h = 448 * e->y_num / e->y_den;
}

void gx_rsx_set_ways(unsigned w)
{
    ways_wanted = w;
}

void gx_rsx_set_aniso(int samples)
{
    aniso_wanted = samples;
}

// Moves the texture that kept an EFB's memory (copy_by_swap) and was not drawn for longest to memory of its own size.
static bool surface_settle(bool all)
{
    TexEntry* e = NULL;
    DevTexture src;
    void* mem;
    u32 offset, pitch;
    int i;

    for (i = 0; i < tex_top; i++) {
        if (tex_cache[i].used && tex_cache[i].surface && (e == NULL || tex_cache[i].frame < e->frame)) {
            e = &tex_cache[i];
        }
    }
    if (e == NULL || (!all && frame - e->frame < 2)) {
        return false;
    }
    pitch = (e->copy_w * 4u + 63) & ~63u;
    mem = dev_local_alloc_top(128, pitch * e->copy_h, &offset);
    if (mem == NULL) {
        return false;
    }
    memset(&src, 0, sizeof(src));
    src.offset = e->offset;
    src.pitch = e->pitch;
    src.width = e->copy_w;
    src.height = e->copy_h;
    src.levels = 1;
    src.wrap_s = src.wrap_t = DEV_WRAP_CLAMP;
    src.min_filter = src.mag_filter = DEV_FILTER_NEAREST;
    dev_time_kind(DEV_KIND_COPY);
    dev_blend(false, DEV_ONE, DEV_ZERO, DEV_EQ_ADD);
    {
        DevTarget dst = { offset, pitch, 0, 0, e->copy_w, e->copy_h };

        pass_quad(&dst, &src, 0.0f, 0.0f, 1.0f, 1.0f, &plain, 0, 0, dst.width, dst.height, 7, 0.5f);
    }
    dev_surface_give(e->offset);
    tex_surfaces--;
    e->surface = false;
    e->mem = mem;
    e->offset = offset;
    e->pitch = pitch;
    tex_gen_now++;
    return true;
}

// A copy of a large part of the EFB that clears it: the EFB's memory becomes the texture, and the EFB gets other memory with
// what it would hold, so nothing is copied. The menus draw a pilot and a machine each in a picture of its own this way. Only
// where the EFB has nothing outside the rectangle, and the format keeps every bit. At most SWAPS textures: each keeps
// 11 MB.
#define SWAPS 4
static bool copy_by_swap(const GpState* s, u32 addr, u32 w, u32 h, u32 cw, u32 ch)
{
    TexEntry* e = find_efb_texture(addr, w, h);
    void* next;
    u32 offset;

    if (multi.on || multi.due || bare.on || cw * ch * 4 < (u32) efb->width * efb_line(448) || !((s->bp[0x41] >> 3) & 1) ||
        (!((s->bp[0x41] >> 4) & 1) && efb_has_alpha(s)) || !efb_only_in(0, 0, cw, ch)) {
        return false;
    }
    if (e != NULL && e->surface) {
        // Draws so far may read it: the barrier below comes before the new ones into it.
        dev_surface_give(e->offset);
    } else {
        if (tex_surfaces == SWAPS && !surface_settle(false)) {
            return false;
        }
        if (e != NULL) {
            tex_evict(e);
        }
        e = tex_slot();
        memset(e, 0, sizeof(*e));
        e->used = e->efb = e->surface = true;
        e->addr = addr;
        e->width = w;
        e->height = h;
        e->levels = 1;
        e->pitch = EFB_PITCH;
        tex_link(e);
        tex_gen_now++;
        tex_surfaces++;
    }
    // What waits elsewhere is of no use to the texture. surface_settle may have bound another target.
    efb_bound = false;
    wipes_due(0, 0, (int) cw, (int) ch);
    wipes[WIPE_COLOR].n = 0;
    next = dev_surface_take(&offset);
    e->copy_w = (u16) cw;
    e->copy_h = (u16) ch;
    e->mem = efb_color;
    e->offset = efb_target.color_offset;
    e->frame = frame;
    e->bytes = (u32) e->width * e->height / 2;
    e->stamp = ps3_mem_stamp();
    efb_color = next;
    efb_target.color_offset = offset;
    // Its draws are done before one reads it, and those that read the older picture before the new ones.
    dev_barrier();
    copies_unread = false;
    dev_target(&efb_target);
    efb_bound = true;
    wipe_add(WIPE_COLOR, 0, 0, efb->width, efb->height, efb_base);
    efb_box[2] = efb_box[0];
    stats.copy_swaps++;
    return true;
}

// Clears a rectangle of the EFB as the modes of the colour, the alpha and the depth say.
static void efb_clear(const GpState* s, int x0, int y0, int x1, int y1, u32 argb, u32 z)
{
    const u32 cm0 = s->bp[0x41];
    const bool rgb = (cm0 >> 3) & 1, alpha = ((cm0 >> 4) & 1) || !efb_has_alpha(s);

    if ((s->bp[0x40] >> 4) & 1) {
        wipe_add(WIPE_DEPTH, x0, y0, x1, y1, z);
    }
    if (rgb && alpha) {
        wipe_add(WIPE_COLOR, x0, y0, x1, y1, argb);
        efb_cleared((u32) x0, (u32) y0, (u32) (x1 - x0), (u32) (y1 - y0), argb,
                    x0 == 0 && y0 == 0 && x1 == efb->width && y1 >= (int) efb_line(448));
    } else if (rgb || ((cm0 >> 4) & 1)) {
        // One without the other cannot wait with those that have both.
        wipes_due(x0, y0, x1, y1);
        dev_target(&efb_target);
        efb_bound = true;
        dev_time_kind(DEV_KIND_COPY);
        dev_scissor((u32) x0, (u32) y0, (u32) (x1 - x0), (u32) (y1 - y0));
        dev_color_mask(true, true);
        dev_clear(rgb, !rgb, false, argb, 0);
        efb_touch(x0, y0, x1, y1);
    }
}

static void wipe(GpState* s, u32 argb)
{
    const u32 *x = s->xf_regs, dst = s->bp[0x42];
    const float at[4] = { u2f(x[0x1D]) - fabsf(u2f(x[0x1A])), u2f(x[0x1E]) - fabsf(u2f(x[0x1B])),
                          u2f(x[0x1D]) + fabsf(u2f(x[0x1A])), u2f(x[0x1E]) + fabsf(u2f(x[0x1B])) };
    int off[2], box[4], i;

    batch_flush();
    scissor_offset(s, &off[0], &off[1]);
    for (i = 0; i < 4; i++) {
        const u32 corner = s->bp[0x20 + i / 2];
        const int edge = (int) ((i & 1 ? corner : corner >> 12) & 0x7FF) + i / 2, view = (int) floorf(at[i] + 0.5f);
        const int most = i & 1 ? EFB_HEIGHT : EFB_WIDTH;

        box[i] = (i < 2 ? (edge > view ? edge : view) : (edge < view ? edge : view)) - off[i & 1];
        box[i] = box[i] < 0 ? 0 : box[i] > most ? most : box[i];
    }
    if (box[2] <= box[0] || box[3] <= box[1]) {
        return;
    }
    if (!efb_has_alpha(s)) {
        argb |= 0xFF000000;
    } else if ((dst >> 8) & 1) {
        argb = (argb & 0xFFFFFF) | (dst & 0xFF) << 24;
    }
    efb_clear(s, (int) efb_column((u32) box[0]), (int) efb_line((u32) box[1]), (int) efb_column((u32) box[2]), (int) efb_line((u32) box[3]), argb,
              0xFFFFFF);
    memo.state_ok = false;
}

// What the textures take of the RSX's memory: those that the last two seconds used, and those that are only kept.
static void tex_log(void)
{
    u32 now = 0, kept = 0, copies = 0, old = 0;
    int i;

    for (i = 0; i < tex_top; i++) {
        const TexEntry* e = &tex_cache[i];

        if (e->used && !e->main && !e->surface && e->mem != NULL) {
            *(frame - e->frame < 480 ? e->efb ? &copies : &now : e->efb ? &old : &kept) += dev_local_size(e->mem);
        }
    }
    ps3_log("backend: KB of textures: %u in use, %u only kept; of the EFB's copies: %u and %u\n", now >> 10, kept >> 10,
            copies >> 10, old >> 10);
}

// The game is done with the copies to keep: from here on they go as the others do.
static void copies_over(void)
{
    int i;

    for (i = 0; i < tex_top; i++) {
        tex_cache[i].keep = false;
    }
}

static void efb_copy(GpState* s)
{
    u32 v = s->bp[BP_EFB_COPY], tl = s->bp[0x49], wh = s->bp[0x4A];
    u32 sx = tl & 0x3FF, sy = (tl >> 10) & 0x3FF, sw = (wh & 0x3FF) + 1, sh = ((wh >> 10) & 0x3FF) + 1;
    u32 addr = (s->bp[0x4B] & 0xFFFFFF) << 5;
    uint64_t t = ps3_prof_now();

    if ((v >> 21) & 1) { // no copy at all: ps3_gx_copies_over in GXFrameBuf.c
        copies_over();
        return;
    }
    batch_flush();
    stats.efb_copies++;
    if (trace_left != 0) {
        trace_left--;
        ps3_log("backend: EFB copy %#x from (%u, %u) %ux%u to %08x\n", v, sx, sy, sw, sh, addr);
    }
    if (sx + sw > EFB_WIDTH) {
        sw = EFB_WIDTH - sx;
    }
    if (sy + sh > EFB_HEIGHT) {
        sh = EFB_HEIGHT - sy;
    }
    // The rectangle in the RSX's EFB.
    u32 rx = efb_column(sx), ry = efb_line(sy), rw = efb_column(sx + sw) - rx, rh = efb_line(sy + sh) - ry;
    bool fresh = false;
    if ((v >> 14) & 1) {
        // The GX frame ends here, not at the present, which may come during the next frame's draws.
        frame_draws = deep_draws = 0;
        gx_frame++;
        if (gx_frame % 1800 == 0) {
            dev_local_log();
            tex_log();
        }
        bare.may = false;
        if (!bare.on) {
            peek_copy(ry + rh);
        }
        // Display copy: an RSX surface for the XFB at addr, the lines scaled as the copy's Y scale says.
        u32 ys = s->bp[0x4E] & 0x1FF;
        float yscale = ys == 0 ? 1.0f : ((v >> 10) & 1) ? 256.0f / (float) ys : (float) ys / 256.0f;
        u32 lines = (u32) (1.0f + (float) (sh - 1) * yscale);
        Xfb* x = xfb_for(addr);

        lines = efb_line(lines > XFB_MAX_HEIGHT ? XFB_MAX_HEIGHT : lines);
        {
            static const float ident[28] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0,
                                             255, 255, 255, 255, 1 / 255.0f, 1 / 255.0f, 1 / 255.0f, 1 / 255.0f };
            void* next;
            u32 next_offset;

            // The older picture at this address goes back; the screen may still show it.
            if (x->mem != NULL) {
                dev_surface_give(x->offset);
            }
            next = dev_surface_take(&next_offset);
            x->width = (u16) rw;
            x->height = (u16) lines;
            x->wide = wide_wanted;
            // The whole EFB, cleared next: it becomes the picture itself, and another surface the EFB.
            if (!multi.on && rx == 0 && ry == 0 && rw == efb->width && lines == rh && ((v >> 11) & 1) &&
                ((s->bp[0x41] >> 3) & 1) && (((s->bp[0x41] >> 4) & 1) || !efb_has_alpha(s))) {
                wipes_due((int) rx, (int) ry, (int) (rx + rw), (int) (ry + rh));
                wipes[WIPE_COLOR].n = 0;
                x->mem = efb_color;
                x->offset = efb_target.color_offset;
                efb_color = next;
                efb_target.color_offset = next_offset;
                fresh = true;
                stats.xfb_swaps++;
                // Earlier draws may still read the older picture.
                dev_barrier();
            } else {
                const FpEntry* fp = copy_program(ident, false);
                DevTarget t = { next_offset, EFB_PITCH, 0, 0, (u16) rw, (u16) lines };

                x->mem = next;
                x->offset = next_offset;
                if (fp != NULL) {
                    copy_pass(&t, rx, ry, rw, rh, fp, lines != rh, false);
                }
            }
            stats.xfb_copies++;
            if (bare.on && fresh) {
                bare_end();
                wipe_add(WIPE_COLOR, 0, 0, efb->width, efb->height, efb_base);
                efb_box[2] = efb_box[0];
                fresh = false;
                if (++bare.pictures % 600 == 0) {
                    ps3_log("backend: %u pictures with a plain end, %u more had depths after it\n", bare.pictures, bare.left);
                }
            }
            // A picture that is not copied whole, or not cleared by that.
            bare_leave();
            bare.hold -= bare.hold != 0;
        }
    } else if (!((v >> 23) & 1)) { // bit 23: only the clear (ps3_gx_clear_only in GXFrameBuf.c)
        // Texture copy: an RSX texture registered for addr, which texture loads at addr then use.
        u32 tpf = (v >> 3) & 0xF, fmt = tpf / 2 + (tpf & 1) * 8;
        bool intensity = (v >> 15) & 1, half = (v >> 9) & 1;
        u32 dw = half ? (sw + 1) / 2 : sw, dh = half ? (sh + 1) / 2 : sh;
        // Bit 22: the RSX's texture has all pixels, and stays (ps3_gx_copy_whole in GXFrameBuf.c).
        const bool whole = (v >> 22) & 1, less = half && !whole;
        u32 cw = less ? (rw + 1) / 2 : rw, ch = less ? (rh + 1) / 2 : rh;
        float colmat[28];
        TexEntry* e;
        // PE pixel format Z24: GXCopyTex of a z format, the formats as for colour (Dolphin).
        bool depth = (s->bp[0x43] & 7) == 3;

        if (depth) {
            bare_leave();
        }
        if (fmt == 6 && !intensity && !half && !depth && ((v >> 11) & 1) && rx == 0 && ry == 0 &&
            copy_by_swap(s, addr, dw, dh, cw, ch)) {
            // Done.
        } else if (!copy_colmat(fmt, intensity && !depth, colmat)) {
            unsupported(depth ? U_DEPTH_COPY : U_COPY_FORMAT, depth ? "a depth copy format" : "an EFB copy format");
        } else {
            const FpEntry* fp = copy_program(colmat, depth);

            e = find_efb_texture(addr, dw, dh);
            if (e != NULL && (e->copy_w != cw || e->copy_h != ch || e->surface)) {
                tex_evict(e);
                e = NULL;
            }
            if (e == NULL) {
                e = tex_slot();
                memset(e, 0, sizeof(*e));
                e->pitch = (cw * 4 + 63) & ~63u;
                e->mem = tex_alloc(e->pitch * ch, &e->offset, true);
                if (e->mem != NULL) {
                    e->used = true;
                    e->efb = true;
                    e->addr = addr;
                    e->width = dw;
                    e->height = dh;
                    e->copy_w = (u16) cw;
                    e->copy_h = (u16) ch;
                    e->levels = 1;
                    tex_link(e);
                    tex_gen_now++;
                }
            }
            if (e != NULL && e->used && fp != NULL) {
                DevTarget t = { e->offset, e->pitch, 0, 0, (u16) cw, (u16) ch };

                e->frame = frame;
                e->keep = whole;
                // At least the texture data's size: 4 bits a texel.
                e->bytes = dw * dh / 2;
                e->stamp = ps3_mem_stamp();
                copy_pass(&t, rx, ry, rw, rh, fp, less, depth);
                // lbshadow.c's shadows are 256x256.
                if ((ps3_diag.gx_ab & 131072) && dw == 256 && dh == 256) {
                    check_shadow(e);
                }
            }
        }
    }
    if ((v >> 11) & 1) {
        u32 ar = s->bp[0x4F], gb = s->bp[0x50], cm0 = s->bp[0x41];
        u32 argb = ((ar >> 8) & 0xFF) << 24 | (ar & 0xFF) << 16 | ((gb >> 8) & 0xFF) << 8 | (gb & 0xFF);

        if (!efb_has_alpha(s)) {
            argb |= 0xFF000000;
        }
        efb_bound = false;
        // An EFB without alpha reads as 1, whatever this memory had.
        efb_clear(s, (int) rx, (int) ry, (int) (rx + rw), (int) (ry + rh), argb, s->bp[0x51] & 0xFFFFFF);
    }
    if ((v >> 14) & 1) {
        efb_change();
        bare.may = !bare.deep;
        bare.deep = false;
    } else if (!((v >> 23) & 1) && ((v >> 11) & 1) && rw * rh * 4 >= (u32) efb->width * efb_line(448)) {
        bare.may = true;
    }
    bare.may = bare.may && multi.on && bare.hold == 0;
    // The pass changed the RSX state the GX draws keep, and a texture at addr may now be the copy.
    fp_current = NULL;
    memo.state_ok = false;
    tex_forget();
    ps3_prof_lap(PROF_COPY, &t);
}

static void tlut_load(GpState* s)
{
    u32 addr = (s->bp[0x64] & 0xFFFFFF) << 5, t = s->bp[BP_LOAD_TLUT1];
    u32 off = (t & 0x3FF) << 9, bytes = ((t >> 10) & 0x7FF) << 5;
    const u8* src = OSPhysicalToCached(addr);

    if (src == NULL || off >= sizeof(tmem_tlut)) {
        return;
    }
    if (off + bytes > sizeof(tmem_tlut)) {
        bytes = sizeof(tmem_tlut) - off;
    }
    memcpy(tmem_tlut + off, src, bytes);
    tlut_loads++;
}

static void tex_invalidate(GpState* s)
{
    // Textures are found by content, so a TMEM invalidate changes nothing here.
    (void) s;
}

// The textures read from [addr, addr + size) go, so the next use decodes the new data (movie frames).
static void mem_changed(GpState* s, u32 addr, u32 size)
{
    bool waited = false;
    int i;

    (void) s;
    batch_flush();
    for (i = 0; i < tex_top; i++) {
        TexEntry* e = &tex_cache[i];

        if (!e->used || e->efb || e->addr >= addr + size || addr >= e->addr + e->bytes) {
            continue;
        }
        // Earlier draws may still sample it.
        if (!waited) {
            dev_finish();
            waited = true;
        }
        tex_free(e);
    }
    if (waited) {
        tex_forget();
    }
}

// The next draws go into the small picture, which is cleared for the part box of the EFB.
static void veil_open(const int box[4])
{
    int x0, y0, x1, y1, n;

    bare.may = false;
    bare_leave();
    veil.on = true;
    veil.step = efb->veil_step;
    veil.to.width = (u16) ((efb->width + veil.step - 1) / veil.step);
    veil.to.height = (u16) ((efb->height + veil.step - 1) / veil.step);
    veil.draws = stats.rsx_draws;
    veil.box[0] = efb->width;
    veil.box[1] = efb->height;
    veil.box[2] = veil.box[3] = 0;
    n = (int) veil.step;
    x0 = box[0] / n - 2;
    y0 = box[1] / n - 2;
    x1 = box[2] / n + 3;
    y1 = box[3] / n + 3;
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > veil.to.width ? veil.to.width : x1;
    y1 = y1 > veil.to.height ? veil.to.height : y1;
    dev_time_kind(DEV_KIND_CLEAR);
    dev_target(&veil.to);
    dev_scissor((u32) x0, (u32) y0, (u32) (x1 - x0), (u32) (y1 - y0));
    dev_color_mask(true, true);
    dev_clear(true, true, false, 0, 0);
    efb_bound = true;
}

// Lays it over the part box of the EFB, where the depth passes func (7: everywhere) against z.
static void veil_lay(const int box[4], u16 src, u32 func, float z)
{
    veil.on = false;
    efb_bound = false;
    if (stats.rsx_draws != veil.draws) {
        const float w = (float) (veil.to.width * veil.step), h = (float) (veil.to.height * veil.step);
        DevTexture t;

        memset(&t, 0, sizeof(t));
        t.offset = veil.to.color_offset;
        t.pitch = veil.to.color_pitch;
        t.width = veil.to.width;
        t.height = veil.to.height;
        t.levels = 1;
        t.wrap_s = t.wrap_t = DEV_WRAP_CLAMP;
        t.min_filter = t.mag_filter = DEV_FILTER_LINEAR;
        wipes_due(box[0], box[1], box[2], box[3]);
        dev_barrier();
        copies_unread = false;
        // Where a draw wrote no alpha the veil's is 0, which leaves the EFB's.
        dev_blend(true, src, DEV_ONE, DEV_EQ_ADD);
        pass_quad(&efb_target, &t, 0.0f, 0.0f, (float) efb->width / w, (float) efb->height / h, &plain, (u32) box[0],
                  (u32) box[1], (u32) (box[2] - box[0]), (u32) (box[3] - box[1]), func, z);
        efb_bound = true;
        efb_touch(box[0], box[1], box[2], box[3]);
        stats.rsx_draws++;
        stats.veils++;
        fp_current = NULL;
        tex_forget();
    }
}

static void veil_set(GpState* s, bool on)
{
    const int all[4] = { 0, 0, efb->width, efb->height };

    (void) s;
    batch_flush();
    if (on == veil.on || (on && (veil.to.color_pitch == 0 || !(ways & GX_RSX_VEILS)))) {
        return;
    }
    if (on) {
        veil_open(all);
    } else {
        veil_lay(veil.box, DEV_ONE_MINUS_DST_COLOR, 7, 0.5f);
    }
    memo.state_ok = false;
}

// The window depth (0 to 1) of an eye depth, as the vertex program and the viewport give it.
static float window_depth(const GpState* s, float eye)
{
    const u32* x = s->xf_regs;

    return (float) (((double) u2f(x[0x1F]) + (double) u2f(x[0x1C]) * ((double) u2f(x[0x25]) / eye - (double) u2f(x[0x24]))) /
                    16777215.0);
}

// Whether the layers can be joined: they add to the picture (its alpha too, but not a fixed one) and write no depth, and
// their depth test, if any, is "nearer".
static bool glow_joins(const GpState* s, const float bounds[6])
{
    const u32 *x = s->xf_regs, zmode = s->bp[0x40], cm0 = s->bp[0x41], func = (zmode >> 1) & 7, src = (cm0 >> 8) & 7;
    const bool test = zmode & 1;
    float sx, sy, cx, cy, at[4];
    int ox, oy, i;

    if (veil.on || veil.to.color_pitch == 0 || !(ways & GX_RSX_VEILS) || (x[0x26] & 1) || bounds[0] <= 0.0f ||
        !(cm0 & 1) || (cm0 & (1u << 11)) || (src != 4 && src != 1) || ((cm0 >> 5) & 7) != 1 ||
        (((cm0 >> 4) & 1) && efb_has_alpha(s) && ((s->bp[0x42] >> 8) & 1)) || (test && (zmode & 16)) || (test && func != 1 && func != 3 && func != 7)) {
        return false;
    }
    // The part of the EFB, as apply_state and the projection place it.
    scissor_offset(s, &ox, &oy);
    sx = u2f(x[0x1A]) * efb->x;
    sy = u2f(x[0x1B]) * efb->y;
    cx = (u2f(x[0x1D]) - (float) ox) * efb->x;
    cy = (u2f(x[0x1E]) - (float) oy) * efb->y;
    for (i = 0; i < 2; i++) {
        at[2 * i] = cx + sx * (u2f(x[0x20]) * bounds[2 + 2 * i] - u2f(x[0x21]));
        // The window's y goes down.
        at[3 - 2 * i] = cy + sy * (u2f(x[0x22]) * bounds[3 + 2 * i] - u2f(x[0x23]));
    }
    glow.box[0] = at[0] > 2.0f ? (int) at[0] - 2 : 0;
    glow.box[1] = at[1] > 2.0f ? (int) at[1] - 2 : 0;
    glow.box[2] = at[2] < (float) efb->width - 3.0f ? (int) at[2] + 3 : efb->width;
    glow.box[3] = at[3] < (float) efb->height - 3.0f ? (int) at[3] + 3 : efb->height;
    glow.tested = test && func != 7;
    glow.near = window_depth(s, bounds[0]);
    glow.far = window_depth(s, bounds[1]);
    return glow.box[2] > glow.box[0] && glow.box[3] > glow.box[1] && glow.far > glow.near && glow.near >= 0.0f &&
           glow.far < 1.0f;
}

static void glow_step(GpState* s, u32 step, const float bounds[6])
{
    int box[4], i;

    batch_flush();
    glow.drop = false;
    if (step == GLOW_JOIN) {
        glow.joined = glow_joins(s, bounds);
        if (glow.joined) {
            veil_open(glow.box);
        }
    } else if (step == GLOW_REST) {
        glow.drop = !glow.joined || !glow.tested;
        if (glow.joined) {
            // Not outside the scissor of its draws either.
            for (i = 0; i < 2; i++) {
                box[i] = glow.box[i] > veil.box[i] ? glow.box[i] : veil.box[i];
                box[2 + i] = glow.box[2 + i] < veil.box[2 + i] ? glow.box[2 + i] : veil.box[2 + i];
            }
            if (box[2] <= box[0] || box[3] <= box[1]) {
                veil.draws = stats.rsx_draws;
            }
            veil_lay(box, DEV_ONE, glow.tested ? 3 : 7, glow.far);
        }
        if (!glow.drop) {
            dev_depth_bounds(true, glow.near, glow.far);
        }
    } else if (glow.joined) {
        dev_depth_bounds(false, 0.0f, 1.0f);
        glow.joined = false;
    }
    memo.state_ok = false;
}

// The game asks for the end of its draws some four times a picture: for three tokens and once behind the display copy. With
// GX_RSX_AHEAD only the first after a display copy waits, and for the one of the picture before: the next picture's commands
// follow while the RSX still draws this one.
static void finish(GpState* s)
{
    static struct {
        u32 mark, frame, picture;
    } end;
    u32 mark;

    (void) s;
    batch_flush();
    // The game may write to its lists again.
    list_drain();
    if (trace_left != 0) {
        ps3_log("backend: finish %u waits for the RSX\n", frame);
    }
    mark = dev_mark();
    frame++;
    if (gx_frame != end.picture) {
        dev_wait_mark(end.mark);
        frame_open = end.frame;
        end.mark = mark;
        end.frame = frame;
        end.picture = gx_frame;
    }
    if (!(ways & GX_RSX_AHEAD)) {
        dev_wait_mark(mark);
        frame_open = frame;
    }
    if (trace_left != 0) {
        ps3_log("backend: finish %u done\n", frame - 1);
    }
}

static void present(GpState* s, u32 xfb)
{
    gx_rsx_present(xfb);
}

static const GpBackend backend = { draw, efb_copy, tlut_load, tex_invalidate, finish, present, mem_changed,
                                   call_list, dev_shutdown, veil_set, glow_step, wipe, scene_end };

const GpBackend* gx_rsx_backend(void)
{
    return &backend;
}

bool gx_rsx_init(void)
{
    u32 off;
    VpSrc z;

    if (initialized) {
        return true;
    }
    if (!dev_init()) {
        return false;
    }
    fp_set_text(false);
    vp_set_text(false);
    // As tall as the largest XFB copy: its target borrows this depth buffer, and the EFB's memory changes places with it.
    multi.mem = dev_local_alloc(1u << 16, MULTI_BYTES, &multi.offset);
    if (multi.mem == NULL) {
        return false;
    }
    dev_target_place(multi.offset, SURFACE_BYTES, EFB_PITCH, true, 1);
    multi_lend(SURFACE_BYTES);
    off = multi.offset;
    efb_color = dev_surface_take(&efb_target.color_offset);
    tex_temp = memalign(128, MAX_TEX_SIZE * MAX_TEX_SIZE * 4 * 4 / 3 + 64);
    if (efb_color == NULL || tex_temp == NULL) {
        OSReport("GX RSX: no memory for the EFB and texture buffers\n");
        return false;
    }
    tex_job_start();
    memset(tex_bucket, 0xFF, sizeof(tex_bucket));
    // Without its memory the display list cache stays off: lists run as commands.
    vc_reset();
    unorm_init();
    vc_mem = dev_local_alloc(128, VC_HEAP, &vc_mem_off);
    vc_stage = memalign(128, VC_STAGE);
    if (vc_mem == NULL || vc_stage == NULL) {
        OSReport("GX RSX: no memory for the display list cache\n");
        dev_local_free(vc_mem);
        vc_mem = NULL;
    }
    efb_target.color_pitch = EFB_PITCH;
    efb_target.depth_offset = off;
    efb_target.depth_pitch = EFB_PITCH;
    efb_target.width = efb->width;
    efb_target.height = efb->height;
    dev_zcull(off, efb->width, efb->height, 1);
    peek_mem = dev_main_alloc(PEEK_BYTES);
    // The copy pass program: position and texcoord 0 as they are.
    z = vp_t(0, NULL);
    vp_init(&vp_scratch);
    vp_op(&vp_scratch, VOP_MOV, VP_OUT(VO_POS), 0xF, false, vp_in(VA_POS, NULL), z, z);
    vp_op(&vp_scratch, VOP_MOV, VP_OUT(VO_TC0), 0xF, false, vp_in(VA_TEX0, NULL), z, z);
    vp_end(&vp_scratch);
    copy_vp.ucode = malloc(16u * vp_scratch.n);
    memcpy(copy_vp.ucode, vp_scratch.w, 16u * vp_scratch.n);
    copy_vp.n = (u16) vp_scratch.n;
    copy_vp.slot = -1;
    copy_vp.regs = 1;
    copy_vp.inputs = vp_scratch.input_mask;
    copy_vp.outputs = vp_scratch.output_mask;
    {
        if (fp_build(&plain, plain_gen(&fp_scratch)) == NULL) {
            return false;
        }
        dev_set_present_programs((const u32(*)[4]) copy_vp.ucode, copy_vp.n, copy_vp.inputs, copy_vp.outputs,
                                 plain.offset, plain.regs, plain.texcoords, plain.half);
    }
    if (dev_local_alloc(128, VEIL_PITCH * VEIL_HEIGHT, &veil.to.color_offset) != NULL) {
        veil.to.color_pitch = VEIL_PITCH;
    }
    // A black EFB with the far depth, alpha 1, as an RGB8 EFB reads.
    dev_target(&efb_target);
    efb_bound = true;
    dev_scissor(0, 0, efb->width, efb->height);
    dev_color_mask(true, true);
    dev_clear(true, true, true, 0xFF000000, 0xFFFFFF);
    efb_base = 0xFF000000;
    // The ring draws' vertices from the SPU, written before the RSX may read them.
    vx_init();
    dev_set_flush_hook(vc_drain);
    dev_set_full_hook(make_room);
    initialized = true;
    return true;
}

void gx_rsx_present(u32 xfb)
{
    uint64_t t = ps3_prof_now();
    GxRsxScreen screen = { { 0, 0, 0, 0, false }, 0, 0 };
    int i;

    batch_flush();
    if (screen_fn != NULL) {
        dev_screen_size(&screen.screen_w, &screen.screen_h);
        screen_fn(&screen);
    }
    for (i = 0; i < XFBS; i++) {
        if (xfbs[i].mem != NULL && xfbs[i].addr == xfb) {
            dev_barrier();
#ifdef PS3_DUMP_FRAMES
            if ((stats.presents + 1) % PS3_DUMP_FRAMES == 0 && stats.presents < 6 * PS3_DUMP_FRAMES) {
                dev_debug_dump("xfb", stats.presents + 1, xfbs[i].mem, EFB_PITCH, xfbs[i].width, xfbs[i].height);
            }
#endif
            dev_time_kind(DEV_KIND_SHOW);
            dev_present(xfbs[i].offset, EFB_PITCH, xfbs[i].width, xfbs[i].height, xfbs[i].wide, &screen.overlay);
            if (ps3_diag.gx_ab & 512) {
                dev_finish();
            }
            stats.presents++;
            // The present pass leaves its own state, and the console's flip runs gcm's state reset (all texture units
            // off). The present can come mid-frame, so every binding goes; A/B: the old way, which drew those black.
            efb_bound = false;
            fp_current = NULL;
            fog_curve = FOG_NONE;
            vp_current = NULL;
            bound_layout = NULL;
            if (ps3_diag.gx_ab & 16777216) {
                textures_bound = false;
            } else {
                tex_forget();
            }
            vc_valid = false;
            memo.state_ok = false;
            // The XMB draws at the flip with its own vertex program, over the loaded ones (the libgcm way loads
            // the program at each set, so the system need not keep them); the constants go up again already.
            if (overlay_on) {
                overlay_presents = OVERLAY_TAIL;
            }
            if (overlay_presents != 0) {
                overlay_presents--;
                vp_forget();
            }
            ps3_prof_lap(PROF_PRESENT, &t);
            return;
        }
    }
}

void gx_rsx_set_overlay(bool on)
{
    overlay_on = on;
}

void gx_rsx_set_screen(void (*fn)(GxRsxScreen* out))
{
    screen_fn = fn;
}

void gx_rsx_get_stats(GxRsxStats* out)
{
    *out = stats;
}
