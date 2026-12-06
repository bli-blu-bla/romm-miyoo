// Save sync with RomM.
//
// The device lists its saves (one per game, the newest if several cores
// have one), RomM answers what to do with each (upload, download,
// conflict, delete, nothing), the device does it and closes the session.
// A save is matched to its game by name: RetroArch names it after the
// game's file, and the game's file is RomM's fs_name.
#define _GNU_SOURCE
#include "saves.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "cjson/cJSON.h"
#include "md5.h"
#include "net.h"

#define SLOT "autosave"
#define MAX_SCOPE 500     // rom_ids RomM takes in one negotiation
#define MAX_LOOKUPS 200   // games asked about in one sync
#define MAX_HASH SAVES_MAX_HASH

/* ------------------------------------------------------------ helpers */

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static int jint(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : 0;
}

static void mkdirs(const char *path)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    mkdir(tmp, 0755);
}

static bool is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcasecmp(s + a - b, suffix);
}

// The file name without its extension
static void stem_of(const char *name, char *out, size_t size)
{
    snprintf(out, size, "%s", name);
    char *dot = strrchr(out, '.');
    if (dot && dot != out)
        *dot = '\0';
}

// As the app names a downloaded game: no folders in it
static void safe_name(const char *in, char *out, size_t size)
{
    snprintf(out, size, "%s", in);
    for (char *p = out; *p; p++)
        if (*p == '/' || *p == '\\')
            *p = '_';
}

// The SD card: the folder above Roms
static void sd_root(char *out, size_t size)
{
    snprintf(out, size, "%s", g_cfg.roms_root);
    char *slash = strrchr(out, '/');
    if (slash && slash != out)
        *slash = '\0';
}

static void saves_dir(char *out, size_t size)
{
    char sd[PATH_MAX];
    sd_root(sd, sizeof(sd));
    snprintf(out, size, "%s/Saves/CurrentProfile/saves", sd);
}

static void states_dir(char *out, size_t size)
{
    char sd[PATH_MAX];
    sd_root(sd, sizeof(sd));
    snprintf(out, size, "%s/Saves/CurrentProfile/states", sd);
}

static void iso_time(time_t t, char *out, size_t size)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, size, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

static void show_time(time_t t, char *out, size_t size)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, size, "%Y-%m-%d %H:%M UTC", &tm);
}

static void status(const SyncUi *ui, const char *text)
{
    if (ui && ui->status)
        ui->status(ui->ud, text);
}

/* ------------------------------------------- games.cfg: known rom ids */

typedef struct {
    int id;
    char folder[64];
    char entry[256];
} Known;

static Known *known = NULL;
static int known_n = 0, known_cap = 0;
// The server the ids are from: each RomM numbers its games itself, so
// the list is dropped when the app talks to another server
static char known_url[CFG_STR];
static bool known_loaded = false;

static void known_file(char *out, size_t size)
{
    snprintf(out, size, "%s/games.cfg", g_home);
}

static void known_load(void)
{
    if (known_loaded && !strcmp(known_url, g_cfg.url))
        return;
    known_loaded = true;
    known_n = 0;
    snprintf(known_url, sizeof(known_url), "%s", g_cfg.url);
    char p[PATH_MAX], line[CFG_STR + 64];
    known_file(p, sizeof(p));
    FILE *fp = fopen(p, "r");
    if (!fp)
        return;
    // ids of another server (or of an unknown one: written before the
    // server was noted) would put the saves under the wrong games
    bool same = false;
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "server\t", 7)) {
            same = !strcmp(line + 7, g_cfg.url);
            continue;
        }
        char *a = strchr(line, '\t'), *b = a ? strchr(a + 1, '\t') : NULL;
        if (line[0] == '#' || !a || !b)
            continue;
        if (!same) {
            fprintf(stderr, "saves: games.cfg is for another server, learnt again\n");
            break;
        }
        *a = *b = '\0';
        if (known_n == known_cap) {
            known_cap = known_cap ? known_cap * 2 : 64;
            known = realloc(known, known_cap * sizeof(Known));
        }
        Known *k = &known[known_n++];
        k->id = atoi(line);
        snprintf(k->folder, sizeof(k->folder), "%s", a + 1);
        snprintf(k->entry, sizeof(k->entry), "%s", b + 1);
    }
    fclose(fp);
}

