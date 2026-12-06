#include "cache.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "cjson/cJSON.h"

// {"server": "<url> <user>", "entries": {"<key>": {"time": <unix>, "value": "..."}}}
static cJSON *root = NULL;
static char owner[CFG_STR * 2 + 2];

static void cache_path(char *out, size_t size)
{
    snprintf(out, size, "%s/cache.json", g_home);
}

static void who(char *out, size_t size)
{
    snprintf(out, size, "%s %s", g_cfg.url, g_cfg.user);
}

static cJSON *entries(void)
{
    char me[sizeof(owner)];
    who(me, sizeof(me));
    if (root && !strcmp(me, owner))
        return cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (root)
        cJSON_Delete(root);
    root = NULL;
    snprintf(owner, sizeof(owner), "%s", me);

    char p[PATH_MAX];
    cache_path(p, sizeof(p));
    FILE *fp = fopen(p, "rb");
    if (fp) {
        fseek(fp, 0, SEEK_END);
        long n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        char *text = n > 0 && n < 8 * 1024 * 1024 ? malloc(n + 1) : NULL;
        if (text && fread(text, 1, n, fp) == (size_t)n) {
            text[n] = '\0';
            root = cJSON_Parse(text);
        }
        free(text);
        fclose(fp);
    }
    const cJSON *server = root ? cJSON_GetObjectItemCaseSensitive(root, "server") : NULL;
    if (root && (!cJSON_IsString(server) || strcmp(server->valuestring, me))) {
        fprintf(stderr, "cache: for another server or user, not used\n");
        cJSON_Delete(root);
        root = NULL;
    }
    if (!root || !cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(root, "entries"))) {
        if (root)
            cJSON_Delete(root);
        root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "server", me);
        cJSON_AddObjectToObject(root, "entries");
    }
    return cJSON_GetObjectItemCaseSensitive(root, "entries");
}

static void save(void)
{
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    cache_path(p, sizeof(p));
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    char *text = cJSON_PrintUnformatted(root);
    FILE *fp = text ? fopen(tmp, "w") : NULL;
    if (fp) {
        fputs(text, fp);
        fflush(fp);
        fsync(fileno(fp));
        fclose(fp);
        if (rename(tmp, p) != 0)
            unlink(tmp);
    }
    free(text);
}

char *cache_get(const char *key, int max_age)
{
    const cJSON *e = cJSON_GetObjectItemCaseSensitive(entries(), key);
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(e, "time");
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(e, "value");
    if (!cJSON_IsNumber(t) || !cJSON_IsString(v))
        return NULL;
    if (max_age != CACHE_FOREVER) {
        // a clock set back (no RTC time yet) counts as too old
        double age = difftime(time(NULL), (time_t)t->valuedouble);
        if (age < 0 || age > max_age)
            return NULL;
    }
    return strdup(v->valuestring);
}

void cache_put(const char *key, const char *value)
{
    cJSON *list = entries();
    cJSON *e = cJSON_CreateObject();
    cJSON_AddNumberToObject(e, "time", (double)time(NULL));
    cJSON_AddStringToObject(e, "value", value ? value : "");
    if (cJSON_GetObjectItemCaseSensitive(list, key))
        cJSON_ReplaceItemInObjectCaseSensitive(list, key, e);
    else
        cJSON_AddItemToObject(list, key, e);
    save();
}

void cache_drop(const char *key)
{
    cJSON *list = entries();
    if (key)
        cJSON_DeleteItemFromObjectCaseSensitive(list, key);
    else
        while (list->child)
            cJSON_DeleteItemFromObjectCaseSensitive(list, list->child->string);
    save();
}
