#ifndef ROMM_ICONS_H__
#define ROMM_ICONS_H__

#include <SDL/SDL.h>

// The console icons of Onion's menu: the "icon" of the Emu/<sys>/config.json
// whose rompath is Roms/<folder> (the icon pack chosen in Onion). Loaded on
// first use, fitted into size x size and kept. NULL: none. Consoles not
// active in Onion: from the Package Manager's copy of their config.json.
SDL_Surface *icons_get(const char *folder, int size);
// Whether Onion has the console of Roms/<folder> active: 1 yes, 0 only in
// its Package Manager, -1 not known (no config.json with that rompath).
int icons_active(const char *folder);
// The console's name in Onion's menu ("label"), NULL when none
const char *icons_label(const char *folder);
void icons_free(void);

#endif
