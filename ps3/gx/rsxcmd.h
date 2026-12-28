// The RSX commands that rsxdev_cell.c sends many times a picture, as librsx (PSL1GHT) writes them, word for word
// (tests/rsxcmd_test.c compares the two). Each librsx call has a stack frame, its own check for space and its own update
// of the context's pointer. Here the caller reserves once for several commands, and p stays in a register. Each function
// returns the next p.
#ifndef PS3_GX_RSXCMD_H
#define PS3_GX_RSXCMD_H

#include <rsx/nv40.h>
#include <rsx/rsx.h>

// volatile: GCC may not join two words into one store, which would be unaligned as often as not.
typedef volatile u32* CmdPtr;

#define CMD_METHOD(method, count) ((u32) (count) << 18 | (method))
#define CMD_NO_INCREMENT 0x40000000u

static inline CmdPtr cmd_1(CmdPtr p, u32 method, u32 a)
{
    p[0] = CMD_METHOD(method, 1);
    p[1] = a;
    return p + 2;
}

static inline CmdPtr cmd_2(CmdPtr p, u32 method, u32 a, u32 b)
{
    p[0] = CMD_METHOD(method, 2);
    p[1] = a;
    p[2] = b;
    return p + 3;
}

static inline CmdPtr cmd_scissor(CmdPtr p, u32 x, u32 y, u32 w, u32 h)
{
    return cmd_2(p, NV40TCL_SCISSOR_HORIZ, w << 16 | x, h << 16 | y);
}

#define CMD_DEPTH_WORDS 6
static inline CmdPtr cmd_depth(CmdPtr p, u32 test, u32 func, u32 write)
{
    p = cmd_1(p, NV40TCL_DEPTH_TEST_ENABLE, test);
    p = cmd_1(p, NV40TCL_DEPTH_FUNC, func);
    return cmd_1(p, NV40TCL_DEPTH_WRITE_ENABLE, write);
}

// rsxSetDepthBoundsTestEnable and rsxSetDepthBounds: only pixels where the depth in memory is in the range.
#define CMD_DEPTH_BOUNDS_WORDS 5
static inline CmdPtr cmd_depth_bounds(CmdPtr p, u32 on, f32 min, f32 max)
{
    union {
        f32 f;
        u32 u;
    } lo = { min }, hi = { max };

    p = cmd_2(p, NV40TCL_DEPTH_BOUNDS_MIN, lo.u, hi.u);
    return cmd_1(p, NV40TCL_DEPTH_BOUNDS_TEST_ENABLE, on);
}

static inline CmdPtr cmd_blend_func(CmdPtr p, u32 src, u32 dst, u32 src_alpha, u32 dst_alpha)
{
    return cmd_2(p, NV40TCL_BLEND_FUNC_SRC, src_alpha << 16 | src, dst_alpha << 16 | dst);
}

static inline CmdPtr cmd_blend_equation(CmdPtr p, u32 color, u32 alpha)
{
    return cmd_1(p, NV40TCL_BLEND_EQUATION, alpha << 16 | color);
}

static inline CmdPtr cmd_blend_color(CmdPtr p, u32 color0, u32 color1)
{
    p = cmd_1(p, NV40TCL_BLEND_COLOR, color0);
    return cmd_1(p, NV40TCL_BLEND_COLOR2, color1);
}

