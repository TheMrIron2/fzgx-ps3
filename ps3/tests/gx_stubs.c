// The OS and VI calls of the game's GX library that the GX tests need no more of.
#include <ps3_dolphin.h>

u32 VIGetTvFormat(void)
{
    return 0;
}

void OSRegisterVersion(const char* id) {}

void OSRegisterResetFunction(void* info) {}

// Weak: the scene test has the backend.
__attribute__((weak)) u32 gx_rsx_peek_z(u32 x, u32 y)
{
    return 0xFFFFFF;
}
