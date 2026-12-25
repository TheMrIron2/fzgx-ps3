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

static const char* const resolutions[] = { "640X448", "1280X720", "1920X1080" };
static const char* const original_native[] = { "ORIGINAL", "NATIVE" };
static const char* const memories[] = { "RSX MEMORY", "MAIN MEMORY" };
static const char* const unseen[] = { "DRAWN", "DROPPED", "MARKED" };
static const char* const hud_sizes[] = { "ORIGINAL", "2X SMOOTH", "2X SHARP" };
static const char* const anisotropies[] = { "NONE", "ORIGINAL", "2X", "4X", "8X", "16X" };
static const char* const smooth_ways[] = { "OFF", "MLAA", "MSAA 2X", "MLAA NOW" };
static const char* const glow_ways[] = { "ORIGINAL", "HALF IF BUSY", "QUARTER IF BUSY", "ALWAYS HALF", "ALWAYS QUARTER" };
static const char* const button_sets[] = { "AUTO", "GAMECUBE", "PLAYSTATION" };
static const char* const off_on[] = { "OFF", "ON" };

const Ps3Option ps3_options[OPT_COUNT] = {
    [OPT_RESOLUTION] = { "resolution", "RESOLUTION",
                         { "MORE THAN 640X448 IS SHARPER, AND", "TURNS THE GAME'S OWN 16:9 ON." }, resolutions, 3, 0 },
    [OPT_FRAME_OVERLAP] = { "frame_overlap", "FRAME OVERLAP",
                            { "PREPARE THE NEXT PICTURE WHILE", "THE LAST ONE IS DRAWN. FASTER." }, off_on, 2, 1 },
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
    [OPT_LAYERS] = { "layers", "HAZE AND GLASS",
                     { "ORIGINAL DRAWS THEM TWICE, AS THE", "GAMECUBE'S RESULT NEEDS HERE." }, original_native, 2, 1 },
    [OPT_HUD] = { "race_display", "RACE DISPLAY",
                  { "AT 1920X1080, 2X DRAWS A TEXEL ON", "2X2 PIXELS. 11 PERCENT SMALLER." }, hud_sizes, 3, 1 },
    [OPT_GLOW] = { "glow", "FIRE AND GLOW",
                   { "LAYERS OF LIGHT ARE ADDED UP AT A", "SMALLER SIZE. SOFTER, FASTER." }, glow_ways, 5, 0 },
    [OPT_ANISO] = { "anisotropy", "ANISOTROPIC",
                    { "CLEARER ROAD AHEAD. ORIGINAL IS THE", "GAMECUBE'S: 4X ON A FEW TEXTURES." }, anisotropies, 6, 1 },
    [OPT_SMOOTH] = { "antialiasing", "ANTIALIASING",
                     { "MLAA SHOWS THE 3D 1 PICTURE LATER.", "MLAA NOW, MSAA: NO DELAY, MORE RSX." }, smooth_ways, 4, 0 },
    [OPT_BUTTONS] = { "buttons", "BUTTONS",
                      { "THE BUTTONS THAT TEXTS SHOW. AUTO:", "THOSE OF THE PAD USED LAST." }, button_sets, 3, 0 },
    [OPT_TEXTURES] = { "main_textures", "TEXTURES IN",
                       { "THE SAME PICTURE, AS FAST.", "" }, memories, 2, 0 },
    [OPT_PERFORMANCE] = { "performance", "PERFORMANCE",
                          { "SHOW THE FRAME RATE AND HOW LONG", "THE GAME, DRAWING AND RSX TAKE." }, off_on, 2, 0 },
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
                    (ps3_option(OPT_LAYERS) ? GX_RSX_COVER : 0) | (ps3_option(OPT_CUT) ? GX_RSX_CUT : 0) |
                    (ps3_option(OPT_TEXTURES) ? GX_RSX_MAIN_TEXTURES : 0) | (ps3_option(OPT_VEILS) ? GX_RSX_VEILS : 0) |
                    (ps3_option(OPT_SMOOTH) == 1 ? GX_RSX_SMOOTH : 0) | (ps3_option(OPT_SMOOTH) == 3 ? GX_RSX_SMOOTH | GX_RSX_SMOOTH_NOW : 0) | (ps3_option(OPT_SMOOTH) == 2 ? GX_RSX_MULTI : 0));
    gx_rsx_set_aniso((1 << ps3_option(OPT_ANISO)) / 2);
    gx_rsx_set_soft(ps3_option(OPT_GLOW));
    // Not an option: an SPU always reads the commands first, unless it does not answer.
    gp_use_reader(true);
    fe_set_unseen((u32) ps3_option(OPT_UNSEEN));
}

// For avframe.c, which reads the option itself.
int ps3_frames_apart(void)
{
    return !ps3_option(OPT_FRAME_OVERLAP);
}
