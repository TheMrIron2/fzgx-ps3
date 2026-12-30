// See early.h. A thread that runs when no other wants the CPU unpacks into memory of its own. What it made stays, as menus open
// the same scenes again, until its place in ARAM is written to or the memory is wanted for a newer file.
#include "early.h"

#include <malloc.h>
#include <stdbool.h>
#include <string.h>

#include <ps3_thread.h>

#include "../audio/aram.h"
#include "../os/copy.h"
#include "../os/load_time.h"
#include "../os/sync.h"
#include "../os/udplog.h"
#include "unpack.h"

#define FILES 80 // a race has 30 machines
#define NOTED (512u << 10) // the log has the larger ones
#define MOST_BYTES (36u << 20)
#define SLICE 0x2000
#define PRIORITY (PS_PRIORITY_GAME + 100)

enum { FREE, ASKED, BUSY, READY, KEPT }; // BUSY: unpacked, or copied for the game; KEPT: the file at disc is one that stays unpacked
typedef struct File {
    const uint8_t* from; // the packed file
    bool kept; // at is its place on the disc, not in ARAM
    uint32_t at, size, unpacked;
    uint32_t disc;
    uint32_t number; // the order they came in
    uint8_t* data;
    int state;
    bool stale; // written to while BUSY
    bool wanted; // the game waits for it
} File;

static PsMutex mutex = PS_MUTEX_INIT;
static PsCond asked = PS_COND_INIT, ready = PS_COND_INIT;
static File files[FILES];
static uint32_t total, numbers; // bytes held; files so far
static bool runs;

static uint32_t le32(const uint8_t* p)
{
    return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0];
}

// With the mutex.
static void drop(File* f)
{
    if (f->data != NULL) {
        free(f->data);
        total -= f->unpacked;
    }
    memset(f, 0, sizeof(*f));
}

// The oldest file in a state, or NULL.
static File* oldest(int state)
{
    File* best = NULL;
    int i;

    for (i = 0; i < FILES; i++) {
        if (files[i].state == state && !(state == READY && files[i].kept) && (best == NULL || files[i].number < best->number)) {
            best = &files[i];
        }
    }
    return best;
}

static void written(uint32_t at, uint32_t size)
{
    int i;

    ps_mutex_lock(&mutex);
    for (i = 0; i < FILES; i++) {
        File* f = &files[i];

        if (f->state == FREE || f->kept || at >= f->at + f->size || f->at >= at + size) {
            continue;
        }
        if (f->state == BUSY) {
            f->stale = true;
        } else {
            drop(f);
        }
    }
    ps_mutex_unlock(&mutex);
}

static void work(void* arg)
{
    (void) arg;
    ps_thread_set_priority(PRIORITY);
    ps_mutex_lock(&mutex);
    for (;;) {
        File* f = oldest(ASKED);
        const uint8_t *src, *end;
        unsigned long long began;
        Unpack u;

        if (f == NULL) {
            ps_cond_wait(&asked, &mutex);
            continue;
        }
        while (total + f->unpacked > MOST_BYTES && oldest(READY) != NULL) {
            drop(oldest(READY));
        }
        f->data = total + f->unpacked > MOST_BYTES ? NULL : memalign(128, f->unpacked);
        if (f->data == NULL) {
            drop(f);
            continue;
        }
        total += f->unpacked;
        f->state = BUSY;
        began = ps3_load_now();
        src = f->from + 8;
        end = src + le32(src - 8);
        u.start = u.out = f->data;
        u.end = f->data + f->unpacked;
        while (end - src > SLICE && !f->stale) {
            const bool hurry = f->wanted;

            ps_mutex_unlock(&mutex);
            if (hurry) {
                ps_thread_set_priority(PS_PRIORITY_GAME);
            }
            src = ps3_unpack(&u, src, src + SLICE, false);
            ps_mutex_lock(&mutex);
        }
        if (!f->stale) {
            ps3_unpack(&u, src, end, true);
        }
        if (f->wanted) {
            ps_thread_set_priority(PRIORITY);
        }
        if (f->stale) {
            drop(f);
        } else {
            f->state = READY;
            if (f->unpacked >= NOTED) {
                ps3_log("early: %u KB unpacked to %u KB in %u us\n", f->size >> 10, f->unpacked >> 10, ps3_load_us(began));
            }
        }
        ps_cond_broadcast(&ready);
    }
}