static void known_write(void)
{
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    known_file(p, sizeof(p));
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *fp = fopen(tmp, "w");
    if (!fp)
        return;
    fprintf(fp, "# RomM rom id <TAB> Roms folder <TAB> file or folder in it\n");
    fprintf(fp, "server\t%s\n", known_url);
    for (int i = 0; i < known_n; i++)
        fprintf(fp, "%d\t%s\t%s\n", known[i].id, known[i].folder, known[i].entry);
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);
    rename(tmp, p);
}

static const Known *known_byEntry(const char *folder, const char *entry)
{
    for (int i = 0; i < known_n; i++)
        if (!strcmp(known[i].entry, entry) && !strcasecmp(known[i].folder, folder))
            return &known[i];
    return NULL;
}

static const Known *known_byId(int id)
{
    for (int i = 0; i < known_n; i++)
        if (known[i].id == id)
            return &known[i];
    return NULL;
}

static void known_set(int id, const char *folder, const char *entry)
{
    // one entry per id and per file
    for (int i = 0; i < known_n;)
        if (known[i].id == id || (!strcmp(known[i].entry, entry) && !strcasecmp(known[i].folder, folder)))
            known[i] = known[--known_n];
        else
            i++;
    if (known_n == known_cap) {
        known_cap = known_cap ? known_cap * 2 : 64;
        known = realloc(known, known_cap * sizeof(Known));
    }
    Known *k = &known[known_n++];
    k->id = id;
    snprintf(k->folder, sizeof(k->folder), "%s", folder);
    snprintf(k->entry, sizeof(k->entry), "%s", entry);
}

int saves_knownId(const char *folder, const char *entry)
{
    known_load();
    const Known *k = known_byEntry(folder, entry);
    return k ? k->id : 0;
}

void saves_remember(int rom_id, const char *folder, const char *entry)
{
    known_load();
    known_set(rom_id, folder, entry);
    known_write();
}

/* --------------------------------------------- the games on the card */

typedef struct {
    int pid;            // RomM platform
    const char *folder; // Roms folder
    char entry[256];    // file or folder in it (RomM's fs_name)
    char stem[256];     // what RetroArch names the save after
    char ext[16];
    int id;             // RomM rom, 0 unknown
    bool asked;         // looked up in RomM already
} LocalRom;

static LocalRom *lr = NULL;
static int lr_n = 0, lr_cap = 0;

bool saves_notGame(const char *name)
{
    return name[0] == '.' || !strcasecmp(name, "Imgs") || ends_with(name, ".db") ||
           ends_with(name, ".png") || ends_with(name, ".txt") || ends_with(name, ".xml") ||
           ends_with(name, ".json") || ends_with(name, ".cfg") || ends_with(name, ".part");
}

static void add_rom(int pid, const char *folder, const char *entry, const char *file)
{
    if (lr_n == lr_cap) {
        lr_cap = lr_cap ? lr_cap * 2 : 256;
        lr = realloc(lr, lr_cap * sizeof(LocalRom));
    }
    LocalRom *r = &lr[lr_n++];
    memset(r, 0, sizeof(*r));
    r->pid = pid;
    r->folder = folder;
    snprintf(r->entry, sizeof(r->entry), "%s", entry);
    stem_of(file, r->stem, sizeof(r->stem));
    const char *dot = strrchr(file, '.');
    snprintf(r->ext, sizeof(r->ext), "%s", dot ? dot + 1 : "");
}

static void scan_roms(const SyncPlatform *plats, int n)
{
    lr_n = 0;
    for (int i = 0; i < n; i++) {
        if (!plats[i].folder || !plats[i].folder[0])
            continue;
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", g_cfg.roms_root, plats[i].folder);
        DIR *d = opendir(dir);
        if (!d)
            continue;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (saves_notGame(e->d_name))
                continue;
            char p[PATH_MAX + 260];
            snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
            if (!is_dir(p)) {
                add_rom(plats[i].id, plats[i].folder, e->d_name, e->d_name);
                continue;
            }
            // a game of several files: saved after the file started
            DIR *sub = opendir(p);
            struct dirent *f;
            while (sub && (f = readdir(sub)))
                if (!saves_notGame(f->d_name))
                    add_rom(plats[i].id, plats[i].folder, e->d_name, f->d_name);
            if (sub)
                closedir(sub);
        }
        closedir(d);
    }
}

static void set_rom_id(const char *folder, const char *entry, int id)
{
    for (int i = 0; i < lr_n; i++)
        if (!strcmp(lr[i].entry, entry) && !strcasecmp(lr[i].folder, folder))
            lr[i].id = id;
}

