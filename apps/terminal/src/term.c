/* okos-term: the okOS terminal - a real terminal (libvterm) drawn in the okOS look: the header with the
   mascot and clock, a window in the theme's colours, the m5x7 pixel font, and box drawing for TUIs.
   Letters outside the pixel font come from DejaVu Sans Mono (stb_truetype).
     Ctrl+= / Ctrl+-   bigger / smaller text        Shift+PgUp/PgDn   scroll back
     Windows key       back to the home screen (the program keeps running)
   Usage: okos-term <app_dir> <title> [command...]   (no command: a shell) */
#include "sys_linux.h"
#include "ui.h"
#include "../../../libatv/font_m5x7.h"
#include <pty.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <vterm.h>
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static int g_theme = 1, g_quit = 0;
static char title[64] = "Terminal";
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void present(void) {
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}

/* ---------------- the terminal ---------------- */
static VTerm *vt; static VTermScreen *vs;
static int master = -1; static pid_t child = -1;
static int FS = 3, CW, CH, cols, rows, ix, iy;   /* font scale, cell size, grid, top-left of the grid (real px) */
static int dirty = 1;
static VTermPos cur; static int cur_vis = 1, alt_screen, menu_req;   /* alt_screen: a full-screen program (htop, mc...) is up */
/* scrollback */
#define SBMAX 2000
typedef struct { int n; VTermScreenCell *c; } SbLine;
static SbLine sb[SBMAX]; static int sb_head, sb_n, sboff;
static uint32_t pal[16], dfg, dbg, accent;

static int cb_damage(VTermRect r, void *u) { (void)r; (void)u; dirty = 1; return 1; }
static int cb_moverect(VTermRect a, VTermRect b, void *u) { (void)a; (void)b; (void)u; dirty = 1; return 1; }
static int cb_movecursor(VTermPos p, VTermPos o, int visible, void *u) { (void)o; (void)u; cur = p; cur_vis = visible; dirty = 1; return 1; }
static int cb_prop(VTermProp p, VTermValue *v, void *u) {
    (void)u;
    if (p == VTERM_PROP_CURSORVISIBLE) cur_vis = v->boolean;
    if (p == VTERM_PROP_ALTSCREEN) alt_screen = v->boolean;
    if (p == VTERM_PROP_MOUSE) { plat_pointer_mode(v->number != VTERM_PROP_MOUSE_NONE); if (!access("/tmp/okos-term-debug", F_OK)) fprintf(stderr, "okos-term: mouse mode %d\n", v->number); }   /* the program wants the mouse (a browser, htop...) */
    dirty = 1; return 1;
}
static int cb_bell(void *u) { (void)u; return 1; }
static int cb_push(int n, const VTermScreenCell *cells, void *u) {
    (void)u;
    SbLine *l = &sb[sb_head];
    free(l->c); l->c = malloc(sizeof(VTermScreenCell) * (size_t)n); l->n = n;
    if (l->c) memcpy(l->c, cells, sizeof(VTermScreenCell) * (size_t)n);
    sb_head = (sb_head + 1) % SBMAX; if (sb_n < SBMAX) sb_n++;
    return 1;
}
static int cb_pop(int n, VTermScreenCell *cells, void *u) {   /* the window grew: bring lines back */
    (void)u;
    if (!sb_n) return 0;
    sb_head = (sb_head + SBMAX - 1) % SBMAX; sb_n--;
    SbLine *l = &sb[sb_head];
    for (int i = 0; i < n; i++) {
        if (l->c && i < l->n) cells[i] = l->c[i];
        else { memset(&cells[i], 0, sizeof cells[i]); cells[i].width = 1; vterm_color_indexed(&cells[i].fg, 7); cells[i].fg.type = VTERM_COLOR_DEFAULT_FG; cells[i].bg.type = VTERM_COLOR_DEFAULT_BG; }
    }
    free(l->c); l->c = 0; l->n = 0;
    return 1;
}
static VTermScreenCallbacks CB = { .damage = cb_damage, .moverect = cb_moverect, .movecursor = cb_movecursor, .settermprop = cb_prop, .bell = cb_bell, .sb_pushline = cb_push, .sb_popline = cb_pop };
static void out_cb(const char *s, size_t len, void *u) {
    (void)u;
    while (len > 0 && master >= 0) { ssize_t w = write(master, s, len); if (w < 0) { if (errno == EINTR || errno == EAGAIN) { usleep(1000); continue; } break; } s += w; len -= (size_t)w; }
}

