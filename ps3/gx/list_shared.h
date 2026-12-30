// The queue of the spare SPUs: display lists (listspu.c) and textures (texspu.c) to convert for the PPU (listjob.c, texjob.c). stdint
// types only.
#ifndef PS3_GX_LIST_SHARED_H
#define PS3_GX_LIST_SHARED_H

#include <stdint.h>

#include "list_look.h"
#include "texblock.h"
#include "vtx_step.h"

#define LIST_JOBS 512
#define LIST_STEPS 40
// What fits into the SPU's memory: the list, its vertices and indices as they become, and its positions.
#define LIST_IN_MAX (40u << 10)
#define LIST_OUT_MAX (64u << 10)
#define LIST_VERTS_MAX 2560u
#define LIST_BYTES (LIST_IN_MAX + 128 + LIST_OUT_MAX + LIST_VERTS_MAX * 12)

// Of a texture: some of its blocks, or some of its small levels, whose data fits as it is and as it becomes.
#define TEX_PART_BLOCKS 4
#define TEX_TAIL_IN (64u << 10)
#define TEX_TAIL_OUT (64u << 10)
#define TEX_TAIL_SIDES (2 * 1024 * 4) // xs and ys of tex_tail
#define LIST_MEMORY (TEX_TAIL_IN + TEX_TAIL_OUT + TEX_TAIL_SIDES)
_Static_assert(LIST_BYTES <= LIST_MEMORY && 2 * TEX_BLOCK_BYTES <= LIST_MEMORY, "every job fits");
typedef struct TexPart {
    TexJob tex;
    uint32_t first, count; // blocks; count 0: the tail
    TexTail tail;
} TexPart;

// A list of draws of one vertex format, whose vertices have all their data in the list.
typedef struct ListWork {
    uint32_t list_ea, size;
    uint32_t out_ea, bytes, idx_at; // the vertices go to out_ea, 16-byte aligned, the indices to idx_at after it; bytes in all
    uint32_t nverts, nidx;
    uint16_t in_size;
    uint8_t nsteps;
    uint8_t look; // of triangles: list_look is wanted
    ListShape shape;
    uint8_t def[9];
    uint8_t pad[3];
    VtxStep step[LIST_STEPS];
} ListWork;

typedef struct ListJob {
    uint32_t is_texture;
    union {
        ListWork list;
        TexPart part;
    } u;
} __attribute__((aligned(128))) ListJob;

// Written in one piece, after the vertices.
typedef struct ListDone { // texjob.h
    ListLook look;
    TexSum sum;      // of a texture's part
    uint32_t bad;    // the list was not what the job says
    uint32_t number; // the job's, from 1
} __attribute__((aligned(128))) ListDone;
_Static_assert(sizeof(ListJob) == 384 && sizeof(ListDone) == 128, "whole lines");

typedef struct ListShared { // texjob.h
    // Atomic: the jobs that are there, by the PPU, and those that an SPU has taken.
    uint32_t head, taken;
    uint32_t atomic_pad[30];
    ListJob job[LIST_JOBS];
    ListDone done[LIST_JOBS];
} __attribute__((aligned(128))) ListShared;

// The list at in to out. False when it has not the vertices that the job says: the game wrote to it meanwhile.
static inline int list_convert(const ListWork* job, const uint8_t* in, uint8_t* out)
{
    const uint8_t* const end = in + job->size;
    uint16_t* idx = (uint16_t*) (out + job->idx_at);
    uint32_t v = 0, x = 0, i, k;

    while (in < end) {
        const uint32_t op = *in++;
        uint32_t count;

        if (op == 0) {
            continue;
        }
        if (!(op & 0x80) || end - in < 2) {
            return 0;
        }
        count = vtx_be16(in);
        in += 2;
        if (count * job->in_size > (uint32_t) (end - in) || v + count > job->nverts ||
            x + list_index_count((op >> 3) & 7, count) > job->nidx) {
            return 0;
        }
        list_put_indices(idx + x, (op >> 3) & 7, v, count);
        x += list_index_count((op >> 3) & 7, count);
        v += count;
        for (k = 0; k < count; k++, in += job->in_size, out += job->shape.out_size) {
            for (i = 0; i < job->nsteps; i++) {
                vtx_step_run(&job->step[i], in + job->step[i].src, out, job->def);
            }
        }
    }
    return v == job->nverts && x == job->nidx;
}

#endif
