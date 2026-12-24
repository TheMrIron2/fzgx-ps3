// The pads for the host game build (see pad_cell.h): none, or pad 0 playing the FZGX_HOST_PAD script.
#include "../pad/gcadapter.h"
#include "../pad/pad_cell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/vi.h>

#include "../os/diag.h"
#include "../os/udplog.h"

u32 soft_presents(void); // rsxdev_soft.c

void ps3_pad_init(void)
{
    const char* script = getenv("FZGX_HOST_PAD");

    if (script != NULL) {
        ps3_pad_script(script);
    }
}

void ps3_pad_read(Ps3Pad* pads, int n)
{
    memset(pads, 0, sizeof(*pads) * (size_t) n);
    if (n < 1 || !ps3_pad_script_play(soft_presents(), &pads[0])) {
        return;
    }
    ps3_diag.pads = 1;
    ps3_diag.pad0_buttons = pads[0].buttons;
}

void ps3_pad_rumble(int index, bool on) {}

// No GameCube adapter on the host.
void ps3_gcadapter_init(void) {}

void ps3_gcadapter_read(Ps3GcPad pads[PS3_GCADAPTER_PORTS])
{
    memset(pads, 0, sizeof(*pads) * PS3_GCADAPTER_PORTS);
}

void ps3_gcadapter_rumble(int port, bool on) {}
