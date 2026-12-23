// Between avmaterial.c, which has the original's material setup, and material.c, which records and replays it.
#ifndef PS3_GX_MATERIAL_H
#define PS3_GX_MATERIAL_H

#include <stdbool.h>

#include <dol/av_material.h>

// What a material needs that depends on the model and not only on the material: loaded once for a model.
enum {
    NEED_NORMAL = 1,    // the normal matrix
    NEED_SPHERE = 2,    // the sphere map's matrix
    NEED_HIGHLIGHT = 4, // the highlight's colour, texture and matrices
};

extern bool ps3_material_recording; // also in gx_put.h, whose GXTexObj avmaterial.c cannot have

// avmaterial.c. The setup leaves out what depends on more than the material while ps3_material_recording holds.
void av_material_setup(AvMaterial* material, AvTexture* textures);
void av_material_needs(AvTevState* tev, u32 needs);
void av_material_own_color(AvMaterial* material);

// GXTransform.c: GXLoadTexMtxImm of the matrix that the unused slots have, always the same one, for the slots of 3 rows
// from 30 to 57. Forget it before it changes.
void ps3_gx_default_matrix(const f32 matrix[3][4], u32 id);
void ps3_gx_default_forget(void);

// material.c, from the setup.
void ps3_material_need(u32 needs);
void ps3_material_normals(bool tangents);

#endif
