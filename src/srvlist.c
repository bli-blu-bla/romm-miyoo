#include "srvlist.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cjson/cJSON.h"

#include "cfg.h"
#include "net.h"

#define PAGE 250
#define COMMON "&with_char_index=false&with_filter_values=false"

static void file_of(int platform_id, char *out, size_t size)
{
    snprintf(out, size, "%s/cache/names-%d.txt", g_home, platform_id);
}

void srvlist_free(SrvList *l)
{
    for (int i = 0; i < l->n; i++) {
        free(l->r[i].fs_name);
        free(l->r[i].fs_name_no_ext);
    }
    free(l->r);
    memset(l, 0, sizeof(*l));
}

static int find(const SrvList *l, int id)
{
    for (int i = 0; i < l->n; i++)
        if (l->r[i].id == id)
            return i;
    return -1;
}

bool srvlist_hasId(const SrvList *l, int id)
{
    return find(l, id) >= 0;
}

// a game added, or put in place of the one with its id (merge: look first)
static void put(SrvList *l, int id, const char *fs, const char *stem, bool merge)
{
    int i = merge ? find(l, id) : -1;
    if (i < 0) {
        if (l->n == l->cap) {
            l->cap = l->cap ? l->cap * 2 : 256;
            l->r = realloc(l->r, l->cap * sizeof(SrvRom));
        }
        i = l->n++;
    }
    else {
        free(l->r[i].fs_name);
        free(l->r[i].fs_name_no_ext);
    }
    l->r[i].id = id;
    l->r[i].fs_name = strdup(fs);
    l->r[i].fs_name_no_ext = strdup(stem);
}

// The kept list of this server; false when there is none
static bool read_kept(int platform_id, SrvList *l)
{
    char p[PATH_MAX], line[1024];
    file_of(platform_id, p, sizeof(p));
    FILE *fp = fopen(p, "r");
    if (!fp)
        return false;
    bool same = false;
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "server\t", 7)) {
            same = !strcmp(line + 7, g_cfg.url);
            if (!same)
                break;
            continue;
        }
        if (!strncmp(line, "since\t", 6)) {
            snprintf(l->since, sizeof(l->since), "%s", line + 6);
            continue;
        }
        char *a = strchr(line, '\t'), *b = a ? strchr(a + 1, '\t') : NULL;
        if (!same || !a || !b)
            continue;
        *a = *b = '\0';
        put(l, atoi(line), a + 1, b + 1, false);
    }
    fclose(fp);
    if (!same || !l->since[0]) {
        srvlist_free(l);
        return false;
    }
    return true;
}

static void write_kept(int platform_id, const SrvList *l)
{
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    file_of(platform_id, p, sizeof(p));
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *fp = fopen(tmp, "w");
    if (!fp)
        return;
    fprintf(fp, "server\t%s\nsince\t%s\n", g_cfg.url, l->since);
    for (int i = 0; i < l->n; i++)
        fprintf(fp, "%d\t%s\t%s\n", l->r[i].id, l->r[i].fs_name, l->r[i].fs_name_no_ext);
    fclose(fp);
    rename(tmp, p);
}

static cJSON *get(const char *path, long *code, char *err, size_t errlen)
{
    Buf b;
    *code = net_get(path, &b, err, errlen);
    cJSON *j = *code == 200 ? cJSON_Parse(b.data) : NULL;
    buf_free(&b);
    if (*code == 200 && !j)
        snprintf(err, errlen, "RomM's answer could not be read.");
    return j;
}

// The games of the platform (updated after `since`, when given) into l
static bool fetch(int platform_id, const char *since, SrvList *l, srvlist_progress cb, void *ud, long *code,
                  char *err, size_t errlen)
{
    char *esc = since ? net_escape(since) : NULL;
    int total = 0;
    bool ok = true;
    for (int offset = 0;;) {
        char path[512];
        snprintf(path, sizeof(path), "/api/roms?platform_ids=%d&limit=%d&offset=%d&order_by=id%s%s" COMMON,
                 platform_id, PAGE, offset, esc ? "&updated_after=" : "", esc ? esc : "");
        cJSON *j = get(path, code, err, errlen);
        if (!j) {
            ok = false;
            break;
        }
        const cJSON *items = cJSON_GetObjectItemCaseSensitive(j, "items"), *r;
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "total");
        if (cJSON_IsNumber(t))
            total = t->valueint;
        int add = 0;
        cJSON_ArrayForEach(r, items)
        {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(r, "id");
            const cJSON *fs = cJSON_GetObjectItemCaseSensitive(r, "fs_name");
            const cJSON *stem = cJSON_GetObjectItemCaseSensitive(r, "fs_name_no_ext");
            const cJSON *up = cJSON_GetObjectItemCaseSensitive(r, "updated_at");
            add++;
            if (!cJSON_IsNumber(id) || !cJSON_IsString(fs))
                continue;
            put(l, id->valueint, fs->valuestring, cJSON_IsString(stem) ? stem->valuestring : "", since != NULL);
            // RomM's own clock: the Miyoo's may be anything
            if (cJSON_IsString(up) && strcmp(up->valuestring, l->since) > 0)
                snprintf(l->since, sizeof(l->since), "%s", up->valuestring);
        }
        cJSON_Delete(j);
        offset += add;
        if (cb)
            cb(ud, offset, total, since == NULL);
        if (add == 0 || offset >= total)
            break;
    }
    free(esc);
    return ok;
}

// How many games RomM has for the platform, -1 when not known
static int count(int platform_id, long *code, char *err, size_t errlen)
{
    char path[256];
    snprintf(path, sizeof(path), "/api/roms?platform_ids=%d&limit=1" COMMON, platform_id);
    cJSON *j = get(path, code, err, errlen);
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "total");
    int n = cJSON_IsNumber(t) ? t->valueint : -1;
    cJSON_Delete(j);
    return n;
}

bool srvlist_load(int platform_id, SrvList *out, srvlist_progress cb, void *ud, long *code, char *err,
                  size_t errlen)
{
    memset(out, 0, sizeof(*out));
    long c = 0;
    if (!code)
        code = &c;
    if (read_kept(platform_id, out)) {
        char since[64];
        snprintf(since, sizeof(since), "%s", out->since);
        if (!fetch(platform_id, since, out, cb, ud, code, err, errlen)) {
            srvlist_free(out);
            return false;
        }
        int n = count(platform_id, code, err, errlen);
        if (n < 0) {
            srvlist_free(out);
            return false;
        }
        if (n == out->n) {
            fprintf(stderr, "srvlist %d: %d games kept, up to date since %s\n", platform_id, out->n, since);
            write_kept(platform_id, out);
            return true;
        }
        // games removed in RomM (or the like): everything again
        fprintf(stderr, "srvlist %d: %d kept, RomM has %d: loaded again\n", platform_id, out->n, n);
        srvlist_free(out);
    }
    if (!fetch(platform_id, NULL, out, cb, ud, code, err, errlen)) {
        srvlist_free(out);
        return false;
    }
    if (out->since[0])
        write_kept(platform_id, out);
    else { // no dates in RomM's answer: not kept
        char p[PATH_MAX];
        file_of(platform_id, p, sizeof(p));
        unlink(p);
    }
    return true;
}
