// The conversion of display lists, and of textures (texjob.h), on the spare SPUs. The GP thread goes on meanwhile: the RSX only must
// not read what they make before list_drain. GP thread only.
#ifndef PS3_GX_LISTJOB_H
#define PS3_GX_LISTJOB_H

#include <stdbool.h>

#include "gp.h"
#include "list_shared.h"
#include "vtx.h"

typedef struct ListTimes {
    u32 lists, parts, waits; // parts of textures
    uint64_t waited; // ticks
} ListTimes;
extern ListTimes list_times;

// Whether the SPUs would take a list of this size and layout now.
bool list_job_takes(const VtxLayout* l, u32 size, u32 nverts, u32 bytes);
// Asks for the list's vertices, and nidx indices at idx_at after them, in the RSX's memory at out. finished gets tag and what the
// SPU says, in some later call here; NULL when the list was not as it had been. At most LIST_JOBS are not finished.
typedef void (*ListFinished)(u32 tag, const ListDone* done);
void list_job(const VtxLayout* l, const GpState* s, const u8* list, u32 size, void* out, u32 bytes, u32 idx_at, u32 nverts, u32 nidx,
              bool look, u32 tag, ListFinished finished);
// The same for a part of a texture. Without SPUs the PPU does it here, and finished is called before the return.
void list_job_texture(const TexPart* part, bool local, u32 tag, ListFinished finished);
// Waits for all of them.
void list_drain(void);
// How list_look reads the layout's vertices. False: it cannot.
bool list_shape(const VtxLayout* l, ListShape* shape);
// list_look by the PPU.
const ListLook* list_look_here(const ListShape* shape, const u8* verts, u32 nverts, const u16* idx, u32 nidx);

#endif
