/*
 * RomM client for RedOnion (Miyoo Mini Plus): browse and search a RomM
 * server's library with covers, and download games into Roms/.
 *
 * Screens: platforms -> games (a platform's, or a search's) -> details;
 * SELECT on a platform: its games only on the Miyoo, to upload to RomM.
 * START opens the settings (server, pairing code or login).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cjson/cJSON.h"

#include "cache.h"
#include "cfg.h"
#include "gfx.h"
#include "icons.h"
#include "net.h"
#include "platmap.h"
#include "romm.h"
#include "saves.h"
#include "srvlist.h"
#include "update.h"

#define PAGE 60
#define ROW_H 40
#define LIST_X 12
#define LIST_W 376
#define LIST_ROWS (BODY_H / ROW_H)
#define SIDE_X 400
#define SIDE_W 228
#define ICON_SZ 30 // console icons in the list of platforms

typedef enum { SCR_PLATFORMS, SCR_ROMS, SCR_DETAIL, SCR_LOCAL } Screen;

static bool quit = false;
static bool restart = false; // after an update: launch.sh starts the app again

static Platform *plats = NULL;
static int plat_n = 0, plat_sel = 0, plat_scroll = 0;
#define ROW_SEARCH 0
#define ROW_SAVES 1
#define PLAT_ROW0 2 // the first platform's row

// the last save sync
static SyncResult sync_last;
static bool sync_done = false;
static time_t sync_when = 0;

static Rom *roms = NULL;
static int rom_n = 0, rom_cap = 0, rom_total = 0, rom_sel = 0, rom_scroll = 0;
static int rom_platform = 0;     // platform id of the list, 0: all
static char rom_search[128] = ""; // search term of the list, "" none
static char rom_title[160] = "";

static int detail_scroll = 0;

static char server_label[128] = "";

static int install_on = -1; // RomM's "install on device": -1 not asked yet (the cache may say), -2 ask RomM
static Uint32 next_claim = 0;
static int claim_fails = 0;

/* ---------------------------------------------------------------- utils */

static void fmt_size(int64_t b, char *out, size_t size)
{
    if (b <= 0)
        snprintf(out, size, "-");
    else if (b < 1024 * 1024)
        snprintf(out, size, "%d KB", (int)((b + 1023) / 1024));
    else if (b < (int64_t)1024 * 1024 * 1024)
        snprintf(out, size, "%.1f MB", b / 1048576.0);
    else
        snprintf(out, size, "%.2f GB", b / 1073741824.0);
}

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static double jnum(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static bool jbool(const cJSON *o, const char *key)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, key));
}

// The strings of an array, joined with ", "
static void jjoin(const cJSON *arr, char *out, size_t size, int max)
{
    out[0] = '\0';
    const cJSON *v;
    int n = 0;
    cJSON_ArrayForEach(v, arr)
    {
        if (!cJSON_IsString(v) || !v->valuestring[0])
            continue;
        if (n >= max)
            break;
        size_t len = strlen(out);
        snprintf(out + len, size - len, "%s%s", n ? ", " : "", v->valuestring);
        n++;
    }
}

static void set_server_label(void)
{
    const char *p = strstr(g_cfg.url, "://");
    snprintf(server_label, sizeof(server_label), "%s", p ? p + 3 : g_cfg.url);
}

static void mkdirs(const char *path)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

// A file name from the server: no folders in it
static void safe_name(const char *in, char *out, size_t size)
{
    snprintf(out, size, "%s", in);
    for (char *p = out; *p; p++)
        if (*p == '/' || *p == '\\')
            *p = '_';
    if (!strcmp(out, ".") || !strcmp(out, ".."))
        snprintf(out, size, "_");
}

static bool path_exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

/* ---------------------------------------------------------------- input */

// The next button pressed (or repeated), SDLK_UNKNOWN when none in
// `wait_ms`. MENU and a closed window also set quit.
// Test runs (host build): ROMM_KEYS plays buttons, U D L R A B X Y,
// S start, E select, M menu, 1 L1, 2 R1, w wait; ROMM_SHOTS saves the
// screen before each one.
static SDLKey scripted_key(void)
{
    static const char *keys = NULL;
    static int shot = 0;
    if (!keys)
        keys = getenv("ROMM_KEYS");
    const char *dir = getenv("ROMM_SHOTS");
    SDL_Delay(600); // covers and the like arrive
    if (dir) {
        char p[512];
        snprintf(p, sizeof(p), "%s/%03d.bmp", dir, shot++);
        SDL_SaveBMP(g_screen, p);
    }
    char c = *keys;
    if (!c) {
        quit = true;
        return BTN_MENU;
    }
    keys++;
    switch (c) {
    case 'U': return SDLK_UP;
    case 'D': return SDLK_DOWN;
    case 'L': return SDLK_LEFT;
    case 'R': return SDLK_RIGHT;
    case 'A': return BTN_A;
    case 'B': return BTN_B;
    case 'X': return BTN_X;
    case 'Y': return BTN_Y;
    case 'S': return BTN_START;
    case 'E': return BTN_SELECT;
    case 'M': return BTN_MENU;
    case '1': return BTN_L1;
    case '2': return BTN_R1;
    default: return SDLK_UNKNOWN;
    }
}

static SDLKey next_key(int wait_ms)
{
    if (getenv("ROMM_KEYS"))
        return scripted_key();
    SDL_Event e;
    Uint32 until = SDL_GetTicks() + wait_ms;
    for (;;) {
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                quit = true;
                return BTN_MENU;
            }
            if (e.type == SDL_KEYDOWN)
                return e.key.keysym.sym;
        }
        if ((int)(until - SDL_GetTicks()) <= 0)
            return SDLK_UNKNOWN;
        SDL_Delay(8);
    }
}

/* ---------------------------------------------------------------- lists */

static void ensure_visible(int sel, int *scroll, int rows, int n)
{
    if (sel < *scroll)
        *scroll = sel;
    if (sel >= *scroll + rows)
        *scroll = sel - rows + 1;
    if (*scroll > n - rows)
        *scroll = n - rows;
    if (*scroll < 0)
        *scroll = 0;
}

static void draw_scrollbar(int x, int y, int h, int scroll, int rows, int n)
{
    if (n <= rows)
        return;
    gfx_round(x, y, 4, h, 2, C_PANEL2);
    int th = h * rows / n;
    if (th < 24)
        th = 24;
    int ty = y + (h - th) * scroll / (n - rows);
    gfx_round(x, ty, 4, th, 2, C_FAINT);
}

static void draw_row_bg(int y, bool selected)
{
    if (selected)
        gfx_selRow(LIST_X, y + 2, LIST_W, ROW_H - 4);
}

static int move_sel(SDLKey k, int sel, int n, int page)
{
    if (n <= 0)
        return 0;
    if (k == SDLK_UP)
        sel = sel > 0 ? sel - 1 : n - 1;
    else if (k == SDLK_DOWN)
        sel = sel < n - 1 ? sel + 1 : 0;
    else if (k == SDLK_LEFT || k == BTN_L1)
        sel = sel - page < 0 ? 0 : sel - page;
    else if (k == SDLK_RIGHT || k == BTN_R1)
        sel = sel + page > n - 1 ? n - 1 : sel + page;
    else if (k == BTN_L2)
        sel = 0;
    else if (k == BTN_R2)
        sel = n - 1;
    return sel;
}

/* -------------------------------------------------------------- dialogs */

static void draw_card(int w, int h, int *x, int *y)
{
    gfx_shade(0, 0, SCR_W, SCR_H, 150);
    *x = (SCR_W - w) / 2;
    *y = (SCR_H - h) / 2;
    gfx_round(*x - 1, *y - 1, w + 2, h + 2, 14, C_LINE);
    gfx_round(*x, *y, w, h, 13, C_PANEL);
}

// A message over the current picture, until A or B
static void message(const char *title, const char *text, Uint32 accent)
{
    SDL_Surface *under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    for (;;) {
        if (under)
            SDL_BlitSurface(under, NULL, g_screen, NULL);
        int x, y, w = 480;
        int lines = gfx_wrap(g_font.body, text, 0, 0, w - 48, 24, 0, 0, C_TEXT);
        if (lines > 9)
            lines = 9;
        int h = 110 + lines * 24;
        draw_card(w, h, &x, &y);
        gfx_round(x + 24, y + 26, 10, 10, 5, accent);
        gfx_text(g_font.title, title, x + 44, y + 16, C_TEXT, w - 68, ALIGN_LEFT);
        gfx_wrap(g_font.body, text, x + 24, y + 56, w - 48, 24, 0, 9, C_DIM);
        gfx_hint(x + w - 90, y + h - 36, "A", "OK");
        gfx_flip();
        SDLKey k = next_key(1000);
        if (k == BTN_A || k == BTN_B || k == BTN_START || quit)
            break;
    }
    if (under) { // the picture under the dialog back
        SDL_BlitSurface(under, NULL, g_screen, NULL);
        SDL_FreeSurface(under);
    }
}

// A yes/no question over the current picture
static bool confirm(const char *title, const char *text, const char *yes)
{
    SDL_Surface *under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    bool answer = false;
    for (;;) {
        if (under)
            SDL_BlitSurface(under, NULL, g_screen, NULL);
        int x, y, w = 480, h = 190;
        draw_card(w, h, &x, &y);
        gfx_text(g_font.title, title, x + 24, y + 16, C_TEXT, w - 48, ALIGN_LEFT);
        gfx_wrap(g_font.body, text, x + 24, y + 56, w - 48, 24, 0, 3, C_DIM);
        int hx = x + 24;
        hx += gfx_hint(hx, y + h - 38, "A", yes);
        gfx_hint(hx, y + h - 38, "B", "Cancel");
        gfx_flip();
        SDLKey k = next_key(1000);
        if (k == BTN_A) {
            answer = true;
            break;
        }
        if (k == BTN_B || quit)
            break;
    }
    if (under) { // the picture under the dialog back
        SDL_BlitSurface(under, NULL, g_screen, NULL);
        SDL_FreeSurface(under);
    }
    return answer;
}

// "Working" card shown while the main thread waits on the network
static void loading(const char *text)
{
    int x, y, w = 340, h = 96;
    draw_card(w, h, &x, &y);
    gfx_spinner(x + 46, y + h / 2, 14, SDL_GetTicks());
    gfx_text(g_font.body, text, x + 80, y + h / 2 - 12, C_TEXT, w - 100, ALIGN_LEFT);
    gfx_flip();
}

// A card with a bar: `now` of `total` steps (total 0: none yet)
static void step_card(const char *title, const char *line, int64_t now, int64_t total)
{
    int x, y, w = 500, h = 150;
    draw_card(w, h, &x, &y);
    gfx_text(g_font.title, title, x + 24, y + 16, C_TEXT, w - 48, ALIGN_LEFT);
    gfx_text(g_font.body, line, x + 24, y + 56, C_DIM, w - 48, ALIGN_LEFT);
    int bx = x + 24, by = y + 100, bw = w - 48;
    gfx_round(bx, by, bw, 14, 7, C_BG);
    if (total > 0 && now > 0) {
        int fw = (int)(bw * (double)(now > total ? total : now) / total);
        if (fw >= 14)
            gfx_round(bx, by, fw, 14, 7, C_ACCENT);
    }
    gfx_flip();
}

static void net_failed(const char *what, const char *err)
{
    char text[400];
    snprintf(text, sizeof(text), "%s\n\n%s\n\nIs WiFi on and the server reachable? Check the settings (START).",
             what, err && err[0] ? err : "No answer from the server.");
    message("Connection problem", text, C_RED);
}

/* ------------------------------------------------------------- keyboard */

