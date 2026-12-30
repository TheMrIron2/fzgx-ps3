// The GameCube's thread scheduler. CRI ADX depends on its rules: a thread runs only while no thread of a higher
// priority is ready, so a raised priority is a lock, and threads are suspended and cancelled from outside.
//
// Each OSThread has an lv2 thread, but only one of them runs at a time: the one in running_slot. The others wait on
// their own condition, with the interrupt lock given up. The rules (run queues, priorities, mutex inheritance) are
// those of the decompiled OSThread.c.
//
// What differs: lv2 cannot stop a thread from outside, so a switch happens where the running thread calls the OS
// (it enables interrupts, sleeps, resumes a thread...), not at any instruction. A loop that waits for another thread
// without an OS call needs ps3_thread_spin (ps3_thread.h).
#include "thread.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ps3_dolphin.h>
#include <ps3_thread.h>

#include "diag.h"
#include "intr.h"
#include "prof.h"
#include "sync.h"
#include "sys.h"

// ADX has 4 threads and the course loader 1; a cancelled thread keeps its slot until its lv2 thread has ended.
#define MAX_SLOTS 16
#define PRIORITIES 32
#define MAIN_PRIORITY 16
#define ATTR_DETACH 1

typedef struct Slot {
    // NULL once the OSThread has ended or was cancelled; its lv2 thread may still be on its way out.
    OSThread* thread;
    void* (*func)(void*);
    void* param;
    PsCond cond;
    bool used, started, dead;
} Slot;

OSThread* __OSCurrentThread;
OSThreadQueue __OSActiveThreadQueue;
volatile bool ps3_thread_hint;

static OSThread main_thread;
static Slot slots[MAX_SLOTS];
static __thread Slot* self;
static Slot* running_slot;
// Since the last log, in ticks: from being chosen to running, and from there to the next choice.
static struct { uint64_t start, start_most, run, run_most; u32 count; } turns[MAX_SLOTS];
static uint64_t chosen_at, turn_from;
static OSThreadQueue run_queue[PRIORITIES];
static u32 run_bits;
static s32 scheduler_disabled;
static OSThreadQueue released_queue;
// When a thread became ready that should run before the running one; 0 when none waits.
static uint64_t late_since;
static void* late_before[PS3_MAIN_WHERE];
Ps3Late ps3_late[PS3_LATE_SITES];
volatile unsigned ps3_late_count;
unsigned ps3_free_mb;

// decomp/src/dol/os/OSMutex.c, where a program links it.
void __OSUnlockAllMutex(OSThread* thread) __attribute__((weak));

static Slot* find_slot(OSThread* thread)
{
    int i;

    for (i = 0; i < MAX_SLOTS; i++) {
        if (slots[i].used && slots[i].thread == thread) {
            return &slots[i];
        }
    }
    return NULL;
}

static void queue_append(OSThreadQueue* queue, OSThread* thread)
{
    OSThread* prev = queue->tail;

    if (prev == NULL) {
        queue->head = thread;
    } else {
        prev->link.next = thread;
    }
    thread->link.prev = prev;
    thread->link.next = NULL;
    queue->tail = thread;
}

// Behind the threads of the same priority.
static void queue_insert(OSThreadQueue* queue, OSThread* thread)
{
    OSThread* next = queue->head;
    OSThread* prev;

    while (next != NULL && next->priority <= thread->priority) {
        next = next->link.next;
    }
    if (next == NULL) {
        queue_append(queue, thread);
        return;
    }
    prev = next->link.prev;
    thread->link.next = next;
    thread->link.prev = prev;
    next->link.prev = thread;
    if (prev == NULL) {
        queue->head = thread;
    } else {
        prev->link.next = thread;
    }
}

static void queue_remove(OSThreadQueue* queue, OSThread* thread)
{
    OSThread* next = thread->link.next;
    OSThread* prev = thread->link.prev;

    if (next == NULL) {
        queue->tail = prev;
    } else {
        next->link.prev = prev;
    }
    if (prev == NULL) {
        queue->head = next;
    } else {
        prev->link.next = next;
    }
}

