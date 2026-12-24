// Host test of os/alarm.c with the scheduler, and of the game's own heap (decomp/src/dol/os/heap.c) with 8-byte
// pointers around it.
#include "../os/diag.h"
#include "../os/intr.h"
#include "test_host.h"

void* fn_80009830(int heap, u32 size, const char* file, int line);
long fn_80009CD4(void* ptr, u32 size, const char* file, int line);
long fn_80009FB4(void* ptr);
s32* fn_8000961C(int heap);

static OSThreadQueue queue;
static volatile int fired;
static OSTime fired_at;
static OSTime periodic_start, periodic_step;

static void on_alarm(OSAlarm* alarm, OSContext* context)
{
    fired++;
    fired_at = OSGetTime();
    // Here, and not in the thread: it may not sleep yet at the first one.
    CHECK(fired_at >= periodic_start + fired * periodic_step);
    OSWakeupThread(&queue);
}

static void test_alarms(void)
{
    static OSAlarm once, periodic, never;
    OSTime period = OSSecondsToTicks((OSTime) 1) / 60, start = OSGetTime();
    BOOL enabled;
    int i;

    OSCreateAlarm(&once);
    OSCreateAlarm(&never);
    OSCreateAlarm(&periodic);
    OSSetAlarm(&never, OSMillisecondsToTicks((OSTime) 60), on_alarm);
    enabled = OSDisableInterrupts();
    OSSetAlarm(&once, OSMillisecondsToTicks((OSTime) 20), on_alarm);
    OSSleepThread(&queue);
    OSRestoreInterrupts(enabled);
    CHECK(fired == 1);
    CHECK(fired_at - start >= OSMillisecondsToTicks((OSTime) 20));
    OSCancelAlarm(&never);

    fired = 0;
    start = OSGetTime();
    periodic_start = start;
    periodic_step = period;
    OSSetPeriodicAlarm(&periodic, start + period, period, on_alarm);
    for (i = 0; i < 60; i++) {
        enabled = OSDisableInterrupts();
        OSSleepThread(&queue);
        OSRestoreInterrupts(enabled);
    }
    OSCancelAlarm(&periodic);
    i = fired;
    printf("alarms: %d in %lld ms\n", i, (long long) OSTicksToMilliseconds(OSGetTime() - start));
    CHECK(i >= 60 && OSGetTime() - start >= 60 * period);
    usleep(100000);
    CHECK(fired == i);
}

static void test_heap(void)
{
    static u8 arena[1 << 20] __attribute__((aligned(32)));
    void* blocks[64];
    void* start = OSInitAlloc(arena, arena + sizeof(arena), 4);
    int heap = OSCreateHeap(start, arena + sizeof(arena));
    long all = OSCheckHeap(heap), i, round;
    s32* table;

    OSSetCurrentHeap(heap);
    CHECK(heap == 0 && all > 0);
    // The GameCube's table: three words an entry.
    CHECK((u8*) start - arena == ((4 * 12 + 31) & ~31));
    table = fn_8000961C(heap);
    CHECK(table[0] == arena + sizeof(arena) - (u8*) start && (u8*) (uintptr_t) (u32) table[1] == (u8*) start);
    memset(blocks, 0, sizeof(blocks));
    srand(1);
    for (round = 0; round < 20000; round++) {
        i = rand() % 64;
        if (blocks[i] != NULL) {
            OSFreeToHeap(heap, blocks[i]);
            blocks[i] = NULL;
        } else {
            u32 size = 1 + (u32) rand() % 9000;

            blocks[i] = OSAllocFromHeap(heap, size);
            CHECK(blocks[i] != NULL && ((uintptr_t) blocks[i] & 31) == 0);
            // A 32-byte header, as the game's size sums assume.
            CHECK(fn_80009FB4(blocks[i]) >= (long) ((size + 63) & ~31u));
            memset(blocks[i], 0xAA, size);
        }
        if (round % 64 == 0) {
            CHECK(OSCheckHeap(heap) >= 0);
        }
    }
    for (i = 0; i < 64; i++) {
        if (blocks[i] != NULL) {
            OSFreeToHeap(heap, blocks[i]);
        }
    }
    CHECK(OSCheckHeap(heap) == all);

    // Shrinking a block in place gives its end back.
    blocks[0] = OSAllocFromHeap(heap, 0x4000);
    blocks[1] = OSAllocFromHeap(heap, 0x100);
    CHECK(fn_80009CD4(blocks[0], 0x1000, "", 0) != 0);
    CHECK(fn_80009FB4(blocks[0]) == 0x1020 && OSCheckHeap(heap) >= 0);
    OSFreeToHeap(heap, blocks[0]);
    OSFreeToHeap(heap, blocks[1]);
    CHECK(OSCheckHeap(heap) == all);
}

int main(void)
{
    ps3_intr_init();
    OSInitAlarm();
    test_alarms();
    test_heap();
    finish();
}
