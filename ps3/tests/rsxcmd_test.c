// Host test (qemu-ppc64): gx/rsxcmd.h writes the same words as librsx itself, which this test links.
#include <stdio.h>
#include <string.h>

#include <rsx/rsx.h>

#include "../gx/rsxcmd.h"

#define WORDS 16384

static u32 lib[WORDS] __attribute__((aligned(128))), own[WORDS] __attribute__((aligned(128)));
static gcmContextData context;
static u32 seed = 1, failures, cases;

// commands.o is linked without the rest of librsx; what this test calls of it needs none of these.
u32 __rsxGetMatrixRow;
u32 __rsxParamShape;
const u32* rsxFragmentProgramGetConstOffsets(const rsxFragmentProgram* fp, const rsxProgramConst* param, u32* count)
{
    return NULL;
}

static u32 rnd(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed ^ seed >> 15;
}

static gcmContextData* begin(void)
{
    memset(lib, 0xA5, sizeof(lib));
    memset(own, 0xA5, sizeof(own));
    context.begin = context.current = lib;
    context.end = lib + WORDS;
    return &context;
}

static void compare(const char* name, CmdPtr end, u32 reserved)
{
    u32 n = (u32) (context.current - lib);

    cases++;
    if ((u32) (end - own) != n || n > reserved || memcmp(lib, own, sizeof(lib)) != 0) {
        if (failures++ < 20) {
            printf("FAIL %s: %u words, librsx %u, reserved %u\n", name, (u32) (end - own), n, reserved);
        }
    }
}

