// The game's materials as the GX registers they set. The original turns a material into TEV stages at each draw, through
// two layers that then find most registers unchanged. Here av_material_setup runs once for a material, with gx_put.h
// recording the registers instead of writing them. The next times compare those registers' words, and write what differs.
//
// The key has all that the setup reads, so a material that the game changes, or another one in its memory, is recorded
// again. Many materials set the same registers: these share one program.
#include <stdbool.h>
#include <string.h>

#include <dolphin/os.h>
#include <gx_material.h>
#include <gx_put.h>
#ifdef GX_MATERIAL_CHECK
extern void ps3_log(const char* format, ...);
#endif

#define BINDING_BITS 12 // a race has about 1100, some with two modes
#define BINDINGS (1 << BINDING_BITS)
#define PROGRAMS 256
#define PUTS 48
#define STAGES 16
#define LAYERS 3

typedef struct Put {
    u32* at;
    u32 mask, value;
} Put;

typedef struct Program {
    u16 end[PUT_KINDS]; // where each kind's puts end in put[]
    u8 stages, textures, needs;
    bool normals, tangents; // the normal's vertex format: 0, 10 or 0, 25
    u8 lighting;
    u16 coords, coord_mask; // tevTcEnab's bits
    s32 multiply_stage;
    AvColorInput color;
    AvAlphaInput alpha;
    u8 map[STAGES];        // each stage's texmapId
    u8 texture_map[LAYERS];
    Put put[PUTS];
} Program;

typedef struct Binding {
    const AvMaterial* material;
    u32 mode, flags, count;
    u32 indices[2];
    struct {
        u32 flags, blend;
        const u32* object;
    } layer[LAYERS];
    const Program* program;
} Binding;
_Static_assert(sizeof(Binding) == 64, "two to a cache line");

extern AvMaterialState lbl_801A3220;
extern s32 lbl_801A6D88, lbl_801A6D84, lbl_801A6D74, lbl_801A6D64, lbl_801A6D58, lbl_801A6D44;
extern AvMaterialCallback lbl_801A6D40;
void fn_80072168(u32 enable);
void fn_800775EC(AvMaterial* material);
void fn_80075080(AvMaterial* material);
void fn_80075C78(AvMaterial* material);
void fn_8007264C(u32 format, s32 attr, s32 count, s32 type, u8 fractional_bits);

bool ps3_material_recording;

static Binding bindings[BINDINGS] __attribute__((aligned(128)));
static Program programs[PROGRAMS];
static u32 nprograms;

// The program being recorded; its puts by kind.
static Program rec;
static Put rec_put[PUT_KINDS][PUTS];
static u32 rec_puts[PUT_KINDS];
static bool rec_full;

void ps3_material_put(Ps3GxPut kind, u32* at, u32 mask, u32 value)
{
    Put* p = rec_put[kind];
    u32 i, n = rec_puts[kind];

    for (i = 0; i < n && p[i].at != at; i++) {
    }
    if (i == PUTS) {
        rec_full = true;
        return;
    }
    if (i == n) {
        rec_puts[kind]++;
        p[i] = (Put) { at, 0, 0 };
    }
    p[i].value = (p[i].value & ~mask) | value;
    p[i].mask |= mask;
}

void ps3_material_order(u32 stage, u32 map, bool coord)
{
    u16 bit = (u16) (1u << stage);

    rec.map[stage] = (u8) map;
    rec.stages = stage >= rec.stages ? (u8) (stage + 1) : rec.stages;
    rec.coord_mask |= bit;
    rec.coords = (u16) ((rec.coords & ~bit) | (coord ? bit : 0));
}

void ps3_material_texture(u32 map)
{
    if (rec.textures == LAYERS) {
        rec_full = true;
    } else {
        rec.texture_map[rec.textures++] = (u8) map;
    }
}

void ps3_material_need(u32 needs)
{
    rec.needs |= needs;
}

void ps3_material_normals(bool tangents)
{
    rec.normals = true;
    rec.tangents = tangents;
}