// rsxLoadTexture, without its four constant fields: a 2D texture of depth 1. location: GCM_LOCATION_*.
#define CMD_TEXTURE_WORDS 9
static inline CmdPtr cmd_texture(CmdPtr p, u32 unit, u32 offset, u32 location, u32 format, u32 levels, u32 remap,
                                 u32 width, u32 height, u32 pitch)
{
    p = cmd_2(p, NV40TCL_TEX_OFFSET(unit), offset,
              (location + 1) | GCM_TEXTURE_DIMS_2D << NV40TCL_TEX_FORMAT_DIMS_SHIFT |
                  format << NV40TCL_TEX_FORMAT_FORMAT_SHIFT | levels << NV40TCL_TEX_FORMAT_MIPMAP_COUNT_SHIFT |
                  NV40TCL_TEX_FORMAT_NO_BORDER | 0x8000);
    p = cmd_1(p, NV40TCL_TEX_SWIZZLE(unit), remap);
    p = cmd_1(p, NV40TCL_TEX_SIZE0(unit), width << NV40TCL_TEX_SIZE0_W_SHIFT | height);
    return cmd_1(p, NV40TCL_TEX_SIZE1(unit), 1u << NV40TCL_TEX_SIZE1_DEPTH_SHIFT | pitch);
}

// rsxTextureControl. aniso: GCM_TEXTURE_MAX_ANISO_*.
static inline CmdPtr cmd_texture_control(CmdPtr p, u32 unit, u32 enable, u32 min_lod, u32 max_lod, u32 aniso)
{
    return cmd_1(p, NV40TCL_TEX_ENABLE(unit),
                 enable << NV40TCL_TEX_ENABLE_SHIFT | min_lod << NV40TCL_TEX_MINLOD_SHIFT |
                     max_lod << NV40TCL_TEX_MAXLOD_SHIFT | aniso << NV40TCL_TEX_MAXANISO_SHIFT);
}

// rsxTextureFilter with the quincunx convolution.
static inline CmdPtr cmd_texture_filter(CmdPtr p, u32 unit, u32 bias, u32 min, u32 mag)
{
    return cmd_1(p, NV40TCL_TEX_FILTER(unit),
                 mag << NV40TCL_TEX_FILTER_MAG_SHIFT | min << NV40TCL_TEX_FILTER_MIN_SHIFT |
                     GCM_TEXTURE_CONVOLUTION_QUINCUNX << NV40TCL_TEX_FILTER_CONV_SHIFT | (bias & 0x1FFF));
}

// rsxTextureWrapMode: R clamped to the edge, no remap or gamma, the depth compare "less".
static inline CmdPtr cmd_texture_wrap(CmdPtr p, u32 unit, u32 s, u32 t)
{
    return cmd_1(p, NV40TCL_TEX_WRAP(unit),
                 s << NV40TCL_TEX_WRAP_S_SHIFT | t << NV40TCL_TEX_WRAP_T_SHIFT |
                     GCM_TEXTURE_CLAMP_TO_EDGE << NV40TCL_TEX_WRAP_R_SHIFT |
                     GCM_TEXTURE_ZFUNC_LESS << NV40TCL_TEX_ZFUNC_SHIFT);
}

// The RSX adds this to every vertex attribute's offset. PSL1GHT has no name for it (docs/PSL1GHT-fixes.md, 18).
#define CMD_VERTEX_BASE_OFFSET 0x1738

// rsxLoadVertexProgramParameterBlock: 32 words at most per method.
static inline u32 cmd_vp_constants_words(u32 count)
{
    return count * 4 + (count + 7) / 8 * 2;
}

static inline CmdPtr cmd_vp_constants(CmdPtr p, u32 first, u32 count, const f32* v)
{
    const u32* s = (const u32*) v;

    while (count != 0) {
        u32 n = count < 8 ? count : 8, i;

        p[0] = CMD_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, n * 4 + 1);
        p[1] = first;
        p += 2;
        first += n;
        count -= n;
        for (i = 0; i < n; i++) {
            u32 a = s[0], b = s[1], c = s[2], d = s[3];

            s += 4;
            p[0] = a;
            p[1] = b;
            p[2] = c;
            p[3] = d;
            p += 4;
        }
    }
    return p;
}

