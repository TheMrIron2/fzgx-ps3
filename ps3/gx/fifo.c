// The GP ring between the write-gather pipe and the GP thread. See fifo.h.
#include "fe.h"
#include "fifo.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>

#include <gx_pipe.h>

#include "../os/diag.h"
#include "../os/mem.h"
#include "../os/prof.h"
#include "../os/sync.h"
#include "../os/sys.h"
#include "../os/thread.h"

// The producer publishes at least this often, so the GP works while the game still writes.
#define PUBLISH_CHUNK 0x4000
// Where the stream's positions begin, a multiple of the ring's size. A check build sets it a little below 4 GB, which the
// game's stream passes after a quarter of an hour.
#ifndef GP_FIFO_START
#define GP_FIFO_START 0
#endif
// A command of up to SLACK bytes may run past the ring end; the next slow path moves it to the ring start.
#define SLACK GX_PIPE_CMD_MAX
// Larger reads are assembled piecewise in the scratch buffer, so a block can exceed the free space.
#define MAX_DIRECT_READ(size) ((size) / 4)

u8* __GXPipeWp;
u8* __GXPipeLimit;

const u8* gp_fifo_rp;
const u8* gp_fifo_avail;
const u8* gp_fifo_released;

static u8* ring;
static u32 ring_size;
// Stream position of ring[0] in the producer's and in the consumer's lap.
static u64 prod_base;
static u64 cons_base;
static u64 published;
static u64 consumed;

// With the command reader on an SPU (fespu.c) between the two sides, the GP thread reads a stream and ring of its own:
// consumed, cons_base and gp_fifo_* are of that one. The positions the SPU writes are the low 32 bits.
static FeShared* fe;
static u8* cons_ring;
// Waits for the SPU look again after this long: it cannot wake a thread.
#define FE_POLL_US 30

static PsMutex lock = PS_MUTEX_INIT;
static PsCond data_cond = PS_COND_INIT;
static PsCond space_cond = PS_COND_INIT;
static PsCond idle_cond = PS_COND_INIT;
static int cons_waiting;
static int prod_waiting;
static int kicked;
static void (*idle_work)(void);

// Display list recording: the ring's write pointers are kept here meanwhile. Stores past the end go to the spill.
static u8* list_start;
static u32 list_size;
static int list_full;
static u8* saved_wp;
static u8* saved_limit;
static u8 list_spill[2 * SLACK];

static u8* scratch;
static u32 scratch_size;

#ifdef GX_PIPE_HASH
// Check builds: an FNV-1a hash of every byte written to the ring in stream order, printed at exit.
static u64 hash_pos;
static u64 hash_val = 0xCBF29CE484222325ull;

// Unpublished bytes of the previous lap sit at their ring offset; those of this lap may run into the slack.
static void hash_to(u64 pos)
{
    for (; hash_pos < pos; hash_pos++) {
        u8 b = hash_pos >= prod_base ? ring[hash_pos - prod_base] : ring[hash_pos % ring_size];

        hash_val = (hash_val ^ b) * 0x100000001B3ull;
    }
}

static void hash_report(void)
{
    hash_to(prod_base + (u64) (__GXPipeWp - ring));
    OSReport("GX pipe hash %016llx over %llu bytes\n", (unsigned long long) hash_val,
             (unsigned long long) hash_pos);
}
#endif

void gp_fifo_init(u32 size)
{
    if (ring != NULL) {
        return;
    }
    ring_size = size;
    // 128-byte aligned for the cache lines the pipe writes.
    ring = memalign(128, size + SLACK);
    if (ring == NULL) {
        OSReport("gp_fifo_init: no memory for 0x%x bytes\n", size);
        abort();
    }
    __GXPipeWp = ring;
    __GXPipeLimit = ring;
    cons_ring = ring;
    gp_fifo_rp = cons_ring;
    gp_fifo_avail = cons_ring;
    gp_fifo_released = cons_ring;
    prod_base = cons_base = published = consumed = GP_FIFO_START;
#ifdef GX_PIPE_HASH
    hash_pos = GP_FIFO_START;
    atexit(hash_report);
#endif
}

bool gp_fifo_reader(void)
{
    const FeShared* s = fe_get(ring, ring_size);

    return s != NULL && __atomic_load_n(&s->done, __ATOMIC_ACQUIRE) == s->turn;
}

