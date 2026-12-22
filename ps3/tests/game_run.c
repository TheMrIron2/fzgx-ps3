// The whole game on the PC: game_host <disc image>. sys_host.c describes the settings.
#include <stdint.h>
#include <stdio.h>

#include "../dvd/dvd.h"

void game_main(int argc, char** argv);

int main(int argc, uint32_t* argv)
{
    if (argc < 2 || !ps3_dvd_mount((const char*) argv[1])) {
        printf("game_host: no disc\n");
        return 1;
    }
    game_main(0, NULL);
    return 0;
}
