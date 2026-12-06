#include "gfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "stb_image.h"

#ifdef PLATFORM_MIYOOMINI
#include "utils/IMG_Save.h"
#endif

SDL_Surface *g_screen;
Fonts g_font;
static SDL_Surface *video;

static TTF_Font *open_font(const char *const *paths, int size)
{
    const char *env = getenv("ROMM_FONT");
    if (env) {
        TTF_Font *f = TTF_OpenFont(env, size);
        if (f)
            return f;
    }
    for (int i = 0; paths[i]; i++) {
        TTF_Font *f = TTF_OpenFont(paths[i], size);
        if (f)
            return f;
    }
    return NULL;
}

bool gfx_init(void)
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        return false;
    SDL_ShowCursor(SDL_DISABLE);
    SDL_EnableKeyRepeat(300, 60);
    if (TTF_Init() != 0)
        return false;
    video = SDL_SetVideoMode(SCR_W, SCR_H, 32, SDL_HWSURFACE);
    if (!video)
        return false;
    // A hardware surface, as in Onion's apps (src/common/utils/sdl_init.h):
    // on the Mini the panel is mounted turned 180 degrees, and the console's
    // SDL turns the picture only in a hardware copy to the screen. From a
    // software surface it came out upside down.
    g_screen = SDL_CreateRGBSurface(SDL_HWSURFACE, SCR_W, SCR_H, 32, 0, 0, 0, 0);
    if (!g_screen)
        return false;

    static const char *const body[] = {
        "/mnt/SDCARD/miyoo/app/Helvetica-Neue-2.ttf",
        "/customer/app/Helvetica-Neue-2.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        NULL};
    static const char *const head[] = {
        "/mnt/SDCARD/miyoo/app/Exo-2-Bold-Italic.ttf",
        "/customer/app/Exo-2-Bold-Italic.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        NULL};
    g_font.small = open_font(body, 15);
    g_font.body = open_font(body, 19);
    g_font.title = open_font(head, 24);
    g_font.huge = open_font(head, 34);
    return g_font.small && g_font.body && g_font.title && g_font.huge;
}

void gfx_quit(void)
{
    if (g_font.small)
        TTF_CloseFont(g_font.small);
    if (g_font.body)
        TTF_CloseFont(g_font.body);
    if (g_font.title)
        TTF_CloseFont(g_font.title);
    if (g_font.huge)
        TTF_CloseFont(g_font.huge);
    if (video) {
        SDL_FillRect(video, NULL, 0);
        SDL_Flip(video);
    }
    if (g_screen)
        SDL_FreeSurface(g_screen);
    TTF_Quit();
    SDL_Quit();
}

bool g_rotate180 = false;

void gfx_flip(void)
{
    if (!g_rotate180) {
        SDL_BlitSurface(g_screen, NULL, video, NULL);
        SDL_Flip(video);
        return;
    }
    // romm.cfg rotate180=1: turned here, pixel by pixel, for an SDL that
    // does not turn the picture itself
    if (SDL_LockSurface(video) != 0)
        return;
    if (SDL_LockSurface(g_screen) == 0) {
        if (video->format->BytesPerPixel == 4) {
            for (int y = 0; y < SCR_H; y++) {
                const Uint32 *src = (const Uint32 *)((Uint8 *)g_screen->pixels + (SCR_H - 1 - y) * g_screen->pitch);
                Uint32 *dst = (Uint32 *)((Uint8 *)video->pixels + y * video->pitch);
                for (int x = 0; x < SCR_W; x++)
                    dst[x] = src[SCR_W - 1 - x];
            }
        }
        SDL_UnlockSurface(g_screen);
    }
    SDL_UnlockSurface(video);
    SDL_Flip(video);
}

void gfx_fill(int x, int y, int w, int h, Uint32 rgb)
{
    SDL_Rect r = {x, y, w > 0 ? w : 0, h > 0 ? h : 0};
    SDL_FillRect(g_screen, &r, rgb);
}

void gfx_round(int x, int y, int w, int h, int r, Uint32 rgb)
{
    if (r * 2 > h)
        r = h / 2;
    if (r * 2 > w)
        r = w / 2;
    gfx_fill(x, y + r, w, h - 2 * r, rgb);
    for (int i = 0; i < r; i++) {
        double dy = r - i - 0.5;
        int inset = r - (int)(sqrt((double)r * r - dy * dy) + 0.5);
        gfx_fill(x + inset, y + i, w - 2 * inset, 1, rgb);
        gfx_fill(x + inset, y + h - 1 - i, w - 2 * inset, 1, rgb);
    }
}

// How far row i of a shape h high is inset by a corner of radius r
static int corner_inset(int i, int h, int r)
{
    int k = i < r ? i : i >= h - r ? h - 1 - i : -1;
    if (k < 0)
        return 0;
    double dy = r - k - 0.5;
    return r - (int)(sqrt((double)r * r - dy * dy) + 0.5);
}

void gfx_cart(int x, int y, int w, int h, int cut, int r, Uint32 rgb)
{
    if (r * 2 > h)
        r = h / 2;
    for (int i = 0; i < h; i++) {
        int in = corner_inset(i, h, r);
        int right = cut - i > in ? cut - i : in;
        gfx_fill(x + in, y + i, w - in - right, 1, rgb);
    }
}

void gfx_selRow(int x, int y, int w, int h)
{
    gfx_cart(x, y, w, h, 10, 6, C_LABEL);
    for (int i = 0; i < 2; i++)
        gfx_fill(x + 5 + i * 4, y + 8, 2, h - 16, C_LABEL_GRIP);
}

void gfx_mark(int x, int y, int h)
{
    // as the app's icon: an arrow into a tray with RomM's buttons
    int w = h + h / 8, ty = y + h / 2, th = h - h / 2;
    gfx_round(x, ty, w, th, h / 6, 0xbda5cf);
    int d = h / 7 < 3 ? 3 : h / 7, dy = ty + th - d - h / 8;
    static const Uint32 btn[3] = {0xe5c7a7, 0xe1a38e, 0x1e1640};
    for (int i = 0; i < 3; i++)
        gfx_round(x + w / 2 - d / 2 + (i - 1) * (d + d / 2 + 1), dy, d, d, d / 2, btn[i]);
    int cx = x + w / 2, stem = h / 4, aw = h * 5 / 8;
    int head = y + h * 3 / 8;
    gfx_fill(cx - stem / 2, y, stem, head - y, 0x9c88e0);
    for (int i = 0; i <= aw / 2; i++)
        gfx_fill(cx - aw / 2 + i, head + i, aw - 2 * i, 1, 0x9c88e0);
}

void gfx_shade(int x, int y, int w, int h, Uint8 alpha)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > SCR_H) h = SCR_H - y;
    if (w <= 0 || h <= 0)
        return;
    int keep = 255 - alpha;
    SDL_LockSurface(g_screen);
    for (int j = y; j < y + h; j++) {
        Uint32 *p = (Uint32 *)((Uint8 *)g_screen->pixels + j * g_screen->pitch) + x;
        for (int i = 0; i < w; i++) {
            Uint32 c = p[i];
            Uint32 r = ((c >> 16) & 0xff) * keep / 255;
            Uint32 g = ((c >> 8) & 0xff) * keep / 255;
            Uint32 b = (c & 0xff) * keep / 255;
            p[i] = (r << 16) | (g << 8) | b;
        }
    }
    SDL_UnlockSurface(g_screen);
}