static const char *kb_rows[2][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl@", "zxcvbnm-_."},
    {"!#$%&+=?:/", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM,()"},
};
static const char *kb_keys[] = {"SHIFT", "SPACE", "DEL", "OK"};

// Text entry with an on-screen keyboard. Returns false when cancelled.
// A types, B deletes (cancels when empty), Y space, X delete,
// SELECT shift, START done.
static bool keyboard(const char *title, char *text, size_t size, bool secret)
{
    char buf[CFG_STR];
    snprintf(buf, sizeof(buf), "%s", text);
    int row = 1, col = 0, shift = 0;
    SDL_Surface *under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    bool done = false, ok = false;
    while (!done && !quit) {
        if (under)
            SDL_BlitSurface(under, NULL, g_screen, NULL);
        gfx_shade(0, 0, SCR_W, SCR_H, 150);
        int x = 10, y = 92, w = 620, h = 378;
        gfx_round(x, y, w, h, 14, C_PANEL);
        gfx_text(g_font.title, title, x + 20, y + 12, C_TEXT, w - 40, ALIGN_LEFT);
        // the text field
        gfx_round(x + 16, y + 50, w - 32, 44, 10, C_BG);
        char shown[CFG_STR];
        if (secret) {
            size_t n = strlen(buf);
            if (n > sizeof(shown) - 1)
                n = sizeof(shown) - 1;
            memset(shown, '*', n);
            shown[n] = '\0';
        }
        else
            snprintf(shown, sizeof(shown), "%s", buf);
        // the end of a long text stays in sight
        const char *vis = shown;
        while (*vis && gfx_textW(g_font.body, vis) > w - 64)
            vis++;
        int tw = gfx_text(g_font.body, vis, x + 30, y + 60, C_TEXT, 0, ALIGN_LEFT);
        if ((SDL_GetTicks() / 500) % 2 == 0)
            gfx_fill(x + 32 + tw, y + 60, 2, 24, C_ACCENT);

        // the keys
        int ky = y + 108, kw = 58, kh = 40, gap = 2;
        for (int r = 0; r < 4; r++) {
            const char *keys = kb_rows[shift][r];
            for (int c = 0; c < 10; c++) {
                int kx = x + 18 + c * (kw + gap), yy = ky + r * (kh + gap);
                bool sel = r == row && c == col;
                gfx_round(kx, yy, kw, kh, 8, sel ? C_LABEL : C_PANEL2);
                char s[2] = {keys[c], '\0'};
                gfx_text(g_font.body, s, kx + kw / 2, yy + 9, sel ? C_LABEL_INK : C_TEXT, 0, ALIGN_CENTER);
            }
        }
        int sy = ky + 4 * (kh + gap);
        int sw[4] = {118, 238, 118, 118}, sx = x + 18;
        for (int c = 0; c < 4; c++) {
            bool sel = row == 4 && col == c;
            Uint32 bg = sel ? C_LABEL : (c == 3 ? C_ACCENT : C_PANEL2);
            if (c == 0 && shift && !sel)
                bg = C_FAINT;
            gfx_round(sx, sy, sw[c], kh, 8, bg);
            gfx_text(g_font.small, kb_keys[c], sx + sw[c] / 2, sy + 11, sel ? C_LABEL_INK : C_TEXT, 0, ALIGN_CENTER);
            sx += sw[c] + gap;
        }
        int hx = x + 18, hy = y + h - 34;
        hx += gfx_hint(hx, hy, "A", "Type");
        hx += gfx_hint(hx, hy, "B", "Delete");
        hx += gfx_hint(hx, hy, "Y", "Space");
        hx += gfx_hint(hx, hy, "SEL", "Shift");
        gfx_hint(hx, hy, "START", "Done");
        gfx_flip();

        SDLKey k = next_key(250);
        size_t len = strlen(buf);
        if (k == SDLK_UP)
            row = (row + 4) % 5;
        else if (k == SDLK_DOWN)
            row = (row + 1) % 5;
        else if (k == SDLK_LEFT)
            col = row == 4 ? (col + 3) % 4 : (col + 9) % 10;
        else if (k == SDLK_RIGHT)
            col = row == 4 ? (col + 1) % 4 : (col + 1) % 10;
        else if (k == BTN_SELECT)
            shift = !shift;
        else if (k == BTN_Y) {
            if (len + 1 < sizeof(buf)) {
                buf[len] = ' ';
                buf[len + 1] = '\0';
            }
        }
        else if (k == BTN_X || (k == BTN_B && len > 0)) {
            while (len > 0 && ((unsigned char)buf[len - 1] & 0xC0) == 0x80)
                len--; // a whole UTF-8 character
            if (len > 0)
                buf[len - 1] = '\0';
        }
        else if (k == BTN_B) {
            done = true;
        }
        else if (k == BTN_START) {
            done = ok = true;
        }
        else if (k == BTN_A) {
            if (row == 4) {
                if (col == 0)
                    shift = !shift;
                else if (col == 1 && len + 1 < sizeof(buf)) {
                    buf[len] = ' ';
                    buf[len + 1] = '\0';
                }
                else if (col == 2 && len > 0)
                    buf[len - 1] = '\0';
                else if (col == 3)
                    done = ok = true;
            }
            else if (len + 1 < sizeof(buf)) {
                buf[len] = kb_rows[shift][row][col];
                buf[len + 1] = '\0';
            }
        }
        if (row == 4 && col > 3)
            col = 3;
    }
    if (under) { // the picture under the dialog back
        SDL_BlitSurface(under, NULL, g_screen, NULL);
        SDL_FreeSurface(under);
    }
    if (ok)
        snprintf(text, size, "%s", buf);
    return ok;
}

/* -------------------------------------------------------------- the API */

static cJSON *api_get(const char *path, const char *what)
{
    Buf b;
    char err[256] = "";
    long code = net_get(path, &b, err, sizeof(err));
    if (code < 200 || code >= 300) {
        fprintf(stderr, "GET %s: %ld %s\n", path, code, err);
        buf_free(&b);
        net_failed(what, err);
        return NULL;
    }
    cJSON *j = cJSON_Parse(b.data ? b.data : "");
    buf_free(&b);
    if (!j)
        net_failed(what, "The answer was not understood (is the URL RomM's?)");
    return j;
}

static void plat_free(void)
{
    free(plats);
    plats = NULL;
    plat_n = 0;
}

static int cmp_plat(const void *a, const void *b)
{
    return strcasecmp(((const Platform *)a)->name, ((const Platform *)b)->name);
}

// The platforms, from the cache when not a day old (fresh: from RomM)
// The games in Roms/<folder> (files and game folders), 0 without one
static int local_games(const char *folder)
{
    if (!folder[0])
        return 0;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/%s", g_cfg.roms_root, folder);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
        n += !saves_notGame(e->d_name);
    closedir(d);
    return n;
}

static bool load_platforms(bool fresh)
{
    cJSON *j = NULL;
    // all of RomM's platforms, also those without games: games on the Miyoo can go there
    char *kept = fresh ? NULL : cache_get("platforms_all", CACHE_DAY);
    if (kept) {
        j = cJSON_Parse(kept);
        free(kept);
    }
    if (!cJSON_IsArray(j)) {
        cJSON_Delete(j);
        loading("Loading platforms...");
        j = api_get("/api/platforms", "The platforms could not be loaded.");
        if (!j)
            return false;
        // kept: only what is used here, RomM's answer is long
        cJSON *keep = cJSON_CreateArray();
        const cJSON *p;
        static const char *const fields[] = {"custom_name", "display_name", "name", "slug", "fs_slug"};
        cJSON_ArrayForEach(p, j)
        {
            cJSON *o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "id", jnum(p, "id"));
            cJSON_AddNumberToObject(o, "rom_count", jnum(p, "rom_count"));
            for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++)
                cJSON_AddStringToObject(o, fields[f], jstr(p, fields[f]));
            cJSON_AddItemToArray(keep, o);
        }
        char *text = cJSON_PrintUnformatted(keep);
        if (text)
            cache_put("platforms_all", text);
        free(text);
        cJSON_Delete(j);
        j = keep;
    }
    plat_free();
    int n = cJSON_GetArraySize(j), none_rom = 0, hidden = 0, missing = 0;
    // room for the Roms folders RomM has no platform of
    static char folders[160][64];
    int nf = platmap_listRomFolders(folders, 160);
    plats = calloc(n + nf + 1, sizeof(Platform));
    char (*taken)[64] = calloc(n + 1, 64); // the folders of RomM's platforms, also the hidden ones
    int nt = 0;
    const cJSON *p;
    cJSON_ArrayForEach(p, j)
    {
        int count = (int)jnum(p, "rom_count");
        Platform *pl = &plats[plat_n++];
        pl->id = (int)jnum(p, "id");
        pl->count = count;
        const char *name = jstr(p, "custom_name");
        if (!name[0])
            name = jstr(p, "display_name");
        if (!name[0])
            name = jstr(p, "name");
        snprintf(pl->name, sizeof(pl->name), "%s", name);
        snprintf(pl->slug, sizeof(pl->slug), "%s", jstr(p, "slug"));
        snprintf(pl->fs_slug, sizeof(pl->fs_slug), "%s", jstr(p, "fs_slug"));
        if (!platmap_folder(pl->slug, pl->fs_slug, pl->folder, sizeof(pl->folder)))
            pl->folder[0] = '\0';
        if (pl->folder[0] && taken)
            snprintf(taken[nt++], 64, "%s", pl->folder);
        pl->local = local_games(pl->folder);
        // shown: with games on the Miyoo, the others unless hidden (also without games in RomM: to upload to)
        if (pl->local == 0 && g_cfg.hide_platforms) {
            hidden++;
            plat_n--;
        }
        else
            none_rom += count <= 0;
    }
    cJSON_Delete(j);
    // folders with games RomM has no platform for: to create it there and upload them
    for (int f = 0; f < nf; f++) {
        char slug[64];
        bool known = false;
        for (int t = 0; t < nt && !known; t++)
            known = !strcasecmp(taken[t], folders[f]);
        if (known || !platmap_slug(folders[f], slug, sizeof(slug)))
            continue;
        int local = local_games(folders[f]);
        if (local == 0)
            continue;
        Platform *pl = &plats[plat_n++];
        const char *label = icons_label(folders[f]);
        snprintf(pl->name, sizeof(pl->name), "%s", label ? label : folders[f]);
        snprintf(pl->slug, sizeof(pl->slug), "%s", slug);
        snprintf(pl->fs_slug, sizeof(pl->fs_slug), "%s", slug);
        snprintf(pl->folder, sizeof(pl->folder), "%s", folders[f]);
        pl->local = local;
        pl->missing = true;
        missing++;
    }
    free(taken);
    fprintf(stderr, "platforms: %d shown (%d none in RomM, %d not in RomM), %d without games here hidden\n",
            plat_n, none_rom, missing, hidden);
    qsort(plats, plat_n, sizeof(Platform), cmp_plat);
    if (plat_sel >= plat_n + PLAT_ROW0)
        plat_sel = 0;
    return true;
}

static void roms_clear(void)
{
    for (int i = 0; i < rom_n; i++)
        free(roms[i].summary);
    rom_n = 0;
    rom_total = 0;
    rom_sel = rom_scroll = 0;
}

static void parse_rom(const cJSON *r, Rom *rom)
{
    memset(rom, 0, sizeof(*rom));
    rom->installed = -1;
    rom->id = (int)jnum(r, "id");
    rom->platform_id = (int)jnum(r, "platform_id");
    const char *name = jstr(r, "name");
    if (!name[0])
        name = jstr(r, "fs_name_no_tags");
    if (!name[0])
        name = jstr(r, "fs_name");
    snprintf(rom->name, sizeof(rom->name), "%s", name);
    snprintf(rom->fs_name, sizeof(rom->fs_name), "%s", jstr(r, "fs_name"));
    snprintf(rom->fs_name_no_ext, sizeof(rom->fs_name_no_ext), "%s", jstr(r, "fs_name_no_ext"));
    snprintf(rom->platform_slug, sizeof(rom->platform_slug), "%s", jstr(r, "platform_slug"));
    snprintf(rom->platform_fs_slug, sizeof(rom->platform_fs_slug), "%s", jstr(r, "platform_fs_slug"));
    const char *pn = jstr(r, "platform_custom_name");
    if (!pn[0])
        pn = jstr(r, "platform_display_name");
    snprintf(rom->platform_name, sizeof(rom->platform_name), "%s", pn);
    rom->size = (int64_t)jnum(r, "fs_size_bytes");
    rom->multi = jbool(r, "has_multiple_files");
    rom->file_count = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(r, "files"));
    // RomM's small cover (it makes it of the large one when it scans): enough
    // for the screen and Onion's box art, quick to fetch and to decode
    snprintf(rom->cover, sizeof(rom->cover), "%s", jstr(r, "path_cover_small"));
    jjoin(cJSON_GetObjectItemCaseSensitive(r, "regions"), rom->regions, sizeof(rom->regions), 4);
    const cJSON *meta = cJSON_GetObjectItemCaseSensitive(r, "metadatum");
    if (cJSON_IsObject(meta)) {
        jjoin(cJSON_GetObjectItemCaseSensitive(meta, "genres"), rom->genres, sizeof(rom->genres), 3);
        jjoin(cJSON_GetObjectItemCaseSensitive(meta, "companies"), rom->companies, sizeof(rom->companies), 2);
        double d = jnum(meta, "first_release_date");
        if (d > 0) {
            time_t t = (time_t)(d > 1e11 ? d / 1000 : d); // ms or s
            struct tm tm;
            if (gmtime_r(&t, &tm))
                rom->year = tm.tm_year + 1900;
        }
    }
    const char *summary = jstr(r, "summary");
    rom->summary = summary[0] ? strdup(summary) : NULL;
}

// The next page of the current list (platform or search)
static bool load_roms_page(void)
{
    char path[1024];
    int n = snprintf(path, sizeof(path), "/api/roms?limit=%d&offset=%d&with_char_index=false&with_filter_values=false",
                     PAGE, rom_n);
    if (rom_platform)
        n += snprintf(path + n, sizeof(path) - n, "&platform_ids=%d", rom_platform);
    if (rom_search[0]) {
        char *e = net_escape(rom_search);
        n += snprintf(path + n, sizeof(path) - n, "&search_term=%s", e);
        free(e);
    }
    else
        snprintf(path + n, sizeof(path) - n, "&order_by=name&order_dir=asc");

    loading(rom_n ? "Loading more..." : "Loading games...");
    cJSON *j = api_get(path, "The games could not be loaded.");
    if (!j)
        return false;
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(j, "items");
    rom_total = (int)jnum(j, "total");
    int add = cJSON_GetArraySize(items);
    if (rom_n + add > rom_cap) {
        int cap = rom_cap ? rom_cap * 2 : 128;
        while (cap < rom_n + add)
            cap *= 2;
        Rom *p = realloc(roms, cap * sizeof(Rom));
        if (!p) {
            cJSON_Delete(j);
            return false;
        }
        roms = p;
        rom_cap = cap;
    }
    const cJSON *r;
    cJSON_ArrayForEach(r, items)
    {
        parse_rom(r, &roms[rom_n++]);
    }
    if (add == 0 || rom_total < rom_n)
        rom_total = rom_n; // no more to come
    cJSON_Delete(j);
    return true;
}

static bool open_list(int platform_id, const char *search, const char *title)
{
    roms_clear();
    rom_platform = platform_id;
    snprintf(rom_search, sizeof(rom_search), "%s", search ? search : "");
    snprintf(rom_title, sizeof(rom_title), "%s", title);
    return load_roms_page();
}

/* ------------------------------------------------------------ installed */

static Platform *platform_of(const Rom *rom)
{
    for (int i = 0; i < plat_n; i++)
        if (plats[i].id == rom->platform_id)
            return &plats[i];
    return NULL;
}

static bool rom_folder(const Rom *rom, char *out, size_t size)
{
    Platform *p = platform_of(rom);
    if (p && p->folder[0]) {
        snprintf(out, size, "%s", p->folder);
        return true;
    }
    return platmap_folder(rom->platform_slug, rom->platform_fs_slug, out, size);
}

// Where the game goes: Roms/<folder>/<file>, or a folder for a game of
// several files
static bool rom_dest(const Rom *rom, char *out, size_t size)
{
    char folder[64], name[256];
    if (!rom_folder(rom, folder, sizeof(folder)))
        return false;
    safe_name(rom->fs_name, name, sizeof(name));
    snprintf(out, size, "%s/%s/%s", g_cfg.roms_root, folder, name);
    return true;
}

static bool rom_installed(Rom *rom)
{
    if (rom->installed < 0) {
        char dest[PATH_MAX];
        rom->installed = rom_dest(rom, dest, sizeof(dest)) && path_exists(dest) ? 1 : 0;
    }
    return rom->installed == 1;
}

/* ------------------------------------------------------------- download */

typedef struct {
    const Rom *rom;
    Uint32 started, last_draw;
    int64_t last_bytes;
    Uint32 last_t;
    double speed;
    bool cancel;
    SDL_Surface *under;
    const char *title;
} Progress;

static bool progress_cb(void *ud, int64_t now, int64_t total)
{
    Progress *pr = ud;
    Uint32 t = SDL_GetTicks();
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT)
            pr->cancel = true;
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == BTN_B)
            pr->cancel = true;
    }
    if (pr->cancel)
        return false;
    if (t - pr->last_draw < 100)
        return true;
    pr->last_draw = t;
    if (total <= 0)
        total = pr->rom->size;
    if (t - pr->last_t >= 500) { // speed from the last half second
        double inst = (now - pr->last_bytes) * 1000.0 / (t - pr->last_t);
        pr->speed = pr->speed > 0 ? pr->speed * 0.6 + inst * 0.4 : inst;
        pr->last_bytes = now;
        pr->last_t = t;
    }

    if (pr->under)
        SDL_BlitSurface(pr->under, NULL, g_screen, NULL);
    int x, y, w = 500, h = 196;
    draw_card(w, h, &x, &y);
    gfx_text(g_font.title, pr->title, x + 24, y + 16, C_TEXT, w - 48, ALIGN_LEFT);
    gfx_text(g_font.body, pr->rom->name, x + 24, y + 54, C_DIM, w - 48, ALIGN_LEFT);
    int bx = x + 24, by = y + 92, bw = w - 48;
    gfx_round(bx, by, bw, 14, 7, C_BG);
    if (total > 0) {
        int fw = (int)(bw * (double)now / total);
        if (fw > bw)
            fw = bw;
        if (fw >= 14)
            gfx_round(bx, by, fw, 14, 7, C_ACCENT);
    }
    else { // size unknown: a moving block
        int pos = (t / 6) % (bw - 80);
        gfx_round(bx + pos, by, 80, 14, 7, C_ACCENT);
    }
    char a[32], b[32], s[32], line[160];
    fmt_size(now, a, sizeof(a));
    fmt_size(total, b, sizeof(b));
    fmt_size((int64_t)pr->speed, s, sizeof(s));
    if (total > 0 && pr->speed > 1) {
        int left = (int)((total - now) / pr->speed);
        snprintf(line, sizeof(line), "%s of %s  -  %s/s  -  %d:%02d left", a, b, s, left / 60, left % 60);
        gfx_text(g_font.body, line, x + 24, y + 116, C_TEXT, bw - 60, ALIGN_LEFT);
        char pct[8];
        snprintf(pct, sizeof(pct), "%d%%", (int)(now * 100 / total));
        gfx_text(g_font.body, pct, x + w - 24, y + 116, C_ACCENT, 0, ALIGN_RIGHT);
    }
    else {
        snprintf(line, sizeof(line), "%s  -  %s/s", a, s);
        gfx_text(g_font.body, line, x + 24, y + 116, C_TEXT, bw, ALIGN_LEFT);
    }
    gfx_hint(x + 24, y + h - 38, "B", "Cancel");
    gfx_flip();
    return true;
}