static s32 best_ready(void)
{
    return run_bits != 0 ? __builtin_clz(run_bits) : PRIORITIES;
}

static void set_run(OSThread* thread)
{
    int i;

    thread->queue = &run_queue[thread->priority];
    queue_append(thread->queue, thread);
    run_bits |= 1u << (31 - thread->priority);
    ps3_thread_hint = true;
    if (__OSCurrentThread != NULL) {
        if (thread->priority < __OSCurrentThread->priority && late_since == 0) {
            late_since = ps3_prof_now();
            for (i = 0; i < PS3_MAIN_WHERE; i++) {
                late_before[i] = ps3_diag_at.main_where[i];
            }
        }
        // It may be in ps3_thread_spin.
        ps_cond_signal(&running_slot->cond);
    }
}

static void unset_run(OSThread* thread)
{
    queue_remove(thread->queue, thread);
    if (thread->queue->head == NULL) {
        run_bits &= ~(1u << (31 - thread->priority));
    }
    thread->queue = NULL;
}

static void active_remove(OSThread* thread)
{
    OSThread* next = thread->linkActive.next;
    OSThread* prev = thread->linkActive.prev;

    if (next == NULL) {
        __OSActiveThreadQueue.tail = prev;
    } else {
        next->linkActive.prev = prev;
    }
    if (prev == NULL) {
        __OSActiveThreadQueue.head = next;
    } else {
        prev->linkActive.next = next;
    }
}

static void active_append(OSThread* thread)
{
    OSThread* prev = __OSActiveThreadQueue.tail;

    if (prev == NULL) {
        __OSActiveThreadQueue.head = thread;
    } else {
        prev->linkActive.next = thread;
    }
    thread->linkActive.prev = prev;
    thread->linkActive.next = NULL;
    __OSActiveThreadQueue.tail = thread;
}

OSPriority __OSGetEffectivePriority(OSThread* thread)
{
    OSPriority priority = thread->base;
    OSMutex* mutex;

    for (mutex = thread->queueMutex.head; mutex != NULL; mutex = mutex->link.next) {
        OSThread* blocked = mutex->queue.head;

        if (blocked != NULL && blocked->priority < priority) {
            priority = blocked->priority;
        }
    }
    return priority;
}

// Returns the thread whose priority depends on this one, as the owner of the mutex it waits for.
static OSThread* set_effective_priority(OSThread* thread, OSPriority priority)
{
    switch (thread->state) {
    case OS_THREAD_STATE_READY:
        unset_run(thread);
        thread->priority = priority;
        set_run(thread);
        break;
    case OS_THREAD_STATE_WAITING:
        queue_remove(thread->queue, thread);
        thread->priority = priority;
        queue_insert(thread->queue, thread);
        if (thread->mutex != NULL) {
            return thread->mutex->thread;
        }
        break;
    case OS_THREAD_STATE_RUNNING:
        ps3_thread_hint = true;
        thread->priority = priority;
        break;
    }
    return NULL;
}

static void update_priority(OSThread* thread)
{
    while (thread != NULL && thread->suspend <= 0) {
        OSPriority priority = __OSGetEffectivePriority(thread);

        if (thread->priority == priority) {
            break;
        }
        thread = set_effective_priority(thread, priority);
    }
}

void __OSPromoteThread(OSThread* thread, OSPriority priority)
{
    while (thread != NULL && thread->suspend <= 0 && thread->priority > priority) {
        thread = set_effective_priority(thread, priority);
    }
}

static void slot_main(void* arg);

static void end_turn(void)
{
    uint64_t now = ps3_prof_now(), run;

    if (running_slot != NULL && turn_from != 0) {
        int i = running_slot - slots;

        run = now - turn_from;
        turns[i].run += run;
        if (run > turns[i].run_most) {
            turns[i].run_most = run;
        }
    }
    turn_from = 0;
    chosen_at = now;
}

