// Motion blur: what the game tells of its view and its machines, and what the workers get of it. See blur_shared.h.
#ifndef PS3_GX_BLUR_H
#define PS3_GX_BLUR_H

#include <stdbool.h>

#include "blur_shared.h"

// The game's thread, while it draws a picture. The view of the race: the matrix from the world to the eye, three rows of four;
// the angle in degrees, as C_MTXPerspective takes them. count: how many views share the screen. Only a single one is blurred.
void ps3_blur_camera(int count, const float* view, float angle, float aspect, float near, float far);
// A machine is drawn: its matrix to the world, and the sphere around its model.
void ps3_blur_machine(int index, const float* matrix, const float* center, float radius);
// 0: off; 1 to 3: a quarter, a half and all of the motion. Any thread.
void ps3_blur_set(int strength);
// Whether this picture's pixels have to tell whose they are (ps3_gx_owner).
int blur_owned(void);

// The game's thread, where the 3D ends: which job is this picture's, or 0. blur_job gives the GP thread that one; it stays for two
// more pictures.
unsigned blur_picture(void);
const BlurJob* blur_job(unsigned n);
// The same with the size of the picture filled in.
void blur_fit(BlurJob* out, const BlurJob* job, uint32_t width, uint32_t height);

// The SPUs that convert textures (texjob.c) blur pictures from now on; shared: a BlurShared. False while they do other work.
bool tex_job_blur(void* shared);

#endif
