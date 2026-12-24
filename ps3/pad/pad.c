// The SDK's PAD calls over DS3 pads and the Wii U GameCube adapter: Cross, Square, Circle, Triangle are A, B, X, Y;
// R1 Z, L2/R2 analog L/R, right stick C. Adapter port N is channel N; DS3 pads take the free channels in order.
#include <stdlib.h>
#include <string.h>

#include <ps3_dolphin.h>

#include "../gx/backend.h"
#include "../os/diag.h"
#include "../os/options.h"
#include "../os/thread.h"
#include "gcadapter.h"
#include "glyphs.h"
#include "menu.h"
#include "pad_cell.h"

// L and R also click at the end of their travel.
#define TRIGGER_CLICK 230

static const struct {
    unsigned ps3;
    u16 gc;
    s8 glyph;
} buttons[] = {
    { PS3_PAD_LEFT, PAD_BUTTON_LEFT, GLYPH_DPAD },
    { PS3_PAD_RIGHT, PAD_BUTTON_RIGHT, GLYPH_DPAD },
    { PS3_PAD_DOWN, PAD_BUTTON_DOWN, GLYPH_DPAD },
    { PS3_PAD_UP, PAD_BUTTON_UP, GLYPH_DPAD },
    { PS3_PAD_R1, PAD_TRIGGER_Z, GLYPH_R1 },
    { PS3_PAD_CROSS, PAD_BUTTON_A, GLYPH_CROSS },
    { PS3_PAD_SQUARE, PAD_BUTTON_B, GLYPH_SQUARE },
    { PS3_PAD_CIRCLE, PAD_BUTTON_X, GLYPH_CIRCLE },
    { PS3_PAD_TRIANGLE, PAD_BUTTON_Y, GLYPH_TRIANGLE },
    { PS3_PAD_START, PAD_BUTTON_START, GLYPH_START },
};

// The characters of the game's font that are pictures of the GameCube's buttons.
static const struct {
    u16 code, gc;
} glyph_codes[] = {
    { 0x839F, PAD_BUTTON_A }, { 0x83A0, PAD_BUTTON_B }, { 0x83B4, PAD_BUTTON_X },     { 0x83B2, PAD_BUTTON_Y },
    { 0x83A4, PAD_TRIGGER_Z }, { 0x83B0, PAD_BUTTON_START }, { 0x83B5, PAD_BUTTON_UP },
};

static const struct {
    unsigned adapter;
    u16 gc;
} gc_buttons[] = {
    { PS3_GC_LEFT, PAD_BUTTON_LEFT }, { PS3_GC_RIGHT, PAD_BUTTON_RIGHT }, { PS3_GC_DOWN, PAD_BUTTON_DOWN },
    { PS3_GC_UP, PAD_BUTTON_UP },     { PS3_GC_Z, PAD_TRIGGER_Z },        { PS3_GC_R, PAD_TRIGGER_R },
    { PS3_GC_L, PAD_TRIGGER_L },      { PS3_GC_A, PAD_BUTTON_A },         { PS3_GC_B, PAD_BUTTON_B },
    { PS3_GC_X, PAD_BUTTON_X },       { PS3_GC_Y, PAD_BUTTON_Y },         { PS3_GC_START, PAD_BUTTON_START },
};

// A GameCube pad's rest position, taken when it appears, as the SI origin command does.
static struct {
    bool taken;
    unsigned char sx, sy, cx, cy, l, r;
} origin[PAD_MAX_CONTROLLERS];

// The DS3 pad index each channel got from the last read, -1 for none or an adapter pad.
static int chan_ds3[PAD_MAX_CONTROLLERS] = { -1, -1, -1, -1 };

// The channels that had a pad at the last read, as PADRead returns them.
static u32 present;
// vi.c: shows the last picture once more.
void ps3_vi_show_again(void);
// The motors as the game wants them.
static u32 motor[PAD_MAX_CONTROLLERS];

// Whether the last input came from a GameCube pad; before the first, whether one is connected.
static bool gc_in_use;

// Notes which kind of pad was used last, by what a channel has now and had not at the last read.
static void note_input(int chan, bool gc, const PADStatus* s)
{
    static u32 held[PAD_MAX_CONTROLLERS];
    static bool any;
    // Far enough that a worn stick at rest does not count.
    u32 now = s->button | (u32) (abs(s->stickX) > 48 || abs(s->stickY) > 48) << 16 |
              (u32) (abs(s->substickX) > 48 || abs(s->substickY) > 48) << 17;

    if (now & ~held[chan]) {
        any = true;
        if (gc_in_use != gc) {
            gc_in_use = gc;
            OSReport("pad: a %s pad is in use\n", gc ? "GameCube" : "DS3");
        }
    } else if (!any && gc) {
        gc_in_use = true;
    }
    held[chan] = now;
}