bool gp_fifo_set_reader(const FeRegisters* registers)
{
    FeShared* s = fe_get(ring, ring_size);
    u32 turn = s->turn + 1;
    uint64_t from = ps3_prof_now();

    if ((fe != NULL) == (registers != NULL)) {
        return true;
    }
    if (registers != NULL) {
        s->in_head = (u32) published;
        s->out_tail = 0;
        s->registers_ea = (u32) (uintptr_t) registers;
    }
    __atomic_store_n(&s->turn, turn, __ATOMIC_RELEASE);
    ps_mutex_lock(&lock);
    while (__atomic_load_n(&s->done, __ATOMIC_ACQUIRE) != turn && ps3_prof_now() - from < ps3_sys_timebase_freq()) {
        ps_cond_timedwait(&space_cond, &lock, FE_POLL_US);
    }
    ps_mutex_unlock(&lock);
    if (s->done != turn && registers != NULL) {
        // It rests again, however late it sees this.
        __atomic_store_n(&s->turn, turn + 1, __ATOMIC_RELEASE);
        return false;
    }
    if (registers != NULL) {
        cons_ring = (u8*) (uintptr_t) s->out_ea;
        cons_base = consumed = 0;
        gp_fifo_rp = cons_ring;
        fe = s;
    } else {
        cons_ring = ring;
        cons_base = prod_base;
        consumed = published;
        gp_fifo_rp = ring + (published - prod_base);
        fe = NULL;
    }
    gp_fifo_avail = gp_fifo_released = gp_fifo_rp;
    return true;
}

static u64 load(u64* p)
{
    return __atomic_load_n(p, __ATOMIC_SEQ_CST);
}

// The bytes of the game's stream that are read.
static u64 read_so_far(void)
{
    u64 pub;
    u32 tail;

    if (fe == NULL) {
        return load(&consumed);
    }
    // In this order: the SPU has not read more than this pub.
    tail = __atomic_load_n(&fe->in_tail, __ATOMIC_SEQ_CST);
    pub = load(&published);
    return pub - (u32) ((u32) pub - tail);
}

// The bytes there are for the GP thread, which has taken pos of them.
static u64 ready(u64 pos)
{
    return fe == NULL ? load(&published) : pos + (u32) (__atomic_load_n(&fe->out_head, __ATOMIC_SEQ_CST) - (u32) pos);
}

// Whether the GP thread waits, with nothing on its way to it. The SPU's in_tail before its out_head: once the first has
// all, the second is final.
static bool all_done(u64 pos)
{
    u64 done;

    if (!__atomic_load_n(&cons_waiting, __ATOMIC_SEQ_CST) || read_so_far() < pos) {
        return false;
    }
    done = load(&consumed);
    return fe == NULL || ready(done) == done;
}

static void wait_consumed(u64 pos)
{
    uint64_t t;
    bool released;

    if (read_so_far() >= pos) {
        return;
    }
    // The GameCube suspended the writer of a full FIFO, and the other threads ran.
    released = ps3_thread_release();
    t = ps3_prof_now();
    ps_mutex_lock(&lock);
    __atomic_store_n(&prod_waiting, 1, __ATOMIC_SEQ_CST);
    ps3_diag.ring_space_wait = 1;
    while (read_so_far() < pos) {
        if (fe != NULL) {
            ps_cond_timedwait(&space_cond, &lock, FE_POLL_US);
        } else {
            ps_cond_wait(&space_cond, &lock);
        }
    }
    ps3_diag.ring_space_wait = 0;
    __atomic_store_n(&prod_waiting, 0, __ATOMIC_SEQ_CST);
    ps_mutex_unlock(&lock);
    if (released) {
        ps3_thread_acquire();
    }
    ps3_prof_lap(PROF_MAIN_RING, &t);
}

static void publish(u64 pos)
{
    __atomic_store_n(&published, pos, __ATOMIC_SEQ_CST);
    if (fe != NULL) {
        __atomic_store_n(&fe->in_head, (u32) pos, __ATOMIC_SEQ_CST);
    }
    if (__atomic_load_n(&cons_waiting, __ATOMIC_SEQ_CST)) {
        ps_mutex_lock(&lock);
        ps_cond_signal(&data_cond);
        ps_mutex_unlock(&lock);
    }
}

// Moves a store that ran past the ring end to the ring start, then publishes what is written.
static u64 wrap_and_publish(void)
{
    u64 pos;

    if (__GXPipeWp >= ring + ring_size) {
        u32 over = (u32) (__GXPipeWp - (ring + ring_size));

        // The ring start still holds the previous lap until the GP has taken it.
        wait_consumed(prod_base + over);
        memcpy(ring, ring + ring_size, over);
        prod_base += ring_size;
        __GXPipeWp = ring + over;
    }
    pos = prod_base + (u64) (__GXPipeWp - ring);
#ifdef GX_PIPE_HASH
    hash_to(pos);
#endif
    publish(pos);
    return pos;
}

