// The command reader on an SPU (fespu.c), which fifo.c puts between the game's ring and the GP thread's.
#ifndef PS3_GX_FE_H
#define PS3_GX_FE_H

#include <stdbool.h>

#include <dolphin/types.h>

#include "fe_shared.h"

// Set before gp_init: the GP thread reads the game's ring itself.
extern bool fe_off;
// Starts the reader on the game's ring, with a ring of the same size for its output. NULL: there is none.
FeShared* fe_init(u8* ring, u32 size);
// So far: register writes that the reader has read and passed on, and its waits in microseconds. False without it.
bool fe_counts(u32* read, u32* kept, u32* idle_us);

// The platform's start of the program (vxjob_cell.c, tests/vxspu_host.c); weak, so other tests run without it.
bool fe_start(FeShared* shared) __attribute__((weak));

#endif
