// What game code needs from the port's scheduler (ps3/os/thread.c), under TARGET_PS3.
#ifndef PS3_THREAD_H
#define PS3_THREAD_H

// In a loop that waits, without an OS call, for what another thread does: lets that thread run. On the GameCube an
// interrupt took the CPU from such a loop.
void ps3_thread_spin(void);

#endif
