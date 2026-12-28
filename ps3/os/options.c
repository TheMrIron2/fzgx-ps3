// The port's options. See options.h.
#include "options.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>

#include "../gx/backend.h"
#include "../gx/fe.h"
#include "../gx/gp.h"
#include "../gx/rsxdev.h"
#include "../include/gx_pipe.h"
#include "sys.h"

static const char* const resolutions[] = { "480p", "720p", "1080p" };
static const char* const aspects[] = { "4:3", "16:9" };
static const char* const memories[] = { "RSX memory", "Main memory" };
static const char* const unseen[] = { "Drawn", "Dropped", "Marked" };
static const char* const hud_sizes[] = { "Original", "2x smooth", "2x sharp" };
static const char* const anisotropies[] = { "None", "Original", "2x", "4x", "8x", "16x" };
static const char* const smooth_ways[] = { "MSAA 2x", "MLAA", "Off", "MSAA 4x", "2x + MLAA", "4x or 2x" };
static const char* const button_sets[] = { "Auto", "GameCube", "PlayStation" };
static const char* const jets[] = { "Full", "Half" };
static const char* const empty_light[] = { "Draw", "Skip black", "Skip faint" };
static const char* const shimmers[] = { "Full", "Half" };
static const char* const off_on[] = { "Off", "On" };

const Ps3Option ps3_options[OPT_COUNT] = {
    // The first values of these two are the display's: first_value.
    [OPT_RESOLUTION] = { "resolution", "Resolution",
                         { "What the game is drawn at.", "" }, resolutions, 3, 0 },
    [OPT_ASPECT] = { "aspect", "Aspect ratio",
                     { "16:9 shows more at the sides.", "" }, aspects, 2, 1 },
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
    // Not in the menu: on the PS3 at 1920x1080, 16x takes the RSX 0.2 to 0.6 ms more than none.
    [OPT_ANISO] = { "samples", "ANISOTROPIC FILTER",
                    { "A CLEARER ROAD AHEAD. ORIGINAL IS THE", "GAMECUBE'S: 4X ON A FEW TEXTURES." }, anisotropies, 6, 5 },
    // On the PS3 at 1920x1080, two samples take the RSX 0.8 ms a picture more than MLAA (docs/native-design.md).
    [OPT_SMOOTH] = { "aa", "Antialiasing",
                     { "4x or 2x: 4x where the RSX has the time.", "MLAA shows the 3D one picture later." }, smooth_ways, 6, SMOOTH_MSAA },
    [OPT_BUTTONS] = { "buttons", "Buttons",
                      { "The buttons that the game's texts show.", "Auto: those of the pad used last." }, button_sets, 3, 0 },
    [OPT_TEXTURES] = { "main_textures", "TEXTURES IN",
                       { "THE SAME PICTURE, AS FAST.", "" }, memories, 2, 0 },
    [OPT_JETS] = { "jets", "Engine jets",
                   { "At 1080p with MSAA 4x: Half draws them", "with half the layers, each brighter." }, jets, 2, 1 },
    [OPT_FRESH] = { "fresh", "Race clear",
                    { "A test: On clears each picture of a race", "in one go. The look is the same." }, off_on, 2, 1 },
    [OPT_SOME] = { "some", "Empty light",
                   { "A test, with MSAA: leaves out light where", "it is black, or (1080p, 4x) nearly so." }, empty_light, 3, 2 },
    [OPT_SHIMMER] = { "shimmer", "Shimmer",
                      { "At 1080p with MSAA 4x: Half draws Big Blue's", "rippling light once, and brighter." }, shimmers, 2, 1 },
    [OPT_SORT] = { "sort", "Far parts last",
                   { "A test: an SPE has near things drawn first,", "to save the RSX hidden pixels." }, off_on, 2, 0 },
    [OPT_PERFORMANCE] = { "performance", "Performance",
                          { "Shows the frame rate, and how long the", "game, the drawing and the RSX take." }, off_on, 2, 0 },
};

static volatile int value[OPT_COUNT];
// Set by the player, now or before. Only these are saved, so that the others follow the display and newer versions.
static bool chosen[OPT_COUNT];
static bool loaded;

// The number of a word "<key>=<number>", or -1.
static int find(const char* text, const char* key)
{
    const size_t n = strlen(key);
    const char* p;

    for (p = text; (p = strstr(p, key)) != NULL; p += n) {
        if ((p == text || p[-1] == ' ') && p[n] == '=') {
            return atoi(p + n + 1);
        }
    }
    return -1;
}

// The PS3 shows the best mode that its owner has allowed in its display settings. The game is drawn for it.
static int first_value(int option)
{
    unsigned w, h;

    dev_screen_size(&w, &h);
    if (h != 0 && option == OPT_RESOLUTION) {
        return h >= 1080 ? GX_RSX_1920X1080 : h >= 720 ? GX_RSX_1280X720 : GX_RSX_640X448;
    }
    if (h != 0 && option == OPT_ASPECT) {
        return dev_screen_wide();
    }
    return ps3_options[option].first;
}

