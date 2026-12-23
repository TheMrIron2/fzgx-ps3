// The GameCube interrupt model on PS3 threads. Disabling interrupts takes one lock, and handlers run
// only while holding it, so a handler never runs inside a disabled section of any thread.
#include "intr.h"
#include "diag.h"
#include "prof.h"
#include "sync.h"
#include "sys.h"
#include "thread.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ps3_dolphin.h>

Ps3Diag ps3_diag;
Ps3DiagAt ps3_diag_at;
Ps3Prof ps3_prof;

static PsMutex intr_lock = PS_MUTEX_INIT;
// Its address differs per thread; ps3_intr_init keeps the main thread's.
static __thread int thread_marker;
static int* main_marker;
// Per thread, as MSR[EE] was saved and restored per thread on the GameCube.
static __thread bool disabled;
// Handlers run on this thread now: no other game thread may take the CPU from them.
static __thread int handler_depth;

static PsMutex wake_lock = PS_MUTEX_INIT;
static PsCond wake_cond = PS_COND_INIT;
static unsigned raised;
// A thread in ps3_intr_wait_awake takes the interrupts; the interrupt thread can sleep on.
static int awake_taker;
static Ps3IntrHandler handlers[PS3_INTR_COUNT];
static const char* const source_names[PS3_INTR_COUNT] = { "DVD", "ARAM", "DSP", "AI", "EXI", "PE token",
                                                                  "PE finish", "VI" };

static unsigned take_raised(void)
{
    return __atomic_exchange_n(&raised, 0, __ATOMIC_SEQ_CST);
}

// Runs raised handlers until none are left. The caller holds intr_lock.
static void run_raised(void)
{
    unsigned bits;

    while ((bits = take_raised()) != 0) {
        int i;
        for (i = 0; i < PS3_INTR_COUNT; i++) {
            if ((bits & (1u << i)) && handlers[i] != NULL) {
                ps3_diag_at.intr_site = source_names[i];
                if (ps3_diag.trace) {
                    OSReport("intr: %s\n", source_names[i]);
                }
                handler_depth++;
                handlers[i]();
                handler_depth--;
                ps3_diag_at.intr_site = NULL;
                // A handler may enable interrupts; the rest still run disabled.
                OSDisableInterrupts();
            }
        }
    }
}

BOOL OSDisableInterrupts(void)
{
    if (&thread_marker == main_marker) {
        const u64* f = __builtin_frame_address(0);  // a stack frame has 8-byte words
        int i;

        ps3_diag.main_disables++;
        // ELFv1: a function saves its return address in its caller's frame, at +16; frames go up the back chain.
        // The first one may repeat the return address, as f can be this call's frame or the caller's.
        ps3_diag_at.main_where[0] = __builtin_return_address(0);
        for (i = 1; i < PS3_MAIN_WHERE; i++) {
            uintptr_t c = (uintptr_t) f[0];

            if (c <= (uintptr_t) f || c - (uintptr_t) f > 0x100000) {
                break;
            }
            ps3_diag_at.main_where[i] = (void*) (uintptr_t) ((const u64*) c)[2];
            f = (const u64*) c;
        }
        for (; i < PS3_MAIN_WHERE; i++) {
            ps3_diag_at.main_where[i] = NULL;
        }
    }
    if (disabled) {
        return FALSE;
    }
    if (&thread_marker == main_marker) {
        uint64_t t = ps3_prof_now();

        ps_mutex_lock(&intr_lock);
        ps3_prof_lap(PROF_MAIN_LOCK, &t);
    } else {
        ps_mutex_lock(&intr_lock);
    }
    disabled = true;
    ps3_diag_at.intr_owner = &thread_marker == main_marker ? "main" : ps_thread_name() ? ps_thread_name() : "other";
    return TRUE;
}

BOOL OSEnableInterrupts(void)
{
    if (!disabled) {
        return TRUE;
    }
    // A pending interrupt is taken as interrupts come on, as on the GameCube.
    if (__atomic_load_n(&raised, __ATOMIC_ACQUIRE) != 0) {
        run_raised();
    }
    if (ps3_thread_hint) {
        ps3_thread_reschedule();
    }
    disabled = false;
    ps3_diag_at.intr_owner = NULL;
    ps_mutex_unlock(&intr_lock);
    return FALSE;
}

BOOL OSRestoreInterrupts(BOOL level)
{
    return level ? OSEnableInterrupts() : OSDisableInterrupts();
}

void ps3_intr_set_handler(int source, Ps3IntrHandler handler)
{
    handlers[source] = handler;
}

void ps3_intr_raise(int source)
{
    __atomic_fetch_or(&raised, 1u << source, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&awake_taker, __ATOMIC_SEQ_CST)) {
        return;
    }
    ps_mutex_lock(&wake_lock);
    ps_cond_signal(&wake_cond);
    ps_mutex_unlock(&wake_lock);
}

