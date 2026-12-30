// Textures as jobs for the spare SPUs. See texjob.h.
#include "texjob.h"

#include <string.h>

#include "../os/udplog.h"
#include "listjob.h"
#include "tex_shared.h"

bool tex_start(TexShared* shared);
bool tex_runs(void);
bool tex_works(void);

static TexShared shared;

void tex_job_start(void)
{
    ps3_log("texjob: %s\n", tex_start(&shared) ? "SPUs convert textures and lists" : "no SPUs for textures and lists");
}

bool tex_job_load(u32 worker, SpuLoad* out)
{
    if (worker >= TEX_WORKERS || !tex_runs()) {
        return false;
    }
    *out = shared.worker[worker].load;
    return true;
}

void tex_job_lists(struct ListShared* lists)
{
    __atomic_store_n(&shared.lists, (u32) (uintptr_t) lists, __ATOMIC_RELEASE);
}

bool tex_job_runs(void)
{
    return tex_works();
}

static u32 level_size(const TexPlan* p, u32 level)
{
    return tex_size(p->fmt, p->width >> level ? p->width >> level : 1, p->height >> level ? p->height >> level : 1);
}

u32 tex_job(void* dst, bool local, const TexPlan* p, const u8* src, bool cells, u32 tag, ListFinished finished)
{
    TexPart part;
    TexJob* j = &part.tex;
    TexTail* t = &part.tail;
    u32 w = p->width, h = p->height, to = (u32) (uintptr_t) dst, blocks = 0, parts = 0, most, i, k;

    if (tex_is_ci(p->fmt)) {
        return 0;
    }
    memset(&part, 0, sizeof(part));
    j->fmt = p->fmt;
    j->kind = p->kind;
    j->pitch = p->pitch;
    j->cells = cells;
    for (i = 0; i < p->levels && i < TEX_JOB_LEVELS && w >= TEX_BLOCK && h >= TEX_BLOCK; i++, w /= 2, h /= 2) {
        j->level[i].src = (u32) (uintptr_t) src;
        j->level[i].dst = to;
        j->level[i].w = w;
        j->level[i].h = h;
        j->level[i].first = blocks;
        blocks += (w + TEX_BLOCK - 1) / TEX_BLOCK * ((h + TEX_BLOCK - 1) / TEX_BLOCK);
        src += tex_size(p->fmt, w, h);
        to += tex_level_bytes(p, i);
    }
    j->levels = i;
    // The first of the small levels is the largest.
    if (i < p->levels && (level_size(p, i) > TEX_TAIL_IN || tex_level_bytes(p, i) > TEX_TAIL_OUT)) {
        return 0;
    }
    // A small one, which often comes alone and is waited for: a block for each SPU.
    most = blocks <= 2 * TEX_PART_BLOCKS ? 1 : TEX_PART_BLOCKS;
    for (part.first = 0; part.first < blocks; part.first += most) {
        part.count = blocks - part.first < most ? blocks - part.first : most;
        list_job_texture(&part, local, tag, finished);
        parts++;
    }
    part.count = 0;
    t->w = p->width;
    t->h = p->height;
    for (; i < p->levels; i = t->levels) {
        t->level = i;
        t->src = (u32) (uintptr_t) src;
        t->dst = to;
        t->src_bytes = t->dst_bytes = 0;
        for (k = i; k < p->levels; k++) {
            const u32 from = level_size(p, k), becomes = tex_level_bytes(p, k);

            if (t->src_bytes + from > TEX_TAIL_IN || t->dst_bytes + becomes > TEX_TAIL_OUT) {
                break;
            }
            t->src_bytes += from;
            t->dst_bytes += becomes;
        }
        t->levels = k;
        src += t->src_bytes;
        to += t->dst_bytes;
        list_job_texture(&part, local, tag, finished);
        parts++;
    }
    return parts;
}
