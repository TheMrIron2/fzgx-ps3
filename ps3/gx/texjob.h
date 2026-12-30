// The conversion of textures on the spare SPUs, in the queue of listjob.h.
#ifndef PS3_GX_TEXJOB_H
#define PS3_GX_TEXJOB_H

#include <stdbool.h>

#include "spu_load.h"
#include "texdec.h"

// Before the first texture. Without SPUs the PPU does all of it.
void tex_job_start(void);
// Asks for a texture at dst: in main memory, or the RSX's (local). src is in main memory and stays as it is until list_drain. finished gets
// tag and the clear cells (cut.h) that each part found, if cells is set, once for each of the parts, whose number is returned; some may
// come before the return. 0: the caller must convert it, with tex_level.
struct ListDone;
u32 tex_job(void* dst, bool local, const TexPlan* p, const u8* src, bool cells, u32 tag,
            void (*finished)(u32 tag, const struct ListDone* done));
bool tex_job_load(u32 worker, SpuLoad* out);
// Where their queue is (listjob.c). Whether they run now: not while antialiasing has them.
struct ListShared;
void tex_job_lists(struct ListShared* lists);
bool tex_job_runs(void);

#endif
