// The port's own options: SELECT opens their menu (pad/menu.c), and the setting "options" keeps them, as words
// "<key>=<number>" in one line. A new option is an entry of the table in options.c and the code that reads its value.
#ifndef PS3_OS_OPTIONS_H
#define PS3_OS_OPTIONS_H

#include <stdbool.h>

enum {
    OPT_RESOLUTION,    // what the RSX draws the game at; above 640x448 the game's own 16:9 mode is on
    OPT_FRAME_OVERLAP, // the game prepares a picture while the last one is drawn (avframe.c)
    OPT_SHADERS,       // this to OPT_VEILS: ways the RSX works faster with the same picture (gx_rsx_set_ways); not in the menu
    OPT_TILES,
    OPT_ZCULL,
    OPT_SOLID,
    OPT_VEILS,
    OPT_UNSEEN,        // FE_UNSEEN_*: what an SPU does with models' parts outside the picture (fespu.c); not in the menu
    OPT_CUT,           // GX_RSX_CUT; not in the menu
    OPT_LAYERS,        // GX_RSX_COVER
    OPT_HUD,           // the race's HUD at 1920x1080: decomp/src/rel/main_rel/sprite.c
    OPT_GLOW,          // gx_rsx_set_half_light
    OPT_ANISO,         // gx_rsx_set_aniso
    OPT_SMOOTH,        // antialiasing: GX_RSX_SMOOTH
    OPT_BUTTONS,       // whose buttons the prompts show: ps3_button_texture in pad/pad.c
    OPT_TEXTURES,      // GX_RSX_MAIN_TEXTURES: as fast, and frees RSX memory; not in the menu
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