// The game in RomM by the MD5 of its file: for games not downloaded by the
// app, named otherwise than in RomM. One file only, up to SAVES_MAX_HASH
// (it is read whole on every sync until found).
// The by-hash request for this file, false if it is not hashed
static bool hash_path(const char *path, char *out, size_t size)
{
    char md5[33];
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > MAX_HASH || !md5_file(path, md5))
        return false;
    snprintf(out, size, "/api/roms/by-hash?md5_hash=%s", md5);
    return true;
}

// RomM's answer to by-hash: the rom's id if it is on that platform
static int hash_answer(long code, const Buf *b, int platform_id)
{
    cJSON *j = code >= 200 && code < 300 ? cJSON_Parse(b->data ? b->data : "") : NULL;
    int id = j && jint(j, "platform_id") == platform_id ? jint(j, "id") : 0;
    if (j)
        cJSON_Delete(j);
    return id;
}

int saves_findByHash(int platform_id, const char *path)
{
    char q[128];
    if (!hash_path(path, q, sizeof(q)))
        return 0;
    Buf b;
    char err[256] = "";
    long code = net_get(q, &b, err, sizeof(err));
    int id = hash_answer(code, &b, platform_id);
    buf_free(&b);
    return id;
}

// The search for the game in RomM: the words of its name
static void search_path(const LocalRom *r, char *path, size_t size)
{
    char words[200] = "";
    size_t n = 0;
    int count = 0;
    for (const char *p = r->stem; *p && *p != '(' && *p != '[' && count < 6;) {
        while (*p && !isalnum((unsigned char)*p) && *p != '(' && *p != '[')
            p++;
        if (!*p || *p == '(' || *p == '[')
            break;
        if (n && n + 1 < sizeof(words))
            words[n++] = ' ';
        while (*p && isalnum((unsigned char)*p) && n + 1 < sizeof(words))
            words[n++] = *p++;
        words[n] = '\0';
        count++;
    }
    if (!words[0])
        snprintf(words, sizeof(words), "%s", r->stem);
    char *term = net_escape(words);
    snprintf(path, size, "/api/roms?platform_ids=%d&search_term=%s&limit=50", r->pid, term);
    free(term);
}

// The game among the search's results: the same file name
static int search_answer(const LocalRom *r, long code, const Buf *b)
{
    cJSON *j = code >= 200 && code < 300 ? cJSON_Parse(b->data ? b->data : "") : NULL;
    int id = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(j, "items"))
    {
        char fs[256];
        safe_name(jstr(it, "fs_name"), fs, sizeof(fs));
        if (!strcasecmp(fs, r->entry) || !strcasecmp(jstr(it, "fs_name_no_ext"), r->stem)) {
            id = jint(it, "id");
            break;
        }
    }
    if (j)
        cJSON_Delete(j);
    return id;
}

// Requests at once: RomM answers several while the Wi-Fi carries the others
#define PARALLEL 4

typedef struct {
    const SyncUi *ui;
    const char *what;
} Progress;

static bool progress(void *ud, int64_t done, int64_t total)
{
    const Progress *p = ud;
    char text[128];
    snprintf(text, sizeof(text), "%s %d/%d", p->what, (int)done, (int)total);
    status(p->ui, text);
    return true;
}

// The games in RomM of these local ones: searched by the words of their
// names and matched by file name, the rest by the MD5 of their file. All
// searches at once, then all MD5s.
static int lookup_ids(const int *idx, int n, const SyncUi *ui)
{
    int found = 0;
    if (n <= 0)
        return 0;
    NetGet *q = calloc(n, sizeof(NetGet));
    int *ids = calloc(n, sizeof(int)), *at = calloc(n, sizeof(int));
    if (!q || !ids || !at)
        goto out;
    for (int i = 0; i < n; i++)
        search_path(&lr[idx[i]], q[i].path, sizeof(q[i].path));
    Progress pr = {ui, "Looking up games..."};
    net_getMany(q, n, PARALLEL, progress, &pr);
    int hn = 0;
    for (int i = 0; i < n; i++) {
        ids[i] = search_answer(&lr[idx[i]], q[i].code, &q[i].out);
        buf_free(&q[i].out);
    }
    // the rest by MD5 (the hashing reads the card, the requests go together)
    status(ui, "Checking game files...");
    for (int i = 0; i < n; i++) {
        const LocalRom *r = &lr[idx[i]];
        char p[PATH_MAX + 260];
        snprintf(p, sizeof(p), "%s/%s/%s", g_cfg.roms_root, r->folder, r->entry);
        if (!ids[i] && hash_path(p, q[hn].path, sizeof(q[hn].path)))
            at[hn++] = i;
    }
    pr.what = "Looking up files...";
    net_getMany(q, hn, PARALLEL, progress, &pr);
    for (int k = 0; k < hn; k++) {
        ids[at[k]] = hash_answer(q[k].code, &q[k].out, lr[idx[at[k]]].pid);
        buf_free(&q[k].out);
    }
    for (int i = 0; i < n; i++) {
        LocalRom *r = &lr[idx[i]];
        fprintf(stderr, "saves: lookup %s/%s: %d\n", r->folder, r->entry, ids[i]);
        if (ids[i]) {
            known_set(ids[i], r->folder, r->entry);
            set_rom_id(r->folder, r->entry, ids[i]);
            found++;
        }
    }
out:
    free(q);
    free(ids);
    free(at);
    return found;
}

