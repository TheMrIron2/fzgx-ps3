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
// The heartbeat thread, once a second.
void ps3_late_log(unsigned heartbeat);

#endif
