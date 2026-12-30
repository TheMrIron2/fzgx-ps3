// Files that stay in memory from the first quiet moment on: those that the game reads again each time a scene opens, while the
// picture stands still. dvd.c says which, reads them when nothing else wants the disk, and asks here before each read.
#ifndef PS3_DVD_RESIDENT_H
#define PS3_DVD_RESIDENT_H

#include <stdbool.h>
#include <stdint.h>

#define RESIDENT_PIECE 0x20000
#define RESIDENT_BYTES (36u << 20) // at most
#define AHEAD_FILES 6 // read ahead: the newest ones stay
#define AHEAD_BYTES (2u << 20) // each, at most

void ps3_resident_reset(void);
// size bytes of the disc from at on are wanted. In the order of their use; the first pieces come first.
void ps3_resident_want(uint32_t at, uint32_t size);
// The game will soon want these. They come before the files that stay, in the place of the oldest ones read ahead. From any thread.
void ps3_resident_ahead(uint32_t at, uint32_t size);
// The next piece to read, of up to RESIDENT_PIECE bytes, and where to. False when there is none.
bool ps3_resident_next(uint32_t* at, void** dst, uint32_t* size);
// It has been read; or could not be, and its range is given up.
void ps3_resident_got(bool ok);
// The bytes, when all of them are here. From any thread.
bool ps3_resident_read(uint32_t at, void* dst, uint32_t size);
const uint8_t* ps3_resident_at(uint32_t at, uint32_t size); // the bytes themselves, when they stay; or NULL
uint32_t ps3_resident_held(void); // bytes

#endif