static SDL_Color color(Uint32 rgb)
{
    SDL_Color c = {(rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 0};
    return c;
}

int gfx_textW(TTF_Font *f, const char *s)
{
    int w = 0, h = 0;
    if (s && *s)
        TTF_SizeUTF8(f, s, &w, &h);
    return w;
}

// Bytes of s that fit in maxw with "..." after them (UTF-8 safe)
static size_t fit_len(TTF_Font *f, const char *s, int maxw)
{
    size_t n = strlen(s);
    char *tmp = malloc(n + 4);
    if (!tmp)
        return 0;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        while (mid > 0 && ((unsigned char)s[mid] & 0xC0) == 0x80)
            mid--;
        if (mid <= lo) {
            break;
        }
        memcpy(tmp, s, mid);
        strcpy(tmp + mid, "...");
        if (gfx_textW(f, tmp) <= maxw)
            lo = mid;
        else
            hi = mid - 1;
    }
    while (lo > 0 && ((unsigned char)s[lo] & 0xC0) == 0x80)
        lo--;
    free(tmp);
    return lo;
}

int gfx_text(TTF_Font *f, const char *s, int x, int y, Uint32 rgb, int maxw, int align)
{
    if (!s || !*s)
        return 0;
    char *owned = NULL;
    const char *txt = s;
    if (maxw > 0 && gfx_textW(f, s) > maxw) {
        size_t n = fit_len(f, s, maxw);
        owned = malloc(n + 4);
        if (!owned)
            return 0;
        memcpy(owned, s, n);
        // a space before the dots looks like a gap: dropped
        while (n > 0 && owned[n - 1] == ' ')
            n--;
        strcpy(owned + n, "...");
        txt = owned;
    }
    SDL_Surface *t = TTF_RenderUTF8_Blended(f, txt, color(rgb));
    int w = 0;
    if (t) {
        w = t->w;
        int dx = align == ALIGN_CENTER ? x - w / 2 : align == ALIGN_RIGHT ? x - w : x;
        SDL_Rect r = {dx, y, 0, 0};
        SDL_BlitSurface(t, NULL, g_screen, &r);
        SDL_FreeSurface(t);
    }
    free(owned);
    return w;
}

