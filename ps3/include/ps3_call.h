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

// For the files whose declaration names no parameters, as some of their calls pass a structure and others its address:
// the address of the variable v's structure, whether v is the structure or a pointer to it.
#define PS3_ADDRESS(v)                                                                                                 \
    __builtin_choose_expr(__builtin_classify_type(v) == 5 /* a pointer */, *(const void* const*) &(v), (const void*) &(v))

#endif
