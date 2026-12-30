// The conversion of large textures on the spare SPUs and the PPU together.
#ifndef PS3_GX_TEXJOB_H
#define PS3_GX_TEXJOB_H

#include <stdbool.h>

#include "spu_load.h"
#include "texdec.h"

// Before the first texture. Without SPUs the PPU does all of it.
void tex_job_start(void);
// The first levels of a texture, those of at least 64x64, to dst: in main memory, or the RSX's (local). How many it did; 0 for a small
// texture. Adds to *cells (cut.h) unless NULL, and clears *opaque when a texel has an alpha below 1. src is in main memory.
u32 tex_job(void* dst, bool local, const TexPlan* p, const u8* src, u16* cells, bool* opaque);
bool tex_job_load(u32 worker, SpuLoad* out);
// The same SPUs convert display lists (listjob.c). Whether they run now: not while antialiasing has them.
struct ListShared;
void tex_job_lists(struct ListShared* lists);
bool tex_job_runs(void);

#endif