static void intr_main(void* arg)
{
    for (;;) {
        ps_mutex_lock(&wake_lock);
        while (__atomic_load_n(&raised, __ATOMIC_SEQ_CST) == 0) {
            ps_cond_wait(&wake_cond, &wake_lock);
        }
        ps_mutex_unlock(&wake_lock);
        OSDisableInterrupts();
        run_raised();
        OSEnableInterrupts();
    }
}

// The SDK's own handlers, by GameCube interrupt number. Only the PE ones are raised; the mask is not
// modelled, as GX unmasks them at init and nothing masks them later.
static __OSInterruptHandler os_handlers[__OS_INTERRUPT_MAX];
static OSInterruptMask os_mask = ~0u;

static void run_os_handler(__OSInterrupt interrupt)
{
    if (os_handlers[interrupt] != NULL) {
        os_handlers[interrupt](interrupt, NULL);
    }
}

static void pe_token(void)
{
    run_os_handler(__OS_INTERRUPT_PI_PE_TOKEN);
}

static void pe_finish(void)
{
    run_os_handler(__OS_INTERRUPT_PI_PE_FINISH);
}

__OSInterruptHandler __OSSetInterruptHandler(__OSInterrupt interrupt, __OSInterruptHandler handler)
{
    __OSInterruptHandler old = os_handlers[interrupt];

    os_handlers[interrupt] = handler;
    if (interrupt == __OS_INTERRUPT_PI_PE_TOKEN) {
        ps3_intr_set_handler(PS3_INTR_PE_TOKEN, pe_token);
    } else if (interrupt == __OS_INTERRUPT_PI_PE_FINISH) {
        ps3_intr_set_handler(PS3_INTR_PE_FINISH, pe_finish);
    }
    return old;
}

__OSInterruptHandler __OSGetInterruptHandler(__OSInterrupt interrupt)
{
    return os_handlers[interrupt];
}

OSInterruptMask __OSMaskInterrupts(OSInterruptMask mask)
{
    OSInterruptMask old = os_mask;

    os_mask |= mask;
    return old;
}

OSInterruptMask __OSUnmaskInterrupts(OSInterruptMask mask)
{
    OSInterruptMask old = os_mask;

    os_mask &= ~mask;
    return old;
}

// Handlers switch FP contexts on the GameCube; PS3 threads keep their own.
void OSClearContext(OSContext* context) {}

void OSSetCurrentContext(OSContext* context) {}

bool ps3_intr_in_handler(void)
{
    return handler_depth != 0;
}

void ps3_intr_wait(PsCond* cond, unsigned long long usec)
{
    // The wait gives the lock up, and the main thread's name with it.
    const char* owner = ps3_diag_at.intr_owner;

    ps3_diag_at.intr_owner = NULL;
    if (usec != 0) {
        ps_cond_timedwait(cond, &intr_lock, usec);
    } else {
        ps_cond_wait(cond, &intr_lock);
    }
    ps3_diag_at.intr_owner = owner;
}

// Low SMT priority, and 16 cycles without an instruction of this thread: the core is the other thread's meanwhile.
static inline void pause_low(void)
{
    __asm__ volatile("or 1,1,1\n\tor 31,31,31\n\tor 31,31,31");
}

void ps3_intr_wait_awake(bool (*stop)(void))
{
    const char* owner = ps3_diag_at.intr_owner;
    uint64_t from;

    ps3_diag_at.intr_owner = NULL;
    __atomic_store_n(&awake_taker, 1, __ATOMIC_SEQ_CST);
    ps_mutex_unlock(&intr_lock);
    while (__atomic_load_n(&raised, __ATOMIC_ACQUIRE) == 0 && !stop()) {
        pause_low();
    }
    // Not to be sent to sleep by the lock either; but its holder may need this thread's place.
    from = ps3_prof_now();
    while (!ps_mutex_try(&intr_lock)) {
        if (ps3_prof_now() - from > ps3_sys_timebase_freq() / 2000) {
            ps_mutex_lock(&intr_lock);
            break;
        }
        pause_low();
    }
    __asm__ volatile("or 2,2,2");
    // In this order: an interrupt raised before the store is seen here, one after it wakes the interrupt thread.
    __atomic_store_n(&awake_taker, 0, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&raised, __ATOMIC_SEQ_CST) != 0) {
        run_raised();
    }
    ps3_diag_at.intr_owner = owner;
}

void ps3_intr_init(void)
{
    static bool started;

    if (!started) {
        started = true;
        main_marker = &thread_marker;
        ps3_thread_init();
        if (ps3_calltrace_main != NULL) {
            ps3_calltrace_main();
        }
        ps_thread_start(intr_main, NULL, "interrupts");
    }
}