/* ------------------------------------------------------- the saves */

typedef struct {
    char core[128];
    char stem[256];
    char path[PATH_MAX];
    time_t mtime;
    long long size;
    char md5[33];
    int rom; // index in lr, -1 none
    int id;  // RomM rom
    bool sent;
} LocalSave;

static LocalSave *ls = NULL;
static int ls_n = 0, ls_cap = 0;

static void scan_saves(void)
{
    ls_n = 0;
    char root[PATH_MAX];
    saves_dir(root, sizeof(root));
    DIR *d = opendir(root);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name);
        DIR *c = opendir(dir);
        struct dirent *f;
        while (c && (f = readdir(c))) {
            if (!ends_with(f->d_name, ".srm"))
                continue;
            if (ls_n == ls_cap) {
                ls_cap = ls_cap ? ls_cap * 2 : 64;
                ls = realloc(ls, ls_cap * sizeof(LocalSave));
            }
            LocalSave *s = &ls[ls_n];
            memset(s, 0, sizeof(*s));
            snprintf(s->core, sizeof(s->core), "%s", e->d_name);
            stem_of(f->d_name, s->stem, sizeof(s->stem));
            snprintf(s->path, sizeof(s->path), "%s/%s", dir, f->d_name);
            struct stat st;
            if (stat(s->path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0)
                continue;
            s->mtime = st.st_mtime;
            s->size = st.st_size;
            s->rom = -1;
            ls_n++;
        }
        if (c)
            closedir(c);
    }
    closedir(d);
}

/* --------------------------------------- where a downloaded save goes */

// A core's name as RetroArch files its saves ("gpSP" for gpsp_libretro)
static bool core_name(const char *lib, char *out, size_t size)
{
    char sd[PATH_MAX], p[PATH_MAX + 128], line[256];
    sd_root(sd, sizeof(sd));
    char base[128];
    snprintf(base, sizeof(base), "%s", lib);
    char *so = strstr(base, ".so");
    if (so)
        *so = '\0';
    if (!strstr(base, "_libretro"))
        strncat(base, "_libretro", sizeof(base) - strlen(base) - 1);
    snprintf(p, sizeof(p), "%s/RetroArch/.retroarch/cores/%s.info", sd, base);
    FILE *fp = fopen(p, "r");
    if (!fp)
        return false;
    bool found = false;
    while (!found && fgets(line, sizeof(line), fp)) {
        char *q;
        if (strncmp(line, "corename", 8) || !(q = strchr(line, '"')))
            continue;
        char *end = strchr(q + 1, '"');
        if (end) {
            *end = '\0';
            snprintf(out, size, "%s", q + 1);
            found = out[0] != '\0';
        }
    }
    fclose(fp);
    return found;
}

// The core set for one game in Onion (GLO: Roms/<sys>/.game_config)
static bool game_core(const char *folder, const char *stem, char *out, size_t size)
{
    char p[PATH_MAX + 300], line[256];
    snprintf(p, sizeof(p), "%s/%s/.game_config/%s.cfg", g_cfg.roms_root, folder, stem);
    FILE *fp = fopen(p, "r");
    if (!fp)
        return false;
    bool found = false;
    while (!found && fgets(line, sizeof(line), fp)) {
        char *q;
        if (strncmp(line, "core", 4) || !(q = strchr(line, '"')))
            continue;
        char *end = strchr(q + 1, '"');
        if (end) {
            *end = '\0';
            found = core_name(q + 1, out, size);
        }
    }
    fclose(fp);
    return found;
}

