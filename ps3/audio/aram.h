// The GameCube's 16 MB of ARAM as main memory (sdk_audio.c). Plain C types only.
#ifndef PS3_AUDIO_ARAM_H
#define PS3_AUDIO_ARAM_H

#include <stdint.h>

#define PS3_ARAM_SIZE (16u << 20)

const uint8_t* ps3_aram(void);
// Called before the game writes to ARAM: size bytes at at, without the wrap. Set before the first write.
extern void (*ps3_aram_written)(uint32_t at, uint32_t size);

#endif