/* ---------------- colours: the theme's 16-colour console palette ---------------- */
static void load_palette(void) {
    static const uint32_t XT[16] = { 0x1a1a2e, 0xff4d5e, 0x7dffa0, 0xffd23f, 0x5aa9ff, 0xc77dff, 0x5ee6e6, 0xdcdcdc,
                                     0x6c6c8a, 0xff7a85, 0xa8ffc0, 0xffe680, 0x8cc4ff, 0xdcadff, 0x9ff3f3, 0xffffff };
    memcpy(pal, XT, sizeof pal);
    const char *d = getenv("OKOS_DATA"); if (!d) d = "/usr/share/okos";
    char p[400], name[40] = ""; snprintf(p, sizeof p, "%s/console/order.txt", d);
    FILE *f = fopen(p, "r");
    if (f) { for (int i = 0; i <= g_theme && fgets(name, sizeof name, f); i++) {} fclose(f); name[strcspn(name, "\n")] = 0; }
    if (!name[0]) return;
    snprintf(p, sizeof p, "%s/console/%s.vtrgb", d, name);
    f = fopen(p, "r"); if (!f) return;
    int v[3][16]; int ok = 1;
    for (int ch = 0; ch < 3 && ok; ch++) for (int i = 0; i < 16; i++) if (fscanf(f, "%d%*[, \n]", &v[ch][i]) != 1) { ok = 0; break; }
    fclose(f);
    if (ok) for (int i = 0; i < 16; i++) pal[i] = (uint32_t)(v[0][i] & 255) << 16 | (uint32_t)(v[1][i] & 255) << 8 | (uint32_t)(v[2][i] & 255);
}
static uint32_t rgb_of(VTermColor *c, int fg, int bold) {
    if (fg && VTERM_COLOR_IS_DEFAULT_FG(c)) return dfg;
    if (!fg && VTERM_COLOR_IS_DEFAULT_BG(c)) return dbg;
    if (VTERM_COLOR_IS_INDEXED(c) && c->indexed.idx < 16) { int i = c->indexed.idx; if (bold && fg && i < 8) i += 8; return pal[i]; }
    vterm_screen_convert_color_to_rgb(vs, c);
    return (uint32_t)c->rgb.red << 16 | (uint32_t)c->rgb.green << 8 | c->rgb.blue;
}

