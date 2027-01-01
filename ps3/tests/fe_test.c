// Host test (qemu-ppc64) of the command reader (gx/fespu.c): random GX streams, each run once with the GP thread as the
// reader and once through the SPU program. Every draw and EFB operation must see the same registers and vertices.
#include <malloc.h>
#include <pthread.h>
#include <sys/wait.h>

#include <gx_pipe.h>

#include "../gx/fe.h"
#include "../gx/fifo.h"
#include "../gx/gp.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "test_host.h"

#define ARENA_SIZE (4 << 20)
// Small, so that it wraps often.
#define RING_SIZE 0x8000
#define COMMANDS 300000
#define CHECKS 2000000

static u8* arena;
static u32* results; // shared by the two processes: a hash per event
static u32 events, seed, switches;
static bool switching;

static u32 rnd(u32 n)
{
    seed = seed * 1664525u + 1013904223u;
    return (u32) (((u64) (seed ^ seed >> 15) * n) >> 32);
}

static u32 fnv(u32 h, const void* data, u32 n)
{
    const u8* p = data;

    while (n-- != 0) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

static void event(const GpState* s, u32 h)
{
    h = fnv(h, &s->matindex_a, offsetof(GpState, bp) - offsetof(GpState, matindex_a));
    // The last write to 0xE0-0xE7 may be to either register set: the sets count.
    h = fnv(h, s->bp, 4 * 0xE0);
    h = fnv(h, &s->bp[0xE8], 4 * (0x100 - 0xE8));
    h = fnv(h, s->tev_color, sizeof(s->tev_color));
    h = fnv(h, s->tev_konst, sizeof(s->tev_konst));
    if (events < CHECKS) {
        results[events++] = h;
    }
}

static void on_draw(GpState* s, int prim, int vat, u32 count, const u8* data)
{
    event(s, fnv((u32) (prim << 8 | vat) + count, data, count * gp_vertex_size(s, vat)));
}

static void on_copy(GpState* s) { event(s, 1); }
static void on_tlut(GpState* s) { event(s, 2); }
static void on_invalidate(GpState* s) { event(s, 3); }
static void on_finish(GpState* s) { event(s, 4); }
static void on_present(GpState* s, u32 xfb) {}
static void on_mem(GpState* s, u32 paddr, u32 size) { event(s, 5 + paddr + size); }
static void on_veil(GpState* s, u32 what) { event(s, 0x20000 + what); }

static void on_glow(GpState* s, u32 step, const float bounds[6])
{
    event(s, fnv(0x30000 + step, (const u8*) bounds, 24));
}

static const GpBackend backend = { on_draw, on_copy, on_tlut, on_invalidate, on_finish, on_present, on_mem, NULL, NULL, on_veil, on_glow };

static u8* at; // where commands go: a list, or NULL for the pipe
static void w8(u32 v)
{
    if (at != NULL) {
        *at++ = (u8) v;
    } else {
        __GXPipe_u8((u8) v);
    }
}
static void w16(u32 v) { w8(v >> 8); w8(v); }
static void w32(u32 v) { w16(v >> 16); w16(v); }

// Few values, so that many writes repeat one.
static u32 value(void) { return rnd(4) == 0 ? seed : rnd(3) * 0x01010101u; }

static void random_command(bool in_list)
{
    static const u8 kinds[] = { 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0 };
    static const u8 effects[] = { 0x47, 0x52, 0x65, 0x66 };
    static u32 vcd_lo, vat_a[8];
    u32 i, n, k = rnd(100), r;

    if (k < 40) {
        r = rnd(8) == 0 ? 0xE0 + rnd(8) : rnd(20) == 0 ? BP_MASK : rnd(256);
        if (bp_has_effect(r)) {
            r = 0x40;
        }
        w8(OP_LOAD_BP);
        w32(r << 24 | (value() & 0xFFFFFF));
    } else if (k < 42) {
        w8(OP_LOAD_BP);
        w32((u32) effects[rnd(4)] << 24 | rnd(256));
    } else if (k < 65) {
        n = 1 + rnd(16);
        r = rnd(4) == 0 ? 0x1000 + rnd(0x60) : rnd(30) == 0 ? rnd(0x1100) : rnd(0x688);
        w8(OP_LOAD_XF);
        w16(n - 1);
        w16(r);
        for (i = 0; i < n; i++) {
            w32(value());
        }
    } else if (k < 75) {
        r = kinds[rnd(sizeof(kinds))] + rnd(16);
        w8(OP_LOAD_CP);
        w8(r);
        // The arrays of the indexed loads stay in the arena.
        w32((r & 0xF0) == 0xA0 ? 0x8000 + rnd(0x8000) : (r & 0xF0) == 0xB0 ? rnd(64) : value());
    } else if (k < 78) {
        w8(OP_LOAD_INDX_A + 8 * rnd(4));
        w32(rnd(200) << 16 | rnd(16) << 12 | rnd(0x680));
    } else if (k < 80) {
        w8(rnd(3) == 0 ? OP_NOP : rnd(2) == 0 ? OP_METRICS : OP_INVL_VC);
    } else if (k < 97 || in_list) {
        // A layout that both this and the stream know: positions and a colour, or any.
        w8(OP_LOAD_CP);
        w8(CP_VCD_LO);
        vcd_lo = rnd(2) ? 1 << 9 | 1 << 13 : 2 << 9 | (rnd(2) ? 3 << 11 : 0);
        w32(vcd_lo);
        w8(OP_LOAD_CP);
        w8(CP_VCD_HI);
        w32(0);
        r = rnd(8);
        vat_a[r] = 1 | rnd(5) << 1 | rnd(6) << 14;
        w8(OP_LOAD_CP);
        w8(CP_VAT_A + r);
        w32(vat_a[r]);
        n = rnd(40) == 0 && !in_list ? rnd(6000) : rnd(30);
        w8(OP_DRAW | rnd(8) << 3 | r);
        w16(n);
        n *= gx_vertex_size(vcd_lo, 0, vat_a[r], 0, 0);
        // Some are gx_draw_is_empty, and some only as far as their last byte.
        k = rnd(8);
        for (i = 0; i < n; i++) {
            w8(k > 1 || (k == 1 && i == n - 1) ? seed + i : 0);
        }
    } else if (k < 98) {
        if (rnd(3) == 0) {
            w8(OP_PS3_WIPE);
            w32(seed);
        } else if (rnd(2)) {
            w8(OP_PS3_VEIL);
            w8(rnd(2));
        } else {
            w8(OP_PS3_GLOW);
            w8(rnd(3));
            for (i = 0; i < 6; i++) {
                w32(seed + i);
            }
        }
    } else {
        w8(OP_PS3_MEM_CHANGED);
        w32(rnd(0x10000));
        w32(rnd(256));
    }
}

static void stream(void)
{
    u32 i, list = 0;

    for (i = 0; i < COMMANDS; i++) {
        u32 k = rnd(1000);

        if (k < 20) {
            // A list, each in memory of its own so that none changes before it runs; the arena is used again after a wait.
            u8* start;
            u32 n = rnd(20), size;

            if (list > 400) {
                __GXPipeWaitIdle();
                list = 0;
            }
            start = arena + 0x20000 + list++ * 0x2000;
            at = start;
            if (rnd(2)) {
                while (n-- != 0 && at - start < 0x1000) {
                    random_command(true);
                }
            } else {
                // Only draws, of whatever layout there is; the last is often cut short.
                while (n-- != 0) {
                    u32 j, bytes = rnd(60);

                    w8(OP_DRAW | rnd(64));
                    w16(rnd(8));
                    for (j = 0; j < bytes; j++) {
                        w8(rnd(4) ? 0 : 0x80 + rnd(64));
                    }
                }
            }
            size = (u32) (at - start);
            memset(at, 0, 32);
            at = NULL;
            w8(OP_CALL_DL);
            w32(OSCachedToPhysical(start));
            w32(rnd(4) == 0 ? size - size / 5 : (size + 31) & ~31u);
        } else if (k < 21) {
            __GXPipeFlush();
        } else if (k < 22) {
            __GXPipeWaitIdle();
        } else if (k == 22 && rnd(4) == 0) {
            // The reader comes and goes.
            bool on = rnd(4) != 0;

            if (switching) {
                switches += on != gp_use_reader(on) ? 1000000 : 1;
            }
        } else if (k < 24) {
            // New array words, through the stream.
            static u32 words[64][16];
            static u32 used;
            u32 j;

            if (used == 64) {
                __GXPipeWaitIdle();
                used = 0;
            }
            for (j = 0; j < 16; j++) {
                words[used][j] = rnd(1000);
            }
            gp_post_copy(arena + rnd(0x3000) * 4, words[used++], 64);
        } else {
            random_command(false);
        }
        __GXPipeBegin();
    }
    gp_fifo_sync();
    event(gp_get_state(), 6);
}

static void* watchdog(void* arg)
{
    sleep(90);
    printf("FAIL: timeout\n");
    fflush(stdout);
    _exit(2);
    return NULL;
}

static u32 run(u32 first, bool off)
{
    pthread_t dog;
    u32 read = 0, kept = 0, idle, lists, unseen, away, empty = 0;
    GpStats st;

    pthread_create(&dog, NULL, watchdog, NULL);
    seed = first;
    switching = !off;
    ps3_intr_init();
    arena = memalign(128, ARENA_SIZE);
    memset(arena, 0, ARENA_SIZE);
    ps3_mem_add_region(arena, ARENA_SIZE);
    gp_init(&backend, RING_SIZE);
    while (switching && !gp_use_reader(true)) {
        usleep(100);
    }
    stream();
    gp_get_stats(&st);
    gp_use_reader(!off);
    fe_counts(&read, &kept, &idle);
    if (!off && (!fe_lists(&lists, &unseen, &away, &empty) || empty < 100)) {
        printf("FAIL: the reader left out %u draws\n", empty);
        _exit(2);
    }
    if ((read != 0) == off || switches >= 1000000) {
        printf("FAIL: the reader is the wrong one\n");
        _exit(2);
    }
    printf("%s: %u events, %u commands on the GP thread, register writes %u -> %u, %u times switched, %u draws left out\n",
           off ? "PPE" : "SPU", events, st.commands, read, kept, switches, empty);
    fflush(stdout);
    return events;
}

#include <sys/mman.h>

// The first of three seeds may be given.
int main(int argc, char** argv)
{
    int first = argc > 1 ? atoi(argv[1]) : 1000;
    u32* all = mmap(NULL, 6 * CHECKS * 4ull + 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    u32* counts = all + 6 * CHECKS;
    pid_t child[6];
    int i, status;

    for (i = 0; i < 6; i++) {
        child[i] = fork();
        if (child[i] == 0) {
            results = all + i * CHECKS;
            counts[i] = run(first + i / 2, i & 1);
            _exit(0);
        }
    }
    for (i = 0; i < 6; i++) {
        waitpid(child[i], &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    for (i = 0; i < 6; i += 2) {
        const u32 *a = all + i * CHECKS, *b = a + CHECKS;
        u32 n, wrong = 0;

        CHECK(counts[i] == counts[i + 1] && counts[i] > 1000);
        for (n = 0; n < counts[i]; n++) {
            if (a[n] != b[n] && wrong++ == 0) {
                printf("FAIL: seed %d differs from event %u on\n", first + i / 2, n);
                failures++;
            }
        }
        printf("seed %d: %u events, %u wrong\n", first + i / 2, counts[i], wrong);
    }
    finish();
}