// The glyph for a character that is a button's picture, or -1 for the game's own: the GameCube's buttons are shown, or
// the DS3 has no such button.
int ps3_button_glyph(u16 code)
{
    const int choice = ps3_option(OPT_BUTTONS);
    size_t i, k;

    if (code < 0x839F || code > 0x83B5 || choice == 1 || (choice == 0 && gc_in_use)) {
        return -1;
    }
    // As read_ds3 gives them, not by a table.
    switch (code) {
    case 0x83AD: return GLYPH_STICK_L;
    case 0x83A6: return GLYPH_STICK_R;
    case 0x83A1: return GLYPH_L2;
    case 0x83AF: return GLYPH_R2;
    }
    for (i = 0; i < sizeof(glyph_codes) / sizeof(glyph_codes[0]); i++) {
        for (k = 0; glyph_codes[i].code == code && k < sizeof(buttons) / sizeof(buttons[0]); k++) {
            if (buttons[k].gc == glyph_codes[i].gc) {
                return buttons[k].glyph;
            }
        }
    }
    return -1;
}

// For font.c: the texture to draw for a character, given the game's own.
void* ps3_button_texture(u16 code, void* own)
{
    const int glyph = ps3_button_glyph(code);

    return glyph < 0 ? own : ps3_glyph_texture(glyph);
}

static s8 axis(unsigned char v, bool flip)
{
    int a = flip ? 128 - (int) v : (int) v - 128;

    return (s8) (a > 127 ? 127 : a);
}

static s8 gc_axis(unsigned char v, unsigned char rest)
{
    int a = (int) v - (int) rest;

    return (s8) (a > 127 ? 127 : a < -128 ? -128 : a);
}

static u8 gc_trigger(unsigned char v, unsigned char rest)
{
    return v > rest ? (u8) (v - rest) : 0;
}

static void read_ds3(PADStatus* s, const Ps3Pad* p)
{
    size_t i;

    for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        if (p->buttons & buttons[i].ps3) {
            s->button |= buttons[i].gc;
        }
    }
    if (p->l2 >= TRIGGER_CLICK) {
        s->button |= PAD_TRIGGER_L;
    }
    if (p->r2 >= TRIGGER_CLICK) {
        s->button |= PAD_TRIGGER_R;
    }
    // The PS3 sticks grow downwards; the GameCube's grow upwards.
    s->stickX = axis(p->lx, false);
    s->stickY = axis(p->ly, true);
    s->substickX = axis(p->rx, false);
    s->substickY = axis(p->ry, true);
    s->triggerLeft = p->l2;
    s->triggerRight = p->r2;
    s->analogA = p->cross;
    s->analogB = p->square;
}

static void read_gc(PADStatus* s, const Ps3GcPad* p, int chan)
{
    size_t i;

    if (!origin[chan].taken) {
        origin[chan].taken = true;
        origin[chan].sx = p->sx;
        origin[chan].sy = p->sy;
        origin[chan].cx = p->cx;
        origin[chan].cy = p->cy;
        origin[chan].l = p->l;
        origin[chan].r = p->r;
    }
    for (i = 0; i < sizeof(gc_buttons) / sizeof(gc_buttons[0]); i++) {
        if (p->buttons & gc_buttons[i].adapter) {
            s->button |= gc_buttons[i].gc;
        }
    }
    s->stickX = gc_axis(p->sx, origin[chan].sx);
    s->stickY = gc_axis(p->sy, origin[chan].sy);
    s->substickX = gc_axis(p->cx, origin[chan].cx);
    s->substickY = gc_axis(p->cy, origin[chan].cy);
    s->triggerLeft = gc_trigger(p->l, origin[chan].l);
    s->triggerRight = gc_trigger(p->r, origin[chan].r);
}

BOOL PADInit(void)
{
    static bool done;

    if (!done) {
        done = true;
        ps3_pad_init();
        ps3_gcadapter_init();
        ps3_menu_init();
    }
    return TRUE;
}

unsigned ps3_pad_frame(void)
{
    GxRsxStats stats;

    gx_rsx_get_stats(&stats);
    return stats.presents;
}

