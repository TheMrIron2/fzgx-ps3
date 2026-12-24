// Button scripts: the PC build plays one from its environment, a console the one in its folder (pad_cell.c).
#include "pad_cell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../os/udplog.h"

#define MAX_STEPS 256

typedef struct Step {
    unsigned at, length;
    unsigned buttons;
    unsigned char l2, r2, lx, ly, rx, ry;
} Step;

static Step steps[MAX_STEPS];
static int nsteps;

// The GameCube buttons, as pad.c maps them, SL SR SU SD for the main stick, CL CR CU CD for the C stick.
static bool parse_input(const char* name, Step* s)
{
    static const struct {
        const char* name;
        unsigned buttons;
    } names[] = {
        { "A", PS3_PAD_CROSS },   { "B", PS3_PAD_SQUARE },  { "X", PS3_PAD_CIRCLE },  { "Y", PS3_PAD_TRIANGLE },
        { "Z", PS3_PAD_R1 },      { "START", PS3_PAD_START }, { "UP", PS3_PAD_UP },   { "DOWN", PS3_PAD_DOWN },
        { "LEFT", PS3_PAD_LEFT }, { "RIGHT", PS3_PAD_RIGHT }, { "SELECT", PS3_PAD_SELECT },
    };
    size_t i;

    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(name, names[i].name) == 0) {
            s->buttons |= names[i].buttons;
            return true;
        }
    }
    // L and R are the analog L2 and R2, pressed past the click.
    if (strcmp(name, "L") == 0) {
        s->buttons |= PS3_PAD_L2;
        s->l2 = 255;
    } else if (strcmp(name, "R") == 0) {
        s->buttons |= PS3_PAD_R2;
        s->r2 = 255;
    } else if (strcmp(name, "SL") == 0) {
        s->lx = 0;
    } else if (strcmp(name, "SR") == 0) {
        s->lx = 255;
    } else if (strcmp(name, "SU") == 0) {
        s->ly = 0;
    } else if (strcmp(name, "SD") == 0) {
        s->ly = 255;
    } else if (strcmp(name, "CL") == 0) {
        s->rx = 0;
    } else if (strcmp(name, "CR") == 0) {
        s->rx = 255;
    } else if (strcmp(name, "CU") == 0) {
        s->ry = 0;
    } else if (strcmp(name, "CD") == 0) {
        s->ry = 255;
    } else {
        return false;
    }
    return true;
}

// Comma-separated "frame:inputs[:frames]", inputs joined by '+', held 6 frames by default. A frame is one that the game
// showed, as in the names of the dumped pictures.
// Example: 600:START,700:A,760:SD:4.
// The text up to the next separator, and *rest after it. strtok_r would store an 8-byte pointer in this file's 4 bytes.
static char* next_part(char** rest, char separator)
{
    char* part = *rest;
    char* end;

    if (part == NULL) {
        return NULL;
    }
    end = strchr(part, separator);
    if (end != NULL) {
        *end++ = '\0';
    }
    *rest = end;
    return part;
}

void ps3_pad_script(const char* script)
{
    char buf[4096];
    char* rest = buf;
    char* item;

    snprintf(buf, sizeof(buf), "%s", script);
    while (nsteps < MAX_STEPS && (item = next_part(&rest, ',')) != NULL) {
        Step* s = &steps[nsteps];
        char* fields[3] = { item, NULL, NULL };
        char* name;

        if (*item == '\0') {
            continue;
        }
        memset(s, 0, sizeof(*s));
        s->lx = s->ly = s->rx = s->ry = 128;
        if ((fields[1] = strchr(item, ':')) == NULL) {
            ps3_log("pad script: \"%s\" has no inputs\n", item);
            continue;
        }
        *fields[1]++ = '\0';
        if ((fields[2] = strchr(fields[1], ':')) != NULL) {
            *fields[2]++ = '\0';
        }
        s->at = (unsigned) strtoul(fields[0], NULL, 10);
        s->length = fields[2] != NULL ? (unsigned) strtoul(fields[2], NULL, 10) : 6;
        while ((name = next_part(&fields[1], '+')) != NULL) {
            if (*name != '\0' && !parse_input(name, s)) {
                ps3_log("pad script: unknown input \"%s\"\n", name);
            }
        }
        nsteps++;
    }
    ps3_log("pad script: %d scripted steps\n", nsteps);
}

bool ps3_pad_script_play(unsigned now, Ps3Pad* pad)
{
    int i;

    if (nsteps == 0) {
        return false;
    }
    memset(pad, 0, sizeof(*pad));
    pad->connected = true;
    pad->lx = pad->ly = pad->rx = pad->ry = 128;
    for (i = 0; i < nsteps; i++) {
        const Step* s = &steps[i];

        if (now - s->at < s->length) {
            pad->buttons |= s->buttons;
            pad->l2 |= s->l2;
            pad->r2 |= s->r2;
            if (s->lx != 128) {
                pad->lx = s->lx;
            }
            if (s->ly != 128) {
                pad->ly = s->ly;
            }
            if (s->rx != 128) {
                pad->rx = s->rx;
            }
            if (s->ry != 128) {
                pad->ry = s->ry;
            }
        }
    }
    pad->cross = pad->buttons & PS3_PAD_CROSS ? 255 : 0;
    pad->square = pad->buttons & PS3_PAD_SQUARE ? 255 : 0;
    return true;
}
