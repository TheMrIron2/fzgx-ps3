// Antialiasing of a finished picture on SPUs (smoothspu.c), between the RSX's thread and the workers. Both sides are
// big-endian; stdint types only.
#ifndef PS3_GX_SMOOTH_SHARED_H
#define PS3_GX_SMOOTH_SHARED_H

#include <stdint.h>

#include "spu_load.h"

// The edges as bits, for each row of 64x64 tiles. As rows: 64 of SMOOTH_ROW_BYTES, half of it for edges against the row above,
// half for those against the pixel before. As columns: the same two turned, each SMOOTH_COLUMN_BYTES: 8 bytes a column, from
// column -64 on.
enum {
    SMOOTH_TILE = 64, SMOOTH_WIDTH = 1920, SMOOTH_HEIGHT = 1088, // the largest picture
    SMOOTH_ROW_BYTES = 512, SMOOTH_COLUMN_BYTES = 16384, SMOOTH_BLOCK = 32768,
    SMOOTH_DOWN = SMOOTH_HEIGHT / SMOOTH_TILE,
    SMOOTH_WORKERS = 4
};

// Each 128-byte line has one side that writes it, but for the counters.
typedef struct SmoothShared {
    // The RSX: the number of the last picture that is in main memory. It waits for the one before to be done first.
    uint32_t asked;
    uint32_t rsx_pad[31];

    // PPU, while no picture is worked on; but for to, which it sets before the RSX asks.
    uint32_t from;                // the picture in main memory, lines of width * 4 bytes, X8R8G8B8
    uint32_t to[4], to_pitch;     // where the changed pixels of picture n go: to[n % 4]
    uint32_t width, height;       // multiples of 128 and of 8
    uint32_t rows, columns;       // the bits: rows of tiles 0 on; a zero one before and behind for rows, two for columns
    uint32_t threshold;           // a difference of a colour channel above it is an edge
    uint32_t label;               // gets the number of each picture that is done, for the RSX
    uint32_t limit;               // timebase ticks after which the tiles left stay as they are
    uint32_t workers;             // a worker with this number or a higher one ends
    uint32_t jpeg;                // a JpegShared: the last worker decodes its pictures too; 0: none
    uint32_t shown;               // the picture's own width; the pixels behind it, up to width, have no edges
    uint32_t ppu_pad[16];

    // The workers, all of them: atomic.
    uint32_t picture, next_edges, done_edges, next_tiles, done_tiles;
    uint32_t atomic_pad[27];

    // The worker that finishes a picture: its number, and counts since the start.
    uint32_t done, ticks, most;   // the time of all pictures, and of the longest since most was read
    uint32_t done_pad[29];

    // Each worker: the units of tiles it left, and its time at work, the video's pictures too.
    struct {
        uint32_t left;
        SpuLoad load;
        uint32_t pad[29];
    } worker[SMOOTH_WORKERS];
} __attribute__((aligned(128))) SmoothShared;

#endif
