// Unpacks the .lz files that the game loads into ARAM ahead of a scene, while the scene before still shows. The game unpacks
// a file when it opens the scene, and stands still for that time; here it only copies it. Plain C types: the game includes it.
#ifndef PS3_DVD_EARLY_H
#define PS3_DVD_EARLY_H

#include <stdint.h>

// A file of size bytes is in ARAM at at now. Files that are no .lz are left alone.
void ps3_early_file(uint32_t at, uint32_t size);
// The unpacked file at dst: its size, or 0 when the caller must unpack it.
uint32_t ps3_early_take(uint32_t at, uint32_t size, uint8_t* dst);

#endif
