// Covers: one worker thread downloads the cover of the ROM asked for last
// to the app's cache folder, decodes and scales it. The main thread only
// draws what is ready; scrolling never waits for the network.
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cfg.h"
#include "gfx.h"
#include "net.h"
#include "romm.h"

#define SLOTS 32

typedef struct {
    int id;
    SDL_Surface *surf; // NULL with missing: none to be had
    bool missing;
    unsigned used;
} Slot;

static pthread_t th;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static bool running = false, quitting = false;
static Slot slots[SLOTS];
static unsigned clock_used = 0;
static int want_id = 0;
static char want_url[600], want_alt[600];

static void cache_dir(char *out, size_t size)
{
    snprintf(out, size, "%s/cache", g_home);
}

static void cache_path(int id, char *out, size_t size)
{
    snprintf(out, size, "%s/cache/%d.img", g_home, id);
}

bool cover_file(int rom_id, char *out, size_t size)
{
    cache_path(rom_id, out, size);
    struct stat st;
    return stat(out, &st) == 0 && st.st_size > 0;
}

static Slot *find(int id)
{
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].id == id)
            return &slots[i];
    return NULL;
}

static void store(int id, SDL_Surface *surf, bool missing)
{
    pthread_mutex_lock(&mx);
    Slot *s = find(id);
    if (!s) { // the least recently used slot
        s = &slots[0];
        for (int i = 1; i < SLOTS; i++)
            if (slots[i].used < s->used)
                s = &slots[i];
        if (s->surf)
            SDL_FreeSurface(s->surf);
        s->surf = NULL;
    }
    else if (s->surf && s->surf != surf) {
        SDL_FreeSurface(s->surf);
    }
    s->id = id;
    s->surf = surf;
    s->missing = missing;
    s->used = ++clock_used;
    pthread_mutex_unlock(&mx);
}

static SDL_Surface *load_scaled(const char *file)
{
    SDL_Surface *full = gfx_loadImage(file);
    if (!full)
        return NULL;
    SDL_Surface *s = gfx_scaleFit(full, COVER_W, COVER_H);
    SDL_FreeSurface(full);
    return s;
}

static bool fetch(const char *url, const char *file)
{
    if (!url[0])
        return false;
    char err[128];
    long code = net_download(url, file, 8 * 1024 * 1024, NULL, NULL, err, sizeof(err));
    if (code < 200 || code >= 300) {
        fprintf(stderr, "cover %s: %s\n", url, err);
        return false;
    }
    return true;
}

static void *worker(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&mx);
        while (!quitting && want_id == 0)
            pthread_cond_wait(&cv, &mx);
        if (quitting) {
            pthread_mutex_unlock(&mx);
            break;
        }
        int id = want_id;
        char url[600], alt[600];
        snprintf(url, sizeof(url), "%s", want_url);
        snprintf(alt, sizeof(alt), "%s", want_alt);
        want_id = 0;
        pthread_mutex_unlock(&mx);

        char file[CFG_STR + 64];
        cache_path(id, file, sizeof(file));
        SDL_Surface *s = NULL;
        struct stat st;
        if (stat(file, &st) == 0 && st.st_size > 0)
            s = load_scaled(file);
        if (!s && fetch(url, file))
            s = load_scaled(file); // NULL: a format stb cannot read (WebP)
        if (!s && fetch(alt, file))
            s = load_scaled(file);
        if (!s)
            unlink(file);
        store(id, s, s == NULL);
    }
    return NULL;
}

void cover_start(void)
{
    char dir[CFG_STR + 16];
    cache_dir(dir, sizeof(dir));
    mkdir(dir, 0755);
    quitting = false;
    running = pthread_create(&th, NULL, worker, NULL) == 0;
}

void cover_stop(void)
{
    if (running) {
        pthread_mutex_lock(&mx);
        quitting = true;
        pthread_cond_signal(&cv);
        pthread_mutex_unlock(&mx);
        pthread_join(th, NULL);
        running = false;
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].surf)
            SDL_FreeSurface(slots[i].surf);
        memset(&slots[i], 0, sizeof(slots[i]));
    }
}

// path_cover_* is relative to RomM's resources folder
static void server_url(const char *path, char *out, size_t size)
{
    if (!path[0])
        out[0] = '\0';
    else if (!strncmp(path, "http://", 7) || !strncmp(path, "https://", 8))
        snprintf(out, size, "%s", path);
    else if (!strncmp(path, "/assets/", 8))
        snprintf(out, size, "%s", path);
    else
        snprintf(out, size, "/assets/romm/resources/%s", path[0] == '/' ? path + 1 : path);
}

bool cover_fetchNow(const Rom *rom)
{
    char file[CFG_STR + 64], url[600];
    if (cover_file(rom->id, file, sizeof(file)))
        return true;
    server_url(rom->cover, url, sizeof(url));
    if (fetch(url, file))
        return true;
    if (!strncmp(rom->url_cover, "//", 2))
        snprintf(url, sizeof(url), "https:%s", rom->url_cover);
    else
        snprintf(url, sizeof(url), "%s", rom->url_cover);
    return fetch(url, file);
}

void cover_request(const Rom *rom)
{
    if (!rom || !running)
        return;
    pthread_mutex_lock(&mx);
    Slot *s = find(rom->id);
    if (s) {
        s->used = ++clock_used;
        pthread_mutex_unlock(&mx);
        return;
    }
    want_id = rom->id;
    server_url(rom->cover, want_url, sizeof(want_url));
    snprintf(want_alt, sizeof(want_alt), "%s", rom->url_cover);
    // IGDB's links can start with "//"
    if (!strncmp(want_alt, "//", 2)) {
        char tmp[600];
        snprintf(tmp, sizeof(tmp), "https:%s", want_alt);
        snprintf(want_alt, sizeof(want_alt), "%s", tmp);
    }
    if (!want_url[0] && !want_alt[0]) {
        want_id = 0;
        pthread_mutex_unlock(&mx);
        store(rom->id, NULL, true);
        return;
    }
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mx);
}

bool cover_draw(int rom_id, int x, int y, int w, int h, bool *missing)
{
    bool drawn = false;
    if (missing)
        *missing = false;
    pthread_mutex_lock(&mx);
    Slot *s = find(rom_id);
    if (s && s->surf) {
        SDL_Surface *img = s->surf;
        int dw = img->w < w ? img->w : w, dh = img->h < h ? img->h : h;
        SDL_Rect src = {(img->w - dw) / 2, (img->h - dh) / 2, dw, dh};
        SDL_Rect dst = {x + (w - dw) / 2, y + (h - dh) / 2, 0, 0};
        SDL_BlitSurface(img, &src, g_screen, &dst);
        drawn = true;
    }
    else if (s && s->missing && missing)
        *missing = true;
    pthread_mutex_unlock(&mx);
    return drawn;
}

void cover_clearCache(void)
{
    char dir[CFG_STR + 16];
    cache_dir(dir, sizeof(dir));
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        char p[CFG_STR + 300];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        unlink(p);
    }
    closedir(d);
    pthread_mutex_lock(&mx);
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].surf)
            SDL_FreeSurface(slots[i].surf);
        memset(&slots[i], 0, sizeof(slots[i]));
    }
    pthread_mutex_unlock(&mx);
}
