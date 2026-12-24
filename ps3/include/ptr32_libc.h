// Included first in every file with 4-byte pointers. The C library has 8-byte ones: a call that stores a pointer
// through an argument writes 8 bytes, over the caller's next variable. Those calls do not compile here.
#ifndef PS3_PTR32_LIBC_H
#define PS3_PTR32_LIBC_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PS3_NO_END(end) \
    ((char**) (0 * sizeof(char[__builtin_constant_p(end) && (end) == (char**) 0 ? 1 : -1])))

#define strtol(s, end, base) strtol(s, PS3_NO_END(end), base)
#define strtoul(s, end, base) strtoul(s, PS3_NO_END(end), base)
#define strtoll(s, end, base) strtoll(s, PS3_NO_END(end), base)
#define strtoull(s, end, base) strtoull(s, PS3_NO_END(end), base)
#define strtod(s, end) strtod(s, PS3_NO_END(end))
#define strtof(s, end) strtof(s, PS3_NO_END(end))
#pragma GCC poison strtok_r strsep getline getdelim asprintf vasprintf posix_memalign open_memstream

#endif