static int run(const char *const argv[])
{
    pid_t pid = fork();
    if (pid == 0) {
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    if (pid < 0)
        return -1;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Pick a Roms folder for a platform without one; saved for next time
static bool choose_folder(const char *slug, const char *name, char *out, size_t size)
{
    static char names[256][64];
    int n = platmap_listRomFolders(names, 256);
    if (n == 0) {
        message("No Roms folder", "The Roms folder on the SD card was not found.", C_RED);
        return false;
    }
    int sel = 0, scroll = 0, rows = 7;
    SDL_Surface *under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    bool ok = false;
    for (;;) {
        if (under)
            SDL_BlitSurface(under, NULL, g_screen, NULL);
        int x, y, w = 460, h = 410;
        draw_card(w, h, &x, &y);
        gfx_text(g_font.title, "Choose the folder", x + 24, y + 14, C_TEXT, w - 48, ALIGN_LEFT);
        char sub[200];
        snprintf(sub, sizeof(sub), "Where do %s games go? (Roms/...)", name);
        gfx_text(g_font.small, sub, x + 24, y + 48, C_DIM, w - 48, ALIGN_LEFT);
        ensure_visible(sel, &scroll, rows, n);
        for (int i = 0; i < rows && scroll + i < n; i++) {
            int ry = y + 76 + i * 38;
            bool s = scroll + i == sel;
            if (s)
                gfx_selRow(x + 16, ry, w - 40, 34);
            gfx_text(g_font.body, names[scroll + i], x + 34, ry + 6, s ? C_LABEL_INK : C_DIM, w - 74, ALIGN_LEFT);
        }
        draw_scrollbar(x + w - 16, y + 76, rows * 38, scroll, rows, n);
        int hx = x + 24;
        hx += gfx_hint(hx, y + h - 38, "A", "Use this folder");
        gfx_hint(hx, y + h - 38, "B", "Cancel");
        gfx_flip();
        SDLKey k = next_key(1000);
        if (k == BTN_A) {
            snprintf(out, size, "%s", names[sel]);
            cfg_mapSet(slug, names[sel]);
            ok = true;
            break;
        }
        if (k == BTN_B || quit)
            break;
        sel = move_sel(k, sel, n, rows);
    }
    if (under) { // the picture under the dialog back
        SDL_BlitSurface(under, NULL, g_screen, NULL);
        SDL_FreeSurface(under);
    }
    return ok;
}

static void save_boxart(const Rom *rom, const char *folder, const char *name)
{
    char src[PATH_MAX], dir[PATH_MAX], dest[PATH_MAX + 64];
    if (!g_cfg.save_covers || !cover_file(rom->id, src, sizeof(src)))
        return;
    snprintf(dir, sizeof(dir), "%s/%s/Imgs", g_cfg.roms_root, folder);
    snprintf(dest, sizeof(dest), "%s/%s.png", dir, name);
    if (path_exists(dest))
        return;
    SDL_Surface *full = gfx_loadImage(src);
    if (!full)
        return;
    SDL_Surface *s = gfx_scaleFit(full, 250, 360);
    SDL_FreeSurface(full);
    if (s) {
        mkdirs(dir);
        gfx_savePng(s, dest);
        SDL_FreeSurface(s);
    }
}

typedef enum { DL_DONE, DL_ALREADY, DL_FAILED, DL_CANCELLED } DlResult;

// Downloads a game into its Roms folder. remote: a request sent from
// RomM: no questions (a game already there is not downloaded again) and
// no messages; the outcome is returned with the reason for a failure.
static DlResult download_rom(Rom *rom, bool remote, char *reason, size_t rlen)
{
    char folder[64];
    if (!rom_folder(rom, folder, sizeof(folder))) {
        const char *name = rom->platform_name[0] ? rom->platform_name : rom->platform_slug;
        if (!choose_folder(rom->platform_slug, name, folder, sizeof(folder))) {
            snprintf(reason, rlen, "No folder chosen on the device for %s", name);
            return remote ? DL_FAILED : DL_CANCELLED;
        }
        for (int i = 0; i < plat_n; i++)
            if (!strcasecmp(plats[i].slug, rom->platform_slug))
                snprintf(plats[i].folder, sizeof(plats[i].folder), "%s", folder);
        for (int i = 0; i < rom_n; i++)
            if (roms[i].platform_id == rom->platform_id)
                roms[i].installed = -1;
    }
    char dir[PATH_MAX], name[256], dest[PATH_MAX + 260];
    snprintf(dir, sizeof(dir), "%s/%s", g_cfg.roms_root, folder);
    safe_name(rom->fs_name, name, sizeof(name));
    snprintf(dest, sizeof(dest), "%s/%s", dir, name);
    mkdirs(dir);

    if (path_exists(dest)) {
        if (remote) {
            snprintf(reason, rlen, "Already in Roms/%s", folder);
            return DL_ALREADY;
        }
        char q[400];
        snprintf(q, sizeof(q), "Roms/%s/%s is already there. Download it again?", folder, name);
        if (!confirm("Already installed", q, "Replace"))
            return DL_CANCELLED;
    }
    struct statvfs vfs;
    if (statvfs(dir, &vfs) == 0 && rom->size > 0) {
        unsigned long long avail = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
        unsigned long long need = (unsigned long long)rom->size * (rom->multi ? 2 : 1) + 8 * 1024 * 1024;
        if (avail < need) {
            char a[32], b[32];
            fmt_size((int64_t)avail, a, sizeof(a));
            fmt_size((int64_t)need, b, sizeof(b));
            snprintf(reason, rlen, "Not enough space on the SD card: %s free, %s needed", a, b);
            if (!remote) {
                char t[200];
                snprintf(t, sizeof(t), "Free on the SD card: %s\nNeeded: %s", a, b);
                message("Not enough space", t, C_RED);
            }
            return DL_FAILED;
        }
    }

    char path[1024];
    char *e = net_escape(rom->fs_name);
    snprintf(path, sizeof(path), "/api/roms/%d/content/%s", rom->id, e);
    free(e);
    // a game of several files comes zipped: unpacked into a folder
    char zip[PATH_MAX + 64];
    snprintf(zip, sizeof(zip), "%s/.romm-%d.zip", dir, rom->id);
    const char *target = rom->multi ? zip : dest;

    Progress pr = {.rom = rom, .started = SDL_GetTicks(), .last_t = SDL_GetTicks(),
                   .title = remote ? "Sent from RomM" : "Downloading"};
    pr.under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    char err[256] = "";
    long code = net_download(path, target, 0, progress_cb, &pr, err, sizeof(err));
    if (pr.under) {
        SDL_BlitSurface(pr.under, NULL, g_screen, NULL);
        SDL_FreeSurface(pr.under);
    }
    if (pr.cancel) {
        snprintf(reason, rlen, "Cancelled on the device");
        return DL_CANCELLED;
    }
    if (code < 200 || code >= 300) {
        snprintf(reason, rlen, "Download failed: %s", err[0] ? err : "no answer");
        if (!remote)
            net_failed("The download failed.", err);
        return DL_FAILED;
    }

    char note[600] = "";
    if (rom->multi) {
        loading("Unpacking...");
        mkdirs(dest);
        const char *argv[] = {"unzip", "-o", "-q", zip, "-d", dest, NULL};
        if (run(argv) == 0)
            unlink(zip);
        else {
            char kept[PATH_MAX + 300];
            snprintf(kept, sizeof(kept), "%s.zip", dest);
            rmdir(dest);
            rename(zip, kept);
            snprintf(note, sizeof(note), "\n\nIt could not be unpacked: kept as %s.zip.", name);
        }
    }

    // the game list is read again when Onion opens the console
    char cache[PATH_MAX + 80];
    snprintf(cache, sizeof(cache), "%s/%s_cache6.db", dir, folder);
    unlink(cache);
    if (g_cfg.save_covers && remote)
        cover_fetchNow(rom); // not shown on the device: not in the cache yet
    save_boxart(rom, folder, rom->multi ? name : (rom->fs_name_no_ext[0] ? rom->fs_name_no_ext : name));
    saves_remember(rom->id, folder, name); // its saves are synced
    for (int i = 0; i < rom_n; i++)
        if (roms[i].id == rom->id)
            roms[i].installed = 1;
    rom->installed = 1;
    snprintf(reason, rlen, "Saved to Roms/%s%s", folder, note[0] ? " (as a zip)" : "");

    if (!remote) {
        char text[900];
        char sz[32];
        fmt_size(rom->size, sz, sizeof(sz));
        snprintf(text, sizeof(text), "%s (%s)\n\nSaved to Roms/%s. It is in the game list now.%s",
                 rom->name, sz, folder, note);
        message("Installed", text, C_GREEN);
    }
    return DL_DONE;
}

static void download(Rom *rom)
{
    char reason[300];
    download_rom(rom, false, reason, sizeof(reason));
}

/* --------------------------------------------------------------- upload */

// Games on the Miyoo that RomM does not have, for one platform: uploaded
// in chunks (/api/roms/upload/...), then RomM is asked to scan the
// platform so they show up.

#define UPLOAD_CHUNK (4 * 1024 * 1024)

typedef enum { UP_NEW, UP_DONE, UP_THERE, UP_FAILED } UpState;

typedef struct {
    char name[256]; // file (or folder) in Roms/<folder>
    int64_t size;
    bool dir;       // a game of several files: not uploaded
    UpState state;
    char err[160];  // why UP_FAILED
} LocalGame;

static LocalGame *lg = NULL;
static int lg_n = 0, lg_cap = 0, lg_sel = 0, lg_scroll = 0;
static Platform lg_plat;  // the platform of the list
static int lg_uploaded = 0; // not yet scanned by RomM
static int up_i = 0, up_n = 0; // "Upload all": the game being uploaded (from 1), of how many
static int plats_stale = 0; // uploaded to and scanned: its count in the platform list is old

static int cmp_local(const void *a, const void *b)
{
    return strcasecmp(((const LocalGame *)a)->name, ((const LocalGame *)b)->name);
}

static void names_progress(void *ud, int done, int total, bool full)
{
    (void)ud;
    char line[128];
    if (total > 0)
        snprintf(line, sizeof(line), full ? "RomM's games: %d of %d" : "Changed in RomM: %d of %d", done, total);
    else
        snprintf(line, sizeof(line), full ? "RomM's games: %d" : "Nothing changed in RomM", done);
    step_card("Comparing with RomM", line, done, total);
}

// RomM has Roms/<folder>/<name>: by its file name, or remembered as one of its games
static bool in_romm(const SrvList *l, char **names, const char *folder, const char *name)
{
    char stem[256];
    snprintf(stem, sizeof(stem), "%s", name);
    char *dot = strrchr(stem, '.');
    if (dot && dot != stem)
        *dot = '\0';
    for (int i = 0; i < l->n; i++)
        if (!strcasecmp(names[i], name) || !strcasecmp(names[i], stem) ||
            !strcasecmp(l->r[i].fs_name_no_ext, name) || !strcasecmp(l->r[i].fs_name_no_ext, stem))
            return true;
    int id = saves_knownId(folder, name);
    return id && srvlist_hasId(l, id);
}

static bool open_local(const Platform *p)
{
    if (!p->folder[0]) {
        message("No folder", "This platform has no folder on the Miyoo yet: it is chosen at the first download.",
                C_YELLOW);
        return false;
    }
    lg_plat = *p;
    lg_n = lg_sel = lg_scroll = 0;
    lg_uploaded = 0;
    step_card("Comparing with RomM", "Asking RomM what is new...", 0, 0);
    SrvList sl;
    long code = 0;
    char err[256] = "";
    if (!srvlist_load(p->id, &sl, names_progress, NULL, &code, err, sizeof(err))) {
        net_failed("The games in RomM could not be loaded.", err);
        return false;
    }
    char **sv = malloc((sl.n ? sl.n : 1) * sizeof(char *)); // file names as the app saves them
    for (int i = 0; i < sl.n; i++) {
        char fs[256];
        safe_name(sl.r[i].fs_name, fs, sizeof(fs));
        sv[i] = strdup(fs);
    }
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/%s", g_cfg.roms_root, p->folder);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (saves_notGame(e->d_name))
            continue;
        if (in_romm(&sl, sv, p->folder, e->d_name))
            continue;
        char p2[PATH_MAX + 260];
        snprintf(p2, sizeof(p2), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p2, &st) != 0)
            continue;
        if (lg_n == lg_cap) {
            lg_cap = lg_cap ? lg_cap * 2 : 64;
            lg = realloc(lg, lg_cap * sizeof(LocalGame));
        }
        LocalGame *g = &lg[lg_n++];
        memset(g, 0, sizeof(*g));
        snprintf(g->name, sizeof(g->name), "%s", e->d_name);
        g->dir = S_ISDIR(st.st_mode);
        g->size = g->dir ? 0 : (int64_t)st.st_size;
    }
    if (d)
        closedir(d);
    for (int i = 0; i < sl.n; i++)
        free(sv[i]);
    free(sv);
    srvlist_free(&sl);
    qsort(lg, lg_n, sizeof(LocalGame), cmp_local);
    return true;
}