// NULL when the material does not fit a program.
static const Program* record(AvMaterial* material, AvTexture* textures)
{
    AvMaterialState* s = &lbl_801A3220;
    AvMaterialState before = *s;
    u32 i, k, n = 0;

    memset(&rec, 0, sizeof(rec));
    memset(rec_puts, 0, sizeof(rec_puts));
    rec_full = false;
    // As after another model: nothing is known to be set.
    s->lighting = 0;
    s->color = AV_COLOR_ZERO;
    s->alpha = AV_ALPHA_ZERO;
    s->multiplyStage = s->addStage = 16;
    s->textureCount = -1;
    memset(s->layerFlags, 0xFF, sizeof(s->layerFlags));
    memset(s->layerTexture, 0xFF, sizeof(s->layerTexture));
    ps3_material_recording = true;
    av_material_setup(material, textures);
    ps3_material_recording = false;
    rec.lighting = s->lighting;
    rec.multiply_stage = s->multiplyStage;
    rec.color = s->color;
    rec.alpha = s->alpha;
    *s = before;
    for (k = 0; k < PUT_KINDS; k++) {
        if (n + rec_puts[k] > PUTS) {
            return NULL;
        }
        memcpy(&rec.put[n], rec_put[k], rec_puts[k] * sizeof(Put));
        n += rec_puts[k];
        rec.end[k] = (u16) n;
    }
    if (rec_full) {
        return NULL;
    }
    for (i = 0; i < nprograms; i++) {
        if (memcmp(&programs[i], &rec, sizeof(rec)) == 0) {
            return &programs[i];
        }
    }
    if (nprograms == PROGRAMS) {
        memset(bindings, 0, sizeof(bindings));
        nprograms = 0;
        ps3_material_last = NULL;
    }
    programs[nprograms] = rec;
    return &programs[nprograms++];
}

static inline void run_puts(Ps3GxPut kind, const Put* p, const Put* end)
{
    for (; p != end; p++) {
        u32 was = *p->at, v = (was & ~p->mask) | p->value;

        if (v != was) {
            ps3_gx_store(kind, p->at, v);
        }
    }
}

static void replay(const Program* p, const Binding* b)
{
    AvMaterialState* s = &lbl_801A3220;
    const u16* end = p->end;
    u32 i, differs = 0;

    if (p->normals) {
        fn_8007264C(0, p->tangents ? 25 : 10, p->tangents, 4, 0);
    }
    if (p->needs != 0) {
        av_material_needs(NULL, p->needs);
    }
    for (i = 0; i < p->textures; i++) {
        ps3_gx_texture(b->layer[i].object, p->texture_map[i]);
    }
#ifdef GX_MATERIAL_CHECK
    // Check build: what the last material's program set is still there.
    if (ps3_material_last == p) {
        static u32 checks, errors;

        for (i = 0; i < p->end[PUT_KINDS - 1]; i++) {
            differs |= (*p->put[i].at & p->put[i].mask) ^ p->put[i].value;
        }
        for (i = 0; i < p->stages; i++) {
            differs |= gx->texmapId[i] ^ p->map[i];
        }
        differs |= (gx->tevTcEnab & p->coord_mask) ^ p->coords;
        if (differs != 0 && errors++ < 20) {
            ps3_log("material check: %u differs\n", checks);
        }
        if (++checks % 50000 == 0) {
            ps3_log("material check: %u kept, %u differ\n", checks, errors);
        }
        differs = 0;
    }
#endif
    // More than half of the materials set what the one before did.
    if (ps3_material_last != p) {
        for (i = 0; i < p->stages; i++) {
            differs |= gx->texmapId[i] ^ p->map[i];
            gx->texmapId[i] = p->map[i];
        }
        i = (gx->tevTcEnab & ~p->coord_mask) | p->coords;
        differs |= gx->tevTcEnab ^ i;
        gx->tevTcEnab = i;
        gx->dirtyState |= differs != 0;
        run_puts(PUT_BP, p->put, &p->put[end[PUT_BP]]);
        run_puts(PUT_ORDER, &p->put[end[PUT_BP]], &p->put[end[PUT_ORDER]]);
        run_puts(PUT_XF, &p->put[end[PUT_ORDER]], &p->put[end[PUT_XF]]);
        run_puts(PUT_MATIDX, &p->put[end[PUT_XF]], &p->put[end[PUT_MATIDX]]);
        run_puts(PUT_GENMODE, &p->put[end[PUT_MATIDX]], &p->put[end[PUT_GENMODE]]);
        ps3_material_last = p;
    }
    s->lighting = p->lighting;
    s->multiplyStage = p->multiply_stage;
    s->color = p->color;
    s->alpha = p->alpha;
    // av_material_setup is to load these again.
    memset(s->layerTexture, 0xFF, sizeof(s->layerTexture));
}

