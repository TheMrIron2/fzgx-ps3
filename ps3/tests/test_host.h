// What the host tests of the OS layer share: CHECK, OSReport and OSPanic, and the time base. Included once per program.
#ifndef PS3_TEST_HOST_H
#define PS3_TEST_HOST_H

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <ps3_dolphin.h>

static int failures;

#define CHECK(x)                                        \
    do {                                                \
        if (!(x)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #x); \
            failures++;                                 \
        }                                               \
    } while (0)

void OSReport(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void OSPanic(const char* file, int line, const char* fmt, ...)
{
    va_list ap;

    fprintf(stderr, "panic %s:%d: ", file, line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    _exit(3);
}

unsigned long long ps3_sys_timebase(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long) t.tv_sec * 1000000000ull + (unsigned long long) t.tv_nsec + 1;
}

unsigned long long ps3_sys_timebase_freq(void)
{
    return 1000000000ull;
}

long long ps3_sys_local_time(void)
{
    return (long long) time(NULL);
}

// The port's threads still run, so not exit().
static __attribute__((noreturn)) void finish(void)
{
    printf("%s\n", failures == 0 ? "PASS" : "FAIL");
    fflush(stdout);
    _exit(failures != 0);
}

#endif
