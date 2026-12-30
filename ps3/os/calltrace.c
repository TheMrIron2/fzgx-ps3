// The main thread's calls for the heartbeat, when the game is built with -finstrument-functions (step 3
// diagnostics). The addresses are the functions' .opd descriptors, as ppu-nm names them.
#include <stddef.h>

#include "diag.h"
#include "load_time.h"
#include "udplog.h"

#define NO_TRACE __attribute__((no_instrument_function))

static __thread int on_main;

void ps3_calltrace_main(void) NO_TRACE;
void __cyg_profile_func_enter(void* fn, void* site) NO_TRACE;
void __cyg_profile_func_exit(void* fn, void* site) NO_TRACE;

void ps3_calltrace_main(void)
{
    on_main = 1;
}

#ifdef CALL_TIMES
// With -DCALL_TIMES too: the calls that took at least CALL_TIMES microseconds in a picture with a long step, with their own time without
// the calls inside them. A call is logged after those inside it, and may be one of several of its name.
#define RECORDS 500
#define PICTURES 8 // waiting for the heartbeat to log them
typedef struct Record {
    void* fn;
    unsigned depth, us, own;
} Record;
static struct {
    unsigned number, count;
    Record records[RECORDS];
} pictures[PICTURES];
static unsigned record_count;
static volatile unsigned kept, logged; // pictures
static unsigned long long began[256], inside[256];

unsigned ps3_ticks_us(unsigned long long ticks) NO_TRACE;

static inline unsigned long long ticks(void) NO_TRACE;

static inline unsigned long long ticks(void)
{
    unsigned long long t;

    do {
        __asm__ volatile("mftb %0" : "=r"(t));
    } while ((unsigned) t == 0); // the Cell's time base reads as 0 at times
    return t;
}

void ps3_calltimes_end(unsigned picture, int late) NO_TRACE;

void ps3_calltimes_end(unsigned picture, int late)
{
    // The next picture's place must be free too.
    if (late && record_count != 0 && kept - logged < PICTURES - 1) {
        pictures[kept % PICTURES].number = picture;
        pictures[kept % PICTURES].count = record_count;
        __atomic_store_n(&kept, kept + 1, __ATOMIC_RELEASE);
    }
    record_count = 0;
}

void ps3_calltimes_log(void) NO_TRACE;

void ps3_calltimes_log(void)
{
    while (logged != __atomic_load_n(&kept, __ATOMIC_ACQUIRE)) {
        const unsigned at = logged % PICTURES;
        const Record* r = pictures[at].records;
        unsigned i;

        for (i = 0; i < pictures[at].count; i++, r++) {
            ps3_log("calls: %u %u %08x %u %u\n", pictures[at].number, r->depth, (unsigned) (unsigned long) r->fn, r->us, r->own);
        }
        __atomic_store_n(&logged, logged + 1, __ATOMIC_RELEASE);
    }
}

static void time_exit(void* fn, unsigned depth) NO_TRACE;

static void time_exit(void* fn, unsigned depth)
{
    Record* r = &pictures[kept % PICTURES].records[record_count];
    unsigned long long took;

    if (depth >= 256) {
        return;
    }
    took = ticks() - began[depth];
    if (depth != 0) {
        inside[depth - 1] += took;
    }
    if (took < 79800000ull * CALL_TIMES / 1000000 || record_count == RECORDS) {
        return;
    }
    r->fn = fn;
    r->depth = depth;
    r->us = ps3_ticks_us(took);
    r->own = ps3_ticks_us(took - inside[depth]);
    record_count++;
}
#endif

static void check_watch(void* fn, void* site) NO_TRACE;

static void check_watch(void* fn, void* site)
{
    unsigned long long* watch = ps3_diag_at.watch;
    unsigned i;

    if (watch == NULL || ps3_diag.watch_hit || *watch == ps3_diag.watch_value) {
        return;
    }
    ps3_diag.watch_hit = 1;
    ps3_diag.watch_seen = *watch;
    ps3_diag_at.watch_fn = fn;
    ps3_diag_at.watch_site = site;
    ps3_diag.watch_on_main = on_main;
    ps3_diag.watch_depth = ps3_diag.main_depth;
    for (i = 0; i < PS3_CALLTRACE_DEPTH; i++) {
        ps3_diag_at.watch_stack[i] = ps3_diag_at.main_stack[i];
    }
}

void __cyg_profile_func_enter(void* fn, void* site)
{
    unsigned depth;

    check_watch(fn, site);
    if (!on_main) {
        return;
    }
    depth = ps3_diag.main_depth;
    if (depth < PS3_CALLTRACE_DEPTH) {
        ps3_diag_at.main_stack[depth] = fn;
    }
    ps3_diag.main_depth = depth + 1;
    ps3_diag_at.main_recent[ps3_diag.main_calls % PS3_CALLTRACE_RECENT] = fn;
    ps3_diag.main_calls++;
#ifdef CALL_TIMES
    if (depth < 256) {
        inside[depth] = 0;
        began[depth] = ticks();
    }
#endif
}

void __cyg_profile_func_exit(void* fn, void* site)
{
    check_watch(fn, site);
    if (on_main && ps3_diag.main_depth != 0) {
        ps3_diag.main_depth--;
#ifdef CALL_TIMES
        time_exit(fn, ps3_diag.main_depth);
#endif
    }
}
