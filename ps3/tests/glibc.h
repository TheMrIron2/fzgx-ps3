// The host's C library has 8-byte pointers, and the files that include this have 4-byte ones (see the Makefile). Pointers
// pass as arguments and results, but not in variables, so stdout and stderr need a function (stdio_host.c). The library's
// uintptr_t would have 8 bytes too.
#define intptr_t glibc_intptr_t
#define uintptr_t glibc_uintptr_t
#include <stdint.h>
#include <stdio.h>
#undef intptr_t
#undef uintptr_t
#undef stdout
#undef stderr
typedef __INTPTR_TYPE__ intptr_t;
typedef __UINTPTR_TYPE__ uintptr_t;
#define stdout test_stdout()
#define stderr test_stderr()
FILE* test_stdout(void);
FILE* test_stderr(void);
// stdio_host.c has main, as argv is an array of pointers.
#define main test_main
