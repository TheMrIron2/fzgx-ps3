// Which part of the game's frame made a picture late: the main loop (_prolog.c) marks the end of each part, and the
// heartbeat logs the pictures that missed a retrace.
#ifndef PS3_OS_LATE_H
#define PS3_OS_LATE_H

enum {
    LATE_START, // the copy of the last picture, the pads
    LATE_GAME,  // mode_update: the game's step
    LATE_ORDER, // DrawOrdSys
    LATE_SOUND,
    LATE_DRAW,  // the 3D scene
    LATE_FLAT,  // the 2D parts
    LATE_DONE,  // waits until the last picture is drawn
    LATE_END,
    LATE_SHOW,  // waits for the retrace
    LATE_PARTS
};

// Main thread: the time since the last mark belongs to this part. LATE_SHOW ends the picture.
void ps3_late_mark(int part);
// Main thread: around a piece of the game's step, by a name that stays (the game's tasks, _prolog_d.c, and pieces inside
// them). The late pictures' largest pieces are logged beside what they usually take. A piece's time holds those inside it.
unsigned long long ps3_late_task_begin(void);
void ps3_late_task_end(const char* name, unsigned long long began);
// The times of the last retrace: its interrupt, the start of the handler, and the wake-up of the game's threads.
extern volatile unsigned long long ps3_retrace_raised, ps3_retrace_handled, ps3_retrace_woken;
// The heartbeat thread, once a second.
void ps3_late_log(unsigned heartbeat);
// calltrace.c, in a build with -finstrument-functions -DCALL_TIMES=<microseconds>: tools/calltimes.py reads its log.
void ps3_calltimes_end(unsigned picture, int late);
void ps3_calltimes_log(void);

#endif
