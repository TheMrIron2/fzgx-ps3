// The port's options. See options.h.
#include "options.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>

#include "../gx/backend.h"
#include "../gx/fe.h"
#include "../gx/gp.h"
#include "../include/gx_pipe.h"
#include "sys.h"

static const char* const resolutions[] = { "640x448", "1280x720", "1920x1080" };
static const char* const memories[] = { "RSX memory", "Main memory" };
static const char* const unseen[] = { "Drawn", "Dropped", "Marked" };
static const char* const hud_sizes[] = { "Original", "2x smooth", "2x sharp" };
static const char* const anisotropies[] = { "None", "Original", "2x", "4x", "8x", "16x" };
static const char* const smooth_ways[] = { "Off", "MLAA", "MSAA 2x", "MLAA now" };
static const char* const button_sets[] = { "Auto", "GameCube", "PlayStation" };
static const char* const off_on[] = { "Off", "On" };

const Ps3Option ps3_options[OPT_COUNT] = {
    [OPT_RESOLUTION] = { "resolution", "Resolution",
                         { "More than 640x448 is sharper, and turns", "the game's own 16:9 on." }, resolutions, 3, 0 },
    // As the GameCube, whose GP draws a picture while the CPU prepares the next. Not in the menu: without it the game, the
    // drawing and the RSX share one 60th of a second, which SELECT MACHINE has no room for, with or without antialiasing.
    [OPT_FRAME_OVERLAP] = { "pictures_ahead", "FRAME OVERLAP",
                            { "PREPARES THE NEXT PICTURE WHILE THE", "LAST ONE IS DRAWN. FASTER." }, off_on, 2, 1 },
    [OPT_SHADERS] = { "shaders", "SHORT SHADERS",
                      { "THE RSX RUNS EACH MATERIAL IN FEWER", "STEPS AND REGISTERS. FASTER." }, off_on, 2, 1 },
    [OPT_TILES] = { "tiles", "TILED MEMORY",
                    { "PIXELS NEAR EACH OTHER ARE SO IN", "MEMORY, DEPTHS PACKED. FASTER." }, off_on, 2, 1 },
    [OPT_ZCULL] = { "zcull", "ZCULL",
                    { "THE RSX SKIPS WHOLE BLOCKS OF", "HIDDEN PIXELS. FASTER." }, off_on, 2, 1 },
    [OPT_SOLID] = { "solid", "SOLID DRAWS",
                    { "NO BLENDING WHERE THE PICTURE IS", "THE SAME WITHOUT IT. FASTER." }, off_on, 2, 1 },
    [OPT_VEILS] = { "veils", "JOINED DUST",
                    { "CLOUDS OVER THE WHOLE PICTURE ARE", "ADDED UP FIRST. FASTER." }, off_on, 2, 1 },
    [OPT_UNSEEN] = { "unseen", "UNSEEN PARTS",
                     { "AN SPE DROPS WHAT IS OUTSIDE THE", "PICTURE. FASTER." }, unseen, 3, 1 },
    [OPT_CUT] = { "cut", "CLEAR PARTS",
                  { "PICTURES ARE DRAWN WITHOUT THEIR", "CLEAR PARTS. FASTER." }, off_on, 2, 1 },
    [OPT_HUD] = { "race_display", "Race display",
                  { "At 1920x1080, 2x draws each of its pixels", "on 2x2 of the screen, 1/9 smaller." }, hud_sizes, 3, 1 },
    [OPT_ANISO] = { "anisotropy", "Anisotropic filter",
                    { "A clearer road ahead. Original is the", "GameCube's: 4x on a few textures." }, anisotropies, 6, 1 },
    [OPT_SMOOTH] = { "antialiasing", "Antialiasing",
                     { "MLAA shows the 3D one picture later. MSAA", "and MLAA now have no delay, but cost more." }, smooth_ways, 4, 0 },
    [OPT_BUTTONS] = { "buttons", "Buttons",
                      { "The buttons that the game's texts show.", "Auto: those of the pad used last." }, button_sets, 3, 0 },
    [OPT_TEXTURES] = { "main_textures", "TEXTURES IN",
                       { "THE SAME PICTURE, AS FAST.", "" }, memories, 2, 0 },
    [OPT_PERFORMANCE] = { "performance", "Performance",
                          { "Shows the frame rate, and how long the", "game, the drawing and the RSX take." }, off_on, 2, 0 },
};

static volatile int value[OPT_COUNT];
static bool loaded;