// A Roms folder RomM has no platform of: the platform created there (its
// folder in RomM's library), the list read again, its games opened to upload
static bool create_platform(int idx)
{
    Platform p = plats[idx];
    char text[400];
    snprintf(text, sizeof(text), "RomM has no %s yet. Create it (\"%s\" in RomM's library) to upload the games of Roms/%s?",
             p.name, p.fs_slug, p.folder);
    if (!confirm("Create in RomM?", text, "Create"))
        return false;
    loading("Creating the platform...");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "fs_slug", p.fs_slug);
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    Buf b;
    char err[256] = "";
    long code = net_sendJson("POST", "/api/platforms", json ? json : "{}", &b, err, sizeof(err));
    free(json);
    cJSON *j = b.data ? cJSON_Parse(b.data) : NULL;
    int id = code >= 200 && code < 300 && j ? (int)jnum(j, "id") : 0;
    char detail[200];
    snprintf(detail, sizeof(detail), "%s", j ? jstr(j, "detail") : "");
    cJSON_Delete(j);
    buf_free(&b);
    fprintf(stderr, "create platform %s: %ld, id %d\n", p.fs_slug, code, id);
    if (code == 401 || code == 403) {
        message("Not allowed",
                "RomM refused it: your user needs the right to edit platforms, and this device paired again "
                "(settings) so that it may.",
                C_RED);
        return false;
    }
    if (code == 0) {
        net_failed("The platform could not be created.", err);
        return false;
    }
    if (id <= 0) {
        snprintf(text, sizeof(text), "RomM did not create it (%ld). %s", code, detail[0] ? detail : err);
        message("Not created", text, C_RED);
        return false;
    }
    // RomM's list again: the new platform in it, in its place
    if (!load_platforms(true))
        return false;
    for (int i = 0; i < plat_n; i++)
        if (plats[i].id == id) {
            plat_sel = i + PLAT_ROW0;
            if (!plats[i].folder[0]) // RomM named it otherwise: the folder it came from
                snprintf(plats[i].folder, sizeof(plats[i].folder), "%s", p.folder);
            return open_local(&plats[i]);
        }
    message("Created", "The platform is in RomM now, but not in its list yet. Try again in a moment.", C_YELLOW);
    return false;
}

typedef struct {
    Progress *pr;
    int64_t base, total;
} ChunkProgress;

static bool chunk_cb(void *ud, int64_t now, int64_t total)
{
    (void)total;
    ChunkProgress *c = ud;
    return progress_cb(c->pr, c->base + now, c->total);
}

static void upload_cancel(const char *upload_id)
{
    char path[160], err[64];
    Buf b;
    snprintf(path, sizeof(path), "/api/roms/upload/%s/cancel", upload_id);
    net_sendJson("POST", path, "", &b, err, sizeof(err));
    buf_free(&b);
}

// One game into RomM's platform folder. False when cancelled.
static void draw_local(void);

static bool upload_game(LocalGame *g)
{
    if (g->dir) {
        g->state = UP_FAILED;
        snprintf(g->err, sizeof(g->err), "A game in a folder: only single files are uploaded.");
        return true;
    }
    char file[PATH_MAX + 260];
    snprintf(file, sizeof(file), "%s/%s/%s", g_cfg.roms_root, lg_plat.folder, g->name);

    // the same game under another name: not uploaded twice
    char title[64] = "Uploading to RomM";
    if (up_n > 0)
        snprintf(title, sizeof(title), "Uploading %d of %d", up_i, up_n);
    if (g->size <= SAVES_MAX_HASH) {
        if (up_n > 0) {
            char line[300];
            snprintf(line, sizeof(line), "In RomM already? %s", g->name);
            step_card(title, line, up_i - 1, up_n);
        }
        else
            loading("Checking RomM...");
        int id = saves_findByHash(lg_plat.id, file);
        if (id) {
            g->state = UP_THERE;
            saves_remember(id, lg_plat.folder, g->name);
            return true;
        }
    }

    FILE *fp = fopen(file, "rb");
    if (!fp) {
        g->state = UP_FAILED;
        snprintf(g->err, sizeof(g->err), "Cannot read the file.");
        return true;
    }
    int chunks = (int)((g->size + UPLOAD_CHUNK - 1) / UPLOAD_CHUNK);
    // the header takes Latin-1 only: the name goes in the body as it is
    char hname[256];
    snprintf(hname, sizeof(hname), "%s", g->name);
    for (char *q = hname; *q; q++)
        if ((unsigned char)*q >= 0x80)
            *q = '_';
    char h1[64], h2[300], h3[64], h4[64];
    snprintf(h1, sizeof(h1), "x-upload-platform: %d", lg_plat.id);
    snprintf(h2, sizeof(h2), "x-upload-filename: %s", hname);
    snprintf(h3, sizeof(h3), "x-upload-total-size: %lld", (long long)g->size);
    snprintf(h4, sizeof(h4), "x-upload-total-chunks: %d", chunks);
    const char *hs[] = {h1, h2, h3, h4, NULL};
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "filename", g->name);
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    Buf b;
    char err[256] = "";
    long code = net_sendJsonH("POST", "/api/roms/upload/start", json, hs, 30L, &b, err, sizeof(err));
    free(json);
    cJSON *j = code >= 200 && code < 300 ? cJSON_Parse(b.data ? b.data : "") : NULL;
    char upload_id[80] = "";
    if (j)
        snprintf(upload_id, sizeof(upload_id), "%s", jstr(j, "upload_id"));
    if (j)
        cJSON_Delete(j);
    bool exists = code == 400 && b.data && strstr(b.data, "already exists");
    buf_free(&b);
    if (exists) { // the same name in RomM's folder, not scanned yet
        fclose(fp);
        g->state = UP_THERE;
        return true;
    }
    if (!upload_id[0]) {
        fclose(fp);
        g->state = UP_FAILED;
        if (code == 401 || code == 403)
            snprintf(g->err, sizeof(g->err),
                     "RomM refused it: your user needs the right to edit the library, and this device paired again (settings).");
        else
            snprintf(g->err, sizeof(g->err), "%s", err[0] ? err : "No answer from the server.");
        return true;
    }

    Rom shown = {0};
    snprintf(shown.name, sizeof(shown.name), "%s", g->name);
    shown.size = g->size;
    Progress pr = {.rom = &shown, .started = SDL_GetTicks(), .last_t = SDL_GetTicks(), .title = title};
    pr.under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    char *buf = malloc(UPLOAD_CHUNK);
    bool ok = buf != NULL;
    int64_t sent = 0;
    for (int i = 0; ok && i < chunks; i++) {
        size_t len = fread(buf, 1, UPLOAD_CHUNK, fp);
        if (len == 0) {
            snprintf(err, sizeof(err), "Cannot read the file.");
            ok = false;
            break;
        }
        char path[160], hi[48];
        snprintf(path, sizeof(path), "/api/roms/upload/%s", upload_id);
        snprintf(hi, sizeof(hi), "x-chunk-index: %d", i);
        const char *ch[] = {hi, NULL};
        ChunkProgress cp = {.pr = &pr, .base = sent, .total = g->size};
        long c = 0;
        for (int attempt = 0; attempt < 3 && !pr.cancel; attempt++) {
            err[0] = '\0';
            c = net_putBytes(path, buf, len, ch, chunk_cb, &cp, &b, err, sizeof(err));
            buf_free(&b);
            if ((c >= 200 && c < 300) || (c >= 400 && c < 500))
                break; // done, or refused: not tried again
        }
        ok = c >= 200 && c < 300 && !pr.cancel;
        sent += len;
    }
    free(buf);
    fclose(fp);
    if (ok) {
        loading("RomM puts the file together...");
        char path[160];
        snprintf(path, sizeof(path), "/api/roms/upload/%s/complete", upload_id);
        code = net_sendJsonH("POST", path, "", NULL, 600L, &b, err, sizeof(err));
        buf_free(&b);
        ok = code >= 200 && code < 300;
    }
    else
        upload_cancel(upload_id);
    if (pr.under) {
        SDL_BlitSurface(pr.under, NULL, g_screen, NULL);
        SDL_FreeSurface(pr.under);
    }
    if (pr.cancel)
        return false;
    if (ok) {
        g->state = UP_DONE;
        lg_uploaded++;
    }
    else {
        g->state = UP_FAILED;
        snprintf(g->err, sizeof(g->err), "%s", err[0] ? err : "No answer from the server.");
    }
    return true;
}

// RomM looks for the new files of the platform
static void scan_uploaded(void)
{
    if (lg_uploaded == 0)
        return;
    char json[64], err[256] = "", text[300];
    snprintf(json, sizeof(json), "{\"type\":\"quick\",\"platforms\":[%d]}", lg_plat.id);
    Buf b;
    loading("Asking RomM to scan...");
    long code = net_sendJsonH("POST", "/api/tasks/scan", json, NULL, 30L, &b, err, sizeof(err));
    buf_free(&b);
    int n = lg_uploaded;
    lg_uploaded = 0;
    // the kept platforms count none of them: RomM's list asked again when back there
    cache_drop("platforms_all");
    plats_stale = lg_plat.id;
    if (code >= 200 && code < 300) {
        snprintf(text, sizeof(text), "%d %s uploaded. RomM is scanning %s: %s up in a moment.", n,
                 n == 1 ? "game" : "games", lg_plat.name, n == 1 ? "it shows" : "they show");
        message("Uploaded", text, C_GREEN);
    }
    else {
        snprintf(text, sizeof(text),
                 "%d %s uploaded. RomM did not start a scan (%s): scan %s in RomM's web page so %s up.", n,
                 n == 1 ? "game" : "games", err[0] ? err : "no answer", lg_plat.name, n == 1 ? "it shows" : "they show");
        message("Uploaded, not scanned", text, C_YELLOW);
    }
}

static void upload_selected(void)
{
    if (lg_n == 0)
        return;
    LocalGame *g = &lg[lg_sel];
    if (g->state == UP_DONE || g->state == UP_THERE)
        return;
    upload_game(g);
    if (g->state == UP_FAILED)
        message("Not uploaded", g->err, C_RED);
    scan_uploaded();
}

static void upload_all(void)
{
    int n = 0;
    int64_t bytes = 0;
    for (int i = 0; i < lg_n; i++)
        if (!lg[i].dir && (lg[i].state == UP_NEW || lg[i].state == UP_FAILED)) {
            n++;
            bytes += lg[i].size;
        }
    if (n == 0) {
        message("Nothing to upload", "Every game of this list is in RomM or cannot be uploaded.", C_GREEN);
        return;
    }
    char sz[32], q[200];
    fmt_size(bytes, sz, sizeof(sz));
    snprintf(q, sizeof(q), "Upload %d %s (%s) to RomM?", n, n == 1 ? "game" : "games", sz);
    if (!confirm("Upload all", q, "Upload"))
        return;
    int failed = 0, there = 0;
    up_i = 0;
    up_n = n;
    for (int i = 0; i < lg_n && !quit; i++) {
        LocalGame *g = &lg[i];
        if (g->dir || g->state == UP_DONE || g->state == UP_THERE)
            continue;
        lg_sel = i;
        up_i++;
        draw_local(); // the list follows
        if (!upload_game(g))
            break; // cancelled: the rest too
        failed += g->state == UP_FAILED;
        there += g->state == UP_THERE;
    }
    up_i = up_n = 0;
    if (there)
        fprintf(stderr, "upload: %d found in RomM under another name\n", there);
    if (failed) {
        char t[300];
        snprintf(t, sizeof(t), "%d %s could not be uploaded. Select one to see why.", failed,
                 failed == 1 ? "game" : "games");
        message("Some not uploaded", t, C_YELLOW);
    }
    scan_uploaded();
}

static void draw_local(void)
{
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    char sub[160];
    snprintf(sub, sizeof(sub), "%s  -  %d / %d", lg_plat.name, lg_n ? lg_sel + 1 : 0, lg_n);
    gfx_header("Only on the Miyoo", sub);
    ensure_visible(lg_sel, &lg_scroll, LIST_ROWS, lg_n);
    for (int i = 0; i < LIST_ROWS && lg_scroll + i < lg_n; i++) {
        LocalGame *g = &lg[lg_scroll + i];
        int y = BODY_Y + i * ROW_H;
        bool sel = lg_scroll + i == lg_sel;
        draw_row_bg(y, sel);
        char sz[32] = "folder";
        if (!g->dir)
            fmt_size(g->size, sz, sizeof(sz));
        int sw = gfx_text(g_font.small, sz, LIST_X + LIST_W - 16, y + 12, sel ? C_LABEL_DIM : C_FAINT, 0, ALIGN_RIGHT);
        int tx = LIST_X + 20;
        if (g->state != UP_NEW) {
            Uint32 c = g->state == UP_FAILED ? C_RED : g->state == UP_DONE ? (sel ? C_LABEL_GREEN : C_GREEN) : C_ACCENT;
            gfx_round(tx, y + 16, 8, 8, 4, c);
            tx += 16;
        }
        gfx_text(g_font.body, g->name, tx, y + 9, sel ? C_LABEL_INK : g->dir ? C_FAINT : C_DIM,
                 LIST_X + LIST_W - 26 - sw - tx, ALIGN_LEFT);
    }
    draw_scrollbar(LIST_X + LIST_W + 4, BODY_Y + 6, BODY_H - 12, lg_scroll, LIST_ROWS, lg_n);
    if (lg_n == 0)
        gfx_wrap(g_font.body, "RomM has every game of this folder.", LIST_X + 16, BODY_Y + 60, LIST_W - 32, 24, 0,
                 3, C_DIM);

    int x = SIDE_X, y = BODY_Y + 12;
    gfx_round(x, y, SIDE_W, BODY_H - 24, 12, C_PANEL);
    if (lg_n > 0) {
        LocalGame *g = &lg[lg_sel];
        int lines = gfx_wrap(g_font.title, g->name, x + 16, y + 16, SIDE_W - 32, 30, 0, 4, C_TEXT);
        int ty = y + 24 + (lines > 4 ? 4 : lines) * 30;
        char t[96];
        snprintf(t, sizeof(t), "Roms/%s", lg_plat.folder);
        gfx_text(g_font.small, t, x + 16, ty, C_FAINT, SIDE_W - 32, ALIGN_LEFT);
        ty += 34;
        const char *state;
        Uint32 col;
        switch (g->state) {
        case UP_DONE: state = "Uploaded. In RomM after its scan."; col = C_GREEN; break;
        case UP_THERE: state = "RomM has it already."; col = C_ACCENT; break;
        case UP_FAILED: state = g->err; col = C_RED; break;
        default:
            state = g->dir ? "A game in a folder: only single files are uploaded." : "Not in RomM. A uploads it.";
            col = g->dir ? C_FAINT : C_DIM;
        }
        gfx_wrap(g_font.body, state, x + 16, ty, SIDE_W - 32, 24, 0, 8, col);
    }
    const char *hints[] = {"A", "Upload", "X", "Upload all", "B", "Back"};
    gfx_footer(hints, 3);
    gfx_flip();
}

/* -------------------------------------------------------------- screens */