static void load(void)
{
    char text[384];
    bool any = ps3_sys_setting("options", text, sizeof(text));
    int i;

    for (i = 0; i < OPT_COUNT; i++) {
        const Ps3Option* o = &ps3_options[i];
        int v = any ? find(text, o->key) : -1;

        chosen[i] = v >= 0 && v < o->count;
        v = chosen[i] ? v : first_value(i);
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
    chosen[option] = true;
    OSReport("option: %s %s\n", ps3_options[option].key, ps3_options[option].values[v]);
}

void ps3_options_save(void)
{
    char text[384] = "";
    int i, n = 0;

    for (i = 0; i < OPT_COUNT; i++) {
        if (chosen[i]) {
            n += snprintf(text + n, sizeof(text) - (size_t) n, "%s%s=%d", n != 0 ? " " : "", ps3_options[i].key, value[i]);
        }
    }
    if (!ps3_sys_setting_write("options", text)) {
        OSReport("option: the settings could not be written\n");
    }
}

// decomp/src/rel/main_rel: the change of the width of the views of a race that runs.
void ps3_camera_widen(float factor);

// The resolution and the shape in effect, which the menu's values become between two pictures.
static int resolution;
static bool wide;

// For prog.c, whose setting this takes the place of: whether the game shows 16:9.
int ps3_widescreen(void)
{
    return wide;
}

// The game's own OPTIONS chose a shape.
void ps3_widescreen_choose(int wanted)
{
    if (ps3_option(OPT_ASPECT) != (wanted != 0)) {
        ps3_option_set(OPT_ASPECT, wanted != 0);
        ps3_options_save();
    }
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

// Whether each pixel costs the RSX so much that some effects are thinner.
static bool heavy(void)
{
    return resolution == GX_RSX_1920X1080 && (ps3_option(OPT_SMOOTH) == SMOOTH_MSAA4 || ps3_option(OPT_SMOOTH) == SMOOTH_ADAPT);
}

// For burner.c. Every other way of drawing has time for all of them.
int ps3_jets_half(void)
{
    return heavy() && ps3_option(OPT_JETS);
}

// For face.c: the same. There each redrawn face takes the RSX some 0.25 ms.
int ps3_faces_in_turn(void)
{
    return heavy();
}

static void apply_resolution(void)
{
    const int wanted = ps3_option(OPT_RESOLUTION);
    const bool shape = ps3_option(OPT_ASPECT) != 0;

    if (wanted == resolution && shape == wide) {
        return;
    }
    // The pictures so far end with the shape they were made for.
    __GXPipeWaitIdle();
    resolution = wanted;
    gx_rsx_set_size(wanted, shape);
    if (shape != wide) {
        wide = shape;
        ps3_camera_widen(wide ? 4.0f / 3.0f : 3.0f / 4.0f);
    }
}

void ps3_options_size(int* w, int* h)
{
    gx_rsx_size(ps3_option(OPT_RESOLUTION), ps3_option(OPT_ASPECT) != 0, w, h);
}

// GX_RSX_SMOOTH, GX_RSX_MULTI with or without GX_RSX_MULTI4, GX_RSX_MULTI with GX_RSX_SMOOTH, both MULTIs with GX_RSX_ADAPT, or 0.
static unsigned smoothing(void)
{
    const int way = ps3_option(OPT_SMOOTH);

    return way == SMOOTH_MLAA ? GX_RSX_SMOOTH : way == SMOOTH_MSAA ? GX_RSX_MULTI :
           way == SMOOTH_MSAA4 ? GX_RSX_MULTI | GX_RSX_MULTI4 : way == SMOOTH_BOTH ? GX_RSX_MULTI | GX_RSX_SMOOTH :
           way == SMOOTH_ADAPT ? GX_RSX_MULTI | GX_RSX_MULTI4 | (ps3_option(OPT_RESOLUTION) == GX_RSX_1920X1080 ? GX_RSX_ADAPT : 0) : 0;
}

void ps3_options_apply(void)
{
    apply_resolution();
    gx_rsx_set_ways((ps3_option(OPT_SHADERS) ? GX_RSX_SHORT_PROGRAMS : 0) | (ps3_option(OPT_TILES) ? GX_RSX_TILED : 0) |
                    (ps3_option(OPT_ZCULL) ? GX_RSX_ZCULL : 0) | (ps3_option(OPT_SOLID) ? GX_RSX_SOLID : 0) |
                    // Haze and glass twice, for the GameCube's exact result, is much of the RSX's time at 1920x1080.
                    (ps3_option(OPT_RESOLUTION) == GX_RSX_1920X1080 ? GX_RSX_COVER : 0) | (ps3_option(OPT_FRAME_OVERLAP) ? GX_RSX_AHEAD : 0) |
                    (ps3_option(OPT_CUT) ? GX_RSX_CUT : 0) | (ps3_option(OPT_FRESH) ? GX_RSX_FRESH : 0) | (ps3_option(OPT_SOME) ? GX_RSX_SOME : 0) |
                    (heavy() && ps3_option(OPT_SOME) == 2 ? GX_RSX_FAINT : 0) |
                    (heavy() && ps3_option(OPT_SHIMMER) ? GX_RSX_CALM : 0) |
                    (ps3_option(OPT_TEXTURES) ? GX_RSX_MAIN_TEXTURES : 0) | (ps3_option(OPT_VEILS) ? GX_RSX_VEILS : 0) |
                    smoothing());
    gx_rsx_set_aniso((1 << ps3_option(OPT_ANISO)) / 2);
    // Not an option: an SPU always reads the commands first, unless it does not answer.
    gp_use_reader(true);
    fe_set_unseen((u32) ps3_option(OPT_UNSEEN));
    fe_set_sort(ps3_option(OPT_SORT) != 0);
}

static volatile int arcade, arcade_runs;

void ps3_arcade_ask(int wanted)
{
    arcade = wanted;
}

int ps3_arcade_wanted(void)
{
    return arcade;
}

void ps3_arcade_set(int on)
{
    // The title takes AX back too: what was asked for is done with.
    if (arcade_runs != on) {
        arcade = 0;
    }
    arcade_runs = on;
}

int ps3_arcade_on(void)
{
    return arcade_runs;
}

// For avframe.c, which reads the option itself.
int ps3_frames_apart(void)
{
    return !ps3_option(OPT_FRAME_OVERLAP);
}
