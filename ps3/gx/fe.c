// The PPU's side of the command reader. See fe.h.
#include "fe.h"

#include <malloc.h>
#include <stdint.h>
#include <string.h>

#include "../os/mem.h"
#include "../os/udplog.h"

// The reader's window on the ring, twice (fespu.c's WIN).
#define SMALLEST_RING (32u << 10)

bool fe_off;
static FeShared* shared;

FeShared* fe_init(u8* ring, u32 size)
{
    FeShared* s;
    u8* out;

    if (fe_off || fe_start == NULL || size < SMALLEST_RING) {
        ps3_log("gp: the GP thread reads the commands\n");
        return NULL;
    }
    s = memalign(128, sizeof(*s));
    out = memalign(128, size);
    if (s == NULL || out == NULL) {
        ps3_log("gp: no memory for the command reader\n");
        return NULL;
    }
    memset(s, 0, sizeof(*s));
    s->in_ea = (u32) (uintptr_t) ring;
    s->out_ea = (u32) (uintptr_t) out;
    s->in_size = s->out_size = size;
    s->regions_ea = (u32) (uintptr_t) ps3_mem_regions();
    if (!fe_start(s)) {
        ps3_log("gp: the command reader did not start\n");
        return NULL;
    }
    ps3_log("gp: an SPU reads the commands\n");
    shared = s;
    return s;
}

bool fe_counts(u32* read, u32* kept, u32* idle_us)
{
    if (shared == NULL) {
        return false;
    }
    *read = __atomic_load_n(&shared->commands, __ATOMIC_RELAXED);
    *kept = __atomic_load_n(&shared->kept, __ATOMIC_RELAXED);
    *idle_us = __atomic_load_n(&shared->idle_us, __ATOMIC_RELAXED);
    return true;
}
