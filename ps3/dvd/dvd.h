#ifndef PS3_DVD_H
#define PS3_DVD_H

#include <stdbool.h>

#include <dolphin/types.h>

// Disc for the SDK's DVD functions: a .iso/.gcm/.ciso image, or an extracted disc folder that holds
// sys/boot.bin, sys/fst.bin and files/.
bool ps3_dvd_mount(const char* path);

// Searches PS3_APP_DIR/games and /dev_usbNNN/games, subfolders too. PS3_APP_DIR/disc.txt can name the disc
// by game ID or path; without it the first GFZE01 disc is used.
bool ps3_dvd_mount_default(void);

// Reads what main.dol has at a GameCube address, for data that this program does not hold itself. False if the disc or
// the address is not there; then dst is all 0.
bool ps3_dvd_read_dol(u32 address, void* dst, u32 size);

// A whole file of the disc, for free(). NULL if it is not there. Any thread; it waits for the read.
u8* ps3_dvd_read_file(const char* path, u32* size);

// Reads of the disc image so far, and what they brought: small reads often find their data in an earlier one.
extern volatile u32 ps3_dvd_reads, ps3_dvd_kb;

// Runs the callbacks of finished reads. The OS layer calls it where the GameCube took the DVD interrupt,
// with interrupts disabled. Never in the read call: a caller may mark itself busy only after it.
void ps3_dvd_dispatch(void);

// Called after each finished read, so the OS layer can wake the thread that dispatches.
void ps3_dvd_set_notify(void (*notify)(void));

#endif
