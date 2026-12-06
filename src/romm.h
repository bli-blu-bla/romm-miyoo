#ifndef ROMM_ROMM_H__
#define ROMM_ROMM_H__

#include <SDL/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "version.h"

// Buttons (Onion's SDL keys, src/common/system/keymap_sw.h)
#define BTN_A SDLK_SPACE
#define BTN_B SDLK_LCTRL
#define BTN_X SDLK_LSHIFT
#define BTN_Y SDLK_LALT
#define BTN_L1 SDLK_e
#define BTN_R1 SDLK_t
#define BTN_L2 SDLK_TAB
#define BTN_R2 SDLK_BACKSPACE
#define BTN_SELECT SDLK_RCTRL
#define BTN_START SDLK_RETURN
#define BTN_MENU SDLK_ESCAPE

typedef struct {
    int id;
    char name[128];
    char slug[64];
    char fs_slug[64];
    int count;
    char folder[64]; // Roms folder, "" when none known
    int local;       // games in it on the Miyoo
    bool missing;    // only a folder on the Miyoo: RomM has no such platform (id 0)
} Platform;

typedef struct {
    int id;
    int platform_id;
    char name[192];
    char fs_name[256];
    char fs_name_no_ext[256];
    char platform_slug[64];
    char platform_fs_slug[64];
    char platform_name[96];
    int64_t size;
    bool multi;
    int file_count;
    char cover[512];     // path_cover_small, or _large without one (on the server)
    char cover_big[512]; // path_cover_large: when the small one cannot be had
    char url_cover[512]; // the metadata provider's own picture
    char regions[96];
    char genres[160];
    char companies[160];
    int year;
    char *summary;
    int installed; // -1 not checked, 0 no, 1 yes
} Rom;

// cover.c: covers fetched and scaled by a worker thread
#define COVER_W 216
#define COVER_H 288
void cover_start(void);
void cover_stop(void);
void cover_request(const Rom *rom);
// Covers likely wanted next (the games around the selected one), most
// likely first: fetched while nothing is asked for, replacing the last list
void cover_prefetch(const Rom *const *roms, int n);
// Draws the cover of rom_id fitting in the box, centred. False if not
// (yet) there; *missing set when it cannot be had.
bool cover_draw(int rom_id, int x, int y, int w, int h, bool *missing);
// The cached cover file (as downloaded), or false
bool cover_file(int rom_id, char *out, size_t size);
// Downloads the cover into the cache now (on the calling thread)
bool cover_fetchNow(const Rom *rom);
void cover_clearCache(void);

#endif
