// The motion blur's part of the spare SPUs' program. See blur_shared.h.
#ifndef PS3_GX_BLURSPU_H
#define PS3_GX_BLURSPU_H

#include "blur_shared.h"

#define BLUR_MEMORY (152 * 1024)

// Works on the picture that was asked for; 0 when there is none. memory: BLUR_MEMORY, 128-byte aligned.
int blur_spu_step(uint32_t shared_ea, uint32_t worker, uint8_t* memory);

#endif
