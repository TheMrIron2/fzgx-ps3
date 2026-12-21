// The OS and VI calls of the game's GX library that the GX tests need no more of.
#include <ps3_dolphin.h>

u32 VIGetTvFormat(void)
{
    return 0;
}

void OSRegisterVersion(const char* id) {}

void OSRegisterResetFunction(void* info) {}
