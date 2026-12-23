// Host test of os/thread.c. The scheduler's rules, then its real client: the game's decomp/src/dol/adx/adx_mgc.c, with
// this file in place of the CRI library behind it. A host thread raises the 60 Hz retrace.
#include <pthread.h>
#include <sched.h>

#include <ps3_dolphin.h>
#include <ps3_thread.h>

#include "../os/diag.h"
#include "../os/intr.h"
#include "../os/thread.h"
#include "test_host.h"

// The retrace, as vi.c has it.
static OSThreadQueue retrace_queue;
static volatile u32 retraces;

static void on_retrace(void)
{
    retraces++;
    OSWakeupThread(&retrace_queue);
}

void VIWaitForRetrace(void)
{
    OSSleepThread(&retrace_queue);
}

static void* __attribute__((noreturn)) retrace_main(void* arg)
{
    for (;;) {
        usleep(16667);
        ps3_intr_raise(PS3_INTR_VI);
    }
}

// Only one game thread runs at a time: each marks itself, and looks for others.
static volatile int inside;

static void work(int loops)
{
    int i;

    for (i = 0; i < loops; i++) {
        CHECK(__atomic_add_fetch(&inside, 1, __ATOMIC_SEQ_CST) == 1);
        sched_yield();
        __atomic_sub_fetch(&inside, 1, __ATOMIC_SEQ_CST);
    }
}

static char trace[64];
static int trace_len;

static void mark(char c)
{
    if (trace_len < (int) sizeof(trace) - 1) {
        trace[trace_len++] = c;
        trace[trace_len] = '\0';
    }
}

static bool traced(const char* want)
{
    bool ok = strcmp(trace, want) == 0;

    if (!ok) {
        printf("trace %s, expected %s\n", trace, want);
    }
    trace_len = 0;
    trace[0] = '\0';
    return ok;
}

static OSThread a, b, c;
static OSThreadQueue queue;
static u8 stack[0x1000];

#define CREATE(t, f, arg, prio) OSCreateThread(t, f, arg, stack + sizeof(stack), sizeof(stack), prio, 1)

static void* once(void* arg)
{
    work(20);
    mark((char) (uintptr_t) arg);
    return NULL;
}

static void* sleeper(void* arg)
{
    mark((char) (uintptr_t) arg);
    OSSleepThread(&queue);
    mark((char) (uintptr_t) arg);
    return NULL;
}

static void* __attribute__((noreturn)) suspender(void* arg)
{
    for (;;) {
        mark('s');
        OSSuspendThread(OSGetCurrentThread());
    }
}

static void test_rules(void)
{
    // A more urgent thread runs at once and to its end; a less urgent one once main sleeps.
    CREATE(&a, once, (void*) 'a', 8);
    CREATE(&b, once, (void*) 'b', 24);
    CHECK(!OSIsThreadTerminated(&a));
    OSResumeThread(&b);
    mark('1');
    OSResumeThread(&a);
    mark('2');
    CHECK(OSIsThreadTerminated(&a) && !OSIsThreadTerminated(&b));
    VIWaitForRetrace();
    mark('3');
    CHECK(OSIsThreadTerminated(&b));
    CHECK(traced("1a2b3"));

    // A queue wakes by priority, not in the order of the sleeps.
    CREATE(&a, sleeper, (void*) 'a', 12);
    CREATE(&b, sleeper, (void*) 'b', 10);
    OSResumeThread(&a);
    OSResumeThread(&b);
    OSWakeupThread(&queue);
    CHECK(traced("abba"));

    // A raised priority keeps threads out; lowering it lets them in.
    CREATE(&a, once, (void*) 'a', 8);
    OSSetThreadPriority(OSGetCurrentThread(), 1);
    OSResumeThread(&a);
    mark('1');
    OSSetThreadPriority(OSGetCurrentThread(), 16);
    mark('2');
    CHECK(traced("1a2"));

    // So does the scheduler lock, until the next OS call.
    CREATE(&a, once, (void*) 'a', 8);
    OSDisableScheduler();
    OSResumeThread(&a);
    mark('1');
    OSEnableScheduler();
    mark('2');
    CHECK(traced("1a2"));

    // Suspended from outside while it sleeps: a wakeup alone does not run it.
    CREATE(&a, sleeper, (void*) 'a', 8);
    OSResumeThread(&a);
    OSSuspendThread(&a);
    OSWakeupThread(&queue);
    mark('1');
    OSResumeThread(&a);
    CHECK(traced("a1a"));

    // A thread that suspends itself; each resume runs it once. Cancelling ends it.
    CREATE(&a, suspender, NULL, 8);
    OSResumeThread(&a);
    OSResumeThread(&a);
    OSResumeThread(&a);
    OSCancelThread(&a);
    CHECK(OSIsThreadTerminated(&a));
    CHECK(traced("sss"));

    // Cancelled before it ever ran, and while it sleeps.
    CREATE(&a, once, (void*) 'a', 8);
    OSCancelThread(&a);
    CREATE(&b, sleeper, (void*) 'b', 8);
    OSResumeThread(&b);
    OSCancelThread(&b);
    OSWakeupThread(&queue);
    CHECK(queue.head == NULL && traced("b"));
    CHECK(OSCheckActiveThreads() == 1);
}

