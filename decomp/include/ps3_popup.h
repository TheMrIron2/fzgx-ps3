#ifndef PS3_POPUP_H
#define PS3_POPUP_H

/* Around the drawing of a message box: at 1920x1080 all of it is drawn at exactly two pixels a unit, around the middle of
 * the screen (sprite.c). Everything between the two must belong to the box. Nothing on the GameCube. */
#ifdef TARGET_PS3
extern void ps3_popup_begin(void);
extern void ps3_popup_end(void);
#define POPUP_BEGIN() ps3_popup_begin();
#define POPUP_END() ps3_popup_end();
/* The height that a group of sprites shrinks towards when RACE DISPLAY is 2X, a multiple of 4; after fn_1_52070. */
extern void ps3_hud_line(s32 y);
#define GROUP_LINE(y) ps3_hud_line(y);
#else
#define POPUP_BEGIN()
#define POPUP_END()
#define GROUP_LINE(y)
#endif

#endif