int gfx_wrap(TTF_Font *f, const char *s, int x, int y, int w, int line_h,
             int skip, int max_lines, Uint32 rgb)
{
    if (!s)
        return 0;
    int line = 0;
    char buf[1024];
    const char *p = s;
    while (*p) {
        if (*p == '\n') { // an empty line
            line++;
            p++;
            continue;
        }
        size_t best = 0;
        for (;;) {
            size_t e = best;
            while (p[e] == ' ')
                e++;
            if (!p[e] || p[e] == '\n')
                break;
            while (p[e] && p[e] != ' ' && p[e] != '\n')
                e++;
            if (e >= sizeof(buf))
                break;
            memcpy(buf, p, e);
            buf[e] = '\0';
            if (gfx_textW(f, buf) > w) {
                // one word wider than the line (an address): broken where
                // the line ends
                while (best == 0 && e > 1) {
                    do
                        e--;
                    while (e > 1 && ((unsigned char)p[e] & 0xC0) == 0x80);
                    buf[e] = '\0';
                    if (gfx_textW(f, buf) <= w)
                        best = e;
                }
                break;
            }
            best = e;
        }
        if (best == 0) {
            while (*p == ' ')
                p++;
            if (!*p || *p == '\n') {
                if (*p)
                    p++;
                continue;
            }
            best = strlen(p) < sizeof(buf) - 1 ? strlen(p) : sizeof(buf) - 1;
            while (best > 0 && ((unsigned char)p[best] & 0xC0) == 0x80)
                best--;
        }
        memcpy(buf, p, best);
        buf[best] = '\0';
        if (line >= skip && line - skip < max_lines)
            gfx_text(f, buf, x, y + (line - skip) * line_h, rgb, w, ALIGN_LEFT);
        line++;
        p += best;
        while (*p == ' ')
            p++;
        if (*p == '\n')
            p++;
    }
    return line;
}

int gfx_hint(int x, int y, const char *btn, const char *label)
{
    // face buttons round, the others (START, SELECT, MENU) a pill
    int bw = gfx_textW(g_font.small, btn);
    int gw = bw + 14 < 24 ? 24 : bw + 14;
    gfx_round(x, y, gw, 24, 12, C_PANEL2);
    gfx_text(g_font.small, btn, x + gw / 2, y + 3, C_TEXT, 0, ALIGN_CENTER);
    int lw = gfx_text(g_font.small, label, x + gw + 7, y + 3, C_DIM, 0, ALIGN_LEFT);
    return gw + 7 + lw + 18;
}

void gfx_footer(const char *const *hints, int n)
{
    gfx_fill(0, SCR_H - FOOTER_H, SCR_W, FOOTER_H, C_BG);
    gfx_fill(12, SCR_H - FOOTER_H, SCR_W - 24, 1, C_LINE);
    int x = 14;
    for (int i = 0; i < n; i++)
        x += gfx_hint(x, SCR_H - FOOTER_H + 6, hints[2 * i], hints[2 * i + 1]);
}