// Side panel of the "Sync saves" row: what it does, the last outcome
static void draw_saves_panel(int x, int y)
{
    gfx_text(g_font.title, "Saves", x + 16, y + 16, C_TEXT, SIDE_W - 32, ALIGN_LEFT);
    gfx_wrap(g_font.body, "Your in-game saves and RomM's, kept the same. Press A to sync now.",
             x + 16, y + 58, SIDE_W - 32, 24, 0, 6, C_DIM);
    int sy = y + BODY_H - 24 - 112;
    gfx_fill(x + 16, sy, SIDE_W - 32, 1, C_LINE);
    const char *state;
    char text[160];
    Uint32 col;
    if (g_cfg.sync_saves == SYNC_OFF) {
        state = "Turned off";
        snprintf(text, sizeof(text), "Turn on \"Sync saves\" in the settings (START).");
        col = C_FAINT;
    }
    else if (!g_cfg.device_id[0]) {
        state = "Not paired";
        snprintf(text, sizeof(text), "Pair it in the settings to sync saves.");
        col = C_FAINT;
    }
    else if (!sync_done) {
        state = "Not synced yet";
        snprintf(text, sizeof(text), "%s", g_cfg.sync_saves == SYNC_START ? "Synced each time the app opens."
                                                                          : "Synced when you press A here.");
        col = C_FAINT;
    }
    else if (!sync_last.ok) {
        state = "Not synced";
        snprintf(text, sizeof(text), "%s", sync_last.error);
        col = C_YELLOW;
    }
    else {
        struct tm tm;
        char t[16];
        localtime_r(&sync_when, &tm);
        strftime(t, sizeof(t), "%H:%M", &tm);
        bool trouble = sync_last.failed || sync_last.skipped;
        state = trouble ? "Partly synced" : "In sync";
        snprintf(text, sizeof(text), "%d %s at %s%s", sync_last.saves, sync_last.saves == 1 ? "save" : "saves", t,
                 trouble ? ", some left out" : "");
        col = trouble ? C_YELLOW : C_GREEN;
    }
    gfx_round(x + 16, sy + 18, 10, 10, 5, col);
    gfx_text(g_font.body, state, x + 34, sy + 11, C_TEXT, SIDE_W - 50, ALIGN_LEFT);
    gfx_wrap(g_font.small, text, x + 16, sy + 42, SIDE_W - 32, 19, 0, 3, C_DIM);
}

static void draw_platforms(void)
{
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    gfx_header("RomM", server_label);
    int n = plat_n + PLAT_ROW0;
    ensure_visible(plat_sel, &plat_scroll, LIST_ROWS, n);
    // the console icons of Onion's menu, when there are any: names in a column after them
    int tx = LIST_X + 20;
    for (int i = 0; i < plat_n; i++)
        if (icons_get(plats[i].folder, ICON_SZ)) {
            tx = LIST_X + 20 + ICON_SZ + 10;
            break;
        }
    for (int i = 0; i < LIST_ROWS && plat_scroll + i < n; i++) {
        int idx = plat_scroll + i, y = BODY_Y + i * ROW_H;
        bool sel = idx == plat_sel;
        draw_row_bg(y, sel);
        if (idx == ROW_SEARCH) {
            gfx_text(g_font.body, "Search all games", LIST_X + 20, y + 9, sel ? C_LABEL_INK : C_ACCENT, LIST_W - 36, ALIGN_LEFT);
            continue;
        }
        if (idx == ROW_SAVES) {
            gfx_text(g_font.body, "Sync saves", LIST_X + 20, y + 9, sel ? C_LABEL_INK : C_ACCENT, LIST_W - 36, ALIGN_LEFT);
            // the platforms below: a shelf of their own
            gfx_fill(LIST_X + 20, y + ROW_H - 1, LIST_W - 40, 1, C_LINE);
            continue;
        }
        Platform *p = &plats[idx - PLAT_ROW0];
        char cnt[16];
        snprintf(cnt, sizeof(cnt), "%d", p->count);
        int cw = gfx_text(g_font.small, p->missing ? "new" : cnt, LIST_X + LIST_W - 16, y + 12,
                          sel ? C_LABEL_DIM : p->missing ? C_YELLOW : C_FAINT, 0, ALIGN_RIGHT);
        SDL_Surface *ic = icons_get(p->folder, ICON_SZ);
        if (ic)
            gfx_blit(ic, LIST_X + 20 + (ICON_SZ - ic->w) / 2, y + (ROW_H - ic->h) / 2);
        gfx_text(g_font.body, p->name, tx, y + 9, sel ? C_LABEL_INK : p->folder[0] ? C_TEXT : C_DIM,
                 LIST_X + LIST_W - 24 - cw - tx, ALIGN_LEFT);
    }
    draw_scrollbar(LIST_X + LIST_W + 4, BODY_Y + 6, BODY_H - 12, plat_scroll, LIST_ROWS, n);

    // side panel
    int x = SIDE_X, y = BODY_Y + 12;
    gfx_round(x, y, SIDE_W, BODY_H - 24, 12, C_PANEL);
    if (plat_sel == ROW_SAVES)
        draw_saves_panel(x, y);
    else if (plat_sel == ROW_SEARCH) {
        gfx_text(g_font.title, "Search", x + 16, y + 16, C_TEXT, SIDE_W - 32, ALIGN_LEFT);
        gfx_wrap(g_font.body, "Find a game by name on all platforms.\n\nPress Y anywhere to search.",
                 x + 16, y + 58, SIDE_W - 32, 24, 0, 10, C_DIM);
        // sending from RomM: whether this console takes games
        int sy = y + BODY_H - 24 - 112;
        gfx_fill(x + 16, sy, SIDE_W - 32, 1, C_LINE);
        const char *state, *text;
        Uint32 col;
        if (!g_cfg.device_id[0]) {
            state = "Not paired";
            text = "Pair it in the settings to send games from RomM.";
            col = C_FAINT;
        }
        else if (install_on == 0) {
            state = "Sending is off";
            text = "Enable installing on devices in RomM.";
            col = C_YELLOW;
        }
        else if (claim_fails > 0) {
            state = "Server not reached";
            text = "Games sent from RomM wait there.";
            col = C_YELLOW;
        }
        else {
            state = "Ready for games";
            text = "Sent from RomM while this app is open.";
            col = C_GREEN;
        }
        gfx_round(x + 16, sy + 18, 10, 10, 5, col);
        gfx_text(g_font.body, state, x + 34, sy + 11, C_TEXT, SIDE_W - 50, ALIGN_LEFT);
        gfx_wrap(g_font.small, text, x + 16, sy + 42, SIDE_W - 32, 19, 0, 3, C_DIM);
    }
    else if (plat_sel - PLAT_ROW0 < plat_n) {
        Platform *p = &plats[plat_sel - PLAT_ROW0];
        int lines = gfx_wrap(g_font.title, p->name, x + 16, y + 16, SIDE_W - 32, 30, 0, 3, C_TEXT);
        int ty = y + 24 + (lines > 3 ? 3 : lines) * 30;
        char t[64];
        if (p->missing)
            snprintf(t, sizeof(t), "Not in RomM yet");
        else if (p->count > 0)
            snprintf(t, sizeof(t), "%d %s in RomM", p->count, p->count == 1 ? "game" : "games");
        else
            snprintf(t, sizeof(t), "None in RomM yet");
        gfx_text(g_font.body, t, x + 16, ty, p->missing ? C_YELLOW : C_DIM, SIDE_W - 32, ALIGN_LEFT);
        snprintf(t, sizeof(t), "%d on this Miyoo", p->local);
        gfx_text(g_font.body, t, x + 16, ty + 26, p->local ? C_TEXT : C_FAINT, SIDE_W - 32, ALIGN_LEFT);
        ty += 66;
        gfx_text(g_font.small, "Saved to", x + 16, ty, C_FAINT, 0, ALIGN_LEFT);
        if (p->folder[0]) {
            snprintf(t, sizeof(t), "Roms/%s", p->folder);
            gfx_text(g_font.body, t, x + 16, ty + 20, C_GREEN, SIDE_W - 32, ALIGN_LEFT);
        }
        else
            gfx_wrap(g_font.body, "No folder yet: chosen at the first download", x + 16, ty + 20,
                     SIDE_W - 32, 22, 0, 3, C_YELLOW);
        // Onion lists the console only once it is active
        if (icons_active(p->folder) == 0)
            gfx_wrap(g_font.small, "Not active in Onion: turn it on in the Package Manager.",
                     x + 16, ty + 54, SIDE_W - 32, 19, 0, 3, C_YELLOW);
        if (p->folder[0]) {
            int hy = y + BODY_H - 24 - 76;
            gfx_fill(x + 16, hy, SIDE_W - 32, 1, C_LINE);
            gfx_wrap(g_font.small, p->missing      ? "A: create the platform in RomM, then upload its games."
                                   : p->count > 0 ? "SELECT: its games only on this Miyoo, to upload to RomM."
                                                  : "A or SELECT: its games on this Miyoo, to upload to RomM.",
                     x + 16, hy + 12, SIDE_W - 32, 19, 0, 3, C_DIM);
        }
    }
    if (plat_n == 0)
        gfx_text(g_font.body, g_cfg.hide_platforms ? "No platforms with games here (see settings)."
                                                   : "RomM has no platforms.",
                 LIST_X + 16, BODY_Y + 60, C_DIM, LIST_W, ALIGN_LEFT);

    const char *hints[] = {"A", "Open", "Y", "Search", "START", "Settings", "MENU", "Exit"};
    gfx_footer(hints, 4);
    gfx_flip();
}

static void draw_meta(const char *label, const char *value, int x, int *y, int w)
{
    if (!value || !value[0])
        return;
    gfx_text(g_font.small, label, x, *y, C_FAINT, 0, ALIGN_LEFT);
    gfx_text(g_font.body, value, x + 82, *y - 3, C_TEXT, w - 82, ALIGN_LEFT);
    *y += 26;
}

// The covers of the games around the selected one, fetched ahead
static void prefetch_around(void)
{
    static const int order[] = {1, 2, -1, 3, 4, -2}; // down first: the usual way
    const Rom *near[sizeof(order) / sizeof(order[0])];
    int n = 0;
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        int k = rom_sel + order[i];
        if (k >= 0 && k < rom_n)
            near[n++] = &roms[k];
    }
    cover_prefetch(near, n);
}

static void draw_cover_box(const Rom *rom, int x, int y, int w, int h)
{
    gfx_round(x, y, w, h, 10, C_PANEL2);
    bool missing = false;
    if (!cover_draw(rom->id, x, y, w, h, &missing)) {
        if (missing) {
            int cw = w / 3, ch = cw * 5 / 4, cx = x + (w - cw) / 2, cy = y + h / 2 - ch / 2 - 14;
            gfx_cart(cx, cy, cw, ch, cw / 4, 6, C_LINE);
            gfx_round(cx + cw / 6, cy + ch * 3 / 10, cw - cw / 3, ch * 3 / 5, 5, C_PANEL2);
            gfx_text(g_font.small, "No cover", x + w / 2, cy + ch + 12, C_FAINT, 0, ALIGN_CENTER);
        }
        else
            gfx_spinner(x + w / 2, y + h / 2, 12, SDL_GetTicks());
    }
}

static void draw_roms(void)
{
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    char sub[64];
    snprintf(sub, sizeof(sub), "%d / %d", rom_n ? rom_sel + 1 : 0, rom_total);
    gfx_header(rom_title, sub);
    ensure_visible(rom_sel, &rom_scroll, LIST_ROWS, rom_n);
    for (int i = 0; i < LIST_ROWS && rom_scroll + i < rom_n; i++) {
        Rom *r = &roms[rom_scroll + i];
        int y = BODY_Y + i * ROW_H;
        bool sel = rom_scroll + i == rom_sel;
        draw_row_bg(y, sel);
        char sz[32];
        fmt_size(r->size, sz, sizeof(sz));
        int sw = gfx_text(g_font.small, sz, LIST_X + LIST_W - 16, y + 12, sel ? C_LABEL_DIM : C_FAINT, 0, ALIGN_RIGHT);
        int tx = LIST_X + 20;
        if (rom_installed(r)) {
            gfx_round(tx, y + 16, 8, 8, 4, sel ? C_LABEL_GREEN : C_GREEN);
            tx += 16;
        }
        gfx_text(g_font.body, r->name, tx, y + 9, sel ? C_LABEL_INK : C_TEXT, LIST_X + LIST_W - 28 - sw - tx, ALIGN_LEFT);
    }
    draw_scrollbar(LIST_X + LIST_W + 4, BODY_Y + 6, BODY_H - 12, rom_scroll, LIST_ROWS, rom_n);
    if (rom_n == 0)
        gfx_text(g_font.body, rom_search[0] ? "Nothing found." : "No games here.", LIST_X + 16, BODY_Y + 60, C_DIM, LIST_W, ALIGN_LEFT);

    // side panel: cover and facts
    if (rom_n > 0) {
        Rom *r = &roms[rom_sel];
        int x = SIDE_X, y = BODY_Y + 8;
        draw_cover_box(r, x + (SIDE_W - COVER_W) / 2, y, COVER_W, COVER_H);
        int ty = y + COVER_H + 8;
        gfx_text(g_font.body, r->name, x + 4, ty, C_TEXT, SIDE_W - 8, ALIGN_LEFT);
        ty += 28;
        char line[200] = "";
        if (!rom_platform && r->platform_name[0])
            snprintf(line, sizeof(line), "%s", r->platform_name);
        else if (r->year)
            snprintf(line, sizeof(line), "%d%s%s", r->year, r->regions[0] ? "  -  " : "", r->regions);
        else
            snprintf(line, sizeof(line), "%s", r->regions);
        gfx_text(g_font.small, line, x + 4, ty, C_DIM, SIDE_W - 8, ALIGN_LEFT);
        ty += 22;
        if (rom_installed(r))
            gfx_text(g_font.small, "Installed", x + 4, ty, C_GREEN, SIDE_W - 8, ALIGN_LEFT);
        else if (r->genres[0])
            gfx_text(g_font.small, r->genres, x + 4, ty, C_FAINT, SIDE_W - 8, ALIGN_LEFT);
    }
    const char *hints[] = {"A", "Details", "X", "Download", "Y", "Search", "SELECT", "Upload", "B", "Back"};
    gfx_footer(hints, rom_platform ? 5 : 4);
    gfx_flip();
}

static int draw_detail(void)
{
    Rom *r = &roms[rom_sel];
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    gfx_header(r->platform_name[0] ? r->platform_name : rom_title, NULL);
    int cx = 16, cy = BODY_Y + 14;
    draw_cover_box(r, cx, cy, COVER_W, COVER_H);

    int x = cx + COVER_W + 20, w = SCR_W - x - 16, y = cy;
    int lines = gfx_wrap(g_font.title, r->name, x, y, w, 30, 0, 2, C_TEXT);
    y += (lines > 2 ? 2 : lines) * 30 + 10;
    char sz[32], files[48], year[8];
    fmt_size(r->size, sz, sizeof(sz));
    if (r->multi)
        snprintf(files, sizeof(files), "%s  (%d files)", sz, r->file_count);
    else
        snprintf(files, sizeof(files), "%s", sz);
    snprintf(year, sizeof(year), "%d", r->year);
    draw_meta("Size", files, x, &y, w);
    draw_meta("Year", r->year ? year : NULL, x, &y, w);
    draw_meta("Region", r->regions, x, &y, w);
    draw_meta("Genre", r->genres, x, &y, w);
    draw_meta("By", r->companies, x, &y, w);
    char folder[64], where[128];
    if (rom_folder(r, folder, sizeof(folder))) {
        snprintf(where, sizeof(where), "Roms/%s", folder);
        draw_meta("Folder", where, x, &y, w);
    }
    if (rom_installed(r)) {
        gfx_round(x, y + 2, 92, 24, 12, 0x1c4a45);
        gfx_text(g_font.small, "Installed", x + 46, y + 5, C_GREEN, 0, ALIGN_CENTER);
        y += 34;
    }
    y += 4;
    gfx_fill(x, y, w, 1, C_LINE);
    y += 10;
    int box_h = SCR_H - FOOTER_H - 8 - y, line_h = 22;
    int vis = box_h / line_h;
    int total = 0;
    if (r->summary) {
        total = gfx_wrap(g_font.small, r->summary, x, y, w - 10, line_h, detail_scroll, vis, C_DIM);
        draw_scrollbar(SCR_W - 10, y, vis * line_h, detail_scroll, vis, total);
    }
    else
        gfx_text(g_font.small, "No description.", x, y, C_FAINT, w, ALIGN_LEFT);

    const char *hints[] = {"A", rom_installed(r) ? "Download again" : "Download", "B", "Back"};
    gfx_footer(hints, 2);
    gfx_flip();
    return total - vis;
}

