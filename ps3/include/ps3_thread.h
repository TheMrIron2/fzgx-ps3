// What game code needs from the port's scheduler (ps3/os/thread.c), under TARGET_PS3.
#ifndef PS3_THREAD_H
#define PS3_THREAD_H

// In a loop that waits, without an OS call, for what another thread does: lets that thread run. On the GameCube an
// interrupt took the CPU from such a loop. Returns after each interrupt too, as one may have ended the wait.
void ps3_thread_spin(void);
// The same in a loop that runs the game's load queue (main_rel/load.c): at once when the queue went on since the last call.
void ps3_load_wait(void);

// In long work without an OS call: lets a more urgent thread that became ready run now, as the interrupt did on the
// GameCube. Costs a load and a branch otherwise.
extern volatile _Bool ps3_thread_hint;
static inline void ps3_thread_handover(void)
{
    if (ps3_thread_hint) {
        ps3_thread_spin();
    }
}

#endif
