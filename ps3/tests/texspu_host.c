// The spare SPUs' program on two threads, for the tests and the game on the PC (vxspu_host.c has the others).
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>

#include "../gx/list_shared.h"
#include "../gx/tex_shared.h"

int tex_spu_step(uint32_t shared_ea, uint32_t worker, uint8_t* memory);
bool tex_start(TexShared* shared);
bool tex_runs(void);
bool tex_works(void);
int list_spu_step(uint32_t shared_ea, uint8_t* memory);

static TexShared* the;

static void* thread_main(void* arg)
{
    static __thread uint8_t memory[LIST_MEMORY] __attribute__((aligned(128)));

    for (;;) {
        if (!tex_spu_step((uint32_t) (uintptr_t) the, (uint32_t) (uintptr_t) arg, memory) &&
            (the->lists == 0 || !list_spu_step(the->lists, memory))) {
            usleep(200);
        }
    }
    return NULL;
}

bool tex_start(TexShared* shared)
{
    pthread_t t;

    the = shared;
    return pthread_create(&t, NULL, thread_main, (void*) 0) == 0 && pthread_create(&t, NULL, thread_main, (void*) 1) == 0;
}

bool tex_runs(void)
{
    return false; // no load to show
}

bool tex_works(void)
{
    return the != NULL;
}
