// The port's own options: SELECT opens their menu (pad/menu.c), and the setting "options" keeps them, as words
// "<key>=<number>" in one line. A new option is an entry of the table in options.c and the code that reads its value.
#ifndef PS3_OS_OPTIONS_H
#define PS3_OS_OPTIONS_H

#include <stdbool.h>

enum {
    OPT_SPE_COMMANDS,  // an SPU reads the GX commands before the GP thread does (gx/fe.h)
    OPT_FRAME_OVERLAP, // the game prepares a picture while the last one is drawn (avframe.c)
    OPT_FAST_WAKE,     // the game and the interrupts run before the GP thread (sync.h)
    OPT_PERFORMANCE,   // the times in a corner of the screen
    OPT_COUNT
};

typedef struct Ps3Option {
    const char* key;
    const char* label;
    const char* help[2]; // lines of at most 35 characters
    const char* const* values;
    int count, first; // how many values, and the one without a saved setting
} Ps3Option;

extern const Ps3Option ps3_options[OPT_COUNT];

// The value's index. Any thread.
int ps3_option(int option);
void ps3_option_set(int option, int value);
void ps3_options_save(void);
// Puts the values into effect, those that are not yet. The game thread, once a picture, between its commands.
void ps3_options_apply(void);

#endif