/* ------------------------------------------------------------ settings */

/* ---------------------------------------------------------------- saves */

static SDL_Surface *sync_under = NULL; // the screen the sync started on

static void sync_status(void *ud, const char *text)
{
    (void)ud;
    if (sync_under) // one card at a time, not dimmed again and again
        SDL_BlitSurface(sync_under, NULL, g_screen, NULL);
    loading(text);
}

// Both sides changed: A keeps the Miyoo's, Y takes RomM's, B leaves both
static ConflictChoice sync_conflict(void *ud, const char *game, const char *detail)
{
    (void)ud;
    if (sync_under)
        SDL_BlitSurface(sync_under, NULL, g_screen, NULL);
    SDL_Surface *under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    ConflictChoice c = CONFLICT_SKIP;
    for (;;) {
        if (under)
            SDL_BlitSurface(under, NULL, g_screen, NULL);
        int x, y, w = 520, h = 250;
        draw_card(w, h, &x, &y);
        gfx_round(x + 24, y + 26, 10, 10, 5, C_YELLOW);
        gfx_text(g_font.title, "Save conflict", x + 44, y + 16, C_TEXT, w - 68, ALIGN_LEFT);
        gfx_text(g_font.body, game, x + 24, y + 56, C_TEXT, w - 48, ALIGN_LEFT);
        gfx_wrap(g_font.body, detail, x + 24, y + 86, w - 48, 24, 0, 4, C_DIM);
        int hx = x + 24;
        hx += gfx_hint(hx, y + h - 38, "A", "Keep Miyoo's");
        hx += gfx_hint(hx, y + h - 38, "Y", "Take RomM's");
        gfx_hint(hx, y + h - 38, "B", "Skip");
        gfx_flip();
        SDLKey k = next_key(1000);
        if (k == BTN_A) { c = CONFLICT_DEVICE; break; }
        if (k == BTN_Y) { c = CONFLICT_SERVER; break; }
        if (k == BTN_B || quit)
            break;
    }
    if (under) {
        SDL_BlitSurface(under, NULL, g_screen, NULL);
        SDL_FreeSurface(under);
    }
    return c;
}

// auto: when the app opens; quiet unless something changed or needs a look
// automatic: when the app opens (only with "At start")
static void sync_saves(bool automatic)
{
    if (automatic && g_cfg.sync_saves != SYNC_START)
        return;
    if (g_cfg.sync_saves == SYNC_OFF) {
        if (!automatic)
            message("Save sync is off", "Turn on \"Sync saves\" in the settings (START) to keep the saves the same as in RomM.",
                    C_YELLOW);
        return;
    }
    if (!g_cfg.device_id[0]) {
        if (!automatic)
            message("Not paired", "Pair this device in the settings (START) to sync saves.", C_YELLOW);
        return;
    }
    SyncPlatform *sp = calloc(plat_n > 0 ? plat_n : 1, sizeof(SyncPlatform));
    int sn = 0;
    for (int i = 0; i < plat_n; i++)
        if (!plats[i].missing) {
            sp[sn].id = plats[i].id;
            sp[sn++].folder = plats[i].folder;
        }
    sync_under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    SyncUi ui = {.status = sync_status, .conflict = sync_conflict};
    SyncResult *r = &sync_last;
    saves_sync(sp, sn, &ui, r);
    free(sp);
    sync_done = true;
    sync_when = time(NULL);
    if (sync_under) {
        SDL_BlitSurface(sync_under, NULL, g_screen, NULL);
        SDL_FreeSurface(sync_under);
        sync_under = NULL;
    }
    draw_platforms(); // the outcome in the side panel, under the summary
    fprintf(stderr, "saves: ok=%d saves=%d up=%d down=%d removed=%d conflicts=%d skipped=%d failed=%d unmatched=%d %s\n",
            r->ok, r->saves, r->uploaded, r->downloaded, r->removed, r->conflicts, r->skipped, r->failed,
            r->unmatched, r->error);
    if (!r->ok) {
        if (!automatic)
            message("Saves not synced", r->error, C_RED);
        return;
    }
    bool changed = r->uploaded || r->downloaded || r->removed || r->failed || r->skipped;
    if (automatic && !changed)
        return;
    char text[1200] = "";
    size_t n = 0;
#define LINE(...) n += snprintf(text + n, n < sizeof(text) ? sizeof(text) - n : 0, __VA_ARGS__)
    if (!changed)
        LINE("All %d %s already the same as in RomM.", r->saves, r->saves == 1 ? "save is" : "saves are");
    if (r->uploaded)
        LINE("Sent to RomM: %d\n", r->uploaded);
    if (r->downloaded)
        LINE("Taken from RomM: %d\n", r->downloaded);
    if (r->removed)
        LINE("Deleted in RomM, put aside here: %d\n", r->removed);
    if (r->skipped)
        LINE("Conflicts left as they are: %d\n", r->skipped);
    if (r->failed)
        LINE("Failed: %d (%s)\n", r->failed, r->error);
    if (r->unmatched)
        LINE("%s%d %s without its game in RomM.\n", changed ? "" : "\n\n", r->unmatched,
             r->unmatched == 1 ? "save" : "saves");
    if (r->backup[0])
        LINE("\nReplaced saves are kept in App/RomM/save-backup.");
#undef LINE
    message(r->failed ? "Saves partly synced" : "Saves synced", text, r->failed ? C_YELLOW : C_GREEN);
}

enum { SET_URL, SET_PAIR, SET_USER, SET_PASS, SET_TLS, SET_COVERS, SET_PLATS, SET_SYNC, SET_TEST, SET_CACHE, SET_LOGOUT, SET_UPDATE, SET_COUNT };

static void settings_value(int i, char *out, size_t size)
{
    out[0] = '\0';
    switch (i) {
    case SET_URL:
        snprintf(out, size, "%s", g_cfg.url[0] ? server_label : "not set");
        break;
    case SET_PAIR:
        snprintf(out, size, "%s", g_cfg.device_id[0] ? "paired" : "");
        break;
    case SET_USER:
        snprintf(out, size, "%s", g_cfg.user);
        break;
    case SET_PASS:
        snprintf(out, size, "%s", g_cfg.pass[0] ? "********" : "");
        break;
    case SET_TLS:
        snprintf(out, size, "%s", g_cfg.insecure ? "On" : "Off");
        break;
    case SET_COVERS:
        snprintf(out, size, "%s", g_cfg.save_covers ? "On" : "Off");
        break;
    case SET_PLATS:
        snprintf(out, size, "%s", g_cfg.hide_platforms ? "Hidden" : "Shown");
        break;
    case SET_SYNC:
        snprintf(out, size, "%s", g_cfg.sync_saves == SYNC_START ? "At start" : g_cfg.sync_saves == SYNC_MANUAL ? "Manual" : "Off");
        break;
    case SET_UPDATE:
        snprintf(out, size, "v%s", ROMM_VERSION);
        break;
    }
}

static const char *settings_label[SET_COUNT] = {
    "Server address", "Pair this device", "Username", "Password",
    "Allow self-signed certificate", "Save covers to Imgs", "Platforms without games here", "Sync saves", "Test connection",
    "Clear cache", "Log out", "Update app"};

static const char *settings_help[SET_COUNT] = {
    "The address of your RomM, as in the browser: http://192.168.1.10:8080 or https://romm.example.com",
    "Shows a code to confirm in RomM's web page. This Miyoo then is a device in RomM, and games can be sent to it.",
    "Instead of pairing: your RomM user name (sent with every request). The Miyoo registers itself as a device.",
    "The password for the user name. Stored on the SD card in romm.cfg.",
    "For a server with its own (self-signed) HTTPS certificate. Leave off otherwise.",
    "Copy a game's cover into Roms/<console>/Imgs when it is downloaded, as its box art.",
    "RomM's platforms with no games in their Roms folder on this Miyoo: shown (also those without games in RomM, to upload to) or left out of the list. Platforms with games here are always shown.",
    "Saves kept the same as in RomM. At start: each time the app opens, and by hand. Manual: only with \"Sync saves\" in the list. Off: left alone.",
    "Checks the address and the login.",
    "Deletes the covers and RomM's answers kept on the SD card (platforms and the like, kept a day). Loaded again when needed.",
    "Forgets the pairing, the user name and the password here. The device stays listed in RomM until removed there.",
    "Looks for a newer version of this app on GitHub and installs it. The settings, games and saves stay."};

static int set_sel = 0;

// The settings' groups: a gap after the last row of each
static bool settings_groupEnd(int i)
{
    return i == SET_TLS || i == SET_PLATS || i == SET_SYNC;
}

static void draw_settings(bool first_run)
{
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    gfx_header(first_run ? "Welcome to RomM" : "Settings", "v" ROMM_VERSION);
    int row_h = 29, y = BODY_Y + 4;
    for (int i = 0; i < SET_COUNT; i++) {
        bool sel = i == set_sel;
        if (sel)
            gfx_selRow(LIST_X, y + 1, LIST_W, row_h - 2);
        char v[CFG_STR];
        settings_value(i, v, sizeof(v));
        Uint32 vc = sel ? C_LABEL_DIM : i == SET_PAIR && g_cfg.device_id[0] ? C_GREEN : C_FAINT;
        int vw = gfx_text(g_font.small, v, LIST_X + LIST_W - 16, y + 6, vc, 120, ALIGN_RIGHT);
        gfx_text(g_font.body, settings_label[i], LIST_X + 20, y + 3, sel ? C_LABEL_INK : C_TEXT,
                 LIST_W - 48 - vw, ALIGN_LEFT);
        y += row_h + (settings_groupEnd(i) ? 10 : 0);
    }

    // side panel: the selected setting, its whole value and what it does
    int x = SIDE_X, py = BODY_Y + 12, ph = BODY_H - 24;
    gfx_round(x, py, SIDE_W, ph, 12, C_PANEL);
    int lines = gfx_wrap(g_font.title, settings_label[set_sel], x + 16, py + 16, SIDE_W - 32, 30, 0, 3, C_TEXT);
    int ty = py + 24 + (lines > 3 ? 3 : lines) * 30;
    char v[CFG_STR];
    settings_value(set_sel, v, sizeof(v));
    if (set_sel == SET_URL && g_cfg.url[0])
        snprintf(v, sizeof(v), "%s", g_cfg.url);
    if (v[0]) {
        int vl = gfx_wrap(g_font.body, v, x + 16, ty, SIDE_W - 32, 22, 0, 2, set_sel == SET_PAIR ? C_GREEN : C_ACCENT);
        ty += (vl > 2 ? 2 : vl) * 22 + 14;
    }
    gfx_wrap(g_font.small, settings_help[set_sel], x + 16, ty, SIDE_W - 32, 19, 0, (py + ph - 12 - ty) / 19, C_DIM);

    const char *hints[] = {"A", "Select", "B", first_run ? "Exit" : "Back"};
    gfx_footer(hints, 2);
    gfx_flip();
}

// Settings, "Update app": the latest release on GitHub, installed when newer
static void update_app(void)
{
    loading("Looking for updates...");
    UpdateInfo u;
    char err[256] = "", text[400];
    if (!update_check(&u, err, sizeof(err))) {
        snprintf(text, sizeof(text), "%s\n\nIs WiFi on?", err[0] ? err : "No answer from GitHub.");
        message("Update", text, C_RED);
        return;
    }
    if (!u.newer) {
        snprintf(text, sizeof(text), "Version %s is the latest.", ROMM_VERSION);
        message("Up to date", text, C_GREEN);
        return;
    }
    char sz[32];
    fmt_size(u.size, sz, sizeof(sz));
    snprintf(text, sizeof(text), "Version %s is out (this is %s). Download it (%s) and install it now?",
             u.version, ROMM_VERSION, sz);
    if (!confirm("Update available", text, "Update"))
        return;

    Rom shown = {0};
    snprintf(shown.name, sizeof(shown.name), "RomM %s", u.version);
    shown.size = u.size;
    Progress pr = {.rom = &shown, .started = SDL_GetTicks(), .last_t = SDL_GetTicks(), .title = "Downloading the update"};
    pr.under = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);
    bool ok = update_download(&u, progress_cb, &pr, err, sizeof(err));
    if (pr.under) {
        SDL_BlitSurface(pr.under, NULL, g_screen, NULL);
        SDL_FreeSurface(pr.under);
    }
    if (ok) {
        loading("Installing...");
        ok = update_install(err, sizeof(err));
    }
    if (!ok) {
        if (strcmp(err, "Cancelled") != 0) {
            snprintf(text, sizeof(text), "%s\n\nThe app is unchanged.", err[0] ? err : "Download failed.");
            message("Update failed", text, C_RED);
        }
        return;
    }
    printf("update: installed %s over %s\n", u.version, ROMM_VERSION);
    fflush(stdout);
    snprintf(text, sizeof(text), "Version %s is installed. The app starts again.", u.version);
    message("Updated", text, C_GREEN);
    restart = quit = true;
}

static void test_connection(void)
{
    loading("Connecting...");
    Buf b;
    char err[256] = "", text[600];
    long code = net_get("/api/heartbeat", &b, err, sizeof(err));
    if (code < 200 || code >= 300) {
        buf_free(&b);
        net_failed("The server did not answer.", err);
        return;
    }
    char version[64] = "?";
    cJSON *j = cJSON_Parse(b.data ? b.data : "");
    buf_free(&b);
    if (j) {
        const cJSON *sys = cJSON_GetObjectItemCaseSensitive(j, "SYSTEM");
        const char *v = jstr(sys, "VERSION");
        if (v[0])
            snprintf(version, sizeof(version), "%s", v);
        cJSON_Delete(j);
    }
    code = net_get("/api/users/me", &b, err, sizeof(err));
    if (code < 200 || code >= 300) {
        buf_free(&b);
        snprintf(text, sizeof(text), "RomM %s answers, but the login does not work:\n%s\n\nPair this device, or enter user and password.",
                 version, err);
        message("Login needed", text, C_YELLOW);
        return;
    }
    j = cJSON_Parse(b.data ? b.data : "");
    buf_free(&b);
    snprintf(text, sizeof(text), "RomM %s\nLogged in as %s.\n%s", version, j ? jstr(j, "username") : "?",
             g_cfg.device_id[0] ? "This Miyoo is a device in RomM." : "Not registered as a device yet.");
    if (j)
        cJSON_Delete(j);
    message("Connected", text, C_GREEN);
}

/* --------------------------------------------------- device and installs */