// The console's own core: what Emu/<sys>/launch.sh starts
static bool default_core(const char *folder, char *out, size_t size)
{
    char sd[PATH_MAX], p[PATH_MAX + 128], line[512];
    sd_root(sd, sizeof(sd));
    snprintf(p, sizeof(p), "%s/Emu/%s/launch.sh", sd, folder);
    FILE *fp = fopen(p, "r");
    if (!fp)
        return false;
    bool found = false;
    while (!found && fgets(line, sizeof(line), fp)) {
        char *s;
        if (!strncmp(line, "default_core=", 13)) {
            char lib[128];
            snprintf(lib, sizeof(lib), "%s", line + 13);
            lib[strcspn(lib, " \t\r\n\"'")] = '\0';
            found = lib[0] && core_name(lib, out, size);
        }
        else if ((s = strstr(line, "cores/")) && strstr(s, "_libretro.so") && s[6] != '$') {
            char lib[128];
            snprintf(lib, sizeof(lib), "%s", s + 6);
            lib[strcspn(lib, " \t\r\n\"'")] = '\0';
            found = core_name(lib, out, size);
        }
    }
    fclose(fp);
    return found;
}

static bool core_for(const LocalRom *r, const char *emulator, char *out, size_t size)
{
    if (game_core(r->folder, r->stem, out, size) || default_core(r->folder, out, size))
        return true;
    char p[PATH_MAX];
    saves_dir(p, sizeof(p));
    size_t len = strlen(p);
    snprintf(p + len, sizeof(p) - len, "/%s", emulator ? emulator : "");
    if (emulator && emulator[0] && !strchr(emulator, '/') && is_dir(p)) {
        snprintf(out, size, "%s", emulator);
        return true;
    }
    return false;
}

// The local game a downloaded save belongs to: the file RetroArch starts
static const LocalRom *rom_for_download(int id)
{
    static const char *prefer[] = {"m3u", "cue", "chd", "pbp", "gdi", "iso", NULL};
    const LocalRom *best = NULL;
    int rank = 99;
    for (int i = 0; i < lr_n; i++) {
        if (lr[i].id != id)
            continue;
        char st[256];
        stem_of(lr[i].entry, st, sizeof(st));
        int r = 50;
        if (!strcmp(lr[i].stem, st) && strcmp(lr[i].entry, lr[i].stem))
            r = 0; // the game is this file
        for (int k = 0; r && prefer[k]; k++)
            if (!strcasecmp(lr[i].ext, prefer[k]))
                r = 1 + k;
        if (r < rank) {
            rank = r;
            best = &lr[i];
        }
    }
    return best;
}

/* ------------------------------------------------------- operations */

typedef struct {
    const SyncUi *ui;
    SyncResult *r;
    int session;
    char device[300]; // escaped device id
    char stamp[32];
} Run;

static void fail(Run *run, const char *what, const char *err)
{
    run->r->failed++;
    if (!run->r->error[0])
        snprintf(run->r->error, sizeof(run->r->error), "%s: %s", what, err && err[0] ? err : "no answer");
    fprintf(stderr, "saves: %s: %s\n", what, err);
}

// A copy of what is replaced, in the app's folder
static void backup(Run *run, const char *path, const char *sub)
{
    if (!exists(path))
        return;
    char dir[PATH_MAX], dest[PATH_MAX + 300];
    snprintf(dir, sizeof(dir), "%s/save-backup/%s", g_home, sub);
    mkdirs(dir);
    const char *name = strrchr(path, '/');
    snprintf(dest, sizeof(dest), "%s/%s.%s", dir, name ? name + 1 : path, run->stamp);
    if (rename(path, dest) != 0) { // another file system: copied
        FILE *in = fopen(path, "rb"), *out = in ? fopen(dest, "wb") : NULL;
        char buf[16384];
        size_t n;
        while (in && out && (n = fread(buf, 1, sizeof(buf), in)) > 0)
            fwrite(buf, 1, n, out);
        if (in)
            fclose(in);
        if (out)
            fclose(out);
    }
    snprintf(run->r->backup, sizeof(run->r->backup), "%s/save-backup", g_home);
}

static bool upload(Run *run, LocalSave *s, bool overwrite, long *code_out)
{
    char *core = net_escape(s->core);
    char path[1024];
    snprintf(path, sizeof(path),
             "/api/saves?rom_id=%d&emulator=%s&slot=" SLOT "&device_id=%s&content_hash=%s&session_id=%d%s",
             s->id, core, run->device, s->md5, run->session, overwrite ? "&overwrite=true" : "");
    free(core);
    char name[300];
    snprintf(name, sizeof(name), "%s.srm", s->stem);
    Buf b;
    char err[256] = "";
    long code = net_upload(path, "saveFile", s->path, name, &b, err, sizeof(err));
    buf_free(&b);
    *code_out = code;
    if (code >= 200 && code < 300) {
        run->r->uploaded++;
        return true;
    }
    if (code == 409)
        return false; // changed in RomM meanwhile: a conflict
    if (code == 401 || code == 403)
        snprintf(err, sizeof(err), "RomM refused it. Pair this device again (settings) so it may write saves.");
    fail(run, s->stem, err);
    return false;
}

