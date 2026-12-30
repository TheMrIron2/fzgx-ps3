// The PPU's side of listspu.c. See listjob.h.
#include "listjob.h"

#include <malloc.h>
#include <string.h>

#include <ps3_dolphin.h>

#include "../os/prof.h"
#include "../os/sync.h"
#include "../os/sys.h"
#include "../os/udplog.h"
#include "rsxdev.h"
#include "texjob.h"
#include "xfgen.h"

// A job takes some 20 to 200 us. When none has been finished for this long the SPUs are gone, and the PPU does them all.
#define WAIT_LIMIT_US 500000u

_Static_assert(LIST_STEPS == VTX_MAX_STEPS, "a job holds every step");

ListTimes list_times;
static ListShared* shared;
static u32 head, tail; // jobs asked for, and finished
static bool tried, lost;
static struct {
    u32 tag;
    ListFinished finished;
    bool local; // a texture for the RSX's memory
} asked[LIST_JOBS];

static bool begin(void)
{
    if (!tried) {
        tried = true;
        shared = memalign(128, sizeof(*shared));
        if (shared != NULL) {
            memset(shared, 0, sizeof(*shared));
            tex_job_lists(shared);
        }
    }
    return shared != NULL && !lost && tex_job_runs();
}

bool list_shape(const VtxLayout* l, ListShape* s)
{
    const u32 type = l->attr[VA_POS].type, count = l->attr[VA_POS].count, most = l->pos3 ? 3 : 2;

    memset(s, 0, sizeof(*s));
    s->scale = l->dq[0];
    s->out_size = l->out_size;
    s->offset = l->attr[VA_POS].offset;
    s->numbers = (u8) (count < most ? count : most);
    s->is_float = type == VTX_F32;
    s->has_matrix = l->vcd_lo & 1;
    s->matrix_offset = l->attr[VA_MIDX_A].offset;
    return type == VTX_F32 || type == VTX_S16;
}

bool list_job_takes(const VtxLayout* l, u32 size, u32 nverts, u32 bytes)
{
    u32 i;

    if (size > LIST_IN_MAX || nverts > LIST_VERTS_MAX || bytes > LIST_OUT_MAX) {
        return false;
    }
    for (i = 0; i < VTX_ARRAYS; i++) {
        if (l->extent[i] != 0) {
            return false;
        }
    }
    return begin();
}

const ListLook* list_look_here(const ListShape* shape, const u8* verts, u32 nverts, const u16* idx, u32 nidx)
{
    static float at[4096][3];
    static ListLook look;

    list_look(&look, shape, verts, nverts, idx, nidx, at, 4096);
    return &look;
}

static void store(u32 dst, const void* from, u32 bytes, bool local)
{
    if (local) {
        dev_write_local((void*) (uintptr_t) dst, from, bytes);
    } else {
        memcpy((void*) (uintptr_t) dst, from, bytes);
    }
}

static void part_here(const TexPart* part, bool local, TexSum* sum)
{
    static u8 out[TEX_TAIL_OUT] __attribute__((aligned(128)));
    static u32 sides[TEX_TAIL_SIDES / 4];
    const TexTail* t = &part->tail;
    TexPlace p;
    u32 n, i;

    for (n = part->first; n < part->first + part->count; n++) {
        tex_block_place(&part->tex, n, &p);
        tex_block(&part->tex, &p, (const void*) (uintptr_t) p.src, p.src_step - p.src_row, out, NULL, sum);
        for (i = 0; i < p.dst_rows; i++) {
            store(p.dst + i * p.dst_step, out + i * p.dst_row, p.dst_row, local);
        }
    }
    if (part->count == 0) {
        tex_tail(&part->tex, t, (const u8*) (uintptr_t) t->src, out, sides, sides + TEX_TAIL_SIDES / 8, sum);
        store(t->dst, out, (t->dst_bytes + 3) & ~3u, local);
    }
}

// The PPU does what the SPUs were asked for.
static void rescue(const ListJob* job, u32 slot)
{
    static u8 out[LIST_OUT_MAX] __attribute__((aligned(128)));
    static ListDone done;
    const ListWork* j = &job->u.list;

    memset(&done, 0, sizeof(done));
    if (job->is_texture) {
        part_here(&job->u.part, asked[slot].local, &done.sum);
        asked[slot].finished(asked[slot].tag, &done);
        return;
    }
    memset(out, 0, j->bytes);
    done.bad = !list_convert(j, (const u8*) (uintptr_t) j->list_ea, out);
    if (!done.bad && j->look) {
        done.look = *list_look_here(&j->shape, out, j->nverts, (const u16*) (out + j->idx_at), j->nidx);
    }
    dev_write_local((void*) (uintptr_t) j->out_ea, out, j->bytes);
    asked[slot].finished(asked[slot].tag, done.bad ? NULL : &done);
}