/* ---------------- drawing letters ---------------- */
static void fill(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x; if (y + h > H) h = H - y;
    for (int j = 0; j < h; j++) { uint32_t *r = back + (size_t)(y + j) * W + x; for (int i = 0; i < w; i++) r[i] = c; }
}
static uint32_t blend(uint32_t a, uint32_t b, int t) {   /* t/255 of b over a */
    int ra = a >> 16 & 255, ga = a >> 8 & 255, ba = a & 255, rb = b >> 16 & 255, gb = b >> 8 & 255, bb = b & 255;
    return (uint32_t)((ra * (255 - t) + rb * t) / 255) << 16 | (uint32_t)((ga * (255 - t) + gb * t) / 255) << 8 | (uint32_t)((ba * (255 - t) + bb * t) / 255);
}
static void m5(int x, int y, unsigned ch, uint32_t c, int bold) {   /* a Latin-1 letter in the pixel font */
    int g = (int)ch - 32; if (g < 0 || g >= 224) return;
    int adv = M5_ADV[g], gw = adv - 1, off = (6 - gw) / 2; if (off < 0) off = 0;
    for (int r = 3; r < 13; r++) {
        unsigned bits = M5_ROWS[g][r]; if (!bits) continue;
        for (int b = 0; b < 8; b++) if (bits & (0x8000u >> b)) {
            fill(x + (off + b) * FS, y + (r - 3) * FS, FS + (bold ? 1 : 0), FS, c);
        }
    }
}
/* box drawing and blocks, drawn with lines so TUIs (and Claude Code) look right */
static int box(int x, int y, unsigned u, uint32_t c, uint32_t bgc) {
    int cw = CW, chh = CH, mx = x + cw / 2, my = y + chh / 2, t = FS > 2 ? FS - 1 : 1, T = t * 2;
    /* up, down, left, right: 0 none, 1 light, 2 heavy, 3 double */
    static const struct { unsigned u; unsigned char a[4]; } L[] = {
        {0x2500,{0,0,1,1}},{0x2501,{0,0,2,2}},{0x2502,{1,1,0,0}},{0x2503,{2,2,0,0}},{0x2504,{0,0,1,1}},{0x2505,{0,0,2,2}},{0x2506,{1,1,0,0}},{0x2507,{2,2,0,0}},
        {0x2508,{0,0,1,1}},{0x2509,{0,0,2,2}},{0x250A,{1,1,0,0}},{0x250B,{2,2,0,0}},{0x254C,{0,0,1,1}},{0x254D,{0,0,2,2}},{0x254E,{1,1,0,0}},{0x254F,{2,2,0,0}},
        {0x250C,{0,1,0,1}},{0x250F,{0,2,0,2}},{0x2510,{0,1,1,0}},{0x2513,{0,2,2,0}},{0x2514,{1,0,0,1}},{0x2517,{2,0,0,2}},{0x2518,{1,0,1,0}},{0x251B,{2,0,2,0}},
        {0x251C,{1,1,0,1}},{0x2523,{2,2,0,2}},{0x2524,{1,1,1,0}},{0x252B,{2,2,2,0}},{0x252C,{0,1,1,1}},{0x2533,{0,2,2,2}},{0x2534,{1,0,1,1}},{0x253B,{2,0,2,2}},
        {0x253C,{1,1,1,1}},{0x254B,{2,2,2,2}},{0x2550,{0,0,3,3}},{0x2551,{3,3,0,0}},{0x2554,{0,3,0,3}},{0x2557,{0,3,3,0}},{0x255A,{3,0,0,3}},{0x255D,{3,0,3,0}},
        {0x2560,{3,3,0,3}},{0x2563,{3,3,3,0}},{0x2566,{0,3,3,3}},{0x2569,{3,0,3,3}},{0x256C,{3,3,3,3}},{0x256D,{0,1,0,1}},{0x256E,{0,1,1,0}},{0x256F,{1,0,1,0}},
        {0x2570,{1,0,0,1}},{0x2574,{0,0,1,0}},{0x2575,{1,0,0,0}},{0x2576,{0,0,0,1}},{0x2577,{0,1,0,0}},{0x2578,{0,0,2,0}},{0x2579,{2,0,0,0}},{0x257A,{0,0,0,2}},{0x257B,{0,2,0,0}},
    };
    for (unsigned i = 0; i < sizeof L / sizeof L[0]; i++) if (L[i].u == u) {
        const unsigned char *a = L[i].a;
        for (int d = 0; d < 4; d++) {
            if (!a[d]) continue;
            int w = a[d] == 2 ? T : t;
            if (a[d] == 3) {   /* double: two thin lines */
                int g = t + 1;
                if (d < 2) { int y0 = d == 0 ? y : my - g, y1 = d == 0 ? my + g + t : y + chh; fill(mx - g, y0, t, y1 - y0, c); fill(mx + g, y0, t, y1 - y0, c); }
                else { int x0 = d == 2 ? x : mx - g, x1 = d == 2 ? mx + g + t : x + cw; fill(x0, my - g, x1 - x0, t, c); fill(x0, my + g, x1 - x0, t, c); }
            } else if (d == 0) fill(mx - w / 2, y, w, my - y + (w + 1) / 2, c);
            else if (d == 1) fill(mx - w / 2, my - w / 2, w, y + chh - (my - w / 2), c);
            else if (d == 2) fill(x, my - w / 2, mx - x + (w + 1) / 2, w, c);
            else fill(mx - w / 2, my - w / 2, x + cw - (mx - w / 2), w, c);
        }
        return 1;
    }
    if (u >= 0x2580 && u <= 0x259F) {
        if (u == 0x2580) fill(x, y, cw, chh / 2, c);
        else if (u >= 0x2581 && u <= 0x2588) { int h = chh * (int)(u - 0x2580) / 8; fill(x, y + chh - h, cw, h, c); }
        else if (u >= 0x2589 && u <= 0x258F) { int w = cw * (int)(0x2590 - u) / 8; fill(x, y, w, chh, c); }
        else if (u == 0x2590) fill(x + cw / 2, y, cw - cw / 2, chh, c);
        else if (u >= 0x2591 && u <= 0x2593) { int k = (int)(u - 0x2590); for (int j = 0; j < chh; j++) for (int i = 0; i < cw; i++) if (((i / FS + j / FS) % 4) < k) fill(x + i, y + j, 1, 1, c); else fill(x + i, y + j, 1, 1, bgc); }
        else if (u == 0x2594) fill(x, y, cw, chh / 8 + 1, c);
        else if (u == 0x2595) fill(x + cw - cw / 8 - 1, y, cw / 8 + 1, chh, c);
        else fill(x + 1, y + 1, cw - 2, chh - 2, c);
        return 1;
    }
    return 0;
}
/* everything else: DejaVu Sans Mono (or DejaVu Sans), cached */
static stbtt_fontinfo fonts[2]; static int nfonts; static float fscale[2];
typedef struct { unsigned u; int fsz; int w, h, xo, yo; unsigned char *a; } TGlyph;
#define GCACHE 1024
static TGlyph gcache[GCACHE];
static void fonts_load(void) {
    static const char *P[2] = { "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf" };
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(P[i], "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        unsigned char *d = malloc((size_t)n);
        if (d && fread(d, 1, (size_t)n, f) == (size_t)n && stbtt_InitFont(&fonts[nfonts], d, 0)) nfonts++;
        fclose(f);
    }
}
static TGlyph *ttglyph(unsigned u) {
    unsigned h = (u * 2654435761u + (unsigned)FS) % GCACHE;
    for (int k = 0; k < GCACHE; k++) {
        TGlyph *g = &gcache[(h + (unsigned)k) % GCACHE];
        if (g->u == u && g->fsz == FS) return g;
        if (!g->u) {
            g->u = u; g->fsz = FS;
            for (int f = 0; f < nfonts; f++) {
                int gi = stbtt_FindGlyphIndex(&fonts[f], (int)u); if (!gi) continue;
                float s = stbtt_ScaleForPixelHeight(&fonts[f], (float)CH * 0.92f); fscale[f] = s;
                int x0, y0, x1, y1; stbtt_GetGlyphBitmapBox(&fonts[f], gi, s, s, &x0, &y0, &x1, &y1);
                int asc; stbtt_GetFontVMetrics(&fonts[f], &asc, 0, 0);
                g->w = x1 - x0; g->h = y1 - y0; g->xo = x0; g->yo = (int)(asc * s) + y0;
                if (g->w > 0 && g->h > 0) { g->a = calloc((size_t)g->w * g->h, 1); stbtt_MakeGlyphBitmap(&fonts[f], g->a, g->w, g->h, g->w, s, s, gi); }
                break;
            }
            return g;
        }
    }
    return 0;
}
static void tt(int x, int y, unsigned u, int width, uint32_t c) {
    static const unsigned SUB[][2] = { { 0x23FA, 0x25CF }, { 0x23F5, 0x25B6 }, { 0x23F8, 0x2016 }, { 0x2733, 0x2731 }, { 0x2722, 0x2731 }, { 0x273B, 0x2731 }, { 0x273D, 0x2731 }, { 0x23BF, 0x2514 } };
    for (unsigned i = 0; i < sizeof SUB / sizeof SUB[0]; i++) if (u == SUB[i][0] && !ttglyph(u)->a) { u = SUB[i][1]; break; }
    TGlyph *g = ttglyph(u);
    if (!g || !g->a) {   /* no letter for this: a small box */
        if (u > 32) { int bx = x + FS, by = y + 2 * FS, bw = CW * width - 2 * FS, bh = CH - 4 * FS; fill(bx, by, bw, FS / 2 + 1, c); fill(bx, by + bh, bw, FS / 2 + 1, c); fill(bx, by, FS / 2 + 1, bh, c); fill(bx + bw - 1, by, FS / 2 + 1, bh, c); }
        return;
    }
    int ox = x + (CW * width - g->w) / 2; if (g->w > CW * width) ox = x;
    int oy = y + g->yo;
    for (int j = 0; j < g->h; j++) {
        int py = oy + j; if (py < 0 || py >= H) continue;
        uint32_t *r = back + (size_t)py * W;
        for (int i = 0; i < g->w; i++) { int px = ox + i, a = g->a[(size_t)j * g->w + i]; if (a && px >= 0 && px < W) r[px] = a >= 250 ? c : blend(r[px], c, a); }
    }
}
static void draw_cell(int col, int row, const VTermScreenCell *cell, int is_cursor) {
    int x = ix + col * CW, y = iy + row * CH, wdt = cell->width > 1 ? 2 : 1;
    VTermColor fgc = cell->fg, bgc = cell->bg;
    uint32_t fg = rgb_of(&fgc, 1, cell->attrs.bold), bg = rgb_of(&bgc, 0, 0);
    int bg_default = VTERM_COLOR_IS_DEFAULT_BG(&cell->bg);
    if (cell->attrs.reverse) { uint32_t t = fg; fg = bg; bg = t; bg_default = 0; }
    if (is_cursor) { bg = accent; fg = dbg; bg_default = 0; }
    if (!bg_default) fill(x, y, CW * wdt, CH, bg);
    uint32_t u = cell->chars[0];
    if (cell->attrs.conceal || !u || u == ' ') goto deco;
    if (u < 256 && u >= 32 && !(u >= 127 && u < 160)) m5(x, y, u, fg, cell->attrs.bold);
    else if (!box(x, y, u, fg, bg_default ? dbg : bg)) tt(x, y, u, wdt, fg);
deco:
    if (cell->attrs.underline) fill(x, y + CH - 2 * FS, CW * wdt, FS > 2 ? FS - 1 : 1, fg);
    if (cell->attrs.strike) fill(x, y + CH / 2, CW * wdt, FS > 2 ? FS - 1 : 1, fg);
}

