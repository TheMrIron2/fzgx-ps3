// The calls of the game that do nothing on the PS3, or give a fixed answer. This file is the list of them all (GXP-12), but
// for the hardware registers in os/ppcarch.c and the cache calls in os/mem.c.
#include <string.h>

#include <ps3_dolphin.h>

#include "../os/udplog.h"

// The console's font, which only the messages about the disc drive use (game_main_disc.c). It is in the GameCube's ROM, so
// the messages have no letters here.
u16 OSGetFontEncode(void)
{
    return 0;
}

u32 OSLoadFont(void* font, void* temp)
{
    return 0;
}

char* OSGetFontTexel(char* string, void* image, s32 pos, s32 stride, s32* width)
{
    memset(image, 0, 0x120);
    *width = 12;
    return *string != '\0' ? string + 1 : string;
}

// What the game keeps in memory over a reset. OSResetSystem goes to the XMB, so there is nothing to keep.
void OSGetSavedRegion(void** start, void** end)
{
    *start = NULL;
    *end = NULL;
}

void OSSetSaveRegion(void* start, void* end) {}

void OSRegisterResetFunction(void* info) {}

// Each library of the SDK names its version here.
void OSRegisterVersion(const char* version)
{
    ps3_log("%s\n", version);
}

// Which values the GameCube's pad measures: ps3/pad gives them all.
void PADSetAnalogMode(u32 mode) {}

// Logitech's steering wheels (lg.c): none is connected.
typedef struct Steering {
    u16 buttons;
    u8 data[6];
    s8 status;
} Steering;

s32 SIResetSteeringAsync(u32 channel, void (*callback)(s32, s32))
{
    return 0;
}

u32 SIReadSteering(u32 channel, Steering* s)
{
    if (s != NULL) {
        memset(s, 0, sizeof(*s));
        s->status = -1;
    }
    return 0;
}

void SIControlSteering(u32 channel, u32 command, s32 level) {}

u32 PADSetSamplingCallback(u32 callback)
{
    return 0;
}

// The GameCube processor's serial number, its four parts XORed (fn_8003D4C0.s). The code that proves a ranking (ranking_d.c)
// starts from it. Any fixed number does.
u32 fn_8003D4C0(void)
{
    return 0x475A4650;
}

// The debugger's files, for the C library of the game. enemy_ctrl.c looks for a file there first, and then on the disc.
int __open_file(const char* name, void* mode, void* file)
{
    return 1;
}

int __position_file(u32 handle, u32* position, int mode, void (*idle)(void))
{
    return 1;
}

int __read_file(u32 handle, u8* buffer, size_t* count, void (*idle)(void))
{
    *count = 0;
    return 1;
}

int __write_file(u32 handle, u8* buffer, size_t* count, void (*idle)(void))
{
    *count = 0;
    return 1;
}

int __close_file(u32 handle)
{
    return 0;
}

int __read_console(u32 handle, u8* buffer, size_t* count, void (*idle)(void))
{
    *count = 0;
    return 1;
}

// Closes the C library's files when the program ends; the game never ends that way.
void (*__stdio_exit)(void);

// printf goes to the log.
int __write_console(u32 handle, u8* buffer, size_t* count, void (*idle)(void))
{
    ps3_log_text((const char*) buffer, (int) *count);
    return 0;
}

int __close_console(u32 handle)
{
    return 0;
}
