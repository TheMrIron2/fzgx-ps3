// memcpy for whole files in the PS3's own memory: it asks for the source's next lines ahead, and clears the target's lines instead of reading them.
#ifndef PS3_OS_COPY_H
#define PS3_OS_COPY_H

#include <stddef.h>

// The two do not overlap.
void ps3_copy(void* dst, const void* src, size_t n);

#endif
