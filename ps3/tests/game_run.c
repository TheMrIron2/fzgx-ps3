// The whole game on the PC: game_host <disc image>. sys_host.c describes the settings.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../dvd/dvd.h"

void game_main(int argc, char** argv);

// sync_host.c: runs fn(arg), which ends the process, on a stack like the PS3's.
__attribute__((noreturn)) void ps_host_main(void* (*fn)(void*), void* arg);

static void* run(void* arg)
{
    (void) arg;
    game_main(0, NULL);
    exit(0);
}

int main(int argc, uint32_t* argv)
{
    if (argc < 2 || !ps3_dvd_mount((const char*) argv[1])) {
        printf("game_host: no disc\n");
        return 1;
    }
    ps_host_main(run, NULL);
}
