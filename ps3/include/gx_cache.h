// gxcache.c's setters of the registers that materials use. The original compares their arguments with those of the last
// call; these compare the register's word, and a material can be recorded through them (gx_put.h).
#include <gx_put.h>

static inline void SetTevColorIn(s32 stage, s32 a, s32 b, s32 c, s32 d)
{
    ps3_gx_put(PUT_BP, &gx->tevc[stage], 0xFFFF, (a & 15) << 12 | (b & 15) << 8 | (c & 15) << 4 | (d & 15));
}

static inline void SetTevAlphaIn(s32 stage, s32 a, s32 b, s32 c, s32 d)
{
    ps3_gx_put(PUT_BP, &gx->teva[stage], 0xFFF0, (a & 7) << 13 | (b & 7) << 10 | (c & 7) << 7 | (d & 7) << 4);
}

static inline u32 TevOp(s32 op, s32 bias, s32 scale, u8 clamp, s32 out)
{
    if (op > 1) {
        // A comparison: its kind is where the scale is, and the bias says so.
        scale = op >> 1;
        bias = 3;
    }
    return (bias & 3) << 16 | (op & 1) << 18 | (clamp & 1) << 19 | (scale & 3) << 20 | (out & 3) << 22;
}

static inline void SetTevColorOp(s32 stage, s32 op, s32 bias, s32 scale, u8 clamp, s32 out)
{
    ps3_gx_put(PUT_BP, &gx->tevc[stage], 0xFF0000, TevOp(op, bias, scale, clamp, out));
}

static inline void SetTevAlphaOp(s32 stage, s32 op, s32 bias, s32 scale, u8 clamp, s32 out)
{
    ps3_gx_put(PUT_BP, &gx->teva[stage], 0xFF0000, TevOp(op, bias, scale, clamp, out));
}

static inline void SetTevIndirect(s32 stage, s32 indStage, s32 format, s32 bias, s32 matrix, s32 wrapS, s32 wrapT,
                                  u8 addPrevious, u8 unmodifiedLod, s32 alpha)
{
    ps3_gx_put(PUT_BP, &ps3_gx_regs.ind[stage], ~0u,
               indStage | format << 2 | bias << 4 | alpha << 7 | matrix << 9 | wrapS << 13 | wrapT << 16 |
                   unmodifiedLod << 19 | addPrevious << 20 | (u32) (stage + 16) << 24);
}

void fn_800729B0(s32 index, s32 red, s32 green, s32 blue, s32 alpha)
{
    ps3_gx_put(PUT_BP, &gx->tevKsel[2 * index], 15, red | green << 2);
    ps3_gx_put(PUT_BP, &gx->tevKsel[2 * index + 1], 15, blue | alpha << 2);
}

void fn_80072AB0(s32 stage, s32 ras, s32 tex)
{
    ps3_gx_put(PUT_BP, &gx->teva[stage], 15, ras | tex << 2);
}

// The colour channel's number in the register, or 7 for none (GXSetTevOrder).
static inline u32 OrderColor(s32 color)
{
    static const u8 channel[10] = { 0, 1, 0, 1, 0, 1, 7, 5, 6, 0 };

    return color == 255 ? 7 : channel[color];
}

void fn_800734A8(s32 stage, s32 coord, s32 map, s32 color)
{
    u32 shift = (stage & 1) ? 12 : 0, bit = 1u << stage, enabled, v, *at = &gx->tref[stage / 2];
    bool texture = map != 255 && !(map & 0x100), has_coord = coord < 8;

    v = ((map & 0xFF) < 8 ? map & 7 : 0) | (has_coord ? coord : 0) << 3 | texture << 6 | OrderColor(color) << 7;
    if (ps3_material_recording) {
        ps3_material_order(stage, map, has_coord);
    } else {
        enabled = (gx->tevTcEnab & ~bit) | (has_coord ? bit : 0);
        if (((*at >> shift) & 0x3FF) != v || gx->texmapId[stage] != map || gx->tevTcEnab != enabled) {
            gx->dirtyState |= 1;
            PS3_MATERIAL_FORGET();
        }
        gx->texmapId[stage] = map;
        gx->tevTcEnab = enabled;
    }
    ps3_gx_put(PUT_ORDER, at, 0x3FFu << shift, v << shift);
}