static void begin_turn(void)
{
    int i = self - slots;
    uint64_t start;

    turn_from = ps3_prof_now();
    start = turn_from - chosen_at;
    turns[i].start += start;
    turns[i].count++;
    if (start > turns[i].start_most) {
        turns[i].start_most = start;
    }
}

void ps3_thread_log_turns(unsigned heartbeat)
{
    u32 us = ps3_sys_timebase_freq() / 1000000;
    BOOL enabled = OSDisableInterrupts();
    char line[400];
    int i, len = 0;

    line[0] = '\0';
    for (i = 0; i < MAX_SLOTS; i++) {
        if (turns[i].count != 0 && len < (int) sizeof(line) - 80) {
            len += snprintf(line + len, sizeof(line) - len, "; %d: %u turns, start %u/%u, run %u/%u", i,
                            turns[i].count, (u32) (turns[i].start / turns[i].count / us),
                            (u32) (turns[i].start_most / us), (u32) (turns[i].run / turns[i].count / us),
                            (u32) (turns[i].run_most / us));
        }
    }
    memset(turns, 0, sizeof(turns));
    OSRestoreInterrupts(enabled);
    OSReport("heartbeat %u: threads (0 is the game), mean/most us%s\n", heartbeat, line);
}

// Gives the CPU to the first ready thread; without one the CPU idles until an interrupt makes a thread ready.
static void dispatch(void)
{
    OSThread* thread;

    ps3_thread_hint = false;
    late_since = 0;
    end_turn();
    if (run_bits == 0) {
        running_slot = NULL;
        __OSCurrentThread = NULL;
        return;
    }
    thread = run_queue[best_ready()].head;
    unset_run(thread);
    thread->state = OS_THREAD_STATE_RUNNING;
    __OSCurrentThread = thread;
    running_slot = find_slot(thread);
    if (running_slot->started) {
        ps_cond_signal(&running_slot->cond);
        return;
    }
    running_slot->started = true;
    if (ps_thread_start(slot_main, running_slot, "OSThread") != 0) {
        OSPanic(__FILE__, __LINE__, "no lv2 thread for an OSThread\n");
    }
}

// Ends the calling lv2 thread; its OSThread is gone already.
static void leave(Slot* slot) __attribute__((noreturn));
static void leave(Slot* slot)
{
    slot->used = false;
    self = NULL;
    OSEnableInterrupts();
    ps_thread_exit();
}

static void wait_for_cpu(void)
{
    while (running_slot != self && !self->dead) {
        ps3_intr_wait(&self->cond, 0);
    }
    if (self->dead) {
        leave(self);
    }
    begin_turn();
}

static void slot_main(void* arg)
{
    void* val;

    ps_thread_set_priority(PS_PRIORITY_GAME);
    OSDisableInterrupts();
    self = arg;
    wait_for_cpu();
    // A new thread starts with interrupts enabled.
    OSEnableInterrupts();
    val = self->func(self->param);
    OSExitThread(val);
}

// The SDK's SelectThread. The caller holds the interrupt lock.
static void select_thread(bool yield)
{
    if (ps3_intr_in_handler()) {
        return;
    }
    if (self == NULL) {
        // The port's own threads only end an idle time.
        if (running_slot == NULL && run_bits != 0) {
            dispatch();
        }
        return;
    }
    if (scheduler_disabled > 0 || self != running_slot) {
        return;
    }
    if (__OSCurrentThread->state == OS_THREAD_STATE_RUNNING) {
        if (!yield && __OSCurrentThread->priority <= best_ready()) {
            ps3_thread_hint = false;
            late_since = 0;
            return;
        }
        if (late_since != 0) {
            uint64_t late = ps3_prof_now() - late_since;

            if (late > ps3_diag.switch_late_max) {
                ps3_diag.switch_late_max = late;
            }
            // A stream runs dry after about this long.
            if (late > ps3_sys_timebase_freq() / 20) {
                Ps3Late* l = &ps3_late[ps3_late_count++ % PS3_LATE_SITES];
                int i;

                l->ticks = late;
                l->thread = (unsigned) (self - slots);
                for (i = 0; i < PS3_MAIN_WHERE; i++) {
                    l->before[i] = late_before[i];
                    l->after[i] = ps3_diag_at.main_where[i];
                }
            }
        }
        __OSCurrentThread->state = OS_THREAD_STATE_READY;
        set_run(__OSCurrentThread);
        if (self == &slots[0]) {
            uint64_t t = ps3_prof_now();

            dispatch();
            wait_for_cpu();
            ps3_prof_lap(PROF_MAIN_OTHER, &t);
            return;
        }
    }
    dispatch();
    wait_for_cpu();
}