#define DEVICE_NAME "Miyoo Mini Plus"
#define DEVICE_CLIENT "RedOnion RomM"
#define DEVICE_PLATFORM "miyoo-mini-plus"
#define CLAIM_EVERY_MS 30000
#define CLAIM_MAX_MS 300000


static void wifi_mac(char *out, size_t size)
{
    out[0] = '\0';
    FILE *fp = fopen("/sys/class/net/wlan0/address", "r");
    if (!fp)
        return;
    if (fgets(out, size, fp))
        out[strcspn(out, "\r\n")] = '\0';
    fclose(fp);
}

// Our own lasting id of this console, sent when it is paired
static void ensure_ident(void)
{
    if (g_cfg.device_ident[0])
        return;
    char mac[32], id[40] = "";
    wifi_mac(mac, sizeof(mac));
    size_t n = 0;
    for (char *p = mac; *p && n < sizeof(id) - 1; p++)
        if (*p != ':')
            id[n++] = *p;
    id[n] = '\0';
    if (!id[0]) { // no WiFi address: random
        unsigned char r[8] = {0};
        FILE *fp = fopen("/dev/urandom", "rb");
        if (fp) {
            if (fread(r, 1, sizeof(r), fp) != sizeof(r))
                memset(r, 0, sizeof(r));
            fclose(fp);
        }
        for (int i = 0; i < 8; i++)
            snprintf(id + i * 2, 3, "%02x", r[i] ^ (unsigned char)(time(NULL) >> (i * 4)));
    }
    snprintf(g_cfg.device_ident, sizeof(g_cfg.device_ident), "miyoo-%s", id);
    cfg_save();
}

static cJSON *device_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", DEVICE_NAME);
    cJSON_AddStringToObject(o, "client", DEVICE_CLIENT);
    cJSON_AddStringToObject(o, "platform", DEVICE_PLATFORM);
    cJSON_AddStringToObject(o, "client_version", ROMM_VERSION);
    return o;
}

// The body of an error answer, lower case, for the words in it
static void lower_text(const Buf *b, char *out, size_t size)
{
    snprintf(out, size, "%s", b->data ? b->data : "");
    for (char *p = out; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 32;
}

// Pairing as a device: RomM gives a code, confirmed in its web page while
// the console asks every few seconds whether it was. Returns true when
// paired.
static bool pair_device(void)
{
    ensure_ident();
    loading("Asking RomM for a code...");
    cJSON *o = device_json();
    cJSON_AddStringToObject(o, "client_device_identifier", g_cfg.device_ident);
    cJSON *scopes = cJSON_AddArrayToObject(o, "requested_scopes");
    const char *want[] = {"me.read", "roms.read", "platforms.read", "assets.read",
                          "devices.read", "devices.write", "roms.user.read", "collections.read",
                          "assets.write", "roms.write", "tasks.run", "platforms.write"};
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++)
        cJSON_AddItemToArray(scopes, cJSON_CreateString(want[i]));
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    Buf b;
    char err[256] = "";
    long rc = net_postJson("/api/auth/device/init", json, false, &b, err, sizeof(err));
    free(json);
    cJSON *j = rc >= 200 && rc < 300 ? cJSON_Parse(b.data ? b.data : "") : NULL;
    buf_free(&b);
    if (!j || !jstr(j, "device_code")[0]) {
        if (j)
            cJSON_Delete(j);
        net_failed("RomM gave no pairing code.", err[0] ? err : "Is this RomM 5 or newer?");
        return false;
    }
    char device_code[256], user_code[64], path[512];
    snprintf(device_code, sizeof(device_code), "%s", jstr(j, "device_code"));
    snprintf(user_code, sizeof(user_code), "%s", jstr(j, "user_code"));
    // the page with the code in it: RomM's page wants it in its address
    // ("No pairing code provided" with verification_path alone)
    snprintf(path, sizeof(path), "%s", jstr(j, "verification_path_complete"));
    if (!path[0])
        snprintf(path, sizeof(path), "%s", jstr(j, "verification_path"));
    fprintf(stderr, "pairing: user_code=%s verification_path=%s verification_path_complete=%s\n",
            user_code, jstr(j, "verification_path"), jstr(j, "verification_path_complete"));
    int interval = (int)jnum(j, "interval");
    int expires = (int)jnum(j, "expires_in");
    cJSON_Delete(j);
    if (interval < 2)
        interval = 5;
    if (expires <= 0)
        expires = 600;

    char url[CFG_STR + 256];
    // The whole address to type: the server as set here (RomM gives only a
    // path, its web page can be on another origin), the page, and the code
    // as user_code= (backend/utils/device_auth.py), added when missing.
    if (!path[0])
        snprintf(path, sizeof(path), "/pair/device");
    if (!strstr(path, "user_code=")) {
        size_t n = strlen(path);
        snprintf(path + n, sizeof(path) - n, "%suser_code=%s", strchr(path, '?') ? "&" : "?", user_code);
    }
    if (!strncmp(path, "http://", 7) || !strncmp(path, "https://", 8))
        snprintf(url, sizeof(url), "%s", path);
    else
        snprintf(url, sizeof(url), "%s%s%s", g_cfg.url, path[0] == '/' ? "" : "/", path);
    fprintf(stderr, "pairing: open %s\n", url);
    Uint32 start = SDL_GetTicks(), next_ask = start + interval * 1000;
    bool paired = false;
    const char *fail = NULL;
    while (!quit && !paired && !fail) {
        Uint32 t = SDL_GetTicks();
        int left = expires - (int)((t - start) / 1000);
        if (left <= 0) {
            fail = "The code has expired. Pair again for a new one.";
            break;
        }
        gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
        gfx_header("Pair this device", "v" ROMM_VERSION);
        int x = 32, y = BODY_Y + 22;
        gfx_text(g_font.body, "1.  Open this address in a browser (signed in to RomM):", x, y, C_DIM, SCR_W - 64, ALIGN_LEFT);
        // the whole address, over two lines when long (no spaces to break at)
        TTF_Font *uf = gfx_textW(g_font.title, url) <= SCR_W - 90 ? g_font.title : g_font.body;
        size_t ulen = strlen(url), cut = ulen;
        while (cut > 0 && gfx_textW(uf, url) > SCR_W - 90) {
            char tmp[CFG_STR + 256];
            snprintf(tmp, sizeof(tmp), "%.*s", (int)cut, url);
            if (gfx_textW(uf, tmp) <= SCR_W - 90)
                break;
            cut--;
        }
        if (cut < ulen) {
            // at a "?" or "/" when there is one, not inside a word
            size_t at = cut;
            while (at > 0 && url[at] != '?' && url[at] != '/')
                at--;
            if (at > ulen / 3)
                cut = url[at] == '/' ? at + 1 : at;
            char first[CFG_STR + 256];
            snprintf(first, sizeof(first), "%.*s", (int)cut, url);
            gfx_text(uf, first, x + 26, y + 30, C_TEXT, 0, ALIGN_LEFT);
            gfx_text(uf, url + cut, x + 26, y + 54, C_TEXT, SCR_W - 90, ALIGN_LEFT);
            y += 12;
        }
        else
            gfx_text(uf, url, x + 26, y + 30, C_TEXT, SCR_W - 90, ALIGN_LEFT);
        y += 84;
        gfx_text(g_font.body, "2.  Check that the page shows this code, and confirm:", x, y, C_DIM, SCR_W - 64, ALIGN_LEFT);
        gfx_round(x + 26, y + 32, SCR_W - 2 * x - 26, 74, 14, C_PANEL2);
        gfx_text(g_font.huge, user_code, (SCR_W + 26) / 2, y + 47, C_ACCENT, SCR_W - 120, ALIGN_CENTER);
        y += 128;
        gfx_spinner(x + 38, y + 14, 10, t);
        char wait[96];
        snprintf(wait, sizeof(wait), "Waiting for the confirmation...  %d:%02d", left / 60, left % 60);
        gfx_text(g_font.body, wait, x + 64, y + 2, C_TEXT, SCR_W - 120, ALIGN_LEFT);
        gfx_wrap(g_font.small, "This Miyoo then appears in RomM as \"" DEVICE_NAME "\": games can be sent to it from there.",
                 x, y + 44, SCR_W - 64, 19, 0, 2, C_FAINT);
        const char *hints[] = {"B", "Cancel"};
        gfx_footer(hints, 1);
        gfx_flip();

        SDLKey k = next_key(250);
        if (k == BTN_B || k == BTN_MENU)
            break;
        if ((int)(SDL_GetTicks() - next_ask) < 0 && !getenv("ROMM_KEYS"))
            continue;
        next_ask = SDL_GetTicks() + interval * 1000;

        cJSON *q = cJSON_CreateObject();
        cJSON_AddStringToObject(q, "device_code", device_code);
        char *qj = cJSON_PrintUnformatted(q);
        cJSON_Delete(q);
        long code = net_postJson("/api/auth/device/token", qj, false, &b, err, sizeof(err));
        free(qj);
        if (code >= 200 && code < 300) {
            cJSON *r = cJSON_Parse(b.data ? b.data : "");
            if (r && jstr(r, "access_token")[0]) {
                snprintf(g_cfg.token, sizeof(g_cfg.token), "%s", jstr(r, "access_token"));
                snprintf(g_cfg.device_id, sizeof(g_cfg.device_id), "%s", jstr(r, "device_id"));
                g_cfg.user[0] = g_cfg.pass[0] = '\0';
                cfg_save();
                paired = true;
            }
            if (r)
                cJSON_Delete(r);
        }
        else if (code >= 400) {
            char low[512];
            lower_text(&b, low, sizeof(low));
            if (strstr(low, "denied"))
                fail = "The pairing was refused in RomM.";
            else if (strstr(low, "expired"))
                fail = "The code has expired. Pair again for a new one.";
            else if (strstr(low, "slow_down"))
                interval += 5;
            // else: still waiting (authorization_pending)
        }
        buf_free(&b);
    }
    if (fail)
        message("Not paired", fail, C_RED);
    if (paired) {
        install_on = -2;
        next_claim = 0;
        message("Paired", "This Miyoo is now a device in RomM.\n\nGames sent to it from RomM's web page are downloaded while this app is open.", C_GREEN);
    }
    return paired;
}

// With a user name and password the console registers itself as a device
// (pairing does this on its own). Quiet: tried again at the next start.
// Tells RomM this device takes games sent to it: only such devices are
// offered in RomM's "Install on device" (capabilities.remote_install).
static void declare_capabilities(void)
{
    // once per device: RomM keeps it
    char *done = cache_get("capabilities", CACHE_FOREVER);
    bool known = done && !strcmp(done, g_cfg.device_id);
    free(done);
    if (known)
        return;
    char path[300], err[256] = "";
    char *id = net_escape(g_cfg.device_id);
    snprintf(path, sizeof(path), "/api/devices/%s", id);
    free(id);
    Buf b;
    long code = net_sendJson("PUT", path, "{\"capabilities\":{\"remote_install\":true}}", &b, err, sizeof(err));
    buf_free(&b);
    fprintf(stderr, "capabilities: %ld %s\n", code, err);
    if (code >= 200 && code < 300)
        cache_put("capabilities", g_cfg.device_id);
}

static void ensure_device(void)
{
    if (!cfg_hasLogin())
        return;
    if (g_cfg.device_id[0]) {
        declare_capabilities();
        return;
    }
    ensure_ident();
    cJSON *o = device_json();
    char mac[32];
    wifi_mac(mac, sizeof(mac));
    if (mac[0])
        cJSON_AddStringToObject(o, "mac_address", mac);
    cJSON_AddStringToObject(o, "hostname", g_cfg.device_ident);
    cJSON_AddBoolToObject(o, "allow_existing", 1);
    cJSON *caps = cJSON_AddObjectToObject(o, "capabilities");
    cJSON_AddBoolToObject(caps, "remote_install", 1);
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    Buf b;
    char err[256] = "";
    long code = net_sendJson("POST", "/api/devices", json, &b, err, sizeof(err));
    free(json);
    cJSON *j = code >= 200 && code < 300 ? cJSON_Parse(b.data ? b.data : "") : NULL;
    buf_free(&b);
    if (j && jstr(j, "device_id")[0]) {
        snprintf(g_cfg.device_id, sizeof(g_cfg.device_id), "%s", jstr(j, "device_id"));
        cfg_save();
        cache_put("capabilities", g_cfg.device_id); // sent with the registration
        fprintf(stderr, "registered as device %s\n", g_cfg.device_id);
    }
    else
        fprintf(stderr, "device registration: %ld %s\n", code, err);
    if (j)
        cJSON_Delete(j);
}

// Whether RomM lets games be sent to devices (its heartbeat says); the
// answer kept a day (fresh: asked again)
static int install_enabled(bool fresh)
{
    char *kept = fresh ? NULL : cache_get("install_enabled", CACHE_DAY);
    if (kept) {
        int on = atoi(kept) ? 1 : 0;
        free(kept);
        return on;
    }
    Buf b;
    char err[256] = "";
    long code = net_get("/api/heartbeat", &b, err, sizeof(err));
    cJSON *j = code >= 200 && code < 300 ? cJSON_Parse(b.data ? b.data : "") : NULL;
    buf_free(&b);
    if (!j)
        return -1;
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(j, "DEVICE_INSTALL");
    int on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(d, "ENABLED")) ? 1 : 0;
    cJSON_Delete(j);
    cache_put("install_enabled", on ? "1" : "0");
    return on;
}

static const char *status_word(DlResult r)
{
    switch (r) {
    case DL_DONE: return "done";
    case DL_ALREADY: return "already_installed";
    case DL_CANCELLED: return "cancelled";
    default: return "failed";
    }
}

static void report(const char *request_id, DlResult r, const char *reason)
{
    char path[512];
    snprintf(path, sizeof(path), "/api/devices/%s/installs/%s", g_cfg.device_id, request_id);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "status", status_word(r));
    if (reason && reason[0])
        cJSON_AddStringToObject(o, "reason", reason);
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    Buf b;
    char err[256] = "";
    long code = net_sendJson("PUT", path, json, &b, err, sizeof(err));
    free(json);
    buf_free(&b);
    if (code < 200 || code >= 300)
        fprintf(stderr, "report %s: %ld %s\n", request_id, code, err);
}