void gfx_header(const char *title, const char *sub)
{
    gfx_fill(0, 0, SCR_W, HEADER_H, C_BG);
    gfx_mark(14, 11, 26);
    int sw = 0;
    if (sub && *sub)
        sw = gfx_text(g_font.small, sub, SCR_W - 16, 16, C_FAINT, 250, ALIGN_RIGHT);
    gfx_text(g_font.title, title, 52, 9, C_TEXT, SCR_W - 52 - 32 - sw, ALIGN_LEFT);
}

void gfx_spinner(int cx, int cy, int r, Uint32 ticks)
{
    int head = (ticks / 90) % 8;
    for (int i = 0; i < 8; i++) {
        double a = i * M_PI / 4;
        int px = cx + (int)(cos(a) * r), py = cy + (int)(sin(a) * r);
        int age = (head - i + 8) % 8;
        Uint32 c = age == 0 ? C_LABEL : age < 3 ? C_ACCENT : C_LINE;
        gfx_round(px - 4, py - 4, 8, 8, 4, c);
    }
}

SDL_Surface *gfx_loadImage(const char *path)
{
    int w, h, n;
    unsigned char *px = stbi_load(path, &w, &h, &n, 4);
    if (!px)
        return NULL;
    SDL_Surface *s = SDL_CreateRGBSurface(SDL_SWSURFACE, w, h, 32,
                                          0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000);
    if (s) {
        SDL_LockSurface(s);
        for (int y = 0; y < h; y++) {
            Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
            const unsigned char *src = px + (size_t)y * w * 4;
            for (int x = 0; x < w; x++, src += 4)
                row[x] = ((Uint32)src[3] << 24) | ((Uint32)src[0] << 16) |
                         ((Uint32)src[1] << 8) | src[2];
        }
        SDL_UnlockSurface(s);
    }
    stbi_image_free(px);
    return s;
}

SDL_Surface *gfx_scaleFit(SDL_Surface *src, int maxw, int maxh)
{
    if (!src || src->w <= 0 || src->h <= 0)
        return NULL;
    double k = (double)maxw / src->w;
    if ((double)maxh / src->h < k)
        k = (double)maxh / src->h;
    int w = (int)(src->w * k + 0.5), h = (int)(src->h * k + 0.5);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    SDL_Surface *d = SDL_CreateRGBSurface(SDL_SWSURFACE, w, h, 32,
                                          0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000);
    if (!d)
        return NULL;
    SDL_LockSurface(src);
    SDL_LockSurface(d);
    // each target pixel: the average of the source pixels it covers
    for (int y = 0; y < h; y++) {
        int y0 = y * src->h / h, y1 = (y + 1) * src->h / h;
        if (y1 <= y0) y1 = y0 + 1;
        Uint32 *out = (Uint32 *)((Uint8 *)d->pixels + y * d->pitch);
        for (int x = 0; x < w; x++) {
            int x0 = x * src->w / w, x1 = (x + 1) * src->w / w;
            if (x1 <= x0) x1 = x0 + 1;
            Uint32 a = 0, r = 0, g = 0, b = 0, cnt = 0;
            for (int sy = y0; sy < y1; sy++) {
                const Uint32 *in = (const Uint32 *)((Uint8 *)src->pixels + sy * src->pitch);
                for (int sx = x0; sx < x1; sx++) {
                    Uint32 c = in[sx];
                    a += c >> 24;
                    r += (c >> 16) & 0xff;
                    g += (c >> 8) & 0xff;
                    b += c & 0xff;
                    cnt++;
                }
            }
            out[x] = ((a / cnt) << 24) | ((r / cnt) << 16) | ((g / cnt) << 8) | (b / cnt);
        }
    }
    SDL_UnlockSurface(d);
    SDL_UnlockSurface(src);
    return d;
}

void gfx_blit(SDL_Surface *s, int x, int y)
{
    if (!s)
        return;
    SDL_Rect r = {x, y, 0, 0};
    SDL_BlitSurface(s, NULL, g_screen, &r);
}

bool gfx_savePng(SDL_Surface *s, const char *path)
{
    if (!s)
        return false;
#ifdef PLATFORM_MIYOOMINI
    IMG_Save(s, (char *)path);
#else
    SDL_SaveBMP(s, path); // host test build: libpng headers are the console's
#endif
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;
    fclose(fp);
    return true;
}