void ps3_thread_reschedule(void)
{
    select_thread(false);
}

static void reschedule(void)
{
    if (ps3_thread_hint) {
        select_thread(false);
    }
}

void ps3_thread_init(void)
{
    if (main_thread.state != OS_THREAD_STATE_NULL) {
        return;
    }
    main_thread.state = OS_THREAD_STATE_RUNNING;
    main_thread.attr = ATTR_DETACH;
    main_thread.priority = main_thread.base = MAIN_PRIORITY;
    main_thread.val = (void*) -1;
    active_append(&main_thread);
    slots[0].thread = &main_thread;
    slots[0].used = slots[0].started = true;
    self = running_slot = &slots[0];
    __OSCurrentThread = &main_thread;
}

// fn_800102AC is OSGetCurrentThread; the decompilation has not named it.
OSThread* fn_800102AC(void)
{
    return __OSCurrentThread;
}

OSThread* OSGetCurrentThread(void)
{
    return __OSCurrentThread;
}

void OSInitThreadQueue(OSThreadQueue* queue)
{
    queue->head = queue->tail = NULL;
}

BOOL OSIsThreadTerminated(OSThread* thread)
{
    return thread->state == OS_THREAD_STATE_MORIBUND || thread->state == OS_THREAD_STATE_NULL;
}

s32 OSDisableScheduler(void)
{
    BOOL enabled = OSDisableInterrupts();
    s32 count = scheduler_disabled++;

    OSRestoreInterrupts(enabled);
    return count;
}

s32 OSEnableScheduler(void)
{
    BOOL enabled = OSDisableInterrupts();
    s32 count = scheduler_disabled--;

    OSRestoreInterrupts(enabled);
    return count;
}

void OSYieldThread(void)
{
    BOOL enabled = OSDisableInterrupts();

    select_thread(true);
    OSRestoreInterrupts(enabled);
}

// The thread runs on an lv2 stack; the caller's stack is the GameCube's and stays unused.
BOOL OSCreateThread(OSThread* thread, void* (*func)(void*), void* param, void* stack, u32 stackSize,
                    OSPriority priority, u16 attr)
{
    BOOL enabled;
    Slot* slot;
    int i;

    if (priority < 0 || priority >= PRIORITIES) {
        return FALSE;
    }
    enabled = OSDisableInterrupts();
    if (find_slot(thread) != NULL) {
        OSReport("OSCreateThread: %p is still in use; it is cancelled\n", thread);
        OSCancelThread(thread);
    }
    for (i = 0; i < MAX_SLOTS && slots[i].used; i++) {
    }
    if (i == MAX_SLOTS) {
        OSRestoreInterrupts(enabled);
        OSReport("OSCreateThread: more than %d threads\n", MAX_SLOTS);
        return FALSE;
    }
    slot = &slots[i];
    slot->thread = thread;
    slot->func = func;
    slot->param = param;
    slot->used = true;
    slot->started = slot->dead = false;
    thread->state = OS_THREAD_STATE_READY;
    thread->attr = attr & ATTR_DETACH;
    thread->priority = thread->base = priority;
    thread->suspend = 1;
    thread->val = (void*) -1;
    thread->mutex = NULL;
    thread->queue = NULL;
    OSInitThreadQueue(&thread->queueJoin);
    thread->queueMutex.head = thread->queueMutex.tail = NULL;
    thread->stackBase = stack;
    thread->stackEnd = (u32*) ((u8*) stack - stackSize);
    thread->error = 0;
    thread->specific[0] = thread->specific[1] = NULL;
    active_append(thread);
    OSRestoreInterrupts(enabled);
    return TRUE;
}

