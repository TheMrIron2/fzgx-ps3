// The port's own options: SELECT opens their menu (pad/menu.c), and the setting "options" keeps them, as words
// "<key>=<number>" in one line. A new option is an entry of the table in options.c and the code that reads its value.
#ifndef PS3_OS_OPTIONS_H
#define PS3_OS_OPTIONS_H

#include <stdbool.h>

enum {
    OPT_RESOLUTION,    // what the RSX draws the game at
    OPT_ASPECT,        // the shape of the picture, in place of the game's own setting, which changes this one
    OPT_FRAME_OVERLAP, // the game prepares a picture while the last one is drawn (avframe.c)
    OPT_SHADERS,       // this to OPT_VEILS: ways the RSX works faster with the same picture (gx_rsx_set_ways); not in the menu
    OPT_TILES,
    OPT_ZCULL,
    OPT_SOLID,
    OPT_VEILS,
    OPT_UNSEEN,        // FE_UNSEEN_*: what an SPU does with models' parts outside the picture (fespu.c); not in the menu
    OPT_CUT,           // GX_RSX_CUT; not in the menu
    OPT_HUD,           // the race's HUD at 1920x1080: decomp/src/rel/main_rel/sprite.c
    OPT_ANISO,         // gx_rsx_set_aniso; not in the menu
    OPT_SMOOTH,        // antialiasing: SMOOTH_*
    OPT_BUTTONS,       // whose buttons the prompts show: ps3_button_texture in pad/pad.c
    OPT_TEXTURES,      // GX_RSX_MAIN_TEXTURES: as fast, and frees RSX memory; not in the menu
    OPT_JETS,          // with MSAA 4x at 1920x1080: decomp/src/rel/main_rel/burner.c. To be judged on the PS3, and then to go
    OPT_SHIMMER,       // with MSAA 4x at 1920x1080: GX_RSX_CALM. The same
    OPT_SORT,          // far parts last (fe_sort.h). The same
    OPT_FRESH,         // GX_RSX_FRESH; not in the menu
    OPT_SOME,          // GX_RSX_SOME. To be measured on the PS3, and then to go
    OPT_PERFORMANCE,   // the times in a corner of the screen
    OPT_COUNT
};

enum { SMOOTH_MSAA, SMOOTH_MLAA, SMOOTH_OFF, SMOOTH_MSAA4, SMOOTH_BOTH, SMOOTH_ADAPT };

typedef struct Ps3Option {
    const char* key;
    const char* label;
    const char* help[2]; // two lines, as wide as the menu
    const char* const* values;
    int count, first; // how many values, and the one without a saved setting, unless the display gives it
} Ps3Option;

extern const Ps3Option ps3_options[OPT_COUNT];

// The value's index. Any thread.
int ps3_option(int option);
void ps3_option_set(int option, int value);
void ps3_options_save(void);
// Puts the values into effect, those that are not yet. The game thread, once a picture, between its commands.
void ps3_options_apply(void);
// The pixels of the picture that the options ask for.
void ps3_options_size(int* w, int* h);

// F-Zero AX, which the disc holds: the menu asks for it, or takes that back, and mode.c begins it at the title or the main
// menu. While AX runs (ps3_arcade_set, by mode.c) the same asks for GX's main menu.
void ps3_arcade_ask(int wanted);
int ps3_arcade_wanted(void);
void ps3_arcade_set(int on);
int ps3_arcade_on(void);

#endif
