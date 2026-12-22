#ifndef PS3_TESTS_AUDIO_HOST_H
#define PS3_TESTS_AUDIO_HOST_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

// What the host port played: 48 kHz L/R float frames.
#define HOST_CAPTURE_FRAMES (48000 * 12)
extern float host_capture[HOST_CAPTURE_FRAMES * 2];
extern volatile uint32_t host_captured;

// For the whole game: play at the port's 48 kHz, not as fast as the sound comes, and write it all to a file.
extern bool host_audio_realtime;
extern FILE* host_audio_file;

#endif
