// How long the game's thread waits for files and unpacks them, for the log of late pictures (late.c). Plain C types: the
// game's files include it.
#ifndef PS3_OS_LOAD_TIME_H
#define PS3_OS_LOAD_TIME_H

unsigned long long ps3_load_now(void);
unsigned ps3_ticks_us(unsigned long long ticks);
unsigned ps3_load_us(unsigned long long began); // microseconds since
void ps3_load_read_since(unsigned long long began);
void ps3_load_unpack_since(unsigned long long began);

#endif
