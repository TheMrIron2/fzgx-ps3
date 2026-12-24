// What the PPU gives each SPU thread of the test. 128 bytes, at 128.
#ifndef MLAA_H
#define MLAA_H
#include <stdint.h>

enum { WIDTH = 1920, HEIGHT = 1080, PITCH = WIDTH * 4 };
// The edges as bits, for each row of 64x64 tiles. As rows: 64 of ROW_BYTES, half of it for edges against the row above, half
// for those against the pixel before. As columns: the same two turned, each COLUMN_BYTES: 8 bytes a column, from column -64 on.
enum { TILE = 64, ACROSS = WIDTH / TILE, DOWN = (HEIGHT + TILE - 1) / TILE, ROW_BYTES = 512, COLUMN_BYTES = 16384, BLOCK = 32768 };

// Shared by the threads, for one picture.
typedef struct Shared {
    uint32_t next_edges, done_edges, next_tiles, done_tiles;
    uint32_t pad[28];
} __attribute__((aligned(128))) Shared;

typedef struct Job {
    uint32_t from, to;            // the picture in main memory, X8R8G8B8, and where the changed pixels go
    uint32_t rows, columns;       // the bits: rows of tiles 0 on; a zero one before and behind for rows, two for columns
    uint32_t shared;              // a Shared for each repeat, zero
    uint32_t to_pitch, threshold, repeats;
    // Out, for all repeats: timebase ticks in all, for edges, for tiles, waiting for DMA; and of the last: tiles read, rows of
    // tiles written, runs.
    uint32_t ticks, edges, tiles, wait, read, written, runs;
    uint32_t blended;             // vectors of four pixels
    uint32_t parts[5];            // of the ticks for tiles: weights along rows, along columns, turning, reading, blending
    uint32_t pad[11];
} __attribute__((aligned(128))) Job;
#endif
