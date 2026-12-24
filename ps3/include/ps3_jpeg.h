// The decoder of the start line's video on an SPU (ps3/gx/jpeg.c), for bg_common.c under TARGET_PS3. The original decodes
// in a thread of low priority, which the game interrupts. The port's threads only switch at an OS call (ps3/os/thread.c),
// so the game had to wait for the picture's end. One picture at a time.
#ifndef PS3_JPEG_H
#define PS3_JPEG_H

#include "types.h"

// Starts to decode a JPEG of 128x128 into an RGBA8 texture, or does nothing while another is open; 0 if it cannot, for the
// caller to use its thread.
int ps3_jpeg_start(const void *data, u32 size, void *texture);
// 1 once for each started picture, when it is done.
int ps3_jpeg_finished(void);
// Waits for the open picture: its memory is free afterwards.
void ps3_jpeg_wait(void);

#endif