// The last SLACK bytes of a list are written through the spill, as a command could run past the end from there.
static void record_room(void)
{
    u32 used, kept = SLACK < list_size ? SLACK : list_size;

    if (__GXPipeLimit != list_spill + SLACK) {
        // First time here: the tail that ran past the limit moves to the spill.
        used = (u32) (__GXPipeWp - (list_start + list_size - kept));
        memcpy(list_spill, list_start + list_size - kept, used);
        __GXPipeWp = list_spill + used;
        __GXPipeLimit = list_spill + SLACK;
    }
    if (__GXPipeWp >= __GXPipeLimit) {
        list_full = 1;
        __GXPipeWp = list_spill;
    }
}

void __GXPipeRecordBegin(void* list, u32 size)
{
    __GXPipeFlush();
    if (list_start != NULL) {
        OSReport("GXBeginDisplayList: already in a display list\n");
        abort();
    }
    saved_wp = __GXPipeWp;
    saved_limit = __GXPipeLimit;
    list_start = list;
    list_size = size;
    list_full = 0;
    __GXPipeWp = list;
    __GXPipeLimit = size > SLACK ? (u8*) list + size - SLACK : list;
}

u32 __GXPipeRecordEnd(void)
{
    u32 kept = SLACK < list_size ? SLACK : list_size, size, padded;

    if (__GXPipeLimit == list_spill + SLACK) {
        u32 used = (u32) (__GXPipeWp - list_spill);

        size = list_size - kept + used;
        if (used > kept) {
            list_full = 1;
        } else if (!list_full) {
            memcpy(list_start + list_size - kept, list_spill, used);
        }
    } else {
        size = (u32) (__GXPipeWp - list_start);
    }
    // GXFlush writes 32 zeros, and only whole bursts of 32 bytes reach the memory.
    padded = (size + 32) & ~31u;
    if (list_full || padded > list_size) {
        padded = 0;
    } else {
        memset(list_start + size, 0, padded - size);
        ps3_mem_written(list_start, padded);
    }
    __GXPipeWp = saved_wp;
    __GXPipeLimit = saved_limit;
    list_start = NULL;
    return padded;
}

int __GXPipeIdle(void)
{
    __GXPipeFlush();
    return all_done(load(&published));
}

void __GXPipeMakeRoom(void)
{
    u64 pos;

    if (ring == NULL) {
        OSReport("GX pipe used before gp_fifo_init\n");
        abort();
    }
    if (list_start != NULL) {
        record_room();
        return;
    }
    pos = wrap_and_publish();
    for (;;) {
        // A store at pos must not reach bytes the GP has not taken.
        u64 read = read_so_far(), limit = read + ring_size - SLACK;

        if (limit > prod_base + ring_size) {
            limit = prod_base + ring_size;
        }
        if (limit > pos + PUBLISH_CHUNK) {
            limit = pos + PUBLISH_CHUNK;
        }
        if (limit > pos) {
            __GXPipeLimit = ring + (limit - prod_base);
            return;
        }
        // From the same reading: a newer one can be all there is, and then no more ever comes.
        wait_consumed(read + 1);
    }
}

void __GXPipeFlush(void)
{
    if (ring != NULL && list_start == NULL) {
        wrap_and_publish();
    }
}

// The consumer's stream position.
static u64 cons_pos(void)
{
    return cons_base + (u64) (gp_fifo_rp - cons_ring);
}

void gp_fifo_release(void)
{
    gp_fifo_released = gp_fifo_rp;
    __atomic_store_n(&consumed, cons_pos(), __ATOMIC_SEQ_CST);
    if (fe != NULL) {
        __atomic_store_n(&fe->out_tail, (u32) consumed, __ATOMIC_RELEASE);
        return;
    }
    if (__atomic_load_n(&prod_waiting, __ATOMIC_SEQ_CST)) {
        ps_mutex_lock(&lock);
        ps_cond_signal(&space_cond);
        ps_mutex_unlock(&lock);
    }
}

// While the SPU has commands of the game's to read, its output is a moment away: worth no sleep. Returns as ready.
static u64 wait_reader(u64 pos)
{
    uint64_t t = ps3_prof_now();
    u32 spins;
    u64 pub = pos;

    for (spins = 0; spins < 2000 && !__atomic_load_n(&kicked, __ATOMIC_RELAXED); spins++) {
        bool at_end = read_so_far() >= load(&published);

        if ((pub = ready(pos)) > pos || at_end) {
            break;
        }
        // Low, then medium SMT priority: the main thread gets the core's issue slots meanwhile.
        __asm__ volatile("or 1,1,1\n\tor 2,2,2");
    }
    ps3_prof_lap(PROF_GP_IDLE, &t);
    return pub;
}

