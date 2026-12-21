// The SDK's GX calls for the tests: prototypes for the game's GX library (decomp/src/dol/gx), whose headers have few,
// and the calls that the game's copy lacks because the game does not use them.
#ifndef PS3_TESTS_GX_API_H
#define PS3_TESTS_GX_API_H

#include <math.h>
#include <string.h>

#include <dolphin/gx.h>
#include <dolphin/gx/GXPriv.h>
#include <dolphin/GXVert.h>

#define GX_TRUE 1
#define GX_FALSE 0
#define GX_FOG_LIN 2
#define GX_TL_RGB565 1
enum { GX_TEV_ADD = 0, GX_TB_ZERO = 0, GX_CS_SCALE_1 = 0 };
enum { GX_CC_CPREV = 0, GX_CC_TEXC = 8, GX_CC_RASC = 10, GX_CC_KONST = 14, GX_CC_ZERO = 15 };
enum { GX_CA_APREV = 0, GX_CA_ZERO = 7 };

GXFifoObj* GXInit(void* base, u32 size);
void GXFlush(void);
void GXDrawDone(void);
void GXSetDrawSync(u16 token);
GXDrawSyncCallback GXSetDrawSyncCallback(GXDrawSyncCallback callback);
GXDrawDoneCallback GXSetDrawDoneCallback(GXDrawDoneCallback callback);
void GXGetGPStatus(GXBool* overhi, GXBool* underlow, GXBool* readIdle, GXBool* cmdIdle, GXBool* brkpt);
void GXBegin(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts);
void GXBeginDisplayList(void* list, u32 size);
u32 GXEndDisplayList(void);
void GXCallDisplayList(void* list, u32 nbytes);
void GXClearVtxDesc(void);
void GXSetVtxDesc(GXAttr attr, GXAttrType type);
void GXSetVtxAttrFmt(GXVtxFmt vtxfmt, GXAttr attr, GXCompCnt cnt, GXCompType type, u8 frac);
void GXSetArray(GXAttr attr, void* base_ptr, u8 stride);
void GXInvalidateVtxCache(void);
void GXInvalidateTexAll(void);
void GXLoadPosMtxImm(const f32 mtx[3][4], u32 id);
void GXLoadNrmMtxImm(const f32 mtx[3][4], u32 id);
void GXLoadTexMtxImm(const f32 mtx[3][4], u32 id, s32 type);
void GXLoadLightObjImm(void* light_obj, u32 light_id);
void GXSetCurrentMtx(u32 value);
void GXSetProjection(const f32 proj[4][4], GXProjectionType type);
void GXSetViewport(f32 left, f32 top, f32 width, f32 height, f32 near_z, f32 far_z);
void GXSetScissor(u32 left, u32 top, u32 width, u32 height);
void GXSetNumChans(u8 n);
void GXSetChanAmbColor(GXChannelID chan, GXColor color);
void GXSetChanMatColor(GXChannelID chan, GXColor color);
void GXSetChanCtrl(GXChannelID chan, GXBool enable, GXColorSrc amb_src, GXColorSrc mat_src, u32 light_mask,
                   GXDiffuseFn diff_fn, GXAttnFn attn_fn);
void GXSetNumTexGens(u8 n);
void GXSetTexCoordGen2(GXTexCoordID dst_coord, GXTexGenType func, GXTexGenSrc src_param, u32 mtx, GXBool normalize,
                       u32 pt_texmtx);
void GXInitTexObj(GXTexObj* obj, void* image_ptr, u16 width, u16 height, GXTexFmt format, GXTexWrapMode wrap_s,
                  GXTexWrapMode wrap_t, GXBool mipmap);
void GXInitTexObjLOD(GXTexObj* obj, GXTexFilter min_filt, GXTexFilter mag_filt, f32 min_lod, f32 max_lod,
                     f32 lod_bias, u8 bias_clamp, u8 do_edge_lod, GXAnisotropy max_aniso);
void GXLoadTexObj(GXTexObj* obj, GXTexMapID id);
void __GXFlushTextureState(void);
void GXSetNumTevStages(u8 n);
void GXSetTevOp(GXTevStageID stage, GXTevMode mode);
void GXSetTevOrder(GXTevStageID stage, GXTexCoordID coord, GXTexMapID map, GXChannelID color);
void GXSetTevColorIn(s32 stage, s32 a, s32 b, s32 c, s32 d);
void GXSetTevAlphaIn(s32 stage, s32 a, s32 b, s32 c, s32 d);
void GXSetTevColorOp(s32 stage, s32 op, s32 bias, s32 scale, u8 clamp, s32 out_reg);
void GXSetTevAlphaOp(s32 stage, s32 op, s32 bias, s32 scale, u8 clamp, s32 out_reg);
void GXSetTevColor(s32 id, GXColor color);
void GXSetTevKColor(s32 id, GXColor color);
void GXSetTevKColorSel(GXTevStageID stage, GXTevKColorSel sel);
void GXSetAlphaCompare(GXCompare comp0, u8 ref0, GXAlphaOp op, GXCompare comp1, u8 ref1);
void GXSetBlendMode(s32 type, s32 src_factor, s32 dst_factor, s32 op);
void GXSetZMode(u8 compare_enable, s32 func, u8 update_enable);
void GXSetZCompLoc(GXBool before_tex);
void GXSetColorUpdate(u8 enable);
void GXSetCullMode(GXCullMode mode);
void GXSetFog(GXFogType type, f32 startz, f32 endz, f32 nearz, f32 farz, GXColor color);
void GXSetCopyClear(GXColor color, u32 z);
void GXSetDispCopySrc(u16 left, u16 top, u16 wd, u16 ht);
void GXSetDispCopyDst(u16 wd, u16 ht);
u32 GXSetDispCopyYScale(f32 vscale);
void GXCopyDisp(void* dest, GXBool clear);
void GXSetTexCopySrc(u16 left, u16 top, u16 wd, u16 ht);
void GXSetTexCopyDst(u16 wd, u16 ht, GXTexFmt fmt, GXBool mipmap);
void GXCopyTex(void* dest, GXBool clear);

