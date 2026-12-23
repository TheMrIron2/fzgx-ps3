// The port's options. See options.h.
#include "options.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>

#include "../gx/gp.h"
#include "sync.h"
#include "sys.h"

static const char* const off_on[] = { "OFF", "ON" };

const Ps3Option ps3_options[OPT_COUNT] = {
    [OPT_SPE_COMMANDS] = { "spe_commands", "SPE COMMANDS",
                           { "AN SPE READS THE GRAPHICS", "COMMANDS FIRST. FASTER." }, off_on, 2, 1 },
    [OPT_FRAME_OVERLAP] = { "frame_overlap", "FRAME OVERLAP",
                            { "PREPARE THE NEXT PICTURE WHILE", "THE LAST ONE IS DRAWN. FASTER." }, off_on, 2, 1 },
    [OPT_FAST_WAKE] = { "fast_wake", "FAST WAKE-UP",
                        { "EXPERIMENTAL: THE GAME RUNS BEFORE", "THE DRAWING AT EACH NEW PICTURE." }, off_on, 2, 1 },
    [OPT_PERFORMANCE] = { "performance", "PERFORMANCE",
                          { "SHOW THE FRAME RATE AND EACH", "THREAD'S TIME FOR A PICTURE." }, off_on, 2, 0 },
};

static volatile int value[OPT_COUNT];
static bool loaded;

static void load(void)
{
    char text[256];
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
    char text[256];
    int i, n = 0;

    for (i = 0; i < OPT_COUNT; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t) n, "%s%s=%d", i != 0 ? " " : "", ps3_options[i].key, value[i]);
    }
    if (!ps3_sys_setting_write("options", text)) {
        OSReport("option: the settings could not be written\n");
    }
}

void ps3_options_apply(void)
{
    gp_use_reader(ps3_option(OPT_SPE_COMMANDS) != 0);
    ps_threads_fast_wake(ps3_option(OPT_FAST_WAKE));
}

// For avframe.c, which reads the option itself.
int ps3_frames_apart(void)
{
    return !ps3_option(OPT_FRAME_OVERLAP);
}
