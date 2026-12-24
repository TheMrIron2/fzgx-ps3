// Quads of a texture with parts of an alpha of 0, where such pixels change nothing: which parts of the quad to draw.
#ifndef PS3_GX_CUT_H
#define PS3_GX_CUT_H

#include <stdbool.h>

#include <dolphin/types.h>

// A map of a texture: CUT_CELLS x CUT_CELLS cells. Bit x of cells[y] is set where a linear filter mixes in a
// texel with an alpha above 0 somewhere in the cell.
#define CUT_CELLS 16

// The map of a texture as tex_convert made it, from its first two levels: for draws that read no others.
// False when no cell is clear, or the kind has no alpha.
bool cut_map(u16 cells[CUT_CELLS], const void* texels, u32 kind, u32 pitch, u32 w, u32 h, u32 levels);

// A part of a quad, in fractions of it: x0 to x1 across, y0 to y1 down.
typedef struct CutRect {
    float x0, y0, x1, y1;
} CutRect;
#define CUT_RECTS 48
// The parts of a quad that are not clear; they do not overlap, and those that touch have the same edge. s and t: the texcoord at the
// quad's two sides, wrap: DEV_WRAP_* of each, pixels: the quad's size on the screen. Parts that are clear stay where the vertices to
// leave them out cost more. *share: the part of the area drawn. -1 when it cannot be told or there are too many.
#define CUT_VERTEX 64.0f // pixels that the RSX and the PPE could do for one more vertex, about
int cut_quad(const u16 cells[CUT_CELLS], const u8 wrap[2], const float s[2], const float t[2], float pixels, CutRect out[CUT_RECTS],
             float* share);

// Rectangles of cut_quad as triangles that turn as (x0, y0), (x1, y0), (x1, y1) does.
#define CUT_MESH_VERTS 256
#define CUT_MESH_IDX (3 * CUT_MESH_VERTS)
typedef struct CutMesh {
    u32 nverts, nidx;
    float at[CUT_MESH_VERTS][2];
    u16 idx[CUT_MESH_IDX];
} CutMesh;
// joined: where two rectangles touch each has the other's corners too, so that no gap shows between them at any angle; a
// quad along the screen's axes has none without. False when the mesh is too large.
bool cut_mesh(const CutRect* r, int n, bool joined, CutMesh* m);

#endif
