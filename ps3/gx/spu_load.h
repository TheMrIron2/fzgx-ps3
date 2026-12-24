// How busy an SPU program is: it says when work begins and when it waits again, and puts the sums where the PPU reads them.
// Waits for DMA count as work, as nothing else can use the SPU meanwhile. In the host builds it counts nothing.
#ifndef PS3_GX_SPU_LOAD_H
#define PS3_GX_SPU_LOAD_H

#include <stdint.h>

typedef struct SpuLoad {
    uint32_t busy; // timebase ticks at work since the start; it wraps
    uint32_t most; // the longest piece of work of the last whole second, in ticks
} SpuLoad;

#ifdef __SPU__
#include <spu_intrinsics.h>
#include <spu_mfcio.h>

#define SPU_LOAD_SECOND 79800000u
static struct {
    uint32_t from, second, most, on;
} load_clock;

static inline void load_begin(void)
{
    if (!load_clock.on) {
        load_clock.on = 1;
        load_clock.from = spu_read_decrementer();
    }
}

static inline void load_end(SpuLoad* l)
{
    // The decrementer counts down.
    const uint32_t now = spu_read_decrementer(), ticks = load_clock.from - now;

    if (!load_clock.on) {
        return;
    }
    load_clock.on = 0;
    l->busy += ticks;
    load_clock.most = ticks > load_clock.most ? ticks : load_clock.most;
    if (load_clock.second - now >= SPU_LOAD_SECOND) {
        load_clock.second = now;
        l->most = load_clock.most;
        load_clock.most = 0;
    }
}
#else
static inline void load_begin(void) {}
static inline void load_end(SpuLoad* l) { (void) l; }
#endif

#endif
