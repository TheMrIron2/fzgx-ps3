// The game's .lz files: LZSS with a 4 KB window, behind the packed and the unpacked size, both little-endian. som.c unpacks
// them with this.
#ifndef PS3_DVD_UNPACK_H
#define PS3_DVD_UNPACK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct Unpack {
    uint8_t *start, *out, *end; // the unpacked data: its start, the next byte, its end
} Unpack;

// Unpacks from the packed bytes in <src, end). Stops before a group that may not be complete, unless they are the last ones:
// at most 16 bytes. Returns the first byte left over; it goes in front of the next ones.
const uint8_t* ps3_unpack(Unpack* u, const uint8_t* src, const uint8_t* end, bool last);

#endif
