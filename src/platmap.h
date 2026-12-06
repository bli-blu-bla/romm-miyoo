#ifndef ROMM_PLATMAP_H__
#define ROMM_PLATMAP_H__

#include <stdbool.h>
#include <stddef.h>

// The folder in Roms/ a RomM platform's games go to, or false when none
// is known: the user's choice (platforms.cfg), the built-in table, then a
// Roms folder with the platform's own name.
bool platmap_folder(const char *slug, const char *fs_slug, char *out, size_t size);

// Folders in Roms/ (sorted), for choosing one by hand. Returns the count.
int platmap_listRomFolders(char names[][64], int max);

#endif
