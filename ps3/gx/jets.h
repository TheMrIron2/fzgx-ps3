// How many of the engine jets' sprites are drawn, by the RSX's load. burner.c in decomp/src/rel/main_rel merges each two.
#ifndef PS3_GX_JETS_H
#define PS3_GX_JETS_H

#include <stdint.h>

// The GP thread, once a picture. us: the RSX's time on the last picture that it is known of, 0 when that is not a new one.
// samples: in each pixel; kpixels: thousands of pixels in the picture.
void jets_step(uint32_t us, uint32_t samples, uint32_t kpixels);
// About how much less the RSX would need with half of the sprites, us; 0 when half are drawn already.
uint32_t jets_to_save(uint32_t samples, uint32_t kpixels);
// Half from now on, until there is time for all.
void jets_halve(void);

// The game's thread. 0: all sprites, 1: half of them, each with the light of two; between them, a fade.
float ps3_jets_thin(void);
// Sprites that halving can help with are drawn, all of them over so many screens.
void ps3_jets_area(float screens);

#endif