// Waits until the stream holds more than pos; returns the published position.
static u64 wait_published(u64 pos)
{
    u64 pub = ready(pos);

    if (pub > pos) {
        return pub;
    }
    if (fe != NULL && (pub = wait_reader(pos)) > pos) {
        return pub;
    }
    ps_mutex_lock(&lock);
    __atomic_store_n(&cons_waiting, 1, __ATOMIC_SEQ_CST);
    ps3_diag.gp_wait = 1;
    for (;;) {
        // In this order, as in all_done.
        bool at_end = fe == NULL || read_so_far() >= load(&published);

        if ((pub = ready(pos)) > pos) {
            break;
        }
        // Not idle while it runs, for gp_fifo_sync.
        if (kicked) {
            kicked = 0;
            __atomic_store_n(&cons_waiting, 0, __ATOMIC_SEQ_CST);
            ps_mutex_unlock(&lock);
            idle_work();
            ps_mutex_lock(&lock);
            __atomic_store_n(&cons_waiting, 1, __ATOMIC_SEQ_CST);
            continue;
        }
        ps_cond_broadcast(&idle_cond);
        {
            uint64_t t = ps3_prof_now();

            if (at_end) {
                ps_cond_wait(&data_cond, &lock);
            } else {
                ps_cond_timedwait(&data_cond, &lock, FE_POLL_US);
            }
            ps3_prof_lap(PROF_GP_IDLE, &t);
        }
    }
    ps3_diag.gp_wait = 0;
    __atomic_store_n(&cons_waiting, 0, __ATOMIC_SEQ_CST);
    ps_mutex_unlock(&lock);
    return pub;
}

static void wrap_reader(void)
{
    if (gp_fifo_rp == cons_ring + ring_size) {
        gp_fifo_rp = cons_ring;
        cons_base += ring_size;
    }
}

static void update_avail(u64 pub)
{
    u64 end = pub - cons_base;

    gp_fifo_avail = cons_ring + (end < ring_size ? end : ring_size);
}

const u8* gp_fifo_take_slow(u32 n)
{
    const u8* p;
    u32 done;

    // The bytes taken so far are parsed; giving them back lets the producer go on while this waits.
    gp_fifo_release();
    wrap_reader();
    if (n <= MAX_DIRECT_READ(ring_size) && n <= (u32) (cons_ring + ring_size - gp_fifo_rp)) {
        u64 pos = cons_pos();
        u64 pub = ready(pos);

        while (pub < pos + n) {
            pub = wait_published(pub);
        }
        update_avail(pub);
        p = gp_fifo_rp;
        gp_fifo_rp += n;
        return p;
    }
    if (scratch_size < n) {
        free(scratch);
        scratch_size = n < 0x10000 ? 0x10000 : n;
        scratch = malloc(scratch_size);
        if (scratch == NULL) {
            OSReport("gp_fifo_take_slow: no memory for 0x%x bytes\n", scratch_size);
            abort();
        }
    }
    for (done = 0; done < n;) {
        u64 pos, pub;
        u32 chunk;

        wrap_reader();
        pos = cons_pos();
        pub = wait_published(pos);
        chunk = n - done;
        if (chunk > pub - pos) {
            chunk = (u32) (pub - pos);
        }
        if (chunk > (u32) (cons_ring + ring_size - gp_fifo_rp)) {
            chunk = (u32) (cons_ring + ring_size - gp_fifo_rp);
        }
        memcpy(scratch + done, gp_fifo_rp, chunk);
        gp_fifo_rp += chunk;
        done += chunk;
        gp_fifo_release();
    }
    wrap_reader();
    update_avail(ready(cons_pos()));
    return scratch;
}

void gp_fifo_set_idle_work(void (*fn)(void))
{
    idle_work = fn;
}

void gp_fifo_kick(void)
{
    ps_mutex_lock(&lock);
    kicked = idle_work != NULL;
    ps_cond_signal(&data_cond);
    ps_mutex_unlock(&lock);
}

void gp_fifo_sync(void)
{
    u64 pos;

    __GXPipeFlush();
    pos = load(&published);
    ps_mutex_lock(&lock);
    while (!all_done(pos)) {
        ps_cond_wait(&idle_cond, &lock);
    }
    ps_mutex_unlock(&lock);
}

void __GXPipeWaitIdle(void)
{
    uint64_t t = ps3_prof_now();
    bool released;

    if (__GXPipeIdle()) {
        return;
    }
    released = ps3_thread_release();
    gp_fifo_sync();
    if (released) {
        ps3_thread_acquire();
    }
    ps3_prof_lap(PROF_MAIN_RING, &t);
}
