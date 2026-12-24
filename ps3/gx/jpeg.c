// The PPU's side of the picture decoder on an SPU (jpegspu.c). See ps3_jpeg.h.
#include <stdbool.h>
#include <stdint.h>

#include <ps3_dolphin.h>
#include <ps3_jpeg.h>
#include <ps3_thread.h>

#include "../os/prof.h"
#include "../os/sys.h"
#include "../os/udplog.h"
#include "jpeg_shared.h"

// A picture that takes longer means the SPU is gone: the game goes back to its thread.
#define WAIT_LIMIT_US 500000u

bool jpeg_start(JpegShared* shared);

static JpegShared shared;
static enum { NEW, RUNS, FAILED } state;
static bool open;
static uint64_t asked_at;
static u32 bad;

static u32 us_since(uint64_t from)
{
    return (u32) ((ps3_prof_now() - from) * 1000000 / ps3_sys_timebase_freq());
}

int ps3_jpeg_start(const void* data, u32 size, void* texture)
{
    u32 in = (u32) (uintptr_t) data, out = (u32) (uintptr_t) texture;

    if (state == NEW) {
        state = jpeg_start(&shared) ? RUNS : FAILED;
        ps3_log("jpeg: %s\n", state == RUNS ? "SPU decodes" : "no SPU; a thread decodes");
    }
    size = (size + 15) & ~15u;
    // As the game with its thread: while one picture is open, another is left out.
    if (open) {
        return 1;
    }
    if (state != RUNS || size > JPEG_IN_MAX || ((in | out) & 15) != 0) {
        return 0;
    }
    shared.in_ea = in;
    shared.in_size = size;
    shared.out_ea = out;
    open = true;
    asked_at = ps3_prof_now();
    // The data and the fields before the count.
    __asm__ volatile("sync" ::: "memory");
    __atomic_store_n(&shared.asked, shared.asked + 1, __ATOMIC_RELEASE);
    return 1;
}

#ifdef JPEG_CHECK
// Check build: the PPU decodes each picture too. The SPU rounds otherwise, so a few values may differ by one.
int fn_1_151AF0(void* data, int mode, void* texture, void* a, void* b, void* work);

static void check(void)
{
    static u8 ref[JPEG_OUT_SIZE] __attribute__((aligned(128))), work[JPEG_WORK_SIZE] __attribute__((aligned(128)));
    static u32 count, differ, most;
    const u8* out = (const u8*) (uintptr_t) shared.out_ea;
    u32 i;

    fn_1_151AF0((void*) (uintptr_t) shared.in_ea, 0, ref, NULL, NULL, work);
    for (i = 0; i < JPEG_OUT_SIZE; i++) {
        u32 d = out[i] > ref[i] ? out[i] - ref[i] : ref[i] - out[i];

        differ += d != 0;
        most = d > most ? d : most;
    }
    if (++count % 60 == 1) {
        ps3_log("jpeg check: %u pictures, %u bytes of each %u differ, by at most %u\n", count, differ / count,
                JPEG_OUT_SIZE, most);
    }
}
#endif

int ps3_jpeg_finished(void)
{
    static u32 pictures, slow, slow_open;

    if (!open) {
        return 0;
    }
    if (__atomic_load_n(&shared.done, __ATOMIC_ACQUIRE) != shared.asked) {
        if (us_since(asked_at) < WAIT_LIMIT_US) {
            slow_open = 1;
            return 0;
        }
        ps3_log("jpeg: the SPU does not answer; a thread decodes\n");
        state = FAILED;
    }
    open = false;
#ifdef JPEG_CHECK
    check();
#endif
    slow += slow_open;
    slow_open = 0;
    if (++pictures % 120 == 0) {
        ps3_log("jpeg: %u pictures, %u not ready at the next frame\n", pictures, slow);
    }
    if (pictures - shared.good != bad) {
        bad = pictures - shared.good;
        ps3_log("jpeg: %u of %u pictures not decoded\n", bad, pictures);
    }
    return 1;
}

void ps3_jpeg_wait(void)
{
    while (open && !ps3_jpeg_finished()) {
        ps3_thread_spin();
    }
}