// False when b is not for this material as it is now.
static inline bool bound(const Binding* b, const AvMaterial* material, const AvTexture* textures, u32 mode)
{
    const u32* indices = (const u32*) &material->unk_14;
    u32 count = material->textureCount, i, differs;

    differs = ((u32) b->material ^ (u32) material) | (b->mode ^ mode) | (b->flags ^ material->flags) |
              (b->count ^ count) | (b->indices[0] ^ indices[0]) | (b->indices[1] ^ indices[1]);
    if (differs != 0) {
        return false;
    }
    for (i = 0; i < count; i++) {
        const AvTexture* t = &textures[material->textures[i]];

        differs |= (b->layer[i].flags ^ t->flags) | (b->layer[i].blend ^ ((t->blend & 0x3FF) | (u32) t->strength << 24)) |
                   ((u32) b->layer[i].object ^ (u32) t->object);
    }
    return differs == 0;
}

static void __attribute__((noinline)) bind(Binding* b, AvMaterial* material, AvTexture* textures, u32 mode)
{
    const u32* indices = (const u32*) &material->unk_14;
    Binding key;
    u32 i;

    memset(&key, 0, sizeof(key));
    key.material = material;
    key.mode = mode;
    key.flags = material->flags;
    key.count = material->textureCount;
    key.indices[0] = indices[0];
    key.indices[1] = indices[1];
    for (i = 0; i < key.count; i++) {
        const AvTexture* t = &textures[material->textures[i]];

        key.layer[i].flags = t->flags;
        key.layer[i].blend = (t->blend & 0x3FF) | (u32) t->strength << 24;
        key.layer[i].object = t->object;
    }
    key.program = record(material, textures);
    *b = key;
}

void fn_80075908(AvMaterial* material, AvTexture* textures)
{
    u32 flags = material->flags, mode;
    Binding* b;

    // Rare: a callback adds stages, a distortion with matrices of its own, and two colour scales at once, where the
    // original has the first one's stage wrong.
    if (lbl_801A6D40 != NULL || (flags & 0x200) || (lbl_801A6D88 != 0 && lbl_801A6D84 != 0) ||
        material->textureCount > LAYERS) {
        av_material_setup(material, textures);
        return;
    }
    mode = (u32) lbl_801A6D74 << 8 | (lbl_801A6D88 != 0) | (lbl_801A6D84 != 0) << 1 | (lbl_801A6D58 != 0) << 2 |
           (lbl_801A6D44 != 0) << 3 | (lbl_801A6D64 != 0) << 4 | (lbl_8019F130[3] == 1.0f) << 5;
    // Two places for each: the second has the one that the first had before.
    b = &bindings[(((u32) material >> 5) + mode * 0x10001u) * 0x9E3779B1u >> (33 - BINDING_BITS) << 1];
    if (!bound(b, material, textures, mode)) {
        if (bound(b + 1, material, textures, mode)) {
            b++;
        } else {
            b[1] = b[0];
            bind(b, material, textures, mode);
        }
    }
    if (b->program == NULL) {
        av_material_setup(material, textures);
        return;
    }
    fn_800775EC(material);
    if (flags & 1) {
        av_material_own_color(material);
    } else {
        fn_80075080(material);
    }
    fn_80072168(((flags >> 2) & 1) ^ 1);
    replay(b->program, b);
    fn_80075C78(material);
    lbl_801A3220.first = 0;
    lbl_801A3220.textureCount = (flags & 0x80) ? 0 : (s8) material->textureCount;
}