// What a thread's end and its cancelling share.
static void end_thread(OSThread* thread)
{
    if (thread->attr & ATTR_DETACH) {
        active_remove(thread);
        thread->state = OS_THREAD_STATE_NULL;
    } else {
        thread->state = OS_THREAD_STATE_MORIBUND;
    }
    if (__OSUnlockAllMutex != NULL) {
        __OSUnlockAllMutex(thread);
    }
    OSWakeupThread(&thread->queueJoin);
}

void OSExitThread(void* val)
{
    Slot* slot = self;

    OSDisableInterrupts();
    slot->thread->val = val;
    // Nothing may switch away before this thread has given up the CPU for good.
    scheduler_disabled++;
    end_thread(slot->thread);
    scheduler_disabled--;
    slot->thread = NULL;
    dispatch();
    leave(slot);
}

void OSCancelThread(OSThread* thread)
{
    BOOL enabled = OSDisableInterrupts();
    Slot* slot = find_slot(thread);

    if (slot == NULL) {
        OSRestoreInterrupts(enabled);
        return;
    }
    if (slot == self) {
        OSExitThread(thread->val);
    }
    switch (thread->state) {
    case OS_THREAD_STATE_READY:
        if (thread->suspend <= 0) {
            unset_run(thread);
        }
        break;
    case OS_THREAD_STATE_WAITING:
        queue_remove(thread->queue, thread);
        thread->queue = NULL;
        if (thread->suspend <= 0 && thread->mutex != NULL) {
            update_priority(thread->mutex->thread);
        }
        break;
    default:
        // Only an interrupt handler gets here, for the thread it interrupted.
        OSReport("OSCancelThread: %p runs; it is not cancelled\n", thread);
        OSRestoreInterrupts(enabled);
        return;
    }
    slot->thread = NULL;
    if (slot->started) {
        slot->dead = true;
        ps_cond_signal(&slot->cond);
    } else {
        slot->used = false;
    }
    end_thread(thread);
    reschedule();
    OSRestoreInterrupts(enabled);
}

s32 OSResumeThread(OSThread* thread)
{
    BOOL enabled = OSDisableInterrupts();
    s32 count = thread->suspend--;

    if (thread->suspend < 0) {
        thread->suspend = 0;
    } else if (thread->suspend == 0) {
        switch (thread->state) {
        case OS_THREAD_STATE_READY:
            thread->priority = __OSGetEffectivePriority(thread);
            set_run(thread);
            break;
        case OS_THREAD_STATE_WAITING:
            queue_remove(thread->queue, thread);
            thread->priority = __OSGetEffectivePriority(thread);
            queue_insert(thread->queue, thread);
            if (thread->mutex != NULL) {
                update_priority(thread->mutex->thread);
            }
            break;
        }
        reschedule();
    }
    OSRestoreInterrupts(enabled);
    return count;
}

s32 OSSuspendThread(OSThread* thread)
{
    BOOL enabled = OSDisableInterrupts();
    s32 count = thread->suspend++;

    if (count == 0) {
        switch (thread->state) {
        case OS_THREAD_STATE_RUNNING:
            ps3_thread_hint = true;
            thread->state = OS_THREAD_STATE_READY;
            break;
        case OS_THREAD_STATE_READY:
            unset_run(thread);
            break;
        case OS_THREAD_STATE_WAITING:
            queue_remove(thread->queue, thread);
            thread->priority = PRIORITIES;
            queue_append(thread->queue, thread);
            if (thread->mutex != NULL) {
                update_priority(thread->mutex->thread);
            }
            break;
        }
        reschedule();
    }
    OSRestoreInterrupts(enabled);
    return count;
}

