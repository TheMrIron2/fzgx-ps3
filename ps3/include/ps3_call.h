// The small structures that the game's files pass by value in one place and by pointer in another. The GameCube passes
// both as an address; the PS3's ABI passes the structure itself in a register. See tools/callcheck.py.
#ifndef PS3_CALL_H
#define PS3_CALL_H

typedef struct {
    unsigned char r, g, b, a;
} Ps3Color;

typedef struct {
    short r, g, b, a;
} Ps3ColorS10;

#endif
