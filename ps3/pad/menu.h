// The options' menu, over the game: SELECT, or Z and START on a GameCube pad.
#ifndef PS3_PAD_MENU_H
#define PS3_PAD_MENU_H

#include <stdbool.h>

#include <ps3_dolphin.h>

void ps3_menu_init(void);
// The pads' new state; select: the button was pressed. True while the menu is open: the caller then holds the game, and
// calls again after the next retrace. The game does not see the buttons that work the menu.
bool ps3_menu_pad(PADStatus status[PAD_MAX_CONTROLLERS], bool select);
// Only the last part of that, for a read outside the game's thread.
void ps3_menu_hide(PADStatus status[PAD_MAX_CONTROLLERS]);

#endif
