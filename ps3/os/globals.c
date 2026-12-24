// GameCube OS globals that lived in low memory, at their retail values.
#include <dolphin/os.h>

u32 __OSBusClock = 162000000;
u32 __OSCoreClock = 486000000;

// Processor interface registers that the SDK writes by name (GXAbort): memory that nothing reads.
vu32 __PIRegs[12];