// Waits until at most left jobs are not finished.
static void wait_for(u32 left)
{
    static PsMutex m = PS_MUTEX_INIT;
    static PsCond c = PS_COND_INIT;
    uint64_t from = 0, last = 0;
    u32 spins = 0;

    while (head - tail > left) {
        const u32 slot = tail % LIST_JOBS;
        const ListDone* d = &shared->done[slot];

        if (__atomic_load_n(&d->number, __ATOMIC_ACQUIRE) == (tail & 0x7FFFFFFF) + 1) {
            tail++;
            last = 0;
            asked[slot].finished(asked[slot].tag, d->bad ? NULL : d);
            continue;
        }
        if (from == 0) {
            from = ps3_prof_now();
            list_times.waits++;
        }
        if (++spins < 4000) {
            // Low, then medium SMT priority: the game's thread gets the core meanwhile.
            __asm__ volatile("or 1,1,1\n\tor 2,2,2");
            continue;
        }
        if (last == 0) {
            last = ps3_prof_now();
        }
        if (ps3_prof_now() - last > (uint64_t) ps3_sys_timebase_freq() * WAIT_LIMIT_US / 1000000) {
            ps3_log("listjob: the SPUs left %u jobs; the PPU does them\n", head - tail);
            while (head != tail) {
                const u32 k = tail++ % LIST_JOBS;

                rescue(&shared->job[k], k);
            }
            lost = true;
            break;
        }
        ps_mutex_lock(&m);
        ps_cond_timedwait(&c, &m, 20);
        ps_mutex_unlock(&m);
    }
    if (from != 0) {
        list_times.waited += ps3_prof_now() - from;
    }
}

void list_drain(void)
{
    if (head != tail) {
        wait_for(0);
    }
}

// The next job's place, which is free once its result has been taken.
static ListJob* next(u32 tag, ListFinished finished)
{
    if (head - tail == LIST_JOBS) {
        wait_for(LIST_JOBS * 3 / 4);
    }
    asked[head % LIST_JOBS].tag = tag;
    asked[head % LIST_JOBS].finished = finished;
    return &shared->job[head % LIST_JOBS];
}

static void send(void)
{
    if (lost) {
        rescue(&shared->job[head % LIST_JOBS], head % LIST_JOBS);
        return;
    }
    head++;
    // The RSX is told to read its memory anew before the draw.
    dev_local_written();
    // The data and the job before the count.
    __asm__ volatile("sync" ::: "memory");
    __atomic_store_n(&shared->head, head, __ATOMIC_RELEASE);
}

void list_job(const VtxLayout* l, const GpState* s, const u8* list, u32 size, void* out, u32 bytes, u32 idx_at, u32 nverts, u32 nidx,
              bool look, u32 tag, ListFinished finished)
{
    ListJob* job = next(tag, finished);
    ListWork* j = &job->u.list;

    job->is_texture = 0;
    j->list_ea = (u32) (uintptr_t) list;
    j->size = size;
    j->out_ea = (u32) (uintptr_t) out;
    j->bytes = bytes;
    j->idx_at = idx_at;
    j->nverts = nverts;
    j->nidx = nidx;
    j->in_size = l->in_size;
    j->nsteps = l->nsteps;
    j->look = list_shape(l, &j->shape) && look;
    vtx_default_midx(s, j->def);
    memcpy(j->step, l->step, l->nsteps * sizeof(VtxStep));
    list_times.lists++;
    send();
}

void list_job_texture(const TexPart* part, bool local, u32 tag, ListFinished finished)
{
    static ListDone done;
    ListJob* job;

    if (!begin()) {
        memset(&done, 0, sizeof(done));
        part_here(part, local, &done.sum);
        finished(tag, &done);
        return;
    }
    job = next(tag, finished);
    asked[head % LIST_JOBS].local = local;
    job->is_texture = 1;
    job->u.part = *part;
    list_times.parts++;
    send();
}