// The unpacked file of the disc that stays, or NULL. With the mutex.
static File* kept_file(uint32_t disc, uint32_t size)
{
    int i;

    for (i = 0; i < FILES; i++) {
        if (files[i].kept && files[i].state >= BUSY && files[i].at == disc && files[i].size == ((size + 31) & ~31u)) {
            return &files[i];
        }
    }
    return NULL;
}

static void add(uint32_t at, const uint8_t* p, uint32_t size, bool kept, uint32_t disc)
{
    uint32_t packed, unpacked;
    File* f;

    packed = le32(p);
    unpacked = le32(p + 4);
    // The two sizes say whether it is an .lz: the file ends within 32 bytes of the packed data.
    if (packed > size - 8 || size - 8 - packed >= 32 || unpacked == 0 || unpacked > MOST_BYTES) {
        return;
    }
    ps_mutex_lock(&mutex);
    if (!runs) {
        ps3_aram_written = written;
        runs = ps_thread_start(work, NULL, "early") == 0;
    }
    f = oldest(FREE);
    if (f == NULL && ((f = oldest(KEPT)) != NULL || (f = oldest(READY)) != NULL)) {
        drop(f);
    }
    if (runs && f != NULL) {
        f->from = p;
        f->kept = kept;
        f->at = at;
        f->size = size;
        f->unpacked = unpacked;
        f->number = ++numbers;
        f->disc = disc;
        f->state = !kept && kept_file(disc, size) != NULL ? KEPT : ASKED;
        ps_cond_signal(&asked);
    }
    ps_mutex_unlock(&mutex);
}

void ps3_early_file(uint32_t at, uint32_t size, uint32_t disc)
{
    at &= PS3_ARAM_SIZE - 1;
    if (size >= 32 && size <= PS3_ARAM_SIZE - at) {
        add(at, ps3_aram() + at, size, false, disc);
    }
}

void ps3_early_keep(uint32_t disc, const uint8_t* file, uint32_t size)
{
    // Read in whole 32 bytes, as the game loads one into ARAM.
    add(disc, file, (size + 31) & ~31u, true, disc);
}

static void copy(uint8_t* dst, const uint8_t* src, uint32_t n)
{
    uint32_t part;

    for (; n != 0; n -= part, dst += part, src += part) {
        part = n < 0x10000 ? n : 0x10000;
        ps3_copy(dst, src, part);
        // For the music's decoder.
        ps3_thread_handover();
    }
}

static uint32_t take(uint32_t at, uint32_t size, uint8_t* dst, bool kept)
{
    unsigned long long began = ps3_load_now();
    uint32_t unpacked = 0;
    int i;

    ps_mutex_lock(&mutex);
    for (i = 0; i < FILES; i++) {
        File* f = &files[i];

        if (f->state == FREE || f->stale || f->kept != kept || f->at != at || f->size != size) {
            continue;
        }
        if (f->state == KEPT) {
            // Neither is ever dropped nor written to, so this file is still there.
            f = kept_file(f->disc, size);
            if (f == NULL) {
                break;
            }
        }
        if (f->state == ASKED) {
            // The caller is as quick.
            if (!kept) {
                drop(f);
            }
            break;
        }
        f->wanted = true;
        while (f->state == BUSY && !f->stale) {
            ps_cond_timedwait(&ready, &mutex, 500);
            ps_mutex_unlock(&mutex);
            ps3_thread_handover();
            ps_mutex_lock(&mutex);
        }
        if (f->state == READY) {
            // Without the mutex, as another thread of the game may run meanwhile and write to ARAM.
            f->state = BUSY;
            f->wanted = false;
            ps_mutex_unlock(&mutex);
            copy(dst, f->data, f->unpacked);
            ps_mutex_lock(&mutex);
            unpacked = f->unpacked;
            f->state = READY;
            if (f->stale) {
                drop(f);
            }
        }
        break;
    }
    ps_mutex_unlock(&mutex);
    if (unpacked != 0) {
        ps3_load_unpack_since(began);
        if (unpacked >= NOTED) {
            ps3_log("early: %u KB taken in %u us\n", unpacked >> 10, ps3_load_us(began));
        }
    }
    return unpacked;
}

uint32_t ps3_early_take(uint32_t at, uint32_t size, uint8_t* dst)
{
    return take(at & (PS3_ARAM_SIZE - 1), size, dst, false);
}

uint32_t ps3_early_take_kept(uint32_t disc, uint32_t size, uint8_t* dst)
{
    return take(disc, (size + 31) & ~31u, dst, true);
}
