#ifndef ROMM_ICONS_H__
#define ROMM_ICONS_H__

#include <SDL/SDL.h>

// The console icons of Onion's menu: the "icon" of the Emu/<sys>/config.json
// whose rompath is Roms/<folder> (the icon pack chosen in Onion). Loaded on
// first use, fitted into size x size and kept. NULL: none.
SDL_Surface *icons_get(const char *folder, int size);
void icons_free(void);

#endif