static void load(void)
{
    char text[384];
    bool any = ps3_sys_setting("options", text, sizeof(text));
    int i;

    for (i = 0; i < OPT_COUNT; i++) {
        const Ps3Option* o = &ps3_options[i];
        const char* p = any ? strstr(text, o->key) : NULL;
        int v = o->first;

        if (p != NULL && p[strlen(o->key)] == '=') {
            v = atoi(p + strlen(o->key) + 1);
            v = v < 0 || v >= o->count ? o->first : v;
        }
        value[i] = v;
        OSReport("option: %s %s\n", o->key, o->values[v]);
    }
    loaded = true;
}

int ps3_option(int option)
{
    if (!loaded) {
        load();
    }
    return value[option];
}

void ps3_option_set(int option, int v)
{
    value[option] = v;
    OSReport("option: %s %s\n", ps3_options[option].key, ps3_options[option].values[v]);
}

void ps3_options_save(void)
{
    char text[384];
    int i, n = 0;

    for (i = 0; i < OPT_COUNT; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t) n, "%s%s=%d", i != 0 ? " " : "", ps3_options[i].key, value[i]);
    }
    if (!ps3_sys_setting_write("options", text)) {
        OSReport("option: the settings could not be written\n");
    }
}

// decomp/src/rel/main_rel: whether the game shows 16:9, by its own setting or by ps3_widescreen; and the change of the
// width of the views of a race that runs.
signed char fn_1_A5DC4(void);
void ps3_camera_widen(float factor);

// The resolution in effect, which the menu's value becomes between two pictures.
static int resolution;

int ps3_widescreen(void)
{
    return resolution != GX_RSX_640X448;
}

// For sprite.c: only this resolution has a whole number of pixels near the original size.
int ps3_hud_size(void)
{
    return resolution == GX_RSX_1920X1080 ? ps3_option(OPT_HUD) : 0;
}

// The same for message boxes, which have it whatever the option says.
int ps3_popup_size(void)
{
    return resolution == GX_RSX_1920X1080;
}

static void apply_resolution(void)
{
    static bool wide;
    int wanted = ps3_option(OPT_RESOLUTION);

    if (wanted != resolution) {
        // The pictures so far end with the shape they were made for.
        __GXPipeWaitIdle();
        resolution = wanted;
        gx_rsx_set_size(wanted);
    }
    if ((fn_1_A5DC4() != 0) != wide) {
        wide = !wide;
        gx_rsx_set_wide(wide);
        ps3_camera_widen(wide ? 4.0f / 3.0f : 3.0f / 4.0f);
        OSReport("option: the picture is %s\n", wide ? "16:9" : "4:3");
    }
}

void ps3_options_apply(void)
{
    apply_resolution();
    gx_rsx_set_ways((ps3_option(OPT_SHADERS) ? GX_RSX_SHORT_PROGRAMS : 0) | (ps3_option(OPT_TILES) ? GX_RSX_TILED : 0) |
                    (ps3_option(OPT_ZCULL) ? GX_RSX_ZCULL : 0) | (ps3_option(OPT_SOLID) ? GX_RSX_SOLID : 0) |
                    // Haze and glass twice, for the GameCube's exact result, is much of the RSX's time at 1920x1080.
                    (ps3_option(OPT_RESOLUTION) == GX_RSX_1920X1080 ? GX_RSX_COVER : 0) | (ps3_option(OPT_FRAME_OVERLAP) ? GX_RSX_AHEAD : 0) |
                    (ps3_option(OPT_CUT) ? GX_RSX_CUT : 0) |
                    (ps3_option(OPT_TEXTURES) ? GX_RSX_MAIN_TEXTURES : 0) | (ps3_option(OPT_VEILS) ? GX_RSX_VEILS : 0) |
                    (ps3_option(OPT_SMOOTH) == 1 ? GX_RSX_SMOOTH : 0) | (ps3_option(OPT_SMOOTH) == 3 ? GX_RSX_SMOOTH | GX_RSX_SMOOTH_NOW : 0) | (ps3_option(OPT_SMOOTH) == 2 ? GX_RSX_MULTI : 0));
    gx_rsx_set_aniso((1 << ps3_option(OPT_ANISO)) / 2);
    // Not an option: an SPU always reads the commands first, unless it does not answer.
    gp_use_reader(true);
    fe_set_unseen((u32) ps3_option(OPT_UNSEEN));
}

static volatile int arcade;

void ps3_arcade_ask(int wanted)
{
    arcade = wanted;
}

int ps3_arcade_wanted(void)
{
    return arcade;
}

// For avframe.c, which reads the option itself.
int ps3_frames_apart(void)
{
    return !ps3_option(OPT_FRAME_OVERLAP);
}