// RomM's save into the core's folder; the old one and the game's resume
// point (which would bring the old one back) are put aside.
static bool download(Run *run, int save_id, const LocalRom *rom, LocalSave *local, const char *emulator)
{
    char core[128], dest[PATH_MAX + 300];
    if (local) {
        snprintf(core, sizeof(core), "%s", local->core);
        snprintf(dest, sizeof(dest), "%s", local->path);
    }
    else {
        if (!core_for(rom, emulator, core, sizeof(core))) {
            fail(run, rom->stem, "No emulator known for this game: start it once, then sync again");
            return false;
        }
        char dir[PATH_MAX];
        saves_dir(dir, sizeof(dir));
        snprintf(dest, sizeof(dest), "%s/%s", dir, core);
        mkdirs(dest);
        size_t len = strlen(dest);
        snprintf(dest + len, sizeof(dest) - len, "/%s.srm", rom->stem);
    }
    char tmp[PATH_MAX + 320];
    snprintf(tmp, sizeof(tmp), "%s.romm", dest);
    char path[600];
    snprintf(path, sizeof(path), "/api/saves/%d/content?device_id=%s&session_id=%d", save_id, run->device, run->session);
    char err[256] = "";
    long code = net_download(path, tmp, 64 * 1024 * 1024, NULL, NULL, err, sizeof(err));
    if (code < 200 || code >= 300) {
        unlink(tmp);
        fail(run, rom->stem, err);
        return false;
    }
    backup(run, dest, core);
    if (rename(tmp, dest) != 0) {
        unlink(tmp);
        fail(run, rom->stem, "Cannot write the save");
        return false;
    }
    // Onion loads the resume point when the game starts: it holds the old save
    char st[PATH_MAX], state[PATH_MAX + 300];
    states_dir(st, sizeof(st));
    snprintf(state, sizeof(state), "%s/%s/%s.state.auto", st, core, rom->stem);
    if (exists(state)) {
        backup(run, state, core);
        size_t len = strlen(state);
        snprintf(state + len, sizeof(state) - len, ".png");
        backup(run, state, core);
    }
    run->r->downloaded++;
    return true;
}

static LocalSave *save_for(int id)
{
    for (int i = 0; i < ls_n; i++)
        if (ls[i].sent && ls[i].id == id)
            return &ls[i];
    return NULL;
}

/* -------------------------------------------------------------- sync */

static void cleanup(void)
{
    free(lr);
    lr = NULL;
    lr_n = lr_cap = 0;
    free(ls);
    ls = NULL;
    ls_n = ls_cap = 0;
}

