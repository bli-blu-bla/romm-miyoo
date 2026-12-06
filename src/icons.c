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
    char label[64];     // the console's name in Onion's menu
    char path[PATH_MAX];
    int size;           // the size it was loaded at, 0: not yet
    SDL_Surface *img;   // NULL when it could not be loaded
    bool active;        // in Emu/ or RApp/, not only in the Package Manager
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

static bool is_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (fp)
        fclose(fp);
    return fp != NULL;
}

// <dir>/*/config.json: Roms folder -> icon (the first one found kept). The
// icon's path is relative to where the config is installed: <home>/<sys>
// (packages not active in Onion are in its Package Manager's data folder).
static void scan_dir(const char *dir, const char *home, const char *pack, bool active)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char p[PATH_MAX + 300];
        snprintf(p, sizeof(p), "%s/%s/config.json", dir, e->d_name);
        char *text = read_text(p);
        cJSON *j = text ? cJSON_Parse(text) : NULL;
        free(text);
        const cJSON *rp = cJSON_GetObjectItem(j, "rompath"), *ic = cJSON_GetObjectItem(j, "icon");
        const char *folder = cJSON_IsString(rp) ? strrchr(rp->valuestring, '/') : NULL;
        folder = folder ? folder + 1 : cJSON_IsString(rp) ? rp->valuestring : "";
        Icon *n;
        // kept also without an icon: whether the console is active
        if (folder[0] && strlen(folder) < sizeof(icons[0].folder) && !find(folder) &&
            (n = realloc(icons, (icon_n + 1) * sizeof(Icon)))) {
            icons = n;
            Icon *ico = &icons[icon_n++];
            memset(ico, 0, sizeof(*ico));
            snprintf(ico->folder, sizeof(ico->folder), "%s", folder);
            ico->active = active;
            const cJSON *lb = cJSON_GetObjectItem(j, "label");
            if (cJSON_IsString(lb))
                snprintf(ico->label, sizeof(ico->label), "%s", lb->valuestring);
            if (!active)
                fprintf(stderr, "console %s only in the Package Manager\n", folder);
            if (cJSON_IsString(ic) && ic->valuestring[0]) {
                char path[PATH_MAX];
                if (ic->valuestring[0] == '/')
                    snprintf(path, sizeof(path), "%s", ic->valuestring);
                else
                    snprintf(path, sizeof(path), "%s/%s/%s", home, e->d_name, ic->valuestring);
                // not there: the same name in the icon pack chosen in Onion
                const char *name = strrchr(ic->valuestring, '/');
                name = name ? name + 1 : ic->valuestring;
                if (!is_file(path) && pack[0])
                    snprintf(path, sizeof(path), "%s/%s", pack, name);
                if (is_file(path))
                    snprintf(ico->path, sizeof(ico->path), "%s", path);
            }
        }
        cJSON_Delete(j);
    }
    closedir(d);
}

// <data>/<package>/<area>: the packages of an area not active in Onion
static void scan_packages(const char *sd, const char *area, const char *pack)
{
    char data[PATH_MAX], home[PATH_MAX];
    snprintf(data, sizeof(data), "%s/App/PackageManager/data/%s", sd, area);
    snprintf(home, sizeof(home), "%s/%s", sd, area);
    DIR *d = opendir(data);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char dir[PATH_MAX * 2];
        snprintf(dir, sizeof(dir), "%s/%s/%s", data, e->d_name, area);
        scan_dir(dir, home, pack, false);
    }
    closedir(d);
}

static void scan(void)
{
    scanned = true;
    char sd[PATH_MAX], p[PATH_MAX + 64], pack[PATH_MAX] = "";
    snprintf(sd, sizeof(sd), "%s", g_cfg.roms_root);
    char *slash = strrchr(sd, '/');
    if (slash && slash != sd)
        *slash = '\0';
    // the icon pack chosen in Onion (its own path, /mnt/SDCARD/Icons/<pack>)
    snprintf(p, sizeof(p), "%s/.tmp_update/config/active_icon_pack", sd);
    char *ap = read_text(p);
    if (ap) {
        ap[strcspn(ap, "\r\n")] = '\0';
        snprintf(pack, sizeof(pack), "%s", ap);
        free(ap);
    }
    if (!pack[0])
        snprintf(pack, sizeof(pack), "%s/Icons/Default", sd);
    // active first, then those only in the Package Manager
    for (int i = 0; i < 2; i++) {
        const char *area = i ? "RApp" : "Emu";
        snprintf(p, sizeof(p), "%s/%s", sd, area);
        scan_dir(p, p, pack, true);
    }
    scan_packages(sd, "Emu", pack);
    scan_packages(sd, "RApp", pack);
    fprintf(stderr, "icons: %d consoles\n", icon_n);
}

SDL_Surface *icons_get(const char *folder, int size)
{
    if (!folder || !folder[0])
        return NULL;
    if (!scanned)
        scan();
    Icon *ico = find(folder);
    if (!ico || !ico->path[0])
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

int icons_active(const char *folder)
{
    if (!folder || !folder[0])
        return -1;
    if (!scanned)
        scan();
    Icon *ico = find(folder);
    return ico ? ico->active : -1;
}

const char *icons_label(const char *folder)
{
    if (!folder || !folder[0])
        return NULL;
    if (!scanned)
        scan();
    Icon *ico = find(folder);
    return ico && ico->label[0] ? ico->label : NULL;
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
