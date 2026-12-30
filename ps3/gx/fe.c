// The PPU's side of the command reader. See fe.h.
#include "fe.h"

#include <malloc.h>
#include <stdint.h>
#include <string.h>

#include "../os/mem.h"
#include "fe_facing.h"
#include "fe_unseen.h"
#include "../os/udplog.h"

// The reader's window on the ring, twice (fespu.c's WIN).
#define SMALLEST_RING (32u << 10)

static FeShared* shared;
static FeBox* boxes; // two to a line
static FeFacing* facings; // NULL: no memory for them
static u32* solids;

FeShared* fe_get(u8* ring, u32 size)
{
    static bool tried;
    FeShared* s;
    u8* out;

    if (tried) {
        return shared;
    }
    tried = true;
    if (fe_start == NULL || size < SMALLEST_RING) {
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
    boxes = memalign(128, 128u << FE_BOX_LINE_BITS);
    if (boxes != NULL) {
        memset(boxes, 0, 128u << FE_BOX_LINE_BITS);
        s->boxes_ea = (u32) (uintptr_t) boxes;
        s->pages_ea = (u32) (uintptr_t) ps3_mem_page_writes();
        facings = memalign(128, sizeof(FeFacing) * 2 << FE_BOX_LINE_BITS);
        if (facings != NULL) {
            memset(facings, 0, sizeof(FeFacing) * 2 << FE_BOX_LINE_BITS);
            s->facings_ea = (u32) (uintptr_t) facings;
        }
    }
    solids = memalign(128, 4u << FE_SOLID_BITS);
    if (solids != NULL) {
        memset(solids, 0, 4u << FE_SOLID_BITS);
        s->solids_ea = (u32) (uintptr_t) solids;
    }
    s->unseen = FE_UNSEEN_DROP;
    // Even: it rests. Its answer to this first turn says that it runs.
    s->turn = 2;
    if (!fe_start(s)) {
        ps3_log("gp: the command reader did not start\n");
        return NULL;
    }
    shared = s;
    return s;
}

bool fe_counts(u32* read, u32* kept, u32* idle_us)
{
    if (shared == NULL || !(shared->turn & 1)) {
        return false;
    }
    *read = __atomic_load_n(&shared->commands, __ATOMIC_RELAXED);
    *kept = __atomic_load_n(&shared->kept, __ATOMIC_RELAXED);
    *idle_us = __atomic_load_n(&shared->idle_us, __ATOMIC_RELAXED);
    return true;
}

bool fe_load(SpuLoad* out)
{
    if (shared == NULL) {
        return false;
    }
    *out = shared->load;
    return true;
}

bool fe_lists(u32* called, u32* unseen, u32* away, u32* empty_draws)
{
    if (shared == NULL || !(shared->turn & 1)) {
        return false;
    }
    *called = __atomic_load_n(&shared->lists, __ATOMIC_RELAXED);
    *unseen = __atomic_load_n(&shared->unseen_lists, __ATOMIC_RELAXED);
    *away = __atomic_load_n(&shared->away_lists, __ATOMIC_RELAXED);
    *empty_draws = __atomic_load_n(&shared->empty_draws, __ATOMIC_RELAXED);
    return true;
}

bool fe_parts(u32 parts[FE_PARTS], u32* busy)
{
    int i;

    if (shared == NULL || !(shared->turn & 1)) {
        return false;
    }
    for (i = 0; i < FE_PARTS; i++) {
        parts[i] = __atomic_load_n(&shared->parts[i], __ATOMIC_RELAXED);
    }
    *busy = __atomic_load_n(&shared->load.busy, __ATOMIC_RELAXED);
    return true;
}

void fe_set_unseen(u32 what)
{
    if (shared != NULL) {
        shared->unseen = what;
    }
}

void fe_set_sort(bool on)
{
    if (shared != NULL) {
        shared->sort = on;
    }
}

void fe_tell(u32 word, bool solid)
{
    if (solids != NULL) {
        u32* at = &solids[word >> (32 - FE_SOLID_BITS)];

        if (solid != (*at == word)) {
            *at = solid ? word : 0;
        }
    }
}

bool fe_sorted(u32* held, u32 why[FE_WHYS])
{
    int i;

    if (shared == NULL || !shared->sort) {
        return false;
    }
    *held = __atomic_load_n(&shared->held, __ATOMIC_RELAXED);
    for (i = 0; i < FE_WHYS; i++) {
        why[i] = __atomic_load_n(&shared->why[i], __ATOMIC_RELAXED);
    }
    return true;
}

void fe_put_box(const FeBox* box, const FeFacing* facing)
{
    FeBox* b;
    FeBox full = *box;

    if (boxes == NULL) {
        return;
    }
    b = &boxes[2 * fe_box_slot(box->paddr, box->size)];
    // The list's old box, else the second place, whose own goes to the first: the older of the two is lost.
    if (b->paddr != box->paddr || b->size != box->size) {
        if (b[1].paddr != box->paddr || b[1].size != box->size) {
            b[0] = b[1];
            if (facings != NULL) {
                facings[b - boxes] = facings[b - boxes + 1];
            }
            __atomic_thread_fence(__ATOMIC_RELEASE);
        }
        b++;
    }
    full.check = fe_box_check(&full);
    // Half written, its check is wrong.
    *b = full;
    if (facings != NULL) {
        FeFacing f = { { 0 } };

        // Another box's, or half written, its check is wrong too.
        if (facing != NULL) {
            f = *facing;
        }
        f.check = fe_facing_check(&f, full.check) ^ (facing == NULL);
        facings[b - boxes] = f;
    }
}
