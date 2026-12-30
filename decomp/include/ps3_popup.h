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
/* In a message box, after fn_1_52070: the new group belongs to the box too. */
extern void ps3_hud_line_always(s32 y);
#define POPUP_GROUP() ps3_hud_line_always(240);
/* The same size for something that is not in the middle: x and y stay where they are, and all around moves towards them. */
#define POPUP_AT_BEGIN(x, y) if (ps3_popup_size()) { fn_1_520A0(); fn_1_52070(x); ps3_hud_line_always(y); }
#define POPUP_AT_END() if (ps3_popup_size()) { fn_1_520CC(); }
/* Whether boxes are at two pixels a unit. They are then 2/3 as wide in 16:9, so what crosses the whole screen is drawn wider. */
extern int ps3_popup_size(void);
#define POPUP_ACROSS(width) (ps3_popup_size() ? (width) * 3 / 2 : (width))
#else
#define POPUP_BEGIN()
#define POPUP_END()
#define GROUP_LINE(y)
#define POPUP_GROUP()
#define POPUP_AT_BEGIN(x, y)
#define POPUP_AT_END()
#define POPUP_ACROSS(width) (width)
#endif

#endif
