// Motion blur of the finished 3D on the spare SPUs (blurspu.c), between the PPU and the workers. Both sides are big-endian;
// stdint types only.
#ifndef PS3_GX_BLUR_SHARED_H
#define PS3_GX_BLUR_SHARED_H

#include <stdint.h>

enum {
    BLUR_TILE = 64,                             // pixels; the depths, and the motions that take their place, have half as many a side
    BLUR_WIDTH = 1920, BLUR_HEIGHT = 1088,      // the largest picture
    BLUR_REACH = 32,                            // no pixel takes others from farther away
    BLUR_ROWS = BLUR_HEIGHT / BLUR_TILE, BLUR_COLUMNS = BLUR_WIDTH / BLUR_TILE,
    // The stencil of a pixel says whose it is (ps3_gx_owner): 0 the course's, up to 30 a machine's, or something flat that hangs among
    // the 3D and has to stay readable.
    BLUR_OWNERS = 32, BLUR_FLAT = 31,
    BLUR_DOWN = 64,                             // in a line of BlurShared.reach
    BLUR_STILL = 128,
    BLUR_WORKERS = 4,
    BLUR_ONE = 64                               // a motion of one pixel
};

// What a worker does: the motions, waiting for the others' motions, and for each tile reading, the means and writing.
enum { BLUR_MOTIONS, BLUR_OTHERS, BLUR_READ, BLUR_MEAN, BLUR_WRITE, BLUR_STEPS };

// Where a point of the picture was one picture ago. A point is (x, y, 1, q): the pixel's middle and one over its eye depth.
// was[] * point = (x', y', 1) * w'.
typedef struct BlurMotion {
    float was[3][4];
} BlurMotion;

// What the game's side works out for a picture (blur.c).
typedef struct BlurJob {
    float q_base, q_scale;  // q = (q_base - depth) * q_scale, of a 24-bit depth
    float strength;         // how much of the motion between two pictures the blur covers
    float most;             // no longer than this many pixels
    uint32_t width, height;
    uint32_t stand;         // a bit for each owner that stays sharp
    uint32_t still;         // nothing moved, or the view jumped: no blur
    BlurMotion owner[BLUR_OWNERS];
} __attribute__((aligned(128))) BlurJob;

// Each 128-byte line has one side that writes it.
typedef struct BlurAsk {
    // The RSX: the number of the last picture that is in main memory. It waits for the one before to be done first.
    uint32_t asked;
    uint32_t rsx_pad[31];

    // PPU, before the RSX asks for a picture; [n % 4] is picture n's.
    uint32_t from, pitch;       // the picture in main memory
    uint32_t depth, depth_pitch; // every second depth of every second line; the workers put the motions there
    uint32_t to_pitch;
    uint32_t label;             // gets the number of each picture that is done, for the RSX; 0: none
    uint32_t limit;             // timebase ticks after which the tiles left stay as they are; before that those that come late are coarser
    uint32_t to[4], job[4];     // where the changed pixels go, and the BlurJob
    uint32_t ppu_pad[17];
} BlurAsk;

typedef struct BlurShared {
    BlurAsk ask;

    // The workers, all of them: atomic.
    uint32_t picture, next_row, done_rows, next_tile, done_tiles;
    uint32_t atomic_pad[27];

    // The worker that finishes a picture: its number, and counts since the start.
    uint32_t done, ticks, most;
    uint32_t done_pad[29];

    // Each worker: the tiles it left because it was late, those it blurred, the timebase ticks of each step, and the tiles made coarser.
    struct {
        uint32_t left, blurred, spent[BLUR_STEPS], coarse;
        uint32_t pad[29 - BLUR_STEPS];
    } worker[BLUR_WORKERS];

    // The longest motion of each tile in pixels: across, with BLUR_STILL where some of it has none, and from BLUR_DOWN on down.
    uint8_t reach[BLUR_ROWS][128];
} __attribute__((aligned(128))) BlurShared;

#endif
