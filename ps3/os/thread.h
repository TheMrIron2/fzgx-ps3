// The GameCube's scheduler over lv2 threads. See thread.c.
#ifndef PS3_OS_THREAD_H
#define PS3_OS_THREAD_H

#include <stdbool.h>

#include <dolphin/os.h>

// The calling thread becomes the GameCube's main thread, priority 16. ps3_intr_init calls it.
void ps3_thread_init(void);

// Set while a switch may be due. OSEnableInterrupts checks it, then calls ps3_thread_reschedule.
extern volatile bool ps3_thread_hint;
// Interrupt handlers ran, on the interrupts' thread: wakes a game thread from ps3_thread_spin. With interrupts disabled.
void ps3_thread_interrupted(void);
// The caller holds the interrupt lock.
void ps3_thread_reschedule(void);

// Logs how long each thread's turns took since the last call, and how long it took to start after it was chosen. The game
// waits for the end of another thread's turn, even one of a lower priority.
void ps3_thread_log_turns(unsigned heartbeat);

// Whether OSSleepThread may be called here: not in an interrupt handler, nor on a thread of the port.
bool ps3_thread_can_sleep(void);

// Around a wait for the port's own threads, as the GP's: the other game threads run meanwhile, as they did while
// the GameCube's main thread was suspended. Returns false, and changes nothing, where a switch is not allowed;
// call ps3_thread_acquire only after true.
bool ps3_thread_release(void);
void ps3_thread_acquire(void);

#endif
