#include "platmap.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "cfg.h"

// RomM platform slugs (mostly IGDB's) and common folder names, per Onion
// Roms folder. Comma separated, compared without case.
static const struct {
    const char *folder;
    const char *slugs;
} table[] = {
    {"GBA", "gba,gameboy-advance,game-boy-advance"},
    {"GB", "gb,gameboy,game-boy"},
    {"GBC", "gbc,gameboy-color,game-boy-color"},
    {"FC", "nes,famicom,fc,nintendo-entertainment-system"},
    {"FDS", "fds,famicom-disk-system"},
    {"SFC", "snes,sfam,sfc,super-nintendo,super-famicom,super-nintendo-entertainment-system"},
    {"NDS", "nds,ds,nintendo-ds"},
    {"VB", "virtualboy,virtual-boy,vb"},
    {"POKE", "pokemon-mini,pokemini"},
    {"GW", "g-and-w,game-and-watch,gw"},
    {"SGB", "sgb,super-game-boy"},
    {"SATELLAVIEW", "satellaview,bs-x"},
    {"SUFAMI", "sufami-turbo,sufami"},
    {"MD", "genesis-slash-megadrive,genesis,megadrive,mega-drive,md,sega-genesis"},
    {"MS", "sms,sega-master-system,mastersystem,master-system"},
    {"GG", "gamegear,game-gear,gg,sega-game-gear"},
    {"SEGACD", "segacd,sega-cd,mega-cd,megacd"},
    {"THIRTYTWOX", "sega32,sega-32x,sega32x,32x"},
    {"SEGASGONE", "sg1000,sg-1000"},
    {"SATURN", "saturn,sega-saturn"},
    {"PS", "psx,ps,ps1,playstation,playstation-1"},
    {"PCE", "tg16,turbografx16--1,turbografx-16,turbografx16,pc-engine,pce,pcengine"},
    {"PCECD", "turbografx-cd,pce-cd,pcecd,pc-engine-cd,tg-cd,turbografx-16-slash-pc-engine-cd"},
    {"SGFX", "supergrafx,pc-engine-supergrafx,sgfx"},
    {"NEOGEO", "neogeoaes,neogeomvs,neo-geo,neogeo"},
    {"NEOCD", "neo-geo-cd,neogeocd"},
    {"NGP", "neo-geo-pocket,neo-geo-pocket-color,ngp,ngpc"},
    {"WS", "wonderswan,wonderswan-color,ws,wsc"},
    {"LYNX", "lynx,atari-lynx"},
    {"ATARI", "atari2600,atari-2600,2600"},
    {"FIFTYTWOHUNDRED", "atari5200,atari-5200,5200"},
    {"SEVENTYEIGHTHUNDRED", "atari7800,atari-7800,7800"},
    {"COLECO", "colecovision,coleco"},
    {"INTELLIVISION", "intellivision"},
    {"VECTREX", "vectrex"},
    {"ODYSSEY", "odyssey-2,odyssey2,odyssey-2-slash-videopac-g7000"},
    {"VIDEOPAC", "videopac-g7400,videopac-plus"},
    {"FAIRCHILD", "fairchild-channel-f,channel-f"},
    {"SUPERVISION", "supervision,watara-supervision"},
    {"MEGADUCK", "mega-duck-slash-cougar-boy,megaduck,mega-duck"},
    {"GAMETANK", "gametank"},
    {"MSX", "msx,msx2,msx1"},
    {"COMMODORE", "c64,commodore-64,commodore64"},
    {"VIC20", "vic-20,vic20"},
    {"AMIGA", "amiga,commodore-amiga"},
    {"CPC", "acpc,amstrad-cpc,cpc"},
    {"ZXS", "zxs,zx-spectrum,zxspectrum,sinclair-zx-spectrum,zx-spectrum-plus-3"},
    {"DOS", "dos,pc-dos,ms-dos"},
    {"ARCADE", "arcade,mame"},
    {"CPS1", "cps1,cps-1"},
    {"CPS2", "cps2,cps-2"},
    {"CPS3", "cps3,cps-3"},
    {"PICO", "pico,pico-8,pico8"},
    {"TIC", "tic-80,tic80,tic"},
};

static bool in_list(const char *list, const char *slug)
{
    if (!slug || !slug[0])
        return false;
    size_t n = strlen(slug);
    const char *p = list;
    while (*p) {
        const char *e = strchr(p, ',');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && !strncasecmp(p, slug, n))
            return true;
        if (!e)
            break;
        p = e + 1;
    }
    return false;
}

// The Roms folder named like `name` (any case): its real name in out
static bool rom_folder_named(const char *name, char *out, size_t size)
{
    if (!name || !name[0])
        return false;
    DIR *d = opendir(g_cfg.roms_root);
    if (!d)
        return false;
    struct dirent *e;
    bool found = false;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] != '.' && !strcasecmp(e->d_name, name)) {
            snprintf(out, size, "%s", e->d_name);
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

bool platmap_folder(const char *slug, const char *fs_slug, char *out, size_t size)
{
    const char *chosen = cfg_mapGet(slug);
    if (!chosen)
        chosen = cfg_mapGet(fs_slug);
    if (chosen) {
        snprintf(out, size, "%s", chosen);
        return true;
    }
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (in_list(table[i].slugs, slug) || in_list(table[i].slugs, fs_slug)) {
            if (!rom_folder_named(table[i].folder, out, size))
                snprintf(out, size, "%s", table[i].folder);
            return true;
        }
    }
    return rom_folder_named(fs_slug, out, size) || rom_folder_named(slug, out, size);
}

bool platmap_slug(const char *folder, char *out, size_t size)
{
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        if (!strcasecmp(table[i].folder, folder)) {
            size_t n = strcspn(table[i].slugs, ",");
            snprintf(out, size, "%.*s", (int)n, table[i].slugs);
            return true;
        }
    return false;
}

static int cmp_names(const void *a, const void *b) { return strcasecmp(a, b); }

int platmap_listRomFolders(char names[][64], int max)
{
    int n = 0;
    DIR *d = opendir(g_cfg.roms_root);
    if (!d)
        return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 64)
            continue;
        char p[CFG_STR + 80];
        struct stat st;
        snprintf(p, sizeof(p), "%s/%s", g_cfg.roms_root, e->d_name);
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode))
            snprintf(names[n++], 64, "%s", e->d_name);
    }
    closedir(d);
    qsort(names, n, 64, cmp_names);
    return n;
}
