// What the PPU gives each SPU thread of the test. 128 bytes, at 128.
#ifndef MLAA_H
#define MLAA_H
#include <stdint.h>

enum { WIDTH = 1920, HEIGHT = 1080, PITCH = WIDTH * 4 };

typedef struct Job {
    uint32_t from, to;            // pictures in main memory, X8R8G8B8
    uint32_t columns;             // 0: the edges along rows; 1: those along columns
    uint32_t index, count;        // this thread among them
    uint32_t threshold, repeats;
    uint32_t ticks, wait, runs;   // out: timebase ticks for all repeats, those of them that waited for DMA; edges of the last
    uint32_t pad[22];
} __attribute__((aligned(128))) Job;
#endif