// select: SELECT is down on a pad.
static u32 read_pads(PADStatus* status, bool* select)
{
    Ps3Pad pads[PAD_MAX_CONTROLLERS];
    Ps3GcPad gc[PS3_GCADAPTER_PORTS];
    u32 connected = 0;
    int chan, k;

    ps3_diag.pad_reads++;
    ps3_pad_read(pads, PAD_MAX_CONTROLLERS);
    ps3_gcadapter_read(gc);
    for (chan = 0; chan < PAD_MAX_CONTROLLERS; chan++) {
        chan_ds3[chan] = -1;
        if (!gc[chan].connected) {
            origin[chan].taken = false;
        }
    }
    // DS3 pad k keeps channel k unless an adapter pad has it; then it takes the first free channel.
    for (k = 0; k < PAD_MAX_CONTROLLERS; k++) {
        if (pads[k].connected && !gc[k].connected) {
            chan_ds3[k] = k;
        }
    }
    for (k = 0; k < PAD_MAX_CONTROLLERS; k++) {
        if (!pads[k].connected || chan_ds3[k] == k) {
            continue;
        }
        for (chan = 0; chan < PAD_MAX_CONTROLLERS && (gc[chan].connected || chan_ds3[chan] >= 0); chan++) {
        }
        if (chan < PAD_MAX_CONTROLLERS) {
            chan_ds3[chan] = k;
        }
    }
    for (chan = 0; chan < PAD_MAX_CONTROLLERS; chan++) {
        PADStatus* s = &status[chan];

        memset(s, 0, sizeof(*s));
        if (gc[chan].connected) {
            read_gc(s, &gc[chan], chan);
        } else if (chan_ds3[chan] >= 0) {
            read_ds3(s, &pads[chan_ds3[chan]]);
        } else {
            s->err = PAD_ERR_NO_CONTROLLER;
            continue;
        }
        note_input(chan, gc[chan].connected, s);
        s->err = PAD_ERR_NONE;
        connected |= PAD_CHAN0_BIT >> chan;
    }
    *select = false;
    for (k = 0; k < PAD_MAX_CONTROLLERS; k++) {
        *select |= pads[k].connected && (pads[k].buttons & PS3_PAD_SELECT);
    }
    {
        static unsigned held;

        // L1 is no GameCube button either: a mark in the log, to time what the player saw.
        if ((pads[0].buttons & PS3_PAD_L1) && !held) {
            OSReport("pad: mark\n");
        }
        held = pads[0].buttons & PS3_PAD_L1;
    }
#ifdef PS3_PAD_AUTOPRESS
    // For RPCS3 runs without a pad: channel 0 holds A for 10 retraces from retrace PS3_PAD_AUTOPRESS.
    if (!pads[0].connected) {
        memset(&status[0], 0, sizeof(status[0]));
        if (VIGetRetraceCount() - PS3_PAD_AUTOPRESS < 10) {
            status[0].button = PAD_BUTTON_A;
            ps3_diag.trace = 1;
        }
        connected |= PAD_CHAN0_BIT;
    }
#endif
    present = connected;
    return connected;
}

static void set_motor(s32 chan, u32 command)
{
    if (chan_ds3[chan] >= 0) {
        ps3_pad_rumble(chan_ds3[chan], command == PAD_MOTOR_RUMBLE);
    } else {
        ps3_gcadapter_rumble(chan, command == PAD_MOTOR_RUMBLE);
    }
}

// The menu's part of a read. True while it is open.
static bool run_menu(PADStatus* status, u32* connected)
{
    static bool held;
    bool select, pressed;

    *connected = read_pads(status, &select);
    pressed = select && !held;
    held = select;
    return ps3_menu_pad(status, pressed);
}

u32 PADRead(PADStatus* status)
{
    u32 connected;
    s32 chan;

    // The game also reads the pads in its retrace callback, which may interrupt a draw: the menu and the options
    // belong to the game's thread.
    if (!ps3_thread_can_sleep()) {
        bool select;

        connected = read_pads(status, &select);
        ps3_menu_hide(status);
        return connected;
    }
    if (run_menu(status, &connected)) {
        // The game stands still here until the menu closes; the sound goes on.
        for (chan = 0; chan < PAD_MAX_CONTROLLERS; chan++) {
            set_motor(chan, PAD_MOTOR_STOP);
        }
        do {
            VIWaitForRetrace();
            ps3_vi_show_again();
        } while (run_menu(status, &connected));
        for (chan = 0; chan < PAD_MAX_CONTROLLERS; chan++) {
            set_motor(chan, motor[chan]);
        }
    }
    ps3_options_apply();
    return connected;
}

// What is in a port: a GameCube pad or nothing (SI_GC_CONTROLLER, SI_ERROR_NO_RESPONSE), as of the last read.
u32 SIProbe(s32 chan)
{
    return present & (PAD_CHAN0_BIT >> chan) ? 0x09000000 : 0x00000008;
}

BOOL PADReset(u32 mask)
{
    return TRUE;
}

BOOL PADRecalibrate(u32 mask)
{
    return TRUE;
}

void PADSetSpec(u32 spec) {}

// Reads happen when the game asks, so there is no sampling rate to set.
void PADSetSamplingRate(u32 msec) {}

void PADControlMotor(s32 chan, u32 command)
{
    if (chan < 0 || chan >= PAD_MAX_CONTROLLERS) {
        return;
    }
    motor[chan] = command;
    set_motor(chan, command);
}

void PADControlAllMotors(const u32* commands)
{
    s32 chan;

    for (chan = 0; chan < PAD_MAX_CONTROLLERS; chan++) {
        PADControlMotor(chan, commands[chan]);
    }
}