static inline void GXEnd(void) {}
static inline void GXColor1u32(u32 c) { GX_WRITE_U32(c); }
static inline void GXColor1x8(u8 i) { GX_WRITE_U8(i); }
static inline void GXMatrixIndex1u8(u8 i) { GX_WRITE_U8(i); }
static inline void GXNormal1x8(u8 i) { GX_WRITE_U8(i); }
static inline void GXPosition1x16(u16 i) { GX_WRITE_U16(i); }
static inline void GXNormal3f32(f32 x, f32 y, f32 z) { GXPosition3f32(x, y, z); }
static inline void GXTexCoord2s16(s16 s, s16 t) { GXTexCoord2u16((u16) s, (u16) t); }
static inline void GXPosition3s16(s16 x, s16 y, s16 z)
{
    GX_WRITE_U16(x);
    GX_WRITE_U16(y);
    GX_WRITE_U16(z);
}

static inline void GXSetTexCoordGen(GXTexCoordID dst, GXTexGenType func, GXTexGenSrc src, u32 mtx)
{
    GXSetTexCoordGen2(dst, func, src, mtx, GX_FALSE, 125);
}

static inline void GXPixModeSync(void)
{
    GX_WRITE_RAS_REG(gx->peCtrl);
}

static inline u16 GXReadDrawSync(void)
{
    return GX_GET_PE_REG(7);
}

static inline void GXLoadNrmMtxImm3x3(const f32 m[3][3], u32 id)
{
    GX_WRITE_U8(0x10);
    GX_WRITE_U32(0x80000 | (id * 3 + 0x400));
    __GXPipeCopy(m, 36);
}

// As GXLoadLightObjImm sends it.
typedef struct GXLightObj {
    u32 reserved[3];
    GXColor color;
    f32 a[3], k[3], pos[3], dir[3];
} GXLightObj;

extern GXRenderModeObj GXNtsc480IntDf;
void GXAdjustForOverscan(const GXRenderModeObj* in, GXRenderModeObj* out, u16 hor, u16 ver);
void GXSetCopyFilter(GXBool aa, const u8 sample_pattern[12][2], GXBool vf, const u8 vfilter[7]);

void GXInitLightPos(GXLightObj* l, f32 x, f32 y, f32 z);
f32 GXInitLightDir(GXLightObj* l, f32 x, f32 y, f32 z);

static inline void GXInitLightColor(GXLightObj* l, GXColor c) { l->color = c; }

static inline void GXInitLightAttn(GXLightObj* l, f32 a0, f32 a1, f32 a2, f32 k0, f32 k1, f32 k2)
{
    l->a[0] = a0, l->a[1] = a1, l->a[2] = a2;
    l->k[0] = k0, l->k[1] = k1, l->k[2] = k2;
}

// The half vector as the direction, and a far position. GXInitLightDir changes the sign.
static inline void GXInitSpecularDir(GXLightObj* l, f32 x, f32 y, f32 z)
{
    f32 hz = 1.0f - z, n = 1.0f / sqrtf(x * x + y * y + hz * hz);

    GXInitLightDir(l, x * n, y * n, -hz * n);
    GXInitLightPos(l, -x * 1048576.0f, -y * 1048576.0f, -z * 1048576.0f);
}

static inline void GXInitTlutObj(GXTlutObj* t, void* lut, u32 format, u16 entries)
{
    t->format = format << 10;
    t->address = 0x64000000 | GX_PHYS_ADDR(lut) >> 5;
    t->numEntries = entries;
}

static inline void GXLoadTlut(GXTlutObj* t, u32 name)
{
    GXTlutRegion* r = gx->tlutRegionCallback(name);

    __GXFlushTextureState();
    GX_WRITE_RAS_REG(t->address);
    GX_WRITE_RAS_REG(r->unk0);
    __GXFlushTextureState();
    r->tlutObj = *t;
    r->tlutObj.format = (t->format & ~0x3FFu) | (r->unk0 & 0x3FF);
}

static inline void GXInitTexObjCI(GXTexObj* obj, void* image, u16 w, u16 h, GXTexFmt format, GXTexWrapMode wrap_s,
                                  GXTexWrapMode wrap_t, GXBool mipmap, u32 tlut)
{
    GXInitTexObj(obj, image, w, h, format, wrap_s, wrap_t, mipmap);
    obj->texture_flags &= ~2;
    obj->tlut_name = tlut;
}

#endif
