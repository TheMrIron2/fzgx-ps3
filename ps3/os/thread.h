// The GameCube's scheduler over lv2 threads. See thread.c.
#ifndef PS3_OS_THREAD_H
#define PS3_OS_THREAD_H

#include <stdbool.h>

#include <dolphin/os.h>

// The calling thread becomes the GameCube's main thread, priority 16. ps3_intr_init calls it.
void ps3_thread_init(void);

// Set while a switch may be due. OSEnableInterrupts checks it, then calls ps3_thread_reschedule.
extern volatile bool ps3_thread_hint;
// The caller holds the interrupt lock.
void ps3_thread_reschedule(void);

// Tells whether the main thread, with nothing to run, should wait without sleeping. lv2 seems to give a woken thread the
// hardware thread of the busy GP thread and not the free one: then it starts only when that sleeps, up to 7 ms later. NULL: never.
extern bool (*ps3_thread_stay_awake)(void);

// Whether OSSleepThread may be called here: not in an interrupt handler, nor on a thread of the port.
bool ps3_thread_can_sleep(void);

// Around a wait for the port's own threads, as the GP's: the other game threads run meanwhile, as they did while
// the GameCube's main thread was suspended. Returns false, and changes nothing, where a switch is not allowed;
// call ps3_thread_acquire only after true.
bool ps3_thread_release(void);
void ps3_thread_acquire(void);

#endif
