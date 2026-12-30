// The PPU's side of the texture conversion. See texjob.h and tex_shared.h.
#include "texjob.h"

#include <string.h>

#include "../os/prof.h"
#include "../os/sys.h"
#include "../os/udplog.h"
#include "rsxdev.h"
#include "tex_shared.h"

// A block takes some 10 us. After this long an SPU is gone, and the PPU does the texture by itself.
#define WAIT_LIMIT_US 1000000u

bool tex_start(TexShared* shared);
bool tex_runs(void);
bool tex_works(void);

static TexShared shared;
static bool lost;

void tex_job_start(void)
{
    ps3_log("texjob: %s\n", tex_start(&shared) ? "SPUs convert textures too" : "no SPUs for textures");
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
    return !lost && tex_works();
}

static int take(void)
{
    u32 left = __atomic_load_n(&shared.left, __ATOMIC_ACQUIRE);

    do {
        if (left == 0) {
            return -1;
        }
    } while (!__atomic_compare_exchange_n(&shared.left, &left, left - 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return (int) left - 1;
}

// The blocks of this job that the SPUs have done, and what those add up to.
static u32 theirs(TexSum* sum)
{
    u32 done = 0, i, k;

    for (i = 0; i < TEX_WORKERS; i++) {
        if (__atomic_load_n(&shared.worker[i].number, __ATOMIC_ACQUIRE) == shared.number) {
            done += __atomic_load_n(&shared.worker[i].done, __ATOMIC_ACQUIRE);
            sum->clear |= *(volatile u32*) &shared.worker[i].sum.clear;
            for (k = 0; k < 16; k++) {
                sum->cells[k] |= *(volatile u16*) &shared.worker[i].sum.cells[k];
            }
        }
    }
    return done;
}

static void block(u32 n, bool local, TexSum* sum)
{
    static u8 out[TEX_BLOCK_BYTES] __attribute__((aligned(128)));
    TexPlace p;
    u32 i;

    tex_block_place(&shared.job, n, &p);
    tex_block(&shared.job, &p, (const void*) (uintptr_t) p.src, p.src_step - p.src_row, out, shared.pal, sum);
    for (i = 0; i < p.dst_rows; i++) {
        void* to = (void*) (uintptr_t) (p.dst + i * p.dst_step);

        if (local) {
            dev_write_local(to, out + i * p.dst_row, p.dst_row);
        } else {
            memcpy(to, out + i * p.dst_row, p.dst_row);
        }
    }
}

// Every 200 textures: the time of all so far, and how much of the work the SPUs did.
static void note(u32 blocks, u32 own, uint64_t begin, uint64_t waits)
{
    static u32 textures, all, ppu;
    static uint64_t ticks, waited;
    const uint64_t now = ps3_prof_now(), us = ps3_sys_timebase_freq() / 1000000;

    all += blocks;
    ppu += own;
    ticks += now - begin;
    waited += now - waits;
    if (++textures % 200 == 0) {
        ps3_log("texjob: %u textures of %u blocks in %u us, %u of them waits; %u blocks by the PPU\n", textures, all,
                (u32) (ticks / us), (u32) (waited / us), ppu);
    }
}

#ifdef TEX_CHECK
// Check build: the PPU makes each level too.
static void check(const u8* made, const TexPlan* p, const u8* src, u32 levels)
{
    static u8 want[TEX_SIDE_MAX * TEX_SIDE_MAX * 4] __attribute__((aligned(128)));
    static u32 count, bad, kinds;
    u32 level, k;

    for (level = 0; level < levels; level++) {
        const u32 bytes = tex_level_bytes(p, level), row = p->pitch != 0 ? p->pitch : bytes;
        const u32 used = p->pitch != 0 ? p->width * tex_kind_bytes[p->kind] : bytes;

        tex_level(want, p, src, level, NULL);
        for (k = 0; k < bytes; k += row) {
            if (memcmp(made + k, want + k, used) != 0 && bad++ < 20) {
                u32 at = 0;

                while (made[k + at] == want[k + at]) {
                    at++;
                }
                ps3_log("texjob check: texture %u, %ux%u, format %u, kind %u, level %u, row %u, byte %u: %02x, want %02x\n", count,
                        p->width, p->height, p->fmt, p->kind, level, k / row, at, made[k + at], want[k + at]);
            }
        }
        made += bytes;
        src += tex_size(p->fmt, p->width >> level, p->height >> level);
    }
    kinds |= 1u << p->fmt;
    if (++count % 20 == 0) {
        ps3_log("texjob check: %u textures, formats %x, %u rows wrong\n", count, kinds, bad);
    }
}
#endif

u32 tex_job(void* dst, bool local, const TexPlan* p, const u8* src, u16* cells, bool* opaque)
{
    TexJob* j = &shared.job;
    TexSum sum = { 0 };
#ifdef TEX_CHECK
    const u8* first = src;
#endif
    u32 w = p->width, h = p->height, to = (u32) (uintptr_t) dst, blocks = 0, own = 0, i;
    uint64_t begin, from;
    int n;

    if (lost || p->fmt == TF_C14X2 || w < TEX_BLOCK || h < TEX_BLOCK || w * h < 2 * TEX_BLOCK * TEX_BLOCK) {
        return 0;
    }
    begin = ps3_prof_now();
    j->fmt = p->fmt;
    j->kind = p->kind;
    j->pitch = p->pitch;
    j->cells = cells != NULL;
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
    if (p->fmt == TF_C4 || p->fmt == TF_C8) {
        memcpy(shared.pal, p->pal, sizeof(shared.pal));
    }
    // 0 is no job's: the programs start with it.
    __atomic_store_n(&shared.number, shared.number + 1 != 0 ? shared.number + 1 : 1, __ATOMIC_RELAXED);
    // The data and the job before the count.
    __asm__ volatile("sync" ::: "memory");
    __atomic_store_n(&shared.left, blocks, __ATOMIC_RELEASE);
#ifdef TEX_CHECK
    // The SPUs first: RPCS3 makes their pauses of 20 us some 1 ms long.
    for (from = ps3_prof_now(); ps3_prof_now() - from < ps3_sys_timebase_freq() / 300;) {
    }
#endif
    while ((n = take()) >= 0) {
        block((u32) n, local, &sum);
        own++;
    }
    from = ps3_prof_now();
    while (theirs(&sum) + own < blocks) {
        if (ps3_prof_now() - from > (uint64_t) ps3_sys_timebase_freq() * WAIT_LIMIT_US / 1000000) {
            ps3_log("texjob: the SPUs do not answer; the PPU converts\n");
            lost = true;
            return 0;
        }
    }
    // After the last count: what came with it.
    theirs(&sum);
    dev_local_written();
    note(blocks, own, begin, from);
#ifdef TEX_CHECK
    check(dst, p, first, j->levels);
#endif
    if (cells != NULL) {
        for (i = 0; i < 16; i++) {
            cells[i] |= sum.cells[i];
        }
    }
    *opaque = *opaque && !sum.clear;
    return j->levels;
}