/* ---------------- layout ---------------- */
static void layout(void) {
    CW = 6 * FS; CH = 10 * FS;
    int wx = 4, wy = 38, ww = UW - 8, wh = UH - 38 - 4;          /* the window, in virtual px */
    ix = (wx + 5) * UI_VS; iy = (wy + 4) * UI_VS;
    int iw = (ww - 10) * UI_VS, ih = (wh - 8) * UI_VS;
    int nc = iw / CW, nr = ih / CH;
    if (nc < 20) nc = 20; if (nr < 5) nr = 5;
    ix += (iw - nc * CW) / 2; iy += (ih - nr * CH) / 2;
    if (nc != cols || nr != rows) {
        cols = nc; rows = nr;
        if (vt) vterm_set_size(vt, rows, cols);
        if (master >= 0) { struct winsize ws = { (unsigned short)rows, (unsigned short)cols, (unsigned short)(cols * CW), (unsigned short)(rows * CH) }; ioctl(master, TIOCSWINSZ, &ws); }
    }
    sboff = 0; dirty = 1;
}
static void render(double t, int blink_on) {
    char st[40]; time_t tt0 = time(0); struct tm tmv; localtime_r(&tt0, &tmv); snprintf(st, sizeof st, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    ui_bg(t);
    ui_header(title, st, t, MOOD_HAPPY);
    ui_win(4, 38, UW - 8, UH - 38 - 4);
    dbg = back[(size_t)(iy + 2) * W + ix + 2];   /* the window's own colour is the terminal's background */
    for (int r = 0; r < rows; r++) {
        int srow = r - sboff;   /* < 0: from the scrollback */
        if (srow < 0) {
            int k = sb_n + srow; if (k < 0) continue;
            SbLine *l = &sb[(sb_head + SBMAX - sb_n + k) % SBMAX];
            for (int c = 0; c < cols && c < l->n; c++) { if (l->c[c].width == 0 || !l->c) continue; draw_cell(c, r, &l->c[c], 0); }
            continue;
        }
        for (int c = 0; c < cols; c++) {
            VTermScreenCell cell; VTermPos p = { srow, c };
            if (!vterm_screen_get_cell(vs, p, &cell)) continue;
            if (cell.width == 0) continue;   /* the right half of a wide letter */
            int isc = !sboff && cur_vis && blink_on && p.row == cur.row && p.col == cur.col;
            draw_cell(c, r, &cell, isc);
            if (cell.width > 1) c++;
        }
    }
    if (sboff) { char m[48]; snprintf(m, sizeof m, "Scrolled back %d lines", sboff); ui_toast(m); }
}

/* ---------------- keys ---------------- */
static int letter_of(int code) {   /* the letter on a key, for Ctrl/Alt shortcuts */
    static const char *lo = "\0\0" "1234567890-=" "\0\0" "qwertyuiop[]" "\0\0" "asdfghjkl;'`" "\0" "\\zxcvbnm,./";
    if (code >= 2 && code <= 53) return (unsigned char)lo[code];
    if (code == 57) return ' ';
    return 0;
}
static void key(int sym) {
    if (sym & K_TEXT) { vterm_keyboard_unichar(vt, (uint32_t)(sym & 0xFF), VTERM_MOD_NONE); sboff = 0; return; }
    if (!(sym & K_TERMKEY)) return;
    int code = sym & 0xFFF, m = VTERM_MOD_NONE;
    if (sym & KM_SHIFT) m |= VTERM_MOD_SHIFT;
    if (sym & KM_CTRL) m |= VTERM_MOD_CTRL;
    if (sym & KM_ALT) m |= VTERM_MOD_ALT;
    /* our own shortcuts */
    if ((sym & KM_CTRL) && (code == 13 || code == 78)) { if (FS < 4) { FS++; layout(); } return; }    /* Ctrl+= / keypad + */
    if ((sym & KM_CTRL) && (code == 12 || code == 74)) { if (FS > 2) { FS--; layout(); } return; }    /* Ctrl+- */
    if ((sym & KM_SHIFT) && code == 104) { sboff += rows - 1; if (sboff > sb_n) sboff = sb_n; dirty = 1; return; }   /* Shift+PgUp */
    if ((sym & KM_SHIFT) && code == 109) { sboff -= rows - 1; if (sboff < 0) sboff = 0; dirty = 1; return; }       /* Shift+PgDn */
    if (code == 68 && !m && !alt_screen) { menu_req = 1; return; }   /* F10 at the shell: the okOS app menu (programs still get it) */
    sboff = 0;
    VTermKey k = VTERM_KEY_NONE;
    switch (code) {
    case 28: case 96: k = VTERM_KEY_ENTER; break;       /* Enter, keypad Enter */
    case 15: k = VTERM_KEY_TAB; break;
    case 14: k = VTERM_KEY_BACKSPACE; break;
    case 1: k = VTERM_KEY_ESCAPE; break;
    case 103: k = VTERM_KEY_UP; break; case 108: k = VTERM_KEY_DOWN; break;
    case 105: k = VTERM_KEY_LEFT; break; case 106: k = VTERM_KEY_RIGHT; break;
    case 110: k = VTERM_KEY_INS; break; case 111: k = VTERM_KEY_DEL; break;
    case 102: k = VTERM_KEY_HOME; break; case 107: k = VTERM_KEY_END; break;
    case 104: k = VTERM_KEY_PAGEUP; break; case 109: k = VTERM_KEY_PAGEDOWN; break;
    default:
        if (code >= 59 && code <= 68) k = (VTermKey)(VTERM_KEY_FUNCTION_0 + 1 + code - 59);   /* F1..F10 */
        else if (code == 87) k = (VTermKey)(VTERM_KEY_FUNCTION_0 + 11);
    }
    if (k != VTERM_KEY_NONE) { vterm_keyboard_key(vt, k, (VTermModifier)m); return; }
    int ch = letter_of(code);
    if (ch) {
        if ((m & VTERM_MOD_SHIFT) && ch >= 'a' && ch <= 'z') ch -= 32;
        vterm_keyboard_unichar(vt, (uint32_t)ch, (VTermModifier)(m & ~VTERM_MOD_SHIFT));
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: okos-term <app_dir> [title] [command...]\n"); return 2; }
    if (argc > 2) snprintf(title, sizeof title, "%s", argv[2]);
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    { const char *h = getenv("HOME"); char p[600]; snprintf(p, sizeof p, "%s/.config/okos/term-size", h ? h : "/tmp"); FILE *f = fopen(p, "r"); if (f) { if (fscanf(f, "%d", &FS) != 1 || FS < 2 || FS > 4) FS = 3; fclose(f); } }
    signal(SIGPIPE, SIG_IGN);
    if (SDL_Init(SDL_INIT_VIDEO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    load_palette(); fonts_load();
    dfg = ui_color("text"); accent = ui_color("accent");
    layout();
    vt = vterm_new(rows, cols);
    vterm_set_utf8(vt, 1);
    vs = vterm_obtain_screen(vt);
    vterm_screen_set_callbacks(vs, &CB, 0);
    vterm_screen_enable_altscreen(vs, 1);
    vterm_screen_enable_reflow(vs, true);
    vterm_screen_set_damage_merge(vs, VTERM_DAMAGE_SCROLL);
    vterm_screen_reset(vs, 1);
    vterm_output_set_callback(vt, out_cb, 0);

    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, (unsigned short)(cols * CW), (unsigned short)(rows * CH) };
    child = forkpty(&master, 0, 0, &ws);
    if (child < 0) { fprintf(stderr, "okos-term: forkpty: %s\n", strerror(errno)); return 1; }
    if (child == 0) {
        unsetenv("OKOS_TASK_LABEL"); unsetenv("OKOS_TASK_ICON"); unsetenv("OKOS_HOME_PID");   /* programs started in here are the terminal's, not home's */
        setenv("TERM", "xterm-256color", 1); setenv("COLORTERM", "truecolor", 1);
        if (!getenv("LANG")) setenv("LANG", "C.UTF-8", 1);
        const char *h = getenv("HOME"); if (h && chdir(h)) {}
        if (argc > 3) { execvp(argv[3], argv + 3); }
        else {
            const char *d = getenv("OKOS_DATA"); char rc[300]; snprintf(rc, sizeof rc, "%s/term-bashrc", d ? d : "/usr/share/okos");
            if (access(rc, R_OK) == 0) execlp("bash", "bash", "--rcfile", rc, "-i", (char *)0);
            execlp("bash", "bash", "-i", (char *)0);
            execlp("sh", "sh", (char *)0);
        }
        _exit(127);
    }
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    plat_text_mode(3); SDL_EnableKeyRepeat(350, 35);
    double hint_until = now_s() + 5, last_draw = 0; int last_blink = -1, child_done = 0;
    char buf[65536];
    while (!g_quit) {
        struct pollfd p = { master, POLLIN, 0 };
        int pr = poll(&p, 1, plat_background() ? 100 : 16);
        if (pr > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR))) {
            for (int loops = 0; loops < 8; loops++) {
                ssize_t n = read(master, buf, sizeof buf);
                if (n > 0) { vterm_input_write(vt, buf, (size_t)n); continue; }
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
                child_done = 1; break;   /* EIO: the program ended */
            }
            vterm_screen_flush_damage(vs);
        }
        if (child_done) { int st; waitpid(child, &st, 0); break; }
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type == SDL_KEYDOWN) { key(e.key.keysym.sym); vterm_screen_flush_damage(vs); }
            if (menu_req) {
                menu_req = 0; plat_text_mode(0);
                int r = ui_app_menu(title, present);
                if (r == 1) plat_go_home(); else if (r == 2) g_quit = 1;
                plat_text_mode(3); dirty = 1;
            }
            if (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {   /* pointer -> the cell under it */
                int c = (e.mouse.x - ix) / CW, r = (e.mouse.y - iy) / CH;
                if (c < 0) c = 0; if (c >= cols) c = cols - 1;
                if (r < 0) r = 0; if (r >= rows) r = rows - 1;
                vterm_mouse_move(vt, r, c, VTERM_MOD_NONE);
                if (e.type != SDL_MOUSEMOTION) vterm_mouse_button(vt, e.mouse.button, e.type == SDL_MOUSEBUTTONDOWN, VTERM_MOD_NONE);
                if (!access("/tmp/okos-term-debug", F_OK)) fprintf(stderr, "okos-term: mouse %d b%d at %d,%d -> row %d col %d\n", e.type, e.mouse.button, e.mouse.x, e.mouse.y, r, c);
                dirty = 1;
            }
        }
        if (plat_background()) { SDL_Flip(scr); continue; }   /* keep reading, nobody to draw for */
        double t = now_s();
        int blink = ((long)(t * 1.8)) & 1;
        if (dirty || blink != last_blink || t - last_draw > 1.0 || t < hint_until) {
            render(t, blink || dirty);
            if (t < hint_until) ui_toast("Win: home   Ctrl+= Ctrl+-: size");
            present();
            dirty = 0; last_blink = blink; last_draw = t;
        }
    }
    plat_text_mode(0);
    { const char *h = getenv("HOME"); char p[600]; snprintf(p, sizeof p, "%s/.config/okos/term-size", h ? h : "/tmp"); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", FS); fclose(f); } }
    if (child > 0 && !child_done) { kill(child, SIGHUP); waitpid(child, 0, WNOHANG); }
    SDL_Quit();
    return 0;
}
