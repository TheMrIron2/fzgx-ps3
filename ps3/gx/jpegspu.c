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

static uint8_t in[JPEG_IN_MAX] __attribute__((aligned(128)));
static uint8_t out[JPEG_OUT_SIZE] __attribute__((aligned(128)));
static uint8_t work[JPEG_WORK_SIZE] __attribute__((aligned(128)));
static JpegShared sh;

// As the game's fn_1_151AF0.
static int decode(void)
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

void jpeg_spu_main(uint32_t shared_ea)
{
    vxio_get(&sh, shared_ea, sizeof(sh));
    for (;;) {
        vxio_get(&sh, shared_ea, 128);
        if (sh.asked == sh.done) {
            vxio_wait_us(WAIT_US);
            continue;
        }
        vxio_get(in, sh.in_ea, sh.in_size);
        if (decode()) {
            vxio_put(out, sh.out_ea, JPEG_OUT_SIZE);
            sh.good++;
        }
        sh.done = sh.asked;
        vxio_put(&sh.done, shared_ea + 128, 128);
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