// More threads than slots over time: every ended or cancelled thread gives its slot back.
static void test_reuse(void)
{
    int i;

    for (i = 0; i < 300; i++) {
        CHECK(CREATE(&a, sleeper, (void*) 'a', 8));
        CHECK(CREATE(&b, once, (void*) 'b', 9));
        OSResumeThread(&a);
        OSResumeThread(&b);
        OSCancelThread(&a);
        // The cancelled lv2 thread needs a moment to end.
        if (i % 4 == 3) {
            VIWaitForRetrace();
        }
    }
    CHECK(OSCheckActiveThreads() == 1);
    trace_len = 0;
    trace[0] = '\0';
}

static volatile bool spin_done;

static void* spinner(void* arg)
{
    // The GameCube took the CPU from this loop at the retrace.
    while (!spin_done) {
        ps3_thread_spin();
    }
    mark('x');
    return NULL;
}

static void test_waits(void)
{
    // A less urgent thread spins while main sleeps, as ADX's "safe" thread does; the retrace gives main the CPU back.
    spin_done = false;
    CREATE(&a, spinner, NULL, 24);
    OSResumeThread(&a);
    VIWaitForRetrace();
    VIWaitForRetrace();
    mark('1');
    spin_done = true;
    VIWaitForRetrace();
    CHECK(traced("1x"));

    // A wait for the port's own threads lets less urgent game threads run.
    CREATE(&a, once, (void*) 'a', 24);
    OSResumeThread(&a);
    CHECK(ps3_thread_release());
    usleep(100000);
    ps3_thread_acquire();
    mark('1');
    CHECK(traced("a1"));
}

// The CRI library behind adx_mgc.c.
typedef void (*SVMCallback)(void*);

int lbl_80178CB8;
static SVMCallback lock_cb, unlock_cb, border_cb;
static volatile int vsync_runs, fs_runs, idle_runs, main_runs;
static volatile int locked;
static int entered;

void SVM_Init(const char* build) {}
void SVM_Finish(void) {}
u32 SVM_SetCbErr(void) { return 0; }
void SVM_SetCbLock(SVMCallback f, void* o) { lock_cb = f; }
void SVM_SetCbUnlock(SVMCallback f, void* o) { unlock_cb = f; }
void SVM_SetCbBdr(int id, SVMCallback f, void* o) { border_cb = f; }

void SVM_CallErr1(const char* message)
{
    printf("FAIL: ADX error: %s\n", message);
    failures++;
}

u32 SVM_Lock(void)
{
    lock_cb(NULL);
    return 0;
}

u32 SVM_Unlock(void)
{
    unlock_cb(NULL);
    return 0;
}

// What every server does: work under the lock, where no other ADX thread may be.
static void serve(volatile int* runs)
{
    SVM_Lock();
    CHECK(++entered == 1);
    CHECK(locked == 0);
    work(10);
    entered--;
    SVM_Unlock();
    (*runs)++;
}

void SVM_ExecSvrVsync(void) { serve(&vsync_runs); }
void SVM_ExecSvrFs(void) { serve(&fs_runs); }
u32 SVM_ExecSvrMain(void) { serve(&main_runs); return 0; }

s32 SVM_ExecSvrMwIdle(void)
{
    serve(&idle_runs);
    return 0;
}

void ADXM_SetupThrd(void* params);
void ADXM_ShutdownThrd(void);
void ADXM_ExecMain(void);

static void test_adx(void)
{
    u32 start;
    int before, i;

    ADXM_SetupThrd(NULL);
    CHECK(OSCheckActiveThreads() == 5);
    start = retraces;
    for (i = 0; i < 120; i++) {
        ADXM_ExecMain();
        work(50);
        VIWaitForRetrace();
    }
    printf("adx: %u retraces: vsync %d, fs %d, idle %d, main %d\n", retraces - start, vsync_runs, fs_runs, idle_runs,
           main_runs);
    CHECK(vsync_runs >= 110 && fs_runs >= 110 && idle_runs >= 110 && main_runs == 120);

    // main holds the lock across sleeps: ADX's "safe" thread, a bare counting loop, must keep the servers out, and
    // still give the CPU back to main.
    SVM_Lock();
    locked = 1;
    before = vsync_runs + fs_runs + idle_runs;
    for (i = 0; i < 10; i++) {
        VIWaitForRetrace();
    }
    CHECK(vsync_runs + fs_runs + idle_runs == before);
    locked = 0;
    SVM_Unlock();
    CHECK(OSGetThreadPriority(OSGetCurrentThread()) == 16);
    for (i = 0; i < 10; i++) {
        VIWaitForRetrace();
    }
    CHECK(vsync_runs + fs_runs + idle_runs >= before + 20);

    // The middleware idle thread runs up to its border and stops there.
    before = idle_runs;
    border_cb(NULL);
    CHECK(idle_runs == before + 1);

    ADXM_ShutdownThrd();
    CHECK(OSCheckActiveThreads() == 1);
}

static bool always(void)
{
    return true;
}

// As the GP thread's: it changes while the main thread waits.
static bool now_and_then(void)
{
    static u32 calls;

    return ++calls % 1000 < 700;
}

int main(void)
{
    pthread_t t;
    int i;

    ps3_intr_init();
    ps3_intr_set_handler(PS3_INTR_VI, on_retrace);
    pthread_create(&t, NULL, retrace_main, NULL);
    CHECK(OSGetThreadPriority(OSGetCurrentThread()) == 16);
    for (i = 0; i < 3; i++) {
        // The main thread sleeps while it waits; it never does; it does now and then.
        ps3_thread_stay_awake = i == 0 ? NULL : i == 1 ? always : now_and_then;
        test_rules();
        test_reuse();
        test_waits();
    }
    test_adx();
    finish();
}
