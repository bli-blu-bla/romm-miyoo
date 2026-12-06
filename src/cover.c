// Covers: one worker thread downloads the cover of the ROM asked for last
// to the app's cache folder, decodes and scales it, then those of the games
// around it. The main thread only draws what is ready; scrolling never
// waits for the network. Whatever the worker has in hand gives way as soon
// as another cover is asked for: scrolled past, it is not finished first.
// The worker keeps one connection open: no TCP and TLS setup for each cover.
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
#define PREFETCH 6 // games around the selected one

typedef struct {
    int id;
    SDL_Surface *surf; // NULL with missing: none to be had
    bool missing;
    unsigned used;
} Slot;

typedef struct {
    int id; // 0: none
    char url[600]; // RomM's small cover
} Job;

static pthread_t th;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static bool running = false, quitting = false;
static Slot slots[SLOTS];
static unsigned clock_used = 0;
static Job want;                // asked for now: before the queue
static Job queue[PREFETCH];     // fetched ahead
static int queue_n = 0;
static int busy_id = 0;         // in the worker's hands
static NetConn *conn = NULL;    // the worker's, kept open between covers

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

// Another cover asked for (the one in hand is taken off `want`), or the
// app closing: the worker's job gives way
static bool newer_wanted(void)
{
    return __atomic_load_n(&want.id, __ATOMIC_RELAXED) != 0 || __atomic_load_n(&quitting, __ATOMIC_RELAXED);
}

static bool keep_going(void *ud, int64_t now, int64_t total)
{
    (void)ud;
    (void)now;
    (void)total;
    return !newer_wanted();
}

// 1 fetched, 0 failed, -1 given way
static int fetch(NetConn *c, const char *url, const char *file, bool may_give_way)
{
    if (!url[0])
        return 0;
    char err[128] = "";
    long code = net_downloadOn(c, url, file, 8 * 1024 * 1024, may_give_way ? keep_going : NULL, NULL, err,
                               sizeof(err));
    if (code >= 200 && code < 300)
        return 1;
    if (may_give_way && !strcmp(err, "Cancelled"))
        return -1;
    fprintf(stderr, "cover %s: %s\n", url, err);
    return 0;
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

// Where the cover is; false when RomM has none
static bool job_of(const Rom *rom, Job *j)
{
    memset(j, 0, sizeof(*j));
    j->id = rom->id;
    server_url(rom->cover, j->url, sizeof(j->url));
    return j->url[0] != '\0';
}

static void *worker(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&mx);
        while (!quitting && want.id == 0 && queue_n == 0)
            pthread_cond_wait(&cv, &mx);
        if (quitting) {
            pthread_mutex_unlock(&mx);
            break;
        }
        Job job;
        bool ahead = want.id == 0;
        if (!ahead) {
            job = want;
            want.id = 0;
        }
        else {
            job = queue[0];
            memmove(queue, queue + 1, --queue_n * sizeof(Job));
            if (find(job.id)) { // there already
                pthread_mutex_unlock(&mx);
                continue;
            }
        }
        busy_id = job.id;
        pthread_mutex_unlock(&mx);

        char file[CFG_STR + 64];
        cache_path(job.id, file, sizeof(file));
        SDL_Surface *s = NULL;
        bool gave_way = false;
        struct stat st;
        bool cached = stat(file, &st) == 0 && st.st_size > 0;
        if (!cached) {
            int r = fetch(conn, job.url, file, true);
            cached = r > 0;
            gave_way = r < 0;
        }
        // decoding takes a while on the console: not for one scrolled past
        // (its file stays in the cache for when it is wanted again)
        if (cached && !gave_way && !(gave_way = newer_wanted())) {
            s = load_scaled(file); // NULL: a format stb cannot read (WebP)
            if (!s)
                unlink(file);
        }
        if (gave_way) // asked for again when wanted
            fprintf(stderr, "cover %d: given way\n", job.id);
        else
            store(job.id, s, s == NULL);
        pthread_mutex_lock(&mx);
        busy_id = 0;
        pthread_mutex_unlock(&mx);
    }
    return NULL;
}

void cover_start(void)
{
    char dir[CFG_STR + 16];
    cache_dir(dir, sizeof(dir));
    mkdir(dir, 0755);
    quitting = false;
    conn = net_connNew();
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
    net_connFree(conn);
    conn = NULL;
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].surf)
            SDL_FreeSurface(slots[i].surf);
        memset(&slots[i], 0, sizeof(slots[i]));
    }
}

bool cover_fetchNow(const Rom *rom)
{
    char file[CFG_STR + 64];
    if (cover_file(rom->id, file, sizeof(file)))
        return true;
    Job j;
    return job_of(rom, &j) && fetch(NULL, j.url, file, false) > 0;
}

void cover_request(const Rom *rom)
{
    if (!rom || !running)
        return;
    pthread_mutex_lock(&mx);
    Slot *s = find(rom->id);
    if (s || rom->id == busy_id || rom->id == want.id) { // there, or on its way
        if (s)
            s->used = ++clock_used;
        pthread_mutex_unlock(&mx);
        return;
    }
    Job j;
    if (!job_of(rom, &j)) {
        pthread_mutex_unlock(&mx);
        store(rom->id, NULL, true);
        return;
    }
    want = j;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mx);
}

void cover_prefetch(const Rom *const *roms, int n)
{
    if (!running)
        return;
    pthread_mutex_lock(&mx);
    queue_n = 0;
    for (int i = 0; i < n && queue_n < PREFETCH; i++) {
        const Rom *r = roms[i];
        if (r && !find(r->id) && r->id != busy_id && r->id != want.id && job_of(r, &queue[queue_n]))
            queue_n++;
    }
    if (queue_n)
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
