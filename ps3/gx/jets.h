// How many of the engine jets' sprites are drawn, by the RSX's load. burner.c in decomp/src/rel/main_rel merges each two: first
// those of far jets, where it shows least, and those of near ones only when that is not enough.
#ifndef PS3_GX_JETS_H
#define PS3_GX_JETS_H

#include <stdint.h>

// From the camera, in the game's units. In a race the player's own jets are nearer, and the others are half of the pixels; of
// those beyond 20 it would be one in twenty.
#define JETS_FAR 10.0f

// The GP thread, once a picture. us: the RSX's time on the last picture that it is known of, 0 when that is not a new one.
// samples: in each pixel; kpixels: thousands of pixels in the picture.
void jets_step(uint32_t us, uint32_t samples, uint32_t kpixels);
// About how much less the RSX would need with half of all sprites, us, than now.
uint32_t jets_to_save(uint32_t samples, uint32_t kpixels);
// Half of all from now on, until there is time for more.
void jets_halve(void);

// The game's thread, for a jet at this distance. 0: all sprites, 1: half of them, each with the light of two; between them, a fade.
float ps3_jets_thin(float away);
// Sprites that halving can help with are drawn, all of them over so many screens.
void ps3_jets_area(float screens, float away);

#endif
