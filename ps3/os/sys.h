// The lv2 side of the OS layer: process setup, time, free memory and the XMB. Standard C types only, so
// SDK sources can include it.
#ifndef PS3_OS_SYS_H
#define PS3_OS_SYS_H

#include <stdbool.h>

// Starts the UDP log and the XMB event handling, and logs the free memory. Call first.
void ps3_sys_init(void);

// The PPE time base (it never reads 0 in its low word) and its frequency in Hz.
unsigned long long ps3_sys_timebase(void);
unsigned long long ps3_sys_timebase_freq(void);

// The console's local time, as seconds since 1970-01-01.
long long ps3_sys_local_time(void);

// The largest memory container lv2 grants now, in MB: the free user memory.
unsigned ps3_sys_free_mb(void);

// A setting for tests: the first line of the file <name>.txt beside the program (the host reads FZGX_HOST_<NAME>).
// Returns false with none.
bool ps3_sys_setting(const char* name, char* text, unsigned size);
// Replaces that file by one line. The host keeps nothing.
bool ps3_sys_setting_write(const char* name, const char* text);

// Runs the XMB callbacks. Returns true once the XMB has asked the game to quit.
bool ps3_sys_poll(void);

// True between the XMB's drawing begin and end events, as of the last poll.
bool ps3_sys_overlay(void);

// The game ends at the next picture, as when the player quits it.
void ps3_sys_quit(void);
// Ends the process and returns to the XMB, or for a test to the program that the setting "return" names.
void ps3_sys_exit(void) __attribute__((noreturn));

#endif