int main(void)
{
    static f32 constants[128 * 4] __attribute__((aligned(16)));
    u32 i, k;

    for (i = 0; i < sizeof(constants) / 4; i++) {
        ((u32*) constants)[i] = rnd();
    }
    for (k = 0; k < 20000; k++) {
        u32 unit = rnd() % 16, a = rnd(), b = rnd(), c = rnd(), d = rnd();
        gcmContextData* ctx = begin();
        gcmTexture g;
        rsxVertexProgram vp;
        rsxFragmentProgram fp;
        CmdPtr p;

        memset(&g, 0, sizeof(g));
        g.format = (u8) a;
        g.mipmap = (u8) (1 + b % 13);
        g.dimension = GCM_TEXTURE_DIMS_2D;
        g.cubemap = GCM_FALSE;
        g.remap = c;
        g.width = (u16) (1 + d % 4096);
        g.height = (u16) (1 + (d >> 16) % 4096);
        g.depth = 1;
        g.location = (c >> 31) ? GCM_LOCATION_CELL : GCM_LOCATION_RSX;
        g.pitch = (a >> 8) & 0xFFFF;
        g.offset = b & 0x0FFFFF80;
        rsxLoadTexture(ctx, (u8) unit, &g);
        rsxTextureControl(ctx, (u8) unit, a & 1, (u16) (b & 0xFFF), (u16) (c & 0xFFF), (u8) (d >> 29));
        rsxTextureFilter(ctx, (u8) unit, (u16) (d & 0x1FFF), (u8) (1 + a % 6), (u8) (1 + b % 2),
                         GCM_TEXTURE_CONVOLUTION_QUINCUNX);
        rsxTextureWrapMode(ctx, (u8) unit, (u8) (1 + a % 3), (u8) (1 + b % 3), GCM_TEXTURE_CLAMP_TO_EDGE, 0,
                           GCM_TEXTURE_ZFUNC_LESS, 0);
        p = cmd_texture(own, unit, g.offset, g.location, g.format, g.mipmap, g.remap, g.width, g.height, g.pitch);
        p = cmd_texture_control(p, unit, a & 1, b & 0xFFF, c & 0xFFF, d >> 29);
        p = cmd_texture_filter(p, unit, d & 0x1FFF, 1 + a % 6, 1 + b % 2);
        p = cmd_texture_wrap(p, unit, 1 + a % 3, 1 + b % 3);
        compare("texture", p, CMD_TEXTURE_WORDS + 6);

        ctx = begin();
        i = 1 + a % 64;
        rsxLoadVertexProgramParameterBlock(ctx, b % 400, i, constants + c % 64 * 4);
        compare("constants", cmd_vp_constants(own, b % 400, i, constants + c % 64 * 4), cmd_vp_constants_words(i));

        ctx = begin();
        memset(&vp, 0, sizeof(vp));
        vp.program.vertex.registerCount = (u8) (a % 48);
        vp.program.vertex.instructionSlot = (u16) (b % 512);
        vp.program.vertex.inputMask = c & 0xFFFF;
        vp.program.vertex.outputMask = d;
        rsxLoadVertexProgramBlock(ctx, &vp, NULL);
        compare("vertex program", cmd_vertex_program(own, b % 512, c & 0xFFFF, d, a % 48), CMD_VP_WORDS);

        ctx = begin();
        memset(&fp, 0, sizeof(fp));
        i = a & (a >> 16) & 0xFFFF;
        fp.program.fragment.registerCount = (u8) (b % 48);
        fp.program.fragment.flags = ((c & 1) ? RSX_SHADER_FP_DEPTH : 0) | ((c & 2) ? RSX_SHADER_FP_KILL : 0);
        fp.program.fragment.texCoordsInputMask = (u16) i;
        fp.program.fragment.texCoords2D = (u16) (i & ~d);
        fp.program.fragment.texCoordsCentroid = (u16) (i & d);
        rsxLoadFragmentProgramLocation(ctx, &fp, d & 0x0FFFFF80, GCM_LOCATION_RSX);
        compare("fragment program", cmd_fragment_program(own, d & 0x0FFFFF80, b % 48, i, i & d, c & 1, false, c & 2),
                CMD_FP_WORDS);

        ctx = begin();
        // Counts around the batches' sizes, and offsets anywhere in 128 bytes.
        i = k % 4 == 0 ? 1 + a % 0x7FF00 : k % 4 == 1 ? (1 + a % 8) * 256 + c % 130 : 1 + a % 700;
        rsxInvalidateVertexCache(ctx);
        rsxDrawIndexArray(ctx, (u8) (1 + b % 8), d & 0x0FFFFFFE, i, GCM_INDEX_TYPE_16B, c & 1);
        compare("draw", cmd_draw_indexed(own, 1 + b % 8, d & 0x0FFFFFFE, i, c & 1), cmd_draw_indexed_words(i));

        ctx = begin();
        rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
        rsxSetScissor(ctx, (u16) a, (u16) (a >> 16), (u16) b, (u16) (b >> 16));
        rsxSetDepthTestEnable(ctx, a & 1);
        rsxSetDepthFunc(ctx, c);
        rsxSetDepthWriteEnable(ctx, b & 1);
        rsxSetDepthBounds(ctx, (f32) (a & 0xFFFF) / 65536.0f, (f32) (b & 0xFFFF) / 65536.0f);
        rsxSetDepthBoundsTestEnable(ctx, d & 1);
        rsxSetBlendEnable(ctx, c & 1);
        rsxSetBlendFunc(ctx, (u16) a, (u16) b, (u16) c, (u16) d);
        rsxSetBlendEquation(ctx, (u16) d, (u16) a);
        rsxSetBlendColor(ctx, c, d);
        rsxSetAlphaTestEnable(ctx, d & 1);
        rsxSetAlphaFunc(ctx, b, c & 0xFF);
        rsxSetColorMask(ctx, a);
        p = cmd_1(own, NV40TCL_TEX_CACHE_CTL, GCM_INVALIDATE_TEXTURE);
        p = cmd_scissor(p, a & 0xFFFF, a >> 16, b & 0xFFFF, b >> 16);
        p = cmd_depth(p, a & 1, c, b & 1);
        p = cmd_depth_bounds(p, d & 1, (f32) (a & 0xFFFF) / 65536.0f, (f32) (b & 0xFFFF) / 65536.0f);
        p = cmd_1(p, NV40TCL_BLEND_ENABLE, c & 1);
        p = cmd_blend_func(p, a & 0xFFFF, b & 0xFFFF, c & 0xFFFF, d & 0xFFFF);
        p = cmd_blend_equation(p, d & 0xFFFF, a & 0xFFFF);
        p = cmd_blend_color(p, c, d);
        p = cmd_1(p, NV40TCL_ALPHA_TEST_ENABLE, d & 1);
        p = cmd_2(p, NV40TCL_ALPHA_TEST_FUNC, b, c & 0xFF);
        p = cmd_1(p, NV40TCL_COLOR_MASK, a);
        compare("state", p, 64);
    }
    printf("rsxcmd_test: %u comparisons with librsx, %u failures\n", cases, failures);
    return failures != 0;
}
