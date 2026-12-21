#ifndef DOLPHIN_OS_OSCONTEXT_H
#define DOLPHIN_OS_OSCONTEXT_H

#include <dolphin/types.h>

#ifdef TARGET_PS3
/* lv2 keeps the registers. This holds the place, so that an OSThread with 8-byte pointers still fits the 0x318 bytes
   the game reserves for each. */
typedef struct OSContext {
    u16 mode;
    u16 state;
    u32 reserved[161];
} OSContext;
#else
typedef struct OSContext {
    u32 gpr[32];
    u32 cr;
    u32 lr;
    u32 ctr;
    u32 xer;
    f64 fpr[32];
    u32 fpscr_pad;
    u32 fpscr;
    u32 srr0;
    u32 srr1;
    u16 mode;
    u16 state;
    u32 gqr[8];
    u32 psf_pad;
    f64 psf[32];
} OSContext;
#endif

void OSSetCurrentContext(OSContext* context);

#endif
