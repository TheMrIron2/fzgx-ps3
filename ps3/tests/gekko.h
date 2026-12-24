// An interpreter for the GameCube CPU's user instructions, to run the original's machine code beside the port's C.
// The program is read from the user's disc image at run time.
#ifndef PS3_TEST_GEKKO_H
#define PS3_TEST_GEKKO_H

#include <types.h>

typedef union FprLane {
    f64 f;
    u64 u;
} FprLane;

typedef struct Gekko {
    u32 r[32];
    FprLane fpr[32][2];
    u32 cr, lr, ctr, xer, gqr[8], dmau;
    u32 fprf;  // the class of the last result: C < > = ?, as in FPSCR
} Gekko;

// Memory is this program's own, at the GameCube's addresses: 24 MB at 0x80000000 and the locked cache at 0xE0000000.
#define GEKKO_LC 0xE0000000ul
#define GEKKO_FREE 0x81000000ul  // above the program: for the tests' data

// Maps the memory and loads main.dol. Returns 0, or prints the reason and returns -1.
int gekko_load(const char* disc);
// Loads one of the disc's REL modules at an address above GEKKO_FREE, for code that uses only itself and main.dol; other
// imports stay 0. Gives each section's address. Returns 0, or prints the reason and returns -1.
int gekko_load_rel(const char* disc, const char* name, u32 base, u32 sections[32]);
// Reads a file of the disc, the first with that name in any folder. Returns its size, or prints the reason and returns 0.
u32 gekko_load_file(const char* disc, const char* name, u32 address);
// Calls the function at an address, with the registers as they are. The stack is at the end of memory.
void gekko_call(Gekko* g, u32 address);
void gekko_set_float(Gekko* g, int reg, f32 x);

#endif