void fn_800735C8(s32 stage, s32 select)
{
    u32 shift = (stage & 1) ? 14 : 4;

    ps3_gx_put(PUT_BP, &gx->tevKsel[stage >> 1], 31u << shift, (u32) select << shift);
}

void fn_80073620(s32 stage, s32 select)
{
    u32 shift = (stage & 1) ? 19 : 9;

    ps3_gx_put(PUT_BP, &gx->tevKsel[stage >> 1], 31u << shift, (u32) select << shift);
}

void fn_80073678(u8 count)
{
    ps3_gx_put(PUT_GENMODE, &gx->genMode, 0x3C00, ((count - 1) & 15) << 10);
}

void fn_800736C0(s32 index, GXStateColor color)
{
    u32 id = (0xE0u + 2 * index) << 24 | 0x800000;

    ps3_gx_put(PUT_BP, &ps3_gx_regs.konst[2 * index], ~0u, id | color.r | color.a << 12);
    ps3_gx_put(PUT_BP, &ps3_gx_regs.konst[2 * index + 1], ~0u, (id + 0x1000000) | color.b | color.g << 12);
}

void fn_80073778(void* object, s32 index)
{
    if (ps3_material_recording) {
        ps3_material_texture(index);
    } else {
        ps3_gx_texture(object, index);
    }
}

void fn_80073898(u8 count)
{
    ps3_gx_put(PUT_GENMODE, &gx->genMode, 0x70000, (count & 7) << 16);
}

// Rare, and what it depends on is no longer here.
void fn_800738E0(s32 stage, s32 coord, s32 map)
{
    GXSetIndTexOrder(stage, coord, map);
}

void fn_800745A4(u32 coord, s32 func, s32 source, u32 matrix, u8 normalize, u32 postMatrix)
{
    // The input's row, for positions, normals, binormals and tangents, then the eight texture coordinates.
    static const u8 rows[12] = { 0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    u32 v = (source < 4) << 2, at = coord < 4 ? 6 + 6 * coord : 6 * (coord - 4);

    if (func == 10) {
        v |= (source == 19 ? 2 : 3) << 4 | 2 << 7;
    } else {
        v |= (source < 12 ? rows[source] : source >= 19 ? 2 : 5) << 7;
        v |= func == 0 ? 2 : func == 1 ? 0 : 1 << 4 | ((source - 12) & 7) << 12 | ((func - 2) & 7) << 15;
    }
    ps3_gx_put(PUT_XF, &ps3_gx_regs.xf[0x40 + coord], ~0u, v);
    ps3_gx_put(PUT_XF, &ps3_gx_regs.xf[0x50 + coord], ~0u, ((postMatrix - 64) & 63) | (normalize & 1) << 8);
    ps3_gx_put(PUT_MATIDX, coord < 4 ? &gx->matIdxA : &gx->matIdxB, 63u << at, (matrix & 63) << at);
}

void fn_80074660(u8 count)
{
    ps3_gx_put(PUT_GENMODE, &gx->genMode, 15, count & 15);
    ps3_gx_put(PUT_XF, &ps3_gx_regs.xf[0x3F], ~0u, count);
}

void fn_80074788(u8 count)
{
    ps3_gx_put(PUT_GENMODE, &gx->genMode, 0x70, (count & 7) << 4);
    ps3_gx_put(PUT_XF, &ps3_gx_regs.xf[9], ~0u, count);
}

void fn_800747D0(u32 id, u8 enable, s32 ambient, s32 material, u32 lights, s32 diffuse, s32 attenuation)
{
    u32 v = (material & 1) | (enable & 1) << 1 | (lights & 15) << 2 | (ambient & 1) << 6 |
            (attenuation == 0 ? 0 : diffuse & 3) << 7 | (attenuation != 2) << 9 | (attenuation != 0) << 10 |
            ((lights >> 4) & 15) << 11;

    ps3_gx_put(PUT_XF, &ps3_gx_regs.xf[14 + (id & 3)], ~0u, v);
    if (id >= 4) {
        ps3_gx_put(PUT_XF, &ps3_gx_regs.xf[16 + (id & 3)], ~0u, v);
    }
}