// Games sent to this console from RomM: asked for every 30 s while the
// app is open (`now`: at once). Without a network it asks less often and
// says nothing; the requests wait on the server.
static void poll_installs(bool now)
{
    if (!g_cfg.device_id[0] || quit)
        return;
    Uint32 t = SDL_GetTicks();
    if (!now && (int)(t - next_claim) < 0 && !getenv("ROMM_KEYS"))
        return;
    Uint32 wait = CLAIM_EVERY_MS;
    for (int i = 0; i < claim_fails && wait < CLAIM_MAX_MS; i++)
        wait *= 2;
    next_claim = t + (wait > CLAIM_MAX_MS ? CLAIM_MAX_MS : wait);

    if (install_on < 0) {
        int on = install_enabled(install_on == -2);
        if (on < 0) {
            claim_fails++;
            return;
        }
        install_on = on;
    }
    if (!install_on)
        return;

    char path[256];
    snprintf(path, sizeof(path), "/api/devices/%s/installs/claim", g_cfg.device_id);
    Buf b;
    char err[256] = "";
    long code = net_sendJson("POST", path, "", &b, err, sizeof(err));
    cJSON *list = code >= 200 && code < 300 ? cJSON_Parse(b.data ? b.data : "") : NULL;
    buf_free(&b);
    if (!list) {
        fprintf(stderr, "claim: %ld %s\n", code, err);
        if (code == 404) { // the device was removed in RomM
            install_on = 0;
            g_cfg.device_id[0] = '\0';
            cfg_save();
        }
        else
            claim_fails++;
        return;
    }
    claim_fails = 0;
    if (cJSON_GetArraySize(list) == 0) {
        cJSON_Delete(list);
        return;
    }
    // each request starts from the screen as it was, not from the last
    // request's dimmed dialog
    SDL_Surface *base = SDL_ConvertSurface(g_screen, g_screen->format, SDL_SWSURFACE);

    char summary[1200] = "";
    int n_done = 0, n_fail = 0;
    const cJSON *req;
    cJSON_ArrayForEach(req, list)
    {
        if (quit)
            break;
        const char *status = jstr(req, "status");
        if (status[0] && strcmp(status, "taken"))
            continue;
        char rid[128];
        snprintf(rid, sizeof(rid), "%s", jstr(req, "id"));
        int rom_id = (int)jnum(req, "rom_id");

        char rp[64], reason[300] = "";
        snprintf(rp, sizeof(rp), "/api/roms/%d", rom_id);
        if (base)
            SDL_BlitSurface(base, NULL, g_screen, NULL);
        loading("A game sent from RomM...");
        Buf rb;
        long rc = net_get(rp, &rb, err, sizeof(err));
        cJSON *rj = rc >= 200 && rc < 300 ? cJSON_Parse(rb.data ? rb.data : "") : NULL;
        buf_free(&rb);
        DlResult res;
        Rom rom;
        memset(&rom, 0, sizeof(rom));
        if (!rj) {
            snprintf(reason, sizeof(reason), "The game could not be read: %s", err);
            snprintf(rom.name, sizeof(rom.name), "Game %d", rom_id);
            res = DL_FAILED;
        }
        else {
            parse_rom(rj, &rom);
            cJSON_Delete(rj);
            res = download_rom(&rom, true, reason, sizeof(reason));
        }
        report(rid, res, reason);
        size_t len = strlen(summary);
        snprintf(summary + len, sizeof(summary) - len, "%s%s: %s",
                 len ? "\n" : "", rom.name,
                 res == DL_DONE ? reason : res == DL_ALREADY ? "already there" : reason);
        if (res == DL_DONE || res == DL_ALREADY)
            n_done++;
        else
            n_fail++;
        free(rom.summary);
    }
    cJSON_Delete(list);
    if (base) {
        SDL_BlitSurface(base, NULL, g_screen, NULL);
        SDL_FreeSurface(base);
    }
    if (n_done + n_fail > 0)
        message(n_fail ? "Sent from RomM: problems" : "Sent from RomM", summary, n_fail ? C_YELLOW : C_GREEN);
}

// Returns true when the platforms are to be loaded again
static bool settings_action(void)
{
    char tmp[CFG_STR];
    switch (set_sel) {
    case SET_URL:
        snprintf(tmp, sizeof(tmp), "%s", g_cfg.url[0] ? g_cfg.url : "http://");
        if (keyboard("Server address", tmp, sizeof(tmp), false)) {
            cfg_normalizeUrl(tmp);
            snprintf(g_cfg.url, sizeof(g_cfg.url), "%s", tmp);
            set_server_label();
            cfg_save();
            return true;
        }
        break;
    case SET_PAIR:
        if (!g_cfg.url[0])
            message("Server first", "Enter the server address first.", C_YELLOW);
        else
            return pair_device();
        break;
    case SET_USER:
        snprintf(tmp, sizeof(tmp), "%s", g_cfg.user);
        if (keyboard("Username", tmp, sizeof(tmp), false)) {
            snprintf(g_cfg.user, sizeof(g_cfg.user), "%s", tmp);
            if (tmp[0]) { // the login used from now on
                g_cfg.token[0] = '\0';
                g_cfg.device_id[0] = '\0';
            }
            cfg_save();
            return true;
        }
        break;
    case SET_PASS:
        tmp[0] = '\0';
        if (keyboard("Password", tmp, sizeof(tmp), true)) {
            snprintf(g_cfg.pass, sizeof(g_cfg.pass), "%s", tmp);
            cfg_save();
            return true;
        }
        break;
    case SET_TLS:
        g_cfg.insecure = !g_cfg.insecure;
        cfg_save();
        return true;
    case SET_COVERS:
        g_cfg.save_covers = !g_cfg.save_covers;
        cfg_save();
        break;
    case SET_PLATS:
        g_cfg.hide_platforms = !g_cfg.hide_platforms;
        cfg_save();
        load_platforms(false); // the kept list, filtered again
        break;
    case SET_SYNC:
        // Off -> At start -> Manual -> Off
        g_cfg.sync_saves = g_cfg.sync_saves == SYNC_OFF ? SYNC_START : g_cfg.sync_saves == SYNC_START ? SYNC_MANUAL : SYNC_OFF;
        cfg_save();
        break;
    case SET_TEST:
        test_connection();
        break;
    case SET_CACHE:
        cover_clearCache();
        cache_drop(NULL);
        install_on = -2;
        message("Done", "The covers and the answers kept from RomM are deleted. The platforms are loaded again.", C_GREEN);
        return true;
        break;
    case SET_UPDATE:
        update_app();
        break;
    case SET_LOGOUT:
        if (confirm("Log out", "Forget the pairing and the login on this device?", "Log out")) {
            g_cfg.token[0] = g_cfg.user[0] = g_cfg.pass[0] = '\0';
            g_cfg.device_id[0] = '\0';
            install_on = -1;
            cfg_save();
            return true;
        }
        break;
    }
    return false;
}

// The settings page; returns when left. first_run: B quits the app.
static void settings_loop(bool first_run)
{
    bool changed = false;
    while (!quit) {
        draw_settings(first_run);
        SDLKey k = next_key(500);
        if (k == BTN_MENU)
            quit = true;
        else if (k == BTN_B) {
            if (first_run && !cfg_hasLogin())
                quit = true;
            break;
        }
        else if (k == BTN_A)
            changed |= settings_action();
        else if (k == SDLK_UP)
            set_sel = (set_sel + SET_COUNT - 1) % SET_COUNT;
        else if (k == SDLK_DOWN)
            set_sel = (set_sel + 1) % SET_COUNT;
    }
    if (changed && !quit && cfg_hasLogin()) {
        install_on = -2; // asked again, as the platforms
        if (load_platforms(true)) {
            ensure_device();
            draw_platforms();
            poll_installs(true);
        }
    }
}

/* ----------------------------------------------------------------- main */

// RomM's platforms again after an upload, the same one selected: its
// count from RomM's scan. Until RomM counts its games, asked again later.
static void refresh_platforms(void)
{
    Platform cur = {0};
    if (plat_sel >= PLAT_ROW0 && plat_sel - PLAT_ROW0 < plat_n)
        cur = plats[plat_sel - PLAT_ROW0];
    int stale = plats_stale;
    if (!load_platforms(true))
        return;
    plats_stale = stale;
    for (int i = 0; i < plat_n; i++) {
        if (plats[i].id == stale && plats[i].count > 0)
            plats_stale = 0;
        if (cur.name[0] && (cur.id ? plats[i].id == cur.id : !strcmp(plats[i].folder, cur.folder)))
            plat_sel = i + PLAT_ROW0;
    }
}

// True when a new list was opened
static bool search(int platform_id, const char *platform_name)
{
    static char term[128] = "";
    char title[64];
    snprintf(title, sizeof(title), "Search %s", platform_name ? platform_name : "all games");
    if (!keyboard(title, term, sizeof(term), false) || !term[0])
        return false;
    char t[200];
    snprintf(t, sizeof(t), "\"%s\"%s%s", term, platform_name ? " in " : "", platform_name ? platform_name : "");
    return open_list(platform_id, term, t);
}

static void app_home(void)
{
    const char *home = getenv("ROMM_HOME");
    if (home && *home)
        snprintf(g_home, sizeof(g_home), "%s", home);
    else if (!getcwd(g_home, sizeof(g_home)))
        snprintf(g_home, sizeof(g_home), ".");
}

int main(void)
{
    app_home();
    cfg_load();
    set_server_label();
    net_init();
    g_rotate180 = g_cfg.rotate180;
    if (!gfx_init()) {
        fprintf(stderr, "romm: video or fonts failed: %s\n", SDL_GetError());
        return 1;
    }
    cover_start();

    Screen scr = SCR_PLATFORMS, local_back = SCR_PLATFORMS;
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    gfx_header("RomM", server_label);
    if (!cfg_hasLogin())
        settings_loop(true);
    else if (!load_platforms(false))
        settings_loop(false);
    else {
        ensure_device();
        draw_platforms();
        sync_saves(true); // only with "At start"
        poll_installs(true);
    }

    while (!quit) {
        int detail_max = 0;
        if (scr == SCR_PLATFORMS)
            draw_platforms();
        else if (scr == SCR_ROMS) {
            if (rom_n > 0) {
                cover_request(&roms[rom_sel]);
                prefetch_around();
            }
            draw_roms();
        }
        else if (scr == SCR_DETAIL) {
            cover_request(&roms[rom_sel]);
            prefetch_around();
            detail_max = draw_detail();
        }
        else if (scr == SCR_LOCAL)
            draw_local();
        // a cover still coming: drawn again soon
        SDLKey k = next_key(scr == SCR_PLATFORMS ? 1000 : 120);
        if (k == SDLK_UNKNOWN) {
            poll_installs(false); // games sent from RomM
            continue;
        }
        if (k == BTN_MENU) {
            quit = true;
            break;
        }

        switch (scr) {
        case SCR_PLATFORMS:
            // uploaded to, counted none: maybe RomM has scanned them by now
            if (k == BTN_A && plats_stale && plat_sel >= PLAT_ROW0 && plat_sel - PLAT_ROW0 < plat_n &&
                plats[plat_sel - PLAT_ROW0].id == plats_stale && plats[plat_sel - PLAT_ROW0].count <= 0)
                refresh_platforms();
            if (k == BTN_B)
                quit = true;
            else if (k == BTN_START) {
                settings_loop(false);
            }
            else if (k == BTN_A && plat_sel == ROW_SAVES)
                sync_saves(false);
            else if (k == BTN_Y || (k == BTN_A && plat_sel == ROW_SEARCH)) {
                if (search(0, NULL))
                    scr = SCR_ROMS;
            }
            else if ((k == BTN_A || k == BTN_SELECT) && plat_sel >= PLAT_ROW0 && plat_sel - PLAT_ROW0 < plat_n &&
                     plats[plat_sel - PLAT_ROW0].missing) { // a folder only here: the platform made in RomM
                if (create_platform(plat_sel - PLAT_ROW0)) {
                    local_back = SCR_PLATFORMS;
                    scr = SCR_LOCAL;
                }
            }
            else if (k == BTN_A && plat_sel >= PLAT_ROW0 && plat_sel - PLAT_ROW0 < plat_n &&
                     plats[plat_sel - PLAT_ROW0].count <= 0) { // nothing in RomM: what can go there
                if (open_local(&plats[plat_sel - PLAT_ROW0])) {
                    local_back = SCR_PLATFORMS;
                    scr = SCR_LOCAL;
                }
            }
            else if (k == BTN_A && plat_sel >= PLAT_ROW0 && plat_sel - PLAT_ROW0 < plat_n) {
                Platform *p = &plats[plat_sel - PLAT_ROW0];
                rom_search[0] = '\0';
                if (open_list(p->id, NULL, p->name))
                    scr = SCR_ROMS;
            }
            else if (k == BTN_SELECT && plat_sel >= PLAT_ROW0 && plat_sel - PLAT_ROW0 < plat_n) {
                if (open_local(&plats[plat_sel - PLAT_ROW0])) {
                    local_back = SCR_PLATFORMS;
                    scr = SCR_LOCAL;
                }
            }
            else
                plat_sel = move_sel(k, plat_sel, plat_n + PLAT_ROW0, LIST_ROWS);
            break;

        case SCR_ROMS:
            if (k == BTN_B)
                scr = SCR_PLATFORMS;
            else if (k == BTN_A && rom_n > 0) {
                detail_scroll = 0;
                scr = SCR_DETAIL;
            }
            else if (k == BTN_X && rom_n > 0)
                download(&roms[rom_sel]);
            else if (k == BTN_Y) {
                Platform *p = NULL;
                for (int i = 0; rom_platform && i < plat_n; i++)
                    if (plats[i].id == rom_platform)
                        p = &plats[i];
                search(rom_platform, p ? p->name : NULL);
            }
            else if (k == BTN_START)
                settings_loop(false);
            else if (k == BTN_SELECT && rom_platform) {
                for (int i = 0; i < plat_n; i++)
                    if (plats[i].id == rom_platform && open_local(&plats[i])) {
                        local_back = SCR_ROMS;
                        scr = SCR_LOCAL;
                    }
            }
            else {
                rom_sel = move_sel(k, rom_sel, rom_n, LIST_ROWS);
                // near the end of what is loaded: the next page
                if (rom_sel >= rom_n - 8 && rom_n < rom_total && k != BTN_R2 &&
                    !(k == SDLK_DOWN && rom_sel == 0))
                    load_roms_page();
                if (k == BTN_R2 && rom_n < rom_total) { // to the very end
                    while (rom_n < rom_total && !quit)
                        if (!load_roms_page())
                            break;
                    rom_sel = rom_n - 1;
                }
            }
            break;

        case SCR_DETAIL:
            if (k == BTN_B)
                scr = SCR_ROMS;
            else if (k == BTN_A)
                download(&roms[rom_sel]);
            else if (k == SDLK_DOWN && detail_scroll < detail_max)
                detail_scroll++;
            else if (k == SDLK_UP && detail_scroll > 0)
                detail_scroll--;
            else if (k == SDLK_LEFT || k == SDLK_RIGHT || k == BTN_L1 || k == BTN_R1) {
                // the previous or next game
                int d = (k == SDLK_LEFT || k == BTN_L1) ? -1 : 1;
                int s = rom_sel + d;
                if (s >= 0 && s < rom_n) {
                    rom_sel = s;
                    detail_scroll = 0;
                    if (rom_sel >= rom_n - 3 && rom_n < rom_total)
                        load_roms_page();
                }
            }
            break;
        case SCR_LOCAL:
            if (k == BTN_B) {
                scr = local_back;
                if (scr == SCR_PLATFORMS && plats_stale)
                    refresh_platforms();
            }
            else if (k == BTN_A)
                upload_selected();
            else if (k == BTN_X)
                upload_all();
            else
                lg_sel = move_sel(k, lg_sel, lg_n, LIST_ROWS);
            break;
        default:
            break;
        }
    }

    cover_stop();
    roms_clear();
    free(roms);
    plat_free();
    icons_free();
    gfx_quit();
    net_quit();
    return restart ? 3 : 0; // 3: launch.sh starts the new version
}
