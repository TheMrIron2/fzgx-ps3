#ifndef DOLPHIN_GX_H
#define DOLPHIN_GX_H

#include "dolphin/types.h"
#include "dolphin/hw_regs.h"

/* The GX write-gather pipe: one memory-mapped port at GX_FIFO_BASE (0xCC008000), written through
   the member whose width the command needs. Declared as an MWCC absolute object: every store is
   emitted in order (volatile), addressed by literal (`lis rX, 0xCC01; stb rY, -0x8000(rX)`) with no
   relocation, and the named object cannot alias the `gx` context, which keeps retail's schedule.
   Proven by GXSetViewportJitter (GXSetViewportJitter) and GXSetFog (GXSetFog). */
typedef union PPCWGPipe {
    u8 u8;
    u16 u16;
    u32 u32;
    u64 u64;
    s8 s8;
    s16 s16;
    s32 s32;
    s64 s64;
    f32 f32;
    f64 f64;
} PPCWGPipe;
typedef PPCWGPipe WGPipe;

#ifdef __MWERKS__
volatile PPCWGPipe GXWGFifo : GX_FIFO_BASE; /* volatile: hardware port */
#else
/* Other compilers (ports): the platform layer defines the pipe and consumes its writes. const, so that a store
   which bypasses GX_PIPE_STORE does not compile. */
extern const volatile PPCWGPipe GXWGFifo; /* volatile: hardware port */
#endif

/* One store of the type T to the pipe. Ports append the bytes to a FIFO of their own (ps3/include/gx_pipe.h), so
   every store must name its width here. GX_PIPE_STORE_TO goes through a pointer to the pipe, which ports ignore. */
#ifdef TARGET_PS3
#include <gx_pipe.h>
#define GX_PIPE_STORE(T, v) __GXPipe_##T(v)
#define GX_PIPE_STORE_TO(pipe, T, v) ((void)(pipe), __GXPipe_##T(v))
#define GX_PIPE_STORE_ABS(T, v) __GXPipe_##T(v)
#else
#define GX_PIPE_STORE(T, v) (GXWGFifo.T = (v))
#define GX_PIPE_STORE_TO(pipe, T, v) ((pipe)->T = (v))
#define GX_PIPE_STORE_ABS(T, v) (*(volatile T *)GX_FIFO_BASE = (v))
#endif

#define GX_WRITE_U8(v) GX_PIPE_STORE(u8, (u8)(v))
#define GX_WRITE_U16(v) GX_PIPE_STORE(u16, (u16)(v))
#define GX_WRITE_U32(v) GX_PIPE_STORE(u32, (u32)(v))
#define GX_WRITE_F32(v) GX_PIPE_STORE(f32, (f32)(v))

/* BP (raster) register write: command byte 0x61 followed by the register word. */
#ifdef TARGET_PS3
#define GX_WRITE_RAS_REG(value) __GXPipeCmd32(0x61, (value))
#else
#define GX_WRITE_RAS_REG(value)  \
    do {                         \
        GXWGFifo.u8 = 0x61;      \
        GXWGFifo.u32 = (value);  \
    } while (0)
#endif

/* XF register write: command byte 0x10, then (count - 1) << 16 | address, then the data words. */
#define GX_WRITE_XF_REG_HDR(addr, count) \
    do {                                  \
        GX_PIPE_STORE(u8, 0x10);          \
        GX_PIPE_STORE(u32, (((count) - 1) << 16) | (addr)); \
    } while (0)

#endif