void saves_sync(const SyncPlatform *plats, int n, const SyncUi *ui, SyncResult *r)
{
    memset(r, 0, sizeof(*r));
    if (!g_cfg.device_id[0]) {
        snprintf(r->error, sizeof(r->error), "This device is not paired with RomM yet (settings).");
        return;
    }
    known_load();
    status(ui, "Looking for saves...");
    scan_roms(plats, n);
    scan_saves();

    // games known from RomM's saves (once each)
    Buf b;
    char err[256] = "";
    long code = net_get("/api/saves?slot=" SLOT, &b, err, sizeof(err));
    if (code < 200 || code >= 300) {
        buf_free(&b);
        if (code == 401 || code == 403)
            snprintf(r->error, sizeof(r->error), "RomM refused to show the saves. Pair this device again (settings).");
        else
            snprintf(r->error, sizeof(r->error), "%s", err[0] ? err : "No answer from the server.");
        cleanup();
        return;
    }
    cJSON *server = cJSON_Parse(b.data ? b.data : "");
    buf_free(&b);
    int lookups = 0;
    bool changed = false;
    NetGet *q = calloc(MAX_LOOKUPS, sizeof(NetGet));
    int qn = 0;
    const cJSON *sv;
    cJSON_ArrayForEach(sv, server)
    {
        int id = jint(sv, "rom_id");
        if (!q || !id || known_byId(id) || lookups >= MAX_LOOKUPS)
            continue;
        char p[64];
        snprintf(p, sizeof(p), "/api/roms/%d", id);
        bool dup = false; // a game with saves of several cores
        for (int k = 0; k < qn && !dup; k++)
            dup = !strcmp(q[k].path, p);
        if (dup)
            continue;
        snprintf(q[qn++].path, sizeof(q[0].path), "%s", p);
        lookups++;
    }
    if (server)
        cJSON_Delete(server);
    Progress pr = {ui, "Games with saves in RomM..."};
    net_getMany(q, qn, PARALLEL, progress, &pr);
    for (int k = 0; k < qn; k++) {
        long c = q[k].code;
        cJSON *rom = c >= 200 && c < 300 ? cJSON_Parse(q[k].out.data ? q[k].out.data : "") : NULL;
        buf_free(&q[k].out);
        if (!rom)
            continue;
        int id = jint(rom, "id"), pid = jint(rom, "platform_id");
        if (!id)
            id = atoi(q[k].path + strlen("/api/roms/"));
        for (int i = 0; i < n; i++)
            if (plats[i].id == pid && plats[i].folder && plats[i].folder[0]) {
                char entry[256];
                safe_name(jstr(rom, "fs_name"), entry, sizeof(entry));
                known_set(id, plats[i].folder, entry);
                changed = true;
            }
        cJSON_Delete(rom);
    }
    free(q);
    for (int i = 0; i < lr_n; i++) {
        const Known *k = known_byEntry(lr[i].folder, lr[i].entry);
        lr[i].id = k ? k->id : 0;
    }

    // each save's game
    // the games of saves no known game has: looked up in RomM, all at once
    status(ui, "Matching saves to games...");
    int *ask = lr_n ? calloc(lr_n, sizeof(int)) : NULL;
    int an = 0;
    for (int i = 0; ask && i < ls_n; i++) {
        bool known_game = false;
        for (int k = 0; k < lr_n && !known_game; k++)
            known_game = lr[k].id && !strcmp(lr[k].stem, ls[i].stem);
        for (int k = 0; k < lr_n && !known_game && lookups < MAX_LOOKUPS; k++)
            if (!lr[k].id && !lr[k].asked && !strcmp(lr[k].stem, ls[i].stem)) {
                lr[k].asked = true;
                ask[an++] = k;
                lookups++;
            }
    }
    if (lookup_ids(ask, an, ui))
        changed = true;
    free(ask);
    for (int i = 0; i < ls_n; i++) {
        LocalSave *s = &ls[i];
        for (int k = 0; k < lr_n && !s->id; k++)
            if (lr[k].id && !strcmp(lr[k].stem, s->stem)) {
                s->id = lr[k].id;
                s->rom = k;
            }
        if (!s->id)
            r->unmatched++;
    }
    if (changed)
        known_write();
    // one save per game: the newest (another core's is left alone)
    for (int i = 0; i < ls_n; i++) {
        if (!ls[i].id)
            continue;
        LocalSave *cur = save_for(ls[i].id);
        if (cur && cur->mtime >= ls[i].mtime)
            continue;
        if (cur)
            cur->sent = false;
        ls[i].sent = true;
    }

    // what RomM says to do
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "device_id", g_cfg.device_id);
    cJSON *arr = cJSON_AddArrayToObject(o, "saves");
    for (int i = 0; i < ls_n; i++) {
        LocalSave *s = &ls[i];
        if (!s->sent)
            continue;
        if (!md5_file(s->path, s->md5)) {
            s->sent = false;
            continue;
        }
        r->saves++;
        char t[32], name[300];
        iso_time(s->mtime, t, sizeof(t));
        snprintf(name, sizeof(name), "%s.srm", s->stem);
        cJSON *e = cJSON_CreateObject();
        cJSON_AddNumberToObject(e, "rom_id", s->id);
        cJSON_AddStringToObject(e, "file_name", name);
        cJSON_AddStringToObject(e, "slot", SLOT);
        cJSON_AddStringToObject(e, "emulator", s->core);
        cJSON_AddStringToObject(e, "content_hash", s->md5);
        cJSON_AddStringToObject(e, "updated_at", t);
        cJSON_AddNumberToObject(e, "file_size_bytes", (double)s->size);
        cJSON_AddItemToArray(arr, e);
    }
    cJSON *ids = cJSON_AddArrayToObject(o, "rom_ids");
    int scope = 0;
    for (int i = 0; i < lr_n && scope < MAX_SCOPE; i++) {
        bool dup = false;
        for (int k = 0; k < i && !dup; k++)
            dup = lr[k].id == lr[i].id;
        if (lr[i].id && !dup) {
            cJSON_AddItemToArray(ids, cJSON_CreateNumber(lr[i].id));
            scope++;
        }
    }
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    status(ui, "Asking RomM...");
    code = net_postJson("/api/sync/negotiate", json, true, &b, err, sizeof(err));
    free(json);
    cJSON *plan = code >= 200 && code < 300 ? cJSON_Parse(b.data ? b.data : "") : NULL;
    if (!plan) {
        const char *body = b.data ? b.data : "";
        if (strstr(body, "disabled"))
            snprintf(r->error, sizeof(r->error), "Save sync is turned off for this device in RomM.");
        else if (code == 404)
            snprintf(r->error, sizeof(r->error), "RomM does not know this device any more. Pair it again (settings).");
        else if (code == 401 || code == 403)
            snprintf(r->error, sizeof(r->error), "RomM refused the sync. Pair this device again (settings).");
        else
            snprintf(r->error, sizeof(r->error), "%s", err[0] ? err : "No answer from the server.");
        buf_free(&b);
        cleanup();
        return;
    }
    buf_free(&b);
    r->ok = true;

    Run run = {.ui = ui, .r = r, .session = jint(plan, "session_id")};
    char *dev = net_escape(g_cfg.device_id);
    snprintf(run.device, sizeof(run.device), "%s", dev);
    free(dev);
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(run.stamp, sizeof(run.stamp), "%Y%m%d-%H%M%S", &tm);

    const cJSON *ops = cJSON_GetObjectItemCaseSensitive(plan, "operations");
    int total = 0, step = 0;
    const cJSON *op;
    cJSON_ArrayForEach(op, ops) if (strcmp(jstr(op, "action"), "no_op")) total++;
    cJSON_ArrayForEach(op, ops)
    {
        const char *action = jstr(op, "action");
        if (!strcmp(action, "no_op"))
            continue;
        int id = jint(op, "rom_id");
        LocalSave *s = save_for(id);
        const LocalRom *rom = s && s->rom >= 0 ? &lr[s->rom] : rom_for_download(id);
        char text[400];
        snprintf(text, sizeof(text), "Saves %d/%d: %s", ++step, total, rom ? rom->stem : jstr(op, "file_name"));
        status(ui, text);
        fprintf(stderr, "saves: %s %d %s (%s)\n", action, id, rom ? rom->stem : "?", jstr(op, "reason"));
        long c = 0;

        if (!strcmp(action, "upload") && s) {
            if (!upload(&run, s, false, &c) && c == 409)
                action = "conflict";
            else
                continue;
        }
        if (!strcmp(action, "download")) {
            if (rom)
                download(&run, jint(op, "save_id"), rom, s, jstr(op, "emulator"));
            continue;
        }
        if (!strcmp(action, "delete") && s) {
            backup(&run, s->path, s->core); // deleted in RomM: put aside here
            r->removed++;
            continue;
        }
        if (!strcmp(action, "conflict") && s) {
            r->conflicts++;
            char a[40], bt[40] = "";
            show_time(s->mtime, a, sizeof(a));
            const char *su = jstr(op, "server_updated_at");
            snprintf(bt, sizeof(bt), "%.16s UTC", su[0] ? su : "?");
            if (bt[10] == 'T')
                bt[10] = ' ';
            char detail[300];
            snprintf(detail, sizeof(detail),
                     "Changed on both sides since the last sync.\n"
                     "On the Miyoo: %s\nIn RomM: %s", a, bt);
            ConflictChoice ch = ui && ui->conflict ? ui->conflict(ui->ud, rom ? rom->stem : s->stem, detail)
                                                   : CONFLICT_SKIP;
            if (ch == CONFLICT_DEVICE)
                upload(&run, s, true, &c);
            else if (ch == CONFLICT_SERVER && jint(op, "save_id"))
                download(&run, jint(op, "save_id"), rom, s, jstr(op, "emulator"));
            else
                r->skipped++;
        }
    }
    cJSON_Delete(plan);

    char path[64], body[96];
    snprintf(path, sizeof(path), "/api/sync/sessions/%d/complete", run.session);
    snprintf(body, sizeof(body), "{\"operations_completed\":%d,\"operations_failed\":%d}",
             r->uploaded + r->downloaded + r->removed, r->failed);
    net_postJson(path, body, true, &b, err, sizeof(err));
    buf_free(&b);
    cleanup();
}
