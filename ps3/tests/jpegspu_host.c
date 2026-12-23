// The picture decoder's SPU program as a thread, for the game on the PC (vxspu_host.c has the others).
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "../gx/jpeg_shared.h"
#include "../gx/vxspu_io.h"

bool jpeg_start(JpegShared* shared);

static void* thread_main(void* arg)
{
    jpeg_spu_main((uint32_t) (uintptr_t) arg);
    return NULL;
}

bool jpeg_start(JpegShared* shared)
{
    pthread_t t;

    return pthread_create(&t, NULL, thread_main, shared) == 0;
}