// rsxLoadVertexProgramBlock of a program that is loaded already.
#define CMD_VP_WORDS 9
static inline CmdPtr cmd_vertex_program(CmdPtr p, u32 start, u32 inputs, u32 outputs, u32 regs)
{
    p = cmd_2(p, NV40TCL_VP_UPLOAD_FROM_ID, start, start);
    p = cmd_1(p, NV40TCL_VP_ATTRIB_EN, inputs);
    p = cmd_1(p, NV40TCL_VP_RESULT_EN, outputs | GCM_ATTRIB_OUTPUT_MASK_POINTSIZE);
    return cmd_1(p, NV40TCL_TRANSFORM_TIMEOUT, regs <= 32 ? 0x0020FFFF : 0x0030FFFF);
}

// rsxLoadFragmentProgramLocation of a program in local memory. half: its colour is H0, else R0. texcoords4 is its
// texCoordsCentroid.
#define CMD_FP_WORDS (4 + 2 * 16)
static inline CmdPtr cmd_fragment_program(CmdPtr p, u32 offset, u32 regs, u32 texcoords, u32 texcoords4, bool depth,
                                          bool half, bool kill)
{
    u32 left;

    p = cmd_1(p, NV40TCL_FP_ADDRESS, (GCM_LOCATION_RSX + 1) | (offset & 0x1FFFFFFF));
    for (left = texcoords; left != 0; left &= left - 1) {
        u32 i = (u32) __builtin_ctz(left), wide = (texcoords4 >> i) & 1;

        p = cmd_1(p, NV40TCL_TEX_COORD_CONTROL(i), wide ? 1u << 4 : 1);
    }
    return cmd_1(p, NV40TCL_FP_CONTROL,
                 (half ? 0 : 0x40) | (depth ? 0xE : 0) | (kill ? NV40TCL_FP_CONTROL_KIL : 0) | (regs > 2 ? regs : 2) << NV40TCL_FP_CONTROL_TEMP_COUNT_SHIFT | 1u << 10);
}

// rsxInvalidateVertexCache, then rsxDrawIndexArray of 16-bit indices; count is 1 to CMD_DRAW_INDICES.
#define CMD_DRAW_INDICES 0x7FF00
static inline u32 cmd_draw_indexed_words(u32 count)
{
    return 8 + 9 + 1 + ((count + 0xFF) >> 8) + 2;
}

static inline CmdPtr cmd_draw_indexed(CmdPtr p, u32 prim, u32 offset, u32 count, u32 location)
{
    // The indices up to the next 128 bytes are a batch of their own.
    u32 lead = (0u - offset & 127) >> 1, start = 0, batches;

    p = cmd_1(p, NV40TCL_VTX_CACHE_INVALIDATE2, 0);
    p = cmd_1(p, NV40TCL_VTX_CACHE_INVALIDATE, 0);
    p = cmd_1(p, NV40TCL_VTX_CACHE_INVALIDATE, 0);
    p = cmd_1(p, NV40TCL_VTX_CACHE_INVALIDATE, 0);
    p = cmd_1(p, NV40TCL_VTX_CACHE_INVALIDATE, 0);
    p = cmd_2(p, NV40TCL_VB_INDEX_BATCH_OFFSET, offset, GCM_INDEX_TYPE_16B << 4 | location);
    p = cmd_1(p, NV40TCL_BEGIN_END, prim);
    if (lead != 0 && lead < count) {
        p = cmd_1(p, NV40TCL_VB_INDEX_BATCH_DRAW, (lead - 1) << 24);
        start = lead;
        count -= lead;
    }
    batches = (count + 0xFF) >> 8;
    *p++ = CMD_METHOD(NV40TCL_VB_INDEX_BATCH_DRAW, batches) | CMD_NO_INCREMENT;
    for (; count > 0x100; count -= 0x100, start += 0x100) {
        *p++ = 0xFF000000 | start;
    }
    *p++ = (count - 1) << 24 | start;
    return cmd_1(p, NV40TCL_BEGIN_END, NV40TCL_BEGIN_END_STOP);
}

#endif
