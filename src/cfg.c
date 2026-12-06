#include "cfg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

Config g_cfg;
char g_home[CFG_STR] = ".";

#define MAP_MAX 64
static struct {
    char slug[64];
    char folder[64];
} map[MAP_MAX];
static int map_n = 0;

static void trim(char *s)
{
    char *p = s;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1]))
        s[--n] = '\0';
}

static void copy(char *dst, const char *src, size_t size)
{
    snprintf(dst, size, "%s", src);
}

void cfg_normalizeUrl(char *url)
{
    trim(url);
    size_t n = strlen(url);
    while (n > 0 && url[n - 1] == '/')
        url[--n] = '\0';
    if (n > 0 && strstr(url, "://") == NULL) {
        char tmp[CFG_STR];
        snprintf(tmp, sizeof(tmp), "http://%s", url);
        copy(url, tmp, CFG_STR);
    }
}

static void path(char *out, size_t size, const char *name)
{
    snprintf(out, size, "%s/%s", g_home, name);
}

static void map_load(void)
{
    char p[CFG_STR + 32], line[256];
    path(p, sizeof(p), "platforms.cfg");
    map_n = 0;
    FILE *fp = fopen(p, "r");
    if (!fp)
        return;
    while (fgets(line, sizeof(line), fp) && map_n < MAP_MAX) {
        trim(line);
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq)
            continue;
        *eq = '\0';
        trim(line);
        trim(eq + 1);
        if (!line[0] || !eq[1])
            continue;
        copy(map[map_n].slug, line, sizeof(map[0].slug));
        copy(map[map_n].folder, eq + 1, sizeof(map[0].folder));
        map_n++;
    }
    fclose(fp);
}

void cfg_load(void)
{
    memset(&g_cfg, 0, sizeof(g_cfg));
    copy(g_cfg.roms_root, "/mnt/SDCARD/Roms", CFG_STR);
    g_cfg.save_covers = true;
    g_cfg.sync_saves = SYNC_OFF; // turned on in the settings

    char p[CFG_STR + 32], line[CFG_STR + 64];
    path(p, sizeof(p), "romm.cfg");
    FILE *fp = fopen(p, "r");
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            trim(line);
            char *eq = strchr(line, '=');
            if (line[0] == '#' || !eq)
                continue;
            *eq = '\0';
            char *key = line, *val = eq + 1;
            trim(key);
            trim(val);
            if (!strcmp(key, "url"))
                copy(g_cfg.url, val, CFG_STR);
            else if (!strcmp(key, "token"))
                copy(g_cfg.token, val, CFG_STR);
            else if (!strcmp(key, "user"))
                copy(g_cfg.user, val, CFG_STR);
            else if (!strcmp(key, "pass"))
                copy(g_cfg.pass, val, CFG_STR);
            else if (!strcmp(key, "roms_root") && val[0])
                copy(g_cfg.roms_root, val, CFG_STR);
            else if (!strcmp(key, "insecure"))
                g_cfg.insecure = atoi(val) != 0;
            else if (!strcmp(key, "device_id"))
                copy(g_cfg.device_id, val, sizeof(g_cfg.device_id));
            else if (!strcmp(key, "device_ident"))
                copy(g_cfg.device_ident, val, sizeof(g_cfg.device_ident));
            else if (!strcmp(key, "rotate180"))
                g_cfg.rotate180 = atoi(val) != 0;
            else if (!strcmp(key, "hide_platforms"))
                g_cfg.hide_platforms = atoi(val) != 0;
            else if (!strcmp(key, "save_covers"))
                g_cfg.save_covers = atoi(val) != 0;
            else if (!strcmp(key, "save_sync")) { // not "sync_saves": that was on by default
                int m = atoi(val);
                g_cfg.sync_saves = m == SYNC_START || m == SYNC_MANUAL ? m : SYNC_OFF;
            }
        }
        fclose(fp);
    }
    cfg_normalizeUrl(g_cfg.url);
    map_load();
}

bool cfg_save(void)
{
    char p[CFG_STR + 32], tmp[CFG_STR + 40];
    path(p, sizeof(p), "romm.cfg");
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *fp = fopen(tmp, "w");
    if (!fp)
        return false;
    fprintf(fp, "# RomM client settings (edit on the device or here)\n");
    fprintf(fp, "url=%s\n", g_cfg.url);
    fprintf(fp, "token=%s\n", g_cfg.token);
    fprintf(fp, "user=%s\n", g_cfg.user);
    fprintf(fp, "pass=%s\n", g_cfg.pass);
    fprintf(fp, "roms_root=%s\n", g_cfg.roms_root);
    fprintf(fp, "insecure=%d\n", g_cfg.insecure ? 1 : 0);
    fprintf(fp, "save_covers=%d\n", g_cfg.save_covers ? 1 : 0);
    fprintf(fp, "rotate180=%d\n", g_cfg.rotate180 ? 1 : 0);
    fprintf(fp, "hide_platforms=%d\n", g_cfg.hide_platforms ? 1 : 0);
    fprintf(fp, "save_sync=%d\n", g_cfg.sync_saves);
    fprintf(fp, "device_id=%s\n", g_cfg.device_id);
    fprintf(fp, "device_ident=%s\n", g_cfg.device_ident);
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);
    return rename(tmp, p) == 0;
}

bool cfg_hasLogin(void)
{
    return g_cfg.url[0] && (g_cfg.token[0] || g_cfg.user[0]);
}

const char *cfg_mapGet(const char *slug)
{
    if (!slug)
        return NULL;
    for (int i = 0; i < map_n; i++)
        if (!strcasecmp(map[i].slug, slug))
            return map[i].folder;
    return NULL;
}

void cfg_mapSet(const char *slug, const char *folder)
{
    int i;
    for (i = 0; i < map_n; i++)
        if (!strcasecmp(map[i].slug, slug))
            break;
    if (i == map_n) {
        if (map_n >= MAP_MAX)
            return;
        map_n++;
    }
    copy(map[i].slug, slug, sizeof(map[0].slug));
    copy(map[i].folder, folder, sizeof(map[0].folder));

    char p[CFG_STR + 32];
    path(p, sizeof(p), "platforms.cfg");
    FILE *fp = fopen(p, "w");
    if (!fp)
        return;
    fprintf(fp, "# RomM platform slug = folder in Roms/\n");
    for (i = 0; i < map_n; i++)
        fprintf(fp, "%s=%s\n", map[i].slug, map[i].folder);
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);
}
