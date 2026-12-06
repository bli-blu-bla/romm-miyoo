#ifndef ROMM_GFX_H__
#define ROMM_GFX_H__

#include <SDL/SDL.h>
#include <SDL/SDL_ttf.h>
#include <stdbool.h>

#define SCR_W 640
#define SCR_H 480
#define HEADER_H 48
#define FOOTER_H 36
#define BODY_Y HEADER_H
#define BODY_H (SCR_H - HEADER_H - FOOTER_H)

// Colours (0xRRGGBB)
#define C_BG 0x121019
#define C_PANEL 0x1c1926
#define C_PANEL2 0x262236
#define C_LINE 0x332e47
#define C_ACCENT 0x7c5cff
#define C_ACCENT_DIM 0x3b2f73
#define C_TEXT 0xedeaf6
#define C_DIM 0x9a94b0
#define C_FAINT 0x625c78
#define C_GREEN 0x4cd38a
#define C_RED 0xff5c7a
#define C_YELLOW 0xffc857

enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

typedef struct {
    TTF_Font *small;  // 15
    TTF_Font *body;   // 19
    TTF_Font *title;  // 24, headings
    TTF_Font *huge;   // 34
} Fonts;

extern SDL_Surface *g_screen; // drawn on, then put on the video surface
extern Fonts g_font;
extern bool g_rotate180; // turn the picture in software (romm.cfg)

bool gfx_init(void);
void gfx_quit(void);
void gfx_flip(void);

void gfx_fill(int x, int y, int w, int h, Uint32 rgb);
void gfx_round(int x, int y, int w, int h, int r, Uint32 rgb);
void gfx_shade(int x, int y, int w, int h, Uint8 alpha); // darken
// Text cut with "..." to maxw (0: no limit). Returns the width drawn.
int gfx_text(TTF_Font *f, const char *s, int x, int y, Uint32 rgb, int maxw, int align);
int gfx_textW(TTF_Font *f, const char *s);
// Word-wrapped text from line `skip`; draws at most `max_lines`.
// Returns the number of lines the whole text takes.
int gfx_wrap(TTF_Font *f, const char *s, int x, int y, int w, int line_h,
             int skip, int max_lines, Uint32 rgb);
// A round button glyph and its label; returns the width taken.
int gfx_hint(int x, int y, const char *btn, const char *label);
void gfx_footer(const char *const *hints, int n);
void gfx_header(const char *title, const char *sub);
void gfx_spinner(int cx, int cy, int r, Uint32 ticks);

// stb_image decode (PNG/JPEG/BMP/GIF) into a 32 bit surface.
SDL_Surface *gfx_loadImage(const char *path);
// Box-filtered copy that fits in maxw x maxh, aspect kept.
SDL_Surface *gfx_scaleFit(SDL_Surface *src, int maxw, int maxh);
void gfx_blit(SDL_Surface *s, int x, int y);
bool gfx_savePng(SDL_Surface *s, const char *path);

#endif
