// The video on the screens over the start line, decoded on an SPU: each picture is a JPEG of 128x128, and the game's own
// decoder (decomp/src/dol/thp) turns it into a texture. Its files are compiled for the SPU as they are.
#include <stdint.h>

#include "jpeg_shared.h"
#include "vxspu_io.h"

// The next picture is a 60th of a second away.
#define WAIT_US 100

int fn_8003BE1C(uint8_t* data, void* info);
int fn_8003C1A4(void* ctx, uint8_t* status, void* work, uint8_t* data, void* info);
void fn_8003CE74(void* ctx, uint8_t* dst, uint8_t alpha);

static JpegShared sh __attribute__((aligned(128)));

// As the game's fn_1_151AF0.
static int decode(uint8_t* in, uint8_t* out, uint8_t* work)
{
    struct { uint16_t height, width; uint32_t format; } info;
    void* ctx[3];
    uint8_t status[4];

    if (!fn_8003BE1C(in, &info) || info.width != 128 || info.height != 128) {
        return 0;
    }
    if (!fn_8003C1A4(ctx, status, work, in, &info)) {
        return 0;
    }
    fn_8003CE74(ctx, out, 0xFF);
    return 1;
}

// The next picture, if one waits. memory: JPEG_MEMORY bytes, 128-byte aligned, which another job may use between two calls.
int jpeg_spu_step(uint32_t shared_ea, uint8_t* memory)
{
    uint8_t *in = memory, *out = in + JPEG_IN_MAX, *work = out + JPEG_OUT_SIZE;

    vxio_get(&sh, shared_ea, sizeof(sh));
    if (sh.asked == sh.done) {
        return 0;
    }
    vxio_get(in, sh.in_ea, sh.in_size);
    if (decode(in, out, work)) {
        vxio_put(out, sh.out_ea, JPEG_OUT_SIZE);
        sh.good++;
    }
    sh.done = sh.asked;
    vxio_put(&sh.done, shared_ea + 128, 128);
    return 1;
}

void jpeg_spu_main(uint32_t shared_ea)
{
    static uint8_t memory[JPEG_MEMORY] __attribute__((aligned(128)));

    for (;;) {
        if (!jpeg_spu_step(shared_ea, memory)) {
            if (sh.leave) {
                return;
            }
            vxio_wait_us(WAIT_US);
        }
    }
}

#ifdef __SPU__
// The decoder measures itself with the GameCube's counters, and tells the caches of its output.
uint32_t PPCMfpmc1(void) { return 0; }
uint32_t PPCMfpmc2(void) { return 0; }
uint32_t PPCMfpmc3(void) { return 0; }
uint32_t PPCMfpmc4(void) { return 0; }
void PPCMtmmcr0(uint32_t value) {}
void PPCMtmmcr1(uint32_t value) {}
void DCStoreRange(void* addr, uint32_t size) {}
uint32_t GXGetTexBufferSize(uint16_t width, uint16_t height, uint32_t format, uint8_t mipmap, uint8_t max_lod)
{
    return 0;
}
#endif
