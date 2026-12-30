// Display lists that the spare SPUs convert (listspu.c) for the PPU (listjob.c). stdint types only.
#ifndef PS3_GX_LIST_SHARED_H
#define PS3_GX_LIST_SHARED_H

#include <stdint.h>

#include "list_look.h"
#include "vtx_step.h"

#define LIST_JOBS 256
#define LIST_STEPS 40
// What fits into the SPU's memory: the list, its vertices and indices as they become, and its positions.
#define LIST_IN_MAX (40u << 10)
#define LIST_OUT_MAX (64u << 10)
#define LIST_VERTS_MAX 2560u
#define LIST_MEMORY (LIST_IN_MAX + 128 + LIST_OUT_MAX + LIST_VERTS_MAX * 12)

// A list of draws of one vertex format, whose vertices have all their data in the list.
typedef struct ListJob {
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
} __attribute__((aligned(128))) ListJob;

// Written in one piece, after the vertices.
typedef struct ListDone {
    ListLook look;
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
static inline int list_convert(const ListJob* job, const uint8_t* in, uint8_t* out)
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
