#include "icons.h"

#include <dirent.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cjson/cJSON.h"

#include "cfg.h"
#include "gfx.h"

typedef struct {
    char folder[64];
    char path[PATH_MAX];
    int size;           // the size it was loaded at, 0: not yet
    SDL_Surface *img;   // NULL when it could not be loaded
} Icon;

static Icon *icons = NULL;
static int icon_n = 0;
static bool scanned = false;

static char *read_text(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    char *buf = malloc(16384);
    size_t n = buf ? fread(buf, 1, 16383, fp) : 0;
    fclose(fp);
    if (buf)
        buf[n] = '\0';
    return buf;
}

static Icon *find(const char *folder)
{
    for (int i = 0; i < icon_n; i++)
        if (!strcasecmp(icons[i].folder, folder))
            return &icons[i];
    return NULL;
}

// <sd>/<area>/*/config.json: Roms folder -> icon (the first one found kept)
static void scan_area(const char *sd, const char *area)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/%s", sd, area);
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char base[PATH_MAX], p[PATH_MAX + 16];
        snprintf(base, sizeof(base), "%s/%s", dir, e->d_name);
        snprintf(p, sizeof(p), "%s/config.json", base);
        char *text = read_text(p);
        cJSON *j = text ? cJSON_Parse(text) : NULL;
        free(text);
        const cJSON *rp = cJSON_GetObjectItem(j, "rompath"), *ic = cJSON_GetObjectItem(j, "icon");
        if (cJSON_IsString(rp) && cJSON_IsString(ic) && ic->valuestring[0]) {
            const char *folder = strrchr(rp->valuestring, '/');
            folder = folder ? folder + 1 : rp->valuestring;
            if (folder[0] && strlen(folder) < sizeof(icons[0].folder) && !find(folder)) {
                Icon *n = realloc(icons, (icon_n + 1) * sizeof(Icon));
                if (n) {
                    icons = n;
                    Icon *ico = &icons[icon_n++];
                    memset(ico, 0, sizeof(*ico));
                    snprintf(ico->folder, sizeof(ico->folder), "%s", folder);
                    // relative to the config's folder, or absolute (/mnt/SDCARD/...)
                    if (ic->valuestring[0] == '/')
                        snprintf(ico->path, sizeof(ico->path), "%s", ic->valuestring);
                    else
                        snprintf(ico->path, sizeof(ico->path), "%s/%s", base, ic->valuestring);
                }
            }
        }
        cJSON_Delete(j);
    }
    closedir(d);
}

static void scan(void)
{
    scanned = true;
    char sd[PATH_MAX];
    snprintf(sd, sizeof(sd), "%s", g_cfg.roms_root);
    char *slash = strrchr(sd, '/');
    if (slash && slash != sd)
        *slash = '\0';
    scan_area(sd, "Emu");
    scan_area(sd, "RApp");
    fprintf(stderr, "icons: %d consoles\n", icon_n);
}

SDL_Surface *icons_get(const char *folder, int size)
{
    if (!folder || !folder[0])
        return NULL;
    if (!scanned)
        scan();
    Icon *ico = find(folder);
    if (!ico)
        return NULL;
    if (ico->size != size) {
        if (ico->img)
            SDL_FreeSurface(ico->img);
        SDL_Surface *src = gfx_loadImage(ico->path);
        ico->img = gfx_scaleFit(src, size, size);
        if (src)
            SDL_FreeSurface(src);
        ico->size = size;
        fprintf(stderr, "icon %s %s\n", ico->folder, ico->img ? "loaded" : "not loaded");
    }
    return ico->img;
}

void icons_free(void)
{
    for (int i = 0; i < icon_n; i++)
        if (icons[i].img)
            SDL_FreeSurface(icons[i].img);
    free(icons);
    icons = NULL;
    icon_n = 0;
    scanned = false;
}
