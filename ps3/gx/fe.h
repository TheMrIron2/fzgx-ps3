// The command reader on an SPU (fespu.c), which fifo.c puts between the game's ring and the GP thread's.
#ifndef PS3_GX_FE_H
#define PS3_GX_FE_H

#include <stdbool.h>

#include <dolphin/types.h>

#include "fe_shared.h"

// The reader for the game's ring, with a ring of the same size for its output: at rest. The first call starts the SPU
// program. NULL: there is none.
FeShared* fe_get(u8* ring, u32 size);
// So far: register writes that the reader has read and passed on, and its waits in microseconds. False while it is off.
bool fe_counts(u32* read, u32* kept, u32* idle_us);

// The ticks of each part of its work, and the load to compare them with.
bool fe_parts(u32 parts[FE_PARTS], u32* busy);
// The lists called so far, those of them that had nothing in the picture, those of these that only faced away, and the draws left out by gx_draw_is_empty.
bool fe_lists(u32* called, u32* unseen, u32* away, u32* empty_draws);
bool fe_load(SpuLoad* out);
// FE_UNSEEN_*. Any thread; the reader sees it soon.
void fe_set_unseen(u32 what);
// Far parts last. The same.
void fe_set_sort(bool on);
// The GP thread: whether the list drawn after OP_PS3_ASK covers all that is behind it.
void fe_tell(u32 word, bool solid);
// So far: parts that waited, and for each FE_WHY_* how often that ended it.
bool fe_sorted(u32* held, u32 why[FE_WHYS]);
// The GP thread: the box of a list it has read, for the reader. check is filled in here.
void fe_put_box(const FeBox* box, const FeFacing* facing); // facing: or NULL

// The platform's start of the program (vxjob_cell.c, tests/vxspu_host.c); weak, so other tests run without it.
bool fe_start(FeShared* shared) __attribute__((weak));

#endif