bool ps3_thread_can_sleep(void)
{
    return self != NULL && self == running_slot && !ps3_intr_in_handler() && scheduler_disabled <= 0;
}

// In an interrupt handler, or on a thread of the port, there is no thread to put to sleep.
void OSSleepThread(OSThreadQueue* queue)
{
    BOOL enabled = OSDisableInterrupts();
    uint64_t t = ps3_prof_now();
    bool is_main = self == &slots[0];

    if (!ps3_thread_can_sleep()) {
        OSPanic(__FILE__, __LINE__, "OSSleepThread where no thread can sleep\n");
    }
    if (is_main) {
        ps3_diag_at.main_sleep = queue;
    }
    __OSCurrentThread->state = OS_THREAD_STATE_WAITING;
    __OSCurrentThread->queue = queue;
    queue_insert(queue, __OSCurrentThread);
    select_thread(false);
    if (is_main) {
        ps3_prof_lap(PROF_MAIN_SLEEP, &t);
        ps3_diag_at.main_sleep = NULL;
    }
    OSRestoreInterrupts(enabled);
}

static void wake(OSThread* thread)
{
    queue_remove(thread->queue, thread);
    thread->queue = NULL;
    thread->state = OS_THREAD_STATE_READY;
    if (thread->suspend <= 0) {
        set_run(thread);
    }
}

void OSWakeupThread(OSThreadQueue* queue)
{
    BOOL enabled = OSDisableInterrupts();

    while (queue->head != NULL) {
        wake(queue->head);
    }
    reschedule();
    OSRestoreInterrupts(enabled);
}

BOOL OSSetThreadPriority(OSThread* thread, OSPriority priority)
{
    BOOL enabled;

    if (priority < 0 || priority >= PRIORITIES) {
        return FALSE;
    }
    enabled = OSDisableInterrupts();
    if (thread->base != priority) {
        thread->base = priority;
        update_priority(thread);
        reschedule();
    }
    OSRestoreInterrupts(enabled);
    return TRUE;
}

OSPriority OSGetThreadPriority(OSThread* thread)
{
    return thread->base;
}

long OSCheckActiveThreads(void)
{
    BOOL enabled = OSDisableInterrupts();
    OSThread* thread;
    long count = 0;

    for (thread = __OSActiveThreadQueue.head; thread != NULL; thread = thread->linkActive.next) {
        count++;
    }
    OSRestoreInterrupts(enabled);
    return count;
}

static bool spinning;

void ps3_thread_interrupted(void)
{
    if (spinning) {
        ps_cond_signal(&running_slot->cond);
    }
}

void ps3_thread_spin(void)
{
    BOOL enabled = OSDisableInterrupts();

    if (self != NULL && self == running_slot && !ps3_intr_in_handler()) {
        if (!ps3_thread_hint) {
            spinning = true;
            ps3_intr_wait(&self->cond, 1000);
            spinning = false;
        }
        reschedule();
    }
    OSRestoreInterrupts(enabled);
}

bool ps3_thread_release(void)
{
    BOOL enabled = OSDisableInterrupts();

    // Interrupts already disabled: the caller counts on no other thread running.
    if (!enabled || !ps3_thread_can_sleep()) {
        OSRestoreInterrupts(enabled);
        return false;
    }
    __OSCurrentThread->state = OS_THREAD_STATE_WAITING;
    __OSCurrentThread->queue = &released_queue;
    queue_insert(&released_queue, __OSCurrentThread);
    dispatch();
    OSRestoreInterrupts(enabled);
    return true;
}

void ps3_thread_acquire(void)
{
    BOOL enabled = OSDisableInterrupts();

    if (!self->dead) {
        wake(self->thread);
        if (running_slot == NULL && run_bits != 0) {
            dispatch();
        }
    }
    wait_for_cpu();
    OSRestoreInterrupts(enabled);
}
