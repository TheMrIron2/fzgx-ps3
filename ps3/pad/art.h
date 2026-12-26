// The game's own pictures and letters for the options' menu, from the player's disc, and drawing with them. The GP thread.
#ifndef PS3_PAD_ART_H
#define PS3_PAD_ART_H

#include <stdbool.h>

#include <ps3_dolphin.h>

typedef struct Image {
    u32* pixels; // 0xAARRGGBB
    int w, h;
} Image;

enum {
    ART_WINDOW,    // a message window
    ART_ARROW,     // to the left
    ART_SPEED,     // the race display's digits of the speed, 24 x 32 each, five in a row
    ART_TIME,      // and of the time: + - ' " in the third row
    ART_LETTERS,   // the letters of the game's texts, 24 x 24 each, white
    ART_COUNT
};

// Reads them all; false without a disc that has them. Once.
bool art_load(void);
const Image* art_get(int which); // ART_*

// A rectangle of a picture onto another, to any size: x and w are the target's pixels. tint multiplies the colour and the
// alpha; 0xFFFFFFFF leaves them.
typedef struct Box {
    float x, y, w, h;
} Box;

void art_draw(const Image* to, Box at, const Image* from, Box part, u32 tint);
// The same with corners of `corner` texels that become corners of `size` pixels, and all between them stretched.
void art_frame(const Image* to, Box at, const Image* from, float corner, float size, u32 tint);
// w x h pixels over those from (x, y) on, as they are.
void art_copy(const Image* to, int x, int y, const u32* from, int w, int h);
// A plain rectangle over what is there.
void art_fill(const Image* to, Box at, u32 argb);
// Text. The letters are made once for a size, that of their cells in pixels, with an edge as wide as `edge`: only that is
// slow. A line is then copies of them, from whole pixels.
void art_letters(float size, float edge);
float art_width(const char* s);
// edge and argb: colours, 0 for none.
void art_text(const Image* to, float x, float y, const char* s, u32 edge, u32 argb);

#endif
