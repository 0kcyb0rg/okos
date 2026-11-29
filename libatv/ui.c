/* ArchiveTV GBA-style UI. Pure drawing code (no SDL), so it can also be built on a PC to render previews. */
#ifdef HOST
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#else
#include "sys.h"
#endif
#include "ui.h"
#include "font_m5x7.h"

static int RW = 640, RH = 480;
int UW = 320, UH = 240, UVIS = 9;
/* VS = real pixels per virtual pixel (2 on the Miyoo, 3 on 1280x768), TS = real pixels per font pixel */
int UI_VS = 2, UI_TS = 3;
#define VS UI_VS
#define OY ((UH - 240) / 2)   /* centres the fixed-layout screens on taller displays */
#define C(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))

/* ---------------- themes ---------------- */
typedef struct {
    const char *name;
    uint32_t outline, text, ink, dim, win, panel, rim, rowalt, hilite, hiedge, hitext;
    uint32_t accent, accentd, accentl, yellow, toast, sky, skyl, teal, lav, mint, shadow, bg1, bg2, good, warn, track, scrtv, pilltext;
    uint32_t bars[7];
    int anim;
    uint32_t limb;      /* antennas; 0 = outline colour */
    uint32_t feet;      /* feet fill with an outline stroke; 0 = plain outline-coloured feet */
    uint32_t more;      /* colour of action rows ("Search videos...", "More..."); 0 = accentd */
    uint32_t tab;       /* selected tab pill; 0 = accent */
} Theme;
static const Theme THEMES[] = {
    { "Cute",
      C(44,48,92), C(44,48,92), C(60,58,104), C(150,140,170), C(255,246,226), C(255,252,244), C(255,252,244), C(250,244,236), C(255,214,92), C(236,186,60), C(44,48,92),
      C(244,104,136), C(206,70,108), C(255,170,186), C(255,214,92), C(255,236,160), C(150,210,246), C(206,236,255), C(76,190,172), C(182,160,232), C(150,226,170), C(214,178,150), C(250,226,200), C(244,212,182), C(40,160,110), C(226,140,40), C(236,228,220), C(150,210,246), C(255,255,255),
      { C(236,236,236), C(255,222,110), C(130,218,224), C(140,220,140), C(234,140,214), C(244,112,120), C(120,140,226) }, 1 },
    { "Night",
      C(10,10,24), C(232,232,250), C(200,200,230), C(130,130,170), C(40,42,78), C(30,32,62), C(70,74,120), C(36,38,72), C(120,90,220), C(80,60,170), C(255,255,255),
      C(255,110,160), C(200,70,130), C(255,170,210), C(255,214,92), C(70,60,120), C(110,200,255), C(180,230,255), C(80,220,200), C(150,130,230), C(120,255,180), C(8,8,20), C(22,22,44), C(28,28,54), C(110,230,160), C(255,190,90), C(60,62,100), C(110,200,255), C(255,255,255),
      { C(90,90,120), C(160,140,60), C(60,140,150), C(60,140,80), C(150,70,140), C(160,60,70), C(60,70,160) }, 1, C(160,160,214), C(150,44,96), C(140,205,255), C(120,90,220) },
    { "Game Boy",
      C(15,56,15), C(15,56,15), C(15,56,15), C(48,98,48), C(155,188,15), C(155,188,15), C(139,172,15), C(145,180,15), C(48,98,48), C(15,56,15), C(155,188,15),
      C(48,98,48), C(15,56,15), C(139,172,15), C(139,172,15), C(139,172,15), C(139,172,15), C(155,188,15), C(48,98,48), C(48,98,48), C(155,188,15), C(15,56,15), C(139,172,15), C(130,162,15), C(15,56,15), C(15,56,15), C(139,172,15), C(139,172,15), C(155,188,15),
      { C(155,188,15), C(139,172,15), C(48,98,48), C(15,56,15), C(48,98,48), C(139,172,15), C(155,188,15) }, 0 },
    { "Plain",
      C(70,70,80), C(30,30,36), C(60,60,70), C(130,130,140), C(240,240,244), C(255,255,255), C(255,255,255), C(246,246,250), C(60,120,230), C(40,90,190), C(255,255,255),
      C(60,120,230), C(40,90,190), C(160,190,240), C(230,190,60), C(255,244,200), C(170,200,240), C(220,234,255), C(40,160,150), C(140,140,200), C(120,230,150), C(200,200,206), C(214,214,220), C(214,214,220), C(30,140,80), C(200,110,20), C(224,224,230), C(170,200,240), C(255,255,255),
      { C(214,214,220), C(214,214,220), C(214,214,220), C(214,214,220), C(214,214,220), C(214,214,220), C(214,214,220) }, 0 },
};
#define NTHEMES ((int)(sizeof THEMES / sizeof THEMES[0]))
static const Theme *TH = &THEMES[0];
static int role_mode = 0;                    /* exporting: draw colour roles, not colours */
#define ROLE_RING  C(1, 0, 14)
#define ROLE_NOISE C(1, 0, 13)
int ui_theme_count(void) { return NTHEMES; }
const char *ui_theme_name(int i) { return THEMES[(i % NTHEMES + NTHEMES) % NTHEMES].name; }
void ui_set_theme(int i) { TH = &THEMES[(i % NTHEMES + NTHEMES) % NTHEMES]; }

#define NAVY    (TH->outline)
#define TEXT    (TH->text)
#define INK     (TH->ink)
#define DIM     (TH->dim)
#define CREAM   (TH->win)
#define WHITE   (TH->panel)
#define RIM     (TH->rim)
#define ROWALT  (TH->rowalt)
#define HILITE  (TH->hilite)
#define HIEDGE  (TH->hiedge)
#define HITEXT  (TH->hitext)
#define PINK    (TH->accent)
#define PINKD   (TH->accentd)
#define BLUSH   (TH->accentl)
#define YELLOW  (TH->yellow)
#define YELLOWL (TH->toast)
#define SKY     (TH->sky)
#define SKYL    (TH->skyl)
#define TEAL    (TH->teal)
#define LAV     (TH->lav)
#define MINT    (TH->mint)
#define SHADOW  (TH->shadow)
#define BG1     (TH->bg1)
#define BG2     (TH->bg2)
#define GOOD    (TH->good)
#define WARN    (TH->warn)
#define TRACK   (TH->track)
#define PILLTX  (TH->pilltext)
#define LIMB    (TH->limb ? TH->limb : TH->outline)

static uint32_t *T;   /* 640x480 target */

/* ---------------- touch: tappable places, recorded while a frame is drawn ----------------
   A tap becomes button presses: mv1 x n1, mv2 x n2, then act (UK_* codes; 0 = none). */
UHit ui_hits[UI_MAXHITS]; int ui_nhits = 0;
UHit ui_hits_live[UI_MAXHITS]; int ui_nhits_live = 0;
void ui_hits_reset(void) { ui_nhits = 0; }
void ui_hits_commit(void) { memcpy(ui_hits_live, ui_hits, sizeof(UHit) * (size_t)ui_nhits); ui_nhits_live = ui_nhits; ui_nhits = 0; }
void ui_hit(int x, int y, int w, int h, int mv1, int n1, int mv2, int n2, int act) {
    if (ui_nhits >= UI_MAXHITS) return;
    if (n1 < 0) { n1 = -n1; }
    if (n2 < 0) { n2 = -n2; }
    UHit *u = &ui_hits[ui_nhits++];
    u->x = (short)x; u->y = (short)y; u->w = (short)w; u->h = (short)h;
    u->mv1 = (short)mv1; u->n1 = (short)n1; u->mv2 = (short)mv2; u->n2 = (short)n2; u->act = (short)act;
}
static void hit_vert(int x, int y, int w, int h, int from, int to, int act) {
    ui_hit(x, y, w, h, to > from ? UK_DOWN : UK_UP, to - from, 0, 0, act);
}

void ui_init(uint32_t *target, int rw, int rh) {
    T = target; RW = rw; RH = rh;
    if (UI_VS < 1 || UI_VS > 6) UI_VS = 2;
    if (UI_TS < 1 || UI_TS > 9) UI_TS = UI_VS * 3 / 2;
    UW = rw / VS; UH = rh / VS;
    UVIS = (UH - 80) / UROWH; if (UVIS > 16) UVIS = 16; if (UVIS < 4) UVIS = 4;
}

/* real-pixel rect */
static void rr(uint32_t *b, int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > RW) w = RW - x;
    if (y + h > RH) h = RH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) { uint32_t *p = b + (y + j) * RW + x; for (int i = 0; i < w; i++) p[i] = c; }
}
/* virtual-pixel rect */
static uint32_t *B;
static void R(int x, int y, int w, int h, uint32_t c) { rr(B, x * VS, y * VS, w * VS, h * VS, c); }
void ui_rect(int x, int y, int w, int h, uint32_t c) { B = T; R(x, y, w, h, c); }
static void P(int x, int y, uint32_t c) { R(x, y, 1, 1, c); }

/* text: the 8x16 font at 1 virtual px = 2 real px */
/* text: m5x7, each font pixel = 3 real pixels (GBA-like scale). x/y are virtual; widths are returned in virtual px.
   maxch keeps the old meaning of "room for maxch 8-px cells" (maxch * 16 real px). */
#define TS UI_TS
static void rglyph(int rx, int ry, unsigned char ch, uint32_t c) {
    if (ch < 32) return;
    const unsigned short *g = M5_ROWS[ch - 32];
    for (int j = 0; j < M5_ROWS_N; j++) {
        unsigned short row = g[j];
        if (!row) continue;
        int i = 0;
        while (i < 16) {
            if (row & (0x8000 >> i)) { int st = i; while (i < 16 && (row & (0x8000 >> i))) i++; rr(B, rx + st * TS, ry + j * TS, (i - st) * TS, TS, c); }
            else i++;
        }
    }
}
static int adv(unsigned char ch) { return ch < 32 ? 0 : M5_ADV[ch - 32] * TS; }
/* one character centred in an 8-px cell (button letters, keyboard keys) */
static void glyph(int x, int y, unsigned char ch, uint32_t c) { rglyph(x * VS + (8 * VS - adv(ch) + TS) / 2, y * VS - 2 * TS, ch, c); }
static int txt_real(int rx, int ry, const char *s, uint32_t c, int maxw) {
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        int a = adv(*p);
        if (w + a - TS > maxw) break;
        rglyph(rx + w, ry, *p, c);
        w += a;
    }
    return w;
}
static int txt(int x, int y, const char *s, uint32_t c, int maxch) {
    int w = txt_real(x * VS, y * VS - 2 * TS, s, c, maxch * 8 * VS);
    return (w + VS - 1) / VS;
}
static int txtw(const char *s, int maxch) {
    int w = 0, maxw = maxch * 8 * VS;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) { int a = adv(*p); if (w + a - TS > maxw) break; w += a; }
    return (w > 0 ? w - TS + 1 : 0) / VS + 1;
}
/* bold-ish text with a soft drop shadow */
static int txt_pop(int x, int y, const char *s, uint32_t c, uint32_t sh, int maxch) {
    txt(x + 1, y + 1, s, sh, maxch);
    return txt(x, y, s, c, maxch);
}
static void txt_center(int cx, int y, const char *s, uint32_t c, int maxch) {
    txt(cx - txtw(s, maxch) / 2, y, s, c, maxch);
}

/* GBA window: rounded navy border, white inner rim, fill, drop shadow */
static void win(int x, int y, int w, int h, uint32_t fill) {
    R(x + 2, y + h, w - 1, 2, SHADOW);
    R(x + w, y + 2, 2, h - 1, SHADOW);
    R(x + 2, y, w - 4, 1, NAVY); R(x + 2, y + h - 1, w - 4, 1, NAVY);
    R(x, y + 2, 1, h - 4, NAVY); R(x + w - 1, y + 2, 1, h - 4, NAVY);
    P(x + 1, y + 1, NAVY); P(x + w - 2, y + 1, NAVY); P(x + 1, y + h - 2, NAVY); P(x + w - 2, y + h - 2, NAVY);
    R(x + 2, y + 1, w - 4, 1, RIM); R(x + 2, y + h - 2, w - 4, 1, RIM);
    R(x + 1, y + 2, 1, h - 4, RIM); R(x + w - 2, y + 2, 1, h - 4, RIM);
    R(x + 2, y + 2, w - 4, h - 4, fill);
}
static void pill(int x, int y, int w, int h, uint32_t fill) {
    R(x + 1, y, w - 2, h, fill); R(x, y + 1, w, h - 2, fill);
}

/* ---------------- the mascot: a little TV ---------------- */
static int MX, MY, MS;
static void M(int x, int y, int w, int h, uint32_t c) { R(MX + x * MS, MY + y * MS, w * MS, h * MS, c); }
static unsigned rng = 12345;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 16; }

/* 22 x 26 units: a 4:3 TV with one short and one long antenna */
int ui_mascot_style = 0;   /* 0 = ArchiveTV's TV, 1 = okOS's laptop */
static void laptop(int x, int y, int s, int mood, double t);
static int sprite_mascot(int x, int y, int s, int mood, double t);
static void mascot(int x, int y, int s, int mood, double t) {
    if (!role_mode && sprite_mascot(x, y, s, mood, t)) return;
    if (ui_mascot_style == 1) { laptop(x - 1, y, s, mood, t); return; }
    MX = x; MY = y; MS = s;
    int tick = (int)(t * 6);
    int blink = (tick % 15) == 0;
    int wiggle = (tick % 40) < 3;   /* long antenna sways now and then */
    /* antennas: short on the left, long on the right */
    for (int i = 0; i < 4; i++) M(10 - i, 7 - i, 1, 1, LIMB);
    for (int i = 0; i < 7; i++) M(12 + i + (wiggle && i > 3 ? (tick % 2 ? 1 : -1) * (i - 3) / 2 : 0), 7 - i, 1, 1, LIMB);
    /* body */
    M(1, 8, 20, 16, NAVY); M(0, 9, 22, 14, NAVY);
    M(2, 9, 18, 14, PINK); M(1, 10, 20, 12, PINK);
    M(2, 9, 18, 1, BLUSH);                       /* highlight */
    M(2, 22, 18, 1, PINKD);                      /* shade */
    /* 4:3 screen */
    M(2, 10, 14, 11, NAVY);
    uint32_t scr = mood == MOOD_SLEEP ? DIM : SKY;
    M(3, 11, 12, 9, scr);
    M(3, 11, 12, 1, SKYL);
    if (mood == MOOD_STATIC) {
        rng = (unsigned)((int)(t * 12) * 7919);   /* new static 12 times a second */
        for (int j = 0; j < 9; j++) for (int i = 0; i < 12; i++) {
            unsigned v = rnd() & 3;
            M(3 + i, 11 + j, 1, 1, role_mode ? ROLE_NOISE : v == 0 ? NAVY : v == 1 ? DIM : v == 2 ? SKYL : PILLTX);
        }
    } else {
        /* eyes */
        if (mood == MOOD_SLEEP || (blink && (mood == MOOD_HAPPY || mood == MOOD_TALK))) { M(5, 14, 2, 1, NAVY); M(11, 14, 2, 1, NAVY); }
        else { M(5, 13, 2, 2, NAVY); M(11, 13, 2, 2, NAVY); M(5, 13, 1, 1, PILLTX); M(11, 13, 1, 1, PILLTX); }
        /* mouth, two rows above the bottom of the screen */
        if (mood == MOOD_SAD) { M(8, 17, 2, 1, NAVY); M(7, 18, 1, 1, NAVY); M(10, 18, 1, 1, NAVY); }
        else if (mood == MOOD_WOW) M(8, 17, 2, 2, NAVY);
        else if (mood == MOOD_TALK) { if ((int)(t * 10) & 1) { M(8, 17, 2, 2, NAVY); } else { M(7, 17, 1, 1, NAVY); M(8, 18, 2, 1, NAVY); M(10, 17, 1, 1, NAVY); } }
        else if (mood == MOOD_SLEEP) M(8, 18, 2, 1, NAVY);
        else { M(7, 17, 1, 1, NAVY); M(8, 18, 2, 1, NAVY); M(10, 17, 1, 1, NAVY); }
        if (mood != MOOD_SLEEP) { M(3, 16, 2, 1, BLUSH); M(13, 16, 2, 1, BLUSH); }
    }
    /* knob + speaker */
    M(17, 11, 3, 3, NAVY); M(18, 12, 1, 1, YELLOW);
    M(17, 16, 3, 1, NAVY); M(17, 18, 3, 1, NAVY);
    /* feet */
    if (TH->feet) {   /* darker pink feet with a dark stroke */
        if (role_mode) { M(2, 24, 5, 3, ROLE_RING); M(15, 24, 5, 3, ROLE_RING); }   /* row 23 is the body's own outline */
        else { M(2, 23, 5, 4, NAVY); M(15, 23, 5, 4, NAVY); }
        M(3, 24, 3, 2, TH->feet); M(16, 24, 3, 2, TH->feet);
    } else { M(3, 24, 3, 2, NAVY); M(16, 24, 3, 2, NAVY); }
}

/* ---------------- screen furniture ---------------- */
void ui_bg(double t) {
    ui_sprites_check();
    ui_hits_reset();
    B = T;
    int off = TH->anim ? (int)(t * 10) % 32 : 0;
    for (int y = -32; y < UH; y += 16)
        for (int x = -32; x < UW; x += 16) {
            int cx = x + off, cy = y + off;
            int odd = ((x + 32) / 16 + (y + 32) / 16) & 1;
            R(cx, cy, 16, 16, odd ? BG1 : BG2);
            if (!odd) { P(cx + 7, cy + 7, BG1); P(cx + 8, cy + 8, BG1); }
        }
}
static int header_still = 0;
/* the other running apps' icons, left of the header's right pill (okOS); returns the space used */
int (*ui_task_icons)(const char **icons, int max, int *cur) = 0;
static int last_tasks_w;
static int header_tasks(int right_x) {
    last_tasks_w = 0;
    if (!ui_task_icons) return 0;
    const char *ic[6]; int cur = -1, n = ui_task_icons(ic, 6, &cur), x = right_x, used = 0;
    for (int i = n - 1; i >= 0; i--) {   /* right to left, so they read 1, 2, 3 */
        USprite *s = ui_sprite_find(ic[i]); if (!s) s = ui_sprite_find("app-default"); if (!s) continue;
        char num[4]; snprintf(num, sizeof num, "%d", i + 1);
        int nw = txtw(num, 16), w = s->w + 9 + nw; x -= w + 3; used += w + 3;
        pill(x, 14, w, 16, i == cur ? LAV : NAVY);
        ui_sprite_draw(s, 0, x + 3, 15 + (14 - s->h) / 2, 1, TEXT, 0);
        B = T;
        txt(x + s->w + 5, 14, num, i == cur ? PILLTX : MINT, 16);
    }
    last_tasks_w = used;
    return used;
}
void ui_header(const char *title, const char *right, double t, int mood) {
    B = T;
    for (int i = 0; i < 7; i++) { int x0 = i * UW / 7, x1 = (i + 1) * UW / 7; R(x0, 0, x1 - x0, 4, TH->bars[i]); }
    R(0, 4, UW, 1, NAVY);
    win(4, 9, UW - 8, 26, CREAM);
    ui_hit(4, 5, 34, 32, 0, 0, 0, 0, UK_B);   /* the TV in the corner = back */
    if (header_still) mascot(10, 7, 1, mood, 1.0);   /* still on the download screen (fixed time: no blink, no bounce) */
    else mascot(10, 7 + ((int)(t * 3) & 1), 1, mood, t);   /* dances on the menus */
    int rw = right && *right ? txtw(right, 16) + 10 : 0;
    int tw = header_tasks(UW - 12 - rw - (rw ? 4 : 0));
    txt_pop(40, 14, title, TEXT, YELLOWL, (UW - 52 - rw - tw - 8) / 8);
    if (rw) {
        int px = UW - 12 - rw;
        pill(px, 14, rw, 16, NAVY);
        txt(px + 5, 14, right, MINT, 16);
    }
}
int ui_keynames = 0;   /* 1 = a laptop: show the keyboard key instead of the handheld button */
static const char *key_label(const char *k) {
    if (!ui_keynames) return k;
    static const struct { const char *b, *key; } M[] = {
        { "A", "Enter" }, { "B", "Esc" }, { "L/R", "Tab" }, { "L", "Shift+Tab" }, { "R", "Tab" }, { "L1", "Shift+Tab" }, { "R1", "Tab" },
        { "L2/R2", "Home/End" }, { "L2", "Home" }, { "R2", "End" }, { "START", "Ctrl+Enter" }, { "SELECT", "F1" }, { "MENU", "F10" },
    };
    for (unsigned i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(k, M[i].b)) return M[i].key;
    return k;
}
static void button_icon(int x, int y, const char *k0, int *w) {
    uint32_t c = LAV, tc = PILLTX;
    const char *k = key_label(k0);
    if (!strcmp(k0, "A")) c = PINK;
    if (TH->anim == 0 && TH->outline == C(15,56,15)) tc = C(155,188,15);
    else if (!strcmp(k0, "B")) { c = YELLOW; tc = NAVY; }
    else if (!strcmp(k0, "X")) c = SKY;
    else if (!strcmp(k0, "Y")) c = TEAL;
    int n = (int)strlen(k);
    if (n == 1) {
        R(x + 3, y, 8, 14, NAVY); R(x + 1, y + 1, 12, 12, NAVY); R(x, y + 3, 14, 8, NAVY);
        R(x + 3, y + 1, 8, 12, c); R(x + 1, y + 3, 12, 8, c); R(x + 2, y + 2, 10, 10, c);
        R(x + 4, y + 2, 4, 1, WHITE);
        glyph(x + 3, y - 1, (unsigned char)k[0], tc);
        *w = 14;
    } else {
        int ww = txtw(k, 12) + 6;
        pill(x, y, ww, 14, NAVY); pill(x + 1, y + 1, ww - 2, 12, c);
        txt(x + 3, y - 1, k, tc, 12);
        *w = ww;
    }
}
/* hints like "A:Open  B:Back  MENU:Quit" */
static char foot_badge[24];
void ui_footer_badge(const char *b) { snprintf(foot_badge, sizeof foot_badge, "%s", b ? b : ""); }
void ui_footer(const char *hints) {
    B = T;
    win(4, UH - 26, UW - 8, 22, CREAM);
    int arrow = foot_badge[0] == 2;
    const char *bt = foot_badge + arrow;
    int bw = foot_badge[0] ? txtw(bt, 12) + 8 + (arrow ? 8 : 0) : 0;
    if (bw) {
        int bx = UW - 10 - bw;
        pill(bx, UH - 22, bw, 15, NAVY);
        if (arrow) {   /* small down arrow */
            int ax = bx + 4, ay = UH - 19;
            R(ax + 2, ay, 2, 5, MINT); R(ax, ay + 4, 6, 1, MINT); R(ax + 1, ay + 5, 4, 1, MINT); R(ax + 2, ay + 6, 2, 1, MINT);
        }
        txt(bx + 4 + (arrow ? 8 : 0), UH - 23, bt, MINT, 12);
    }
    if (!hints) return;
    int x = 12, y = UH - 22;
    char tok[64];
    const char *p = hints;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        int n = 0;
        while (p[n] && !(p[n] == ' ' && p[n + 1] == ' ') && n < 63) n++;
        memcpy(tok, p, (size_t)n); tok[n] = 0; p += n;
        char *colon = strchr(tok, ':');
        if (colon) {
            *colon = 0; int w = 0;
            button_icon(x, y + 1, tok, &w);
            { int k = ui_key_from_name(tok); if (k) ui_hit(x - 2, y - 3, w + 4 + txtw(colon + 1, 20) + 8, 21, 0, 0, 0, 0, k); }
            x += w + 4;
            const char *lab = colon + 1;
            if (ui_keynames && !strcmp(lab, "Tab") && (!strcmp(tok, "L/R") || !strcmp(tok, "L") || !strcmp(tok, "R"))) lab = "Next tab";
            x += txt(x, y, lab, INK, 20) + 12;
        } else x += txt(x, y, tok, INK, 30) + 12;
        if (x > UW - 20 - bw) break;
    }
}
void ui_toast(const char *msg) {
    B = T;
    if (!msg || !*msg) return;
    int w = txtw(msg, 34) + 20;
    int x = (UW - w) / 2, y = UH - 52;
    win(x, y, w, 22, YELLOWL);
    txt(x + 10, y + 3, msg, TEXT, 34);
}

static void cursor(int x, int y, double t) {
    int dx = ((int)(t * 4) & 1);
    x += dx;
    for (int i = 0; i < 5; i++) R(x + i, y + i, 1, 11 - 2 * i, NAVY);
    for (int i = 0; i < 3; i++) R(x + 1 + i, y + 2 + i, 1, 7 - 2 * i, PINK);
}
int ui_marquee_extra = 0;   /* how many characters the selected title scrolls (set while drawing) */
void ui_list(const URow *rows, int n, int sel, int top, int moff, double t, const char *empty) {
    B = T;
    int x = 4, y = 38, w = UW - 8, h = UVIS * UROWH + 12;
    win(x, y, w, h, WHITE);
    if (!n) {
        /* sleepy TV with one or two lines under it ("\n" splits), centred in the box */
        const char *msg = empty ? empty : "Nothing here.";
        char l1b[80]; const char *nl = strchr(msg, '\n'), *l2 = 0;
        if (nl) { size_t k = (size_t)(nl - msg); if (k >= sizeof l1b) k = sizeof l1b - 1; memcpy(l1b, msg, k); l1b[k] = 0; l2 = nl + 1; msg = l1b; }
        int block = 81 + 6 + (l2 ? 26 : 13);
        int my = y + (h - block) / 2 - 2;
        mascot(UW / 2 - 33, my, 3, MOOD_SLEEP, t);
        txt_center(UW / 2, my + 85, msg, DIM, 36);
        if (l2) txt_center(UW / 2, my + 98, l2, DIM, 36);
        return;
    }
    for (int i = 0; i < UVIS && top + i < n; i++) {
        int pos = top + i, ry = y + 6 + i * UROWH;
        const URow *r = &rows[i];   /* rows[i] is item top+i */
        int hi = pos == sel;
        hit_vert(x + 4, ry, w - 16, UROWH, sel, pos, UK_A);
        if (!hi && (pos & 1)) R(x + 4, ry, w - 16, UROWH, ROWALT);
        if (hi) {
            R(x + 5, ry, w - 18, UROWH, HILITE); R(x + 4, ry + 1, w - 16, UROWH - 2, HILITE);
            R(x + 5, ry + UROWH - 2, w - 18, 1, HIEDGE);
            cursor(x + 7, ry + 3, t);
        }
        int sidew = r->side && *r->side ? txtw(r->side, 14) : 0;
        int mainw = (w - 40) - (sidew ? sidew + 8 : 0);          /* virtual px for the title */
        int tx0 = x + 18;
        if (r->icon && *r->icon) {   /* small sprite icon, editable in Pixel */
            USprite *ic = ui_sprite_find(r->icon);
            if (ic) {
                int iy = ry + (UROWH - ic->h) / 2;
                ui_sprite_draw(ic, 0, tx0, iy, 1, hi ? HITEXT : TEXT, t);
                B = T;
                tx0 += ic->w + 5; mainw -= ic->w + 5;
            }
        }
        uint32_t c = r->tone == 1 ? GOOD : r->tone == 2 ? WARN : r->tone == 3 ? DIM : r->tone == 4 ? (TH->more ? TH->more : PINKD) : TEXT;
        if (hi) c = HITEXT;
        const char *m = r->main ? r->main : "";
        if (hi) {   /* moff = ms since this row was selected: scroll long titles */
            int L = (int)strlen(m), extra = 0;
            while (extra < L && txtw(m + extra, 100) > mainw) extra++;
            ui_marquee_extra = extra;
            if (extra > 0 && moff > 1000) { int step = (moff - 1000) / 200 % (extra + 10); m += step > extra ? extra : step; }
        }
        txt_real(tx0 * VS, (ry + 1) * VS - 2 * TS, m, c, mainw * VS);
        if (sidew) txt(x + w - 12 - sidew, ry + 1, r->side, hi ? HITEXT : DIM, 14);
    }
    /* scrollbar */
    if (n > UVIS) {
        int tx = x + w - 8, ty = y + 6, th = h - 12;
        R(tx, ty, 3, th, TRACK);
        int bh = th * UVIS / n; if (bh < 8) bh = 8;
        int by = ty + (th - bh) * top / (n - UVIS);
        R(tx, by, 3, bh, PINK);
    }
}
void ui_message(const char *title, const char *l1, const char *l2, int mood, const char *hints, double t) {
    ui_bg(t);
    ui_header(title, "", t, mood == MOOD_SAD ? MOOD_SAD : MOOD_HAPPY);
    B = T;
    win(24, 50 + OY, UW - 48, 150, WHITE);
    int bob = mood == MOOD_STATIC ? 0 : ((int)(t * 3) & 1);
    int has1 = l1 && *l1, has2 = l2 && *l2;
    int block = 78 + (has1 ? 22 : 0) + (has2 ? 22 : 0);
    int top = 50 + OY + (150 - block) / 2;
    mascot(UW / 2 - 33, top + bob, 3, mood, t);
    if (has1) txt_center(UW / 2, top + 84, l1, TEXT, 34);
    if (has2) txt_center(UW / 2, top + 106, l2, DIM, 34);
    ui_footer(hints);
}
/* a progress bar along the bottom of ui_message's window (0..1) */
void ui_progress(float f) {
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    int x = 48, w = UW - 96, y = 50 + OY + 150 - 12;
    ui_rect(x - 1, y - 1, w + 2, 8, ui_color("dim"));
    ui_rect(x, y, w, 6, ui_color("panel"));
    ui_rect(x, y, (int)(w * f), 6, ui_color("good"));
}
static void fmt_sz(char *d, int cap, long long b) {
    if (b <= 0) snprintf(d, (size_t)cap, "?");
    else if (b < 1024 * 1024) snprintf(d, (size_t)cap, "%dK", (int)(b / 1024));
    else snprintf(d, (size_t)cap, "%d.%dM", (int)(b >> 20), (int)((b & 0xFFFFF) * 10 >> 20));
}
double ui_play_at = 0;   /* watch-now: fraction of the file needed before it starts playing (0 = none) */
void ui_download(const char *name, long long got, long long total, double rate, const char *eta, int cancelling, double t, const char *hints) {
    ui_bg(t);
    header_still = 1; ui_header("Downloading", "", t, MOOD_WOW); header_still = 0;
    B = T;
    win(16, 44 + OY, UW - 32, 160, WHITE);
    mascot(36, 58 + OY + ((int)(t * 4) & 1), 2, total > 0 && got >= total ? MOOD_HAPPY : MOOD_WOW, t);
    txt(96, 60 + OY, name, TEXT, 25);
    char a[24], b[24], line[64];
    fmt_sz(a, sizeof a, got); fmt_sz(b, sizeof b, total);
    if (total > 0) snprintf(line, sizeof line, "%s / %s", a, b); else snprintf(line, sizeof line, "%s", a);
    txt(96, 82 + OY, line, INK, 25);
    if (rate > 0) { snprintf(line, sizeof line, "%dK/s  %s left", (int)(rate / 1024), eta ? eta : ""); txt(96, 102 + OY, line, DIM, 25); }
    else txt(96, 102 + OY, "Tuning in...", DIM, 25);
    /* progress bar with moving candy stripes */
    int bx = 30, by = 138 + OY, bw = UW - 60, bh = 16;
    R(bx + 1, by, bw - 2, bh, NAVY); R(bx, by + 1, bw, bh - 2, NAVY);
    R(bx + 1, by + 1, bw - 2, bh - 2, TRACK);
    int fw = total > 0 ? (int)((bw - 2) * (double)got / (double)total) : 0;
    if (total <= 0) { fw = 40; }
    int fx = bx + 1;
    if (total <= 0) fx = bx + 1 + ((int)(t * 80) % (bw - 42));
    int so = (int)(t * 20) % 8;
    for (int i = 0; i < fw; i++) {
        int stripe = ((i + so) / 4) & 1;
        R(fx + i, by + 1, 1, bh - 2, stripe ? PINK : BLUSH);
    }
    if (fw > 2) R(fx, by + 2, fw, 1, BLUSH);
    if (total > 0 && ui_play_at > 0 && ui_play_at < 1) {   /* a little marker where playback kicks in */
        int mx = bx + 1 + (int)((bw - 2) * ui_play_at);
        R(mx, by - 2, 1, bh + 4, YELLOW); R(mx - 2, by - 5, 5, 1, YELLOW); R(mx - 1, by - 4, 3, 1, YELLOW);
        int pa = (int)(ui_play_at * 100 + 0.5); if (pa < 1) pa = 1;
        snprintf(line, sizeof line, "%d%%  -  plays at %d%%", (int)(100.0 * got / total), pa);
        txt_center(UW / 2, by + 22, line, TEXT, 24);
    } else if (total > 0) { snprintf(line, sizeof line, "%d%%", (int)(100.0 * got / total)); txt_center(UW / 2, by + 22, line, TEXT, 6); }
    ui_footer(cancelling ? "Stopping..." : hints ? hints : "B:Cancel");
}
/* player overlay on top of a video frame (buf is 640x480) */
double ui_osd_avail = -1;   /* streaming: fraction of the video downloaded so far (-1 = all of it) */
void ui_osd(uint32_t *buf, const char *title, double pos, double dur, int paused, const char *clock, double t) {
    B = buf;
    win(4, 4, txtw(title, 26) + 44, 26, CREAM);
    mascot(11, 3, 1, paused ? MOOD_SLEEP : MOOD_HAPPY, 1.0);   /* still, like the header one */
    txt(40, 9, title, TEXT, 26);
    if (clock) { pill(UW - 54, 8, 48, 16, NAVY); txt(UW - 50, 8, clock, MINT, 5); }
    /* bottom: a soft dark fade with a thin bar, like a normal video player */
    for (int y = (UH - 30) * VS; y < RH; y++) {
        int k = (y - (UH - 30) * VS) * 2 / VS;  /* 0..59 */
        int keep = 256 - (k < 24 ? k * 6 : 150); /* fade in, then ~40% brightness */
        uint32_t *row = buf + y * RW;
        for (int x = 0; x < RW; x++) {
            uint32_t v = row[x];
            row[x] = ((((v >> 16) & 255) * (uint32_t)keep >> 8) << 16) | ((((v >> 8) & 255) * (uint32_t)keep >> 8) << 8) | ((v & 255) * (uint32_t)keep >> 8);
        }
    }
    char a[24], b[24];
    int s = (int)pos; if (s < 0) s = 0;
    if (s >= 3600) snprintf(a, sizeof a, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60); else snprintf(a, sizeof a, "%d:%02d", s / 60, s % 60);
    b[0] = 0;
    if (dur > 0) { int d = (int)dur; if (d >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", d / 3600, d / 60 % 60, d % 60); else snprintf(b, sizeof b, "%d:%02d", d / 60, d % 60); }
    uint32_t wt = C(240, 240, 248), gr = C(170, 170, 185);
    int ty = UH - 22;
    txt(10, ty - 2, a, wt, 10);
    int bl = txtw(b, 10);
    if (bl) txt(UW - 10 - bl, ty - 2, b, gr, 10);
    if (paused) txt((UW - txtw("PAUSED", 6)) / 2, ty - 2, "PAUSED", wt, 6);
    int bx = 10, by = UH - 5, bw = UW - 20;
    if (ui_osd_avail >= 0 && ui_osd_avail < 1) {   /* downloaded part = light track, the rest = dark */
        int aw = (int)(bw * VS * ui_osd_avail);
        rr(buf, bx * VS, by * VS, bw * VS, VS, C(55, 55, 70));
        if (aw > 0) rr(buf, bx * VS, by * VS, aw, VS, C(130, 130, 150));
    } else rr(buf, bx * VS, by * VS, bw * VS, VS, C(110, 110, 125));
    int fw = dur > 0 ? (int)(bw * VS * pos / dur) : 0;
    if (fw > bw * VS) fw = bw * VS;
    if (fw > 0) rr(buf, bx * VS, by * VS, fw, VS, PINK);
    rr(buf, bx * VS + fw - 3 * VS / 2, by * VS - VS, 3 * VS, 3 * VS, wt);   /* small dot */
}

/* ---------------- on-screen keyboard ---------------- */
static const char *KROWS[4] = { "abcdefghij", "klmnopqrst", "uvwxyz0123", "456789-'.&" };
int ui_kb_char(int kx, int ky) { return ky < 4 ? KROWS[ky][kx] : 0; }
/* bottom row: 0 = SHIFT (cols 0-1), 1 = SPACE (2-5), 2 = DEL (6-7), 3 = action (8-9) */
int ui_kb_special(int kx) { return kx < 2 ? 0 : kx < 6 ? 1 : kx < 8 ? 2 : 3; }
const char *ui_kb_hint = 0;
void ui_keyboard(const char *title, const char *text, int kx, int ky, double t, const char *action, int caps) {
    ui_bg(t);
    ui_header(title, "", t, MOOD_WOW);
    B = T;
    /* text field */
    win(4, 38, UW - 8, 28, WHITE);
    R(12, 44, UW - 24, 17, ROWALT);
    int n = (int)strlen(text), maxch = (UW - 40) / 8;
    const char *shown = n > maxch ? text + n - maxch : text;
    int w = txt(16, 45, shown, TEXT, maxch);
    if (((int)(t * 2.5)) & 1) R(16 + w + 1, 47, 2, 12, PINK);
    if (!n) txt(16 + 6, 45, ui_kb_hint ? ui_kb_hint : action && !strcmp(action, "SEARCH") ? "type a show, a topic..." : "type a name...", DIM, 30);
    /* keys */
    win(4, 72 + OY / 2, UW - 8, 136, CREAM);
    int kw = 28, kh = 22, x0 = (UW - (10 * (kw + 2) - 2)) / 2, y0 = 80 + OY / 2;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 10; c++) {
            int x = x0 + c * (kw + 2), y = y0 + r * (kh + 3);
            int hi = (r == ky && c == kx);
            ui_hit(x - 1, y - 1, kw + 2, kh + 3, r > ky ? UK_DOWN : UK_UP, r - ky, c > kx ? UK_RIGHT : UK_LEFT, c - kx, UK_A);
            uint32_t face = hi ? HILITE : WHITE;
            R(x + 1, y + kh, kw - 1, 2, hi ? HIEDGE : SHADOW);
            R(x + 1, y, kw - 2, kh, NAVY); R(x, y + 1, kw, kh - 2, NAVY);
            R(x + 1, y + 1, kw - 2, kh - 2, face);
            R(x + 2, y + 1, kw - 4, 1, hi ? HIEDGE : RIM);
            char ch = KROWS[r][c];
            glyph(x + (kw - 8) / 2, y + 3, (unsigned char)(caps && ch >= 'a' && ch <= 'z' ? ch - 32 : ch), hi ? HITEXT : INK);
        }
    /* bottom row */
    const char *lab[4] = { caps ? "ABC" : "abc", "SPACE", "DEL", action && *action ? action : "OK" };
    static const int cs[4] = { 0, 2, 6, 8 }, ce[4] = { 1, 5, 7, 9 };
    for (int i = 0; i < 4; i++) {
        int x = x0 + cs[i] * (kw + 2), y = y0 + 4 * (kh + 3);
        int ww = (ce[i] - cs[i] + 1) * (kw + 2) - 2;
        int hi = ky == 4 && ui_kb_special(kx) == i;
        { int cur = ui_kb_special(kx); ui_hit(x - 1, y - 1, ww + 2, kh + 3, UK_DOWN, 4 - ky, i > cur ? UK_RIGHT : UK_LEFT, i - cur, UK_A); }
        uint32_t face = i == 3 ? (hi ? PINKD : PINK) : (i == 0 && caps) ? (hi ? HIEDGE : YELLOWL) : (hi ? HILITE : WHITE);
        R(x + 1, y + kh, ww - 1, 2, SHADOW);
        R(x + 1, y, ww - 2, kh, NAVY); R(x, y + 1, ww, kh - 2, NAVY);
        R(x + 1, y + 1, ww - 2, kh - 2, face);
        int L = (int)strlen(lab[i]);
        (void)L;
        txt(x + (ww - txtw(lab[i], 12)) / 2, y + 3, lab[i], i == 3 ? PILLTX : (hi ? HITEXT : INK), 12);
    }
    ui_footer("A:Type  B:Del  SELECT:Shift");
}

/* small centred bubble with a static-y mascot, e.g. "Buffering..." over the video */
void ui_badge(const char *msg, double t) {
    B = T;
    int w = txtw(msg, 30) + 56, h = 34;
    int x = (UW - w) / 2, y = (UH - h) / 2;
    win(x, y, w, h, CREAM);
    mascot(x + 8, y + 4, 1, MOOD_STATIC, t);
    txt(x + 42, y + 9, msg, TEXT, 30);
}

/* header with tabs instead of a title (home screen) */
void ui_header_tabs(const char *const *tabs, int n, int sel, const char *right, double t) {
    ui_header("", right, t, MOOD_HAPPY);
    if (ui_nhits) ui_nhits--;   /* on the home screen the TV isn't a back button */
    B = T;
    int x = 37;
    int avail = UW - 10 - x - (right && *right ? txtw(right, 16) + 14 : 0) - last_tasks_w;
    int total = 0;
#define TABW(i) (tabs[i][0] == 1 || tabs[i][0] == 2 ? 14 : txtw(tabs[i], 8) + 5)
    for (int i = 0; i < n; i++) total += TABW(i);
    int gap = n > 1 ? (avail - total) / (n - 1) : 0;
    if (gap > 8) gap = 8;
    if (gap < 0) gap = 0;
    for (int i = 0; i < n; i++) {
        int w = TABW(i);
        ui_hit(x - 2, 9, w + 4, 26, i > sel ? UK_R1 : UK_L1, i - sel, 0, 0, 0);
        if (i == sel) pill(x, 13, w, 18, NAVY), pill(x + 1, 14, w - 2, 16, TH->tab ? TH->tab : PINK);
        uint32_t c = i == sel ? PILLTX : DIM;
        if (tabs[i][0] == 1) {   /* little pixel gear */
            static const char *G[10] = { "...##...", ".#.##.#.", "########", ".##..##.", "##....##", "##....##", ".##..##.", "########", ".#.##.#.", "...##..." };
            int gx = x + (w - 8) / 2, gy = 17;
            USprite *sp = ui_sprite_find("gear");
            if (sp) ui_sprite_draw(sp, 0, gx, gy, 1, c, t);
            else for (int j = 0; j < 10; j++) for (int k = 0; k < 8; k++) if (G[j][k] == '#') R(gx + k, gy + j, 1, 1, c);
        } else if (tabs[i][0] == 2) {   /* little pixel star */
            static const char *S[9] = { "....#....", "....#....", "...###...", "#########", ".#######.", "..#####..", ".###.###.", ".##...##.", ".#.....#." };
            int gx = x + (w - 9) / 2, gy = 17;
            USprite *sp = ui_sprite_find("star");
            if (sp) ui_sprite_draw(sp, 0, gx, gy, 1, i == sel ? c : YELLOW, t);
            else for (int j = 0; j < 9; j++) for (int k = 0; k < 9; k++) if (S[j][k] == '#') R(gx + k, gy + j, 1, 1, i == sel ? c : YELLOW);
        } else txt(x + 3, 14, tabs[i], c, 8);
        x += w + gap;
    }
}
/* popup menu over whatever is on screen */
void ui_menu(const char *title, const char *const *items, int n, int sel, double t) {
    B = T;
    int maxl = txtw(title, 30);
    for (int i = 0; i < n; i++) { int l = txtw(items[i], 30) + 10; if (l > maxl) maxl = l; }
    int w = maxl + 40, h = n * UROWH + 34;
    if (w < 160) w = 160;
    int x = (UW - w) / 2, y = (UH - h) / 2;
    ui_hits_reset(); ui_hit(0, 0, UW, UH, 0, 0, 0, 0, UK_B);   /* modal: tapping outside = back */
    ui_hit(x, y, w, h, 0, 0, 0, 0, 0);
    for (int i = 0; i < n; i++) hit_vert(x + 4, y + 27 + i * UROWH, w - 8, UROWH, sel, i, UK_A);
    win(x, y, w, h, WHITE);
    R(x + 2, y + 2, w - 4, 20, CREAM);
    R(x + 2, y + 22, w - 4, 1, NAVY);
    txt(x + 10, y + 4, title, TEXT, 30);
    for (int i = 0; i < n; i++) {
        int ry = y + 27 + i * UROWH;
        if (i == sel) {
            R(x + 5, ry, w - 10, UROWH, HILITE); R(x + 4, ry + 1, w - 8, UROWH - 2, HILITE);
            cursor(x + 7, ry + 3, t);
        }
        txt(x + 20, ry + 1, items[i], i == sel ? HITEXT : TEXT, 30);
    }
}

/* start screen: the mascot says something in a speech bubble */
const char *ui_hello_text[4] = { "ArchiveTV", "okcyborg.com", "Videos from Internet Archive", "Donate: archive.org/donate" };
void ui_hello(const char *say, int shown, const char *hints, double t) {
    ui_bg(t);
    ui_header(ui_hello_text[0], ui_hello_text[1], t, MOOD_HAPPY);
    ui_hits_reset(); ui_hit(0, 0, UW, UH, 0, 0, 0, 0, UK_A);
    B = T;
    win(24, 44 + OY, UW - 48, 162, WHITE);
    static const int HOP[12] = { 0, 2, 3, 4, 4, 3, 2, 0, 0, 0, 0, 0 };   /* a little hop every ~1.5 s */
    int hop = HOP[(int)(t * 8) % 12];
    int talking = shown < (int)strlen(say);
    mascot(UW / 2 - 33, 52 + OY - hop, 3, talking ? MOOD_TALK : MOOD_HAPPY, t);
    int tw = txtw(say, 32), bw = tw + 20, bx = (UW - bw) / 2, by = 140 + OY, cx = UW / 2;
    R(bx + 2, by, bw - 4, 1, NAVY); R(bx + 2, by + 23, bw - 4, 1, NAVY);
    R(bx, by + 2, 1, 20, NAVY); R(bx + bw - 1, by + 2, 1, 20, NAVY);
    P(bx + 1, by + 1, NAVY); P(bx + bw - 2, by + 1, NAVY); P(bx + 1, by + 22, NAVY); P(bx + bw - 2, by + 22, NAVY);
    R(bx + 1, by + 2, bw - 2, 20, CREAM); R(bx + 2, by + 1, bw - 4, 22, CREAM);
    /* tail pointing up at the TV */
    for (int i = 0; i < 6; i++) {
        R(cx - i - 1, by - 6 + i, 2 * i + 3, 1, NAVY);
        if (i) R(cx - i, by - 6 + i, 2 * i + 1, 1, CREAM);
    }
    R(cx - 5, by, 11, 1, CREAM);
    { char part[96]; int n = shown < 0 ? 0 : shown; if (n > 95) n = 95; snprintf(part, sizeof part, "%.*s", n, say); txt(bx + 10, by + 4, part, TEXT, 32); }
    if (ui_hello_text[2]) txt_center(UW / 2, 172 + OY, ui_hello_text[2], DIM, 36);
    if (ui_hello_text[3]) txt_center(UW / 2, 184 + OY, ui_hello_text[3], PINK, 36);
    ui_footer_badge("");
    ui_footer(hints);
}

void ui_about(double t) {
    ui_bg(t);
    ui_header("About", "v1.0", t, MOOD_HAPPY);
    B = T;
    int y0 = 40 + OY;
    win(12, y0, UW - 24, 168, WHITE);
    int x = 26, vx = 100;
    txt(x, y0 + 8, "ArchiveTV", TEXT, 24);
    txt(x, y0 + 24, "Old TV for your Miyoo.", DIM, 30);
    int y = y0 + 44;
    txt(x, y, "Made by", DIM, 10);   txt(vx, y, "@0kCyb0rg", PINK, 26); y += 15;
    txt(x, y, "Web", DIM, 10);       txt(vx, y, "okcyborg.com", PINK, 26); y += 15;
    txt(x, y, "Videos", DIM, 10);    txt(vx, y, "Internet Archive", TEXT, 26); y += 15;
    txt(x, y, "Donate", DIM, 10);    txt(vx, y, "archive.org/donate", PINK, 26); y += 15;
    txt(x, y, "Music", DIM, 10);     txt(vx, y, "Select a Level", TEXT, 26); y += 15;
    txt(x, y, "Font", DIM, 10);      txt(vx, y, "m5x7 by Daniel Linssen", TEXT, 26); y += 15;
    txt(x, y, "Effect", DIM, 10);    txt(vx, y, "Onion OS scanlines", TEXT, 26); y += 15;
    ui_footer_badge("");
    ui_footer("B:Back");
}

int ui_key_from_name(const char *k) {
    static const struct { const char *n; int k; } M[] = {
        { "A", UK_A }, { "B", UK_B }, { "X", UK_X }, { "Y", UK_Y }, { "L", UK_L1 }, { "R", UK_R1 }, { "L1", UK_L1 }, { "R1", UK_R1 },
        { "L2", UK_L2 }, { "R2", UK_R2 }, { "L/R", UK_R1 }, { "L2/R2", UK_R2 }, { "START", UK_START }, { "SELECT", UK_SELECT }, { "MENU", UK_MENU },
    };
    for (unsigned i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(k, M[i].n)) return M[i].k;
    return 0;
}

/* a card of "key  value" lines (About screens): vals starting with '@' or "http" are drawn as links */
void ui_info(const char *title, const char *right, const char *head, const char *sub, const char *const *keys, const char *const *vals, int n, const char *hints, double t) {
    ui_bg(t);
    ui_header(title, right, t, MOOD_HAPPY);
    B = T;
    int y0 = 40 + OY, h = UH - 40 - 30 - 2 * OY;
    if (h > 168 + (UH - 240)) h = 168 + (UH - 240);
    win(12, y0, UW - 24, h, WHITE);
    int x = 26, vx = 100;
    mascot(UW - 26 - 66, y0 + 8, 3, MOOD_HAPPY, t);
    if (head) txt(x, y0 + 8, head, TEXT, 24);
    if (sub) txt(x, y0 + 24, sub, DIM, 30);
    int y = y0 + 44;
    for (int i = 0; i < n && y < y0 + h - 14; i++, y += 15) {
        txt(x, y, keys[i], DIM, 10);
        const char *v = vals[i] ? vals[i] : "";
        txt(vx, y, v, (v[0] == '@' || strstr(v, ".com") || strstr(v, ".org")) ? PINK : TEXT, (UW - vx - 30) / 8);
    }
    ui_footer_badge("");
    ui_footer(hints ? hints : "B:Back");
}


/* ---------------- the OS mascot: a little laptop (three designs while we pick one) ---------------- */
/* the TV's face, on a 12 x 9 screen whose top-left unit is (sx, sy) */
static void face(int sx, int sy, int mood, double t, int laptop_) {
    int tick = (int)(t * 6), blink = (tick % 15) == 0;
    if (mood == MOOD_STATIC && laptop_) {   /* busy: looking up at the Wi-Fi waves */
        M(sx + 2, sy + 1, 2, 2, NAVY); M(sx + 8, sy + 1, 2, 2, NAVY); M(sx + 2, sy + 1, 1, 1, PILLTX); M(sx + 8, sy + 1, 1, 1, PILLTX);
        M(sx + 5, sy + 6, 2, 1, NAVY);
        M(sx, sy + 5, 2, 1, BLUSH); M(sx + 10, sy + 5, 2, 1, BLUSH);
        return;
    }
    if (mood == MOOD_STATIC) {
        rng = (unsigned)((int)(t * 12) * 7919);
        for (int j = 0; j < 9; j++) for (int i = 0; i < 12; i++) { unsigned v = rnd() & 3; M(sx + i, sy + j, 1, 1, v == 0 ? NAVY : v == 1 ? DIM : v == 2 ? SKYL : PILLTX); }
        return;
    }
    if (mood == MOOD_SLEEP || (blink && (mood == MOOD_HAPPY || mood == MOOD_TALK))) { M(sx + 2, sy + 3, 2, 1, NAVY); M(sx + 8, sy + 3, 2, 1, NAVY); }
    else { M(sx + 2, sy + 2, 2, 2, NAVY); M(sx + 8, sy + 2, 2, 2, NAVY); M(sx + 2, sy + 2, 1, 1, PILLTX); M(sx + 8, sy + 2, 1, 1, PILLTX); }
    if (mood == MOOD_SAD) { M(sx + 5, sy + 6, 2, 1, NAVY); M(sx + 4, sy + 7, 1, 1, NAVY); M(sx + 7, sy + 7, 1, 1, NAVY); }
    else if (mood == MOOD_WOW) M(sx + 5, sy + 6, 2, 2, NAVY);
    else if (mood == MOOD_TALK) { if ((int)(t * 10) & 1) M(sx + 5, sy + 6, 2, 2, NAVY); else { M(sx + 4, sy + 6, 1, 1, NAVY); M(sx + 5, sy + 7, 2, 1, NAVY); M(sx + 7, sy + 6, 1, 1, NAVY); } }
    else if (mood == MOOD_SLEEP) M(sx + 5, sy + 7, 2, 1, NAVY);
    else { M(sx + 4, sy + 6, 1, 1, NAVY); M(sx + 5, sy + 7, 2, 1, NAVY); M(sx + 7, sy + 6, 1, 1, NAVY); }
    if (mood != MOOD_SLEEP) { M(sx, sy + 5, 2, 1, BLUSH); M(sx + 10, sy + 5, 2, 1, BLUSH); }
}
/* the lid: outline, pink frame, screen with a face. (x, y) = top-left unit, w x h units incl. outline */
static void lid(int x, int y, int w, int h, int mood, double t) {
    M(x + 1, y, w - 2, h, NAVY); M(x, y + 1, w, h - 2, NAVY);
    M(x + 1, y + 1, w - 2, h - 2, PINK);
    M(x + 2, y + 1, w - 4, 1, BLUSH);
    int sx = x + 2, sy = y + 2, sw = w - 4, sh = h - 3;     /* wide screen, thin bezel: it's a laptop, not a TV */
    M(sx, sy, sw, sh, NAVY);
    M(sx + 1, sy + 1, sw - 2, sh - 2, mood == MOOD_SLEEP ? DIM : SKY);
    M(sx + 1, sy + 1, sw - 2, 1, SKYL);
    face(sx + 1 + (sw - 2 - 12) / 2, sy + 1 + (sh - 2 - 9 + 1) / 2, mood, t, 1);
}
/* keyboard deck: two rows of keys and a touchpad on a lighter top, pink front lip */
static void deck(int x, int y, int w) {
    M(x + 1, y, w - 2, 4, NAVY); M(x, y + 1, w, 2, NAVY); M(x + 2, y + 4, w - 4, 1, NAVY);   /* rounded at the bottom */
    M(x + 1, y, w - 2, 3, BLUSH);
    for (int i = x + 3; i < x + w - 3; i += 2) M(i, y, 1, 1, NAVY);
    for (int i = x + 4; i < x + w - 4; i += 2) M(i, y + 1, 1, 1, NAVY);
    M(x + w / 2 - 3, y + 2, 6, 1, PINK);                   /* touchpad */
    M(x + 2, y + 3, w - 4, 1, PINKD);
    /* the same small feet in every theme; themes with coloured feet (Night) colour them */
    uint32_t fc = TH->feet ? TH->feet : NAVY;
    M(x + 4, y + 5, 3, 1, fc); M(x + w - 7, y + 5, 3, 1, fc);
}
/* okOS's mascot: a little laptop. Its Wi-Fi waves only appear while it's busy (MOOD_STATIC: loading, connecting). */
static void laptop(int x, int y, int s, int mood, double t) {
    MX = x; MY = y; MS = s;
    if (mood == MOOD_STATIC) {   /* the arcs light up one by one, going out */
        int wave = (int)(t * 5) % 4;
        uint32_t c1 = wave >= 1 ? LIMB : DIM, c2 = wave >= 2 ? LIMB : DIM, c3 = wave >= 3 ? LIMB : DIM;
        M(11, 5, 2, 1, c1);
        M(9, 4, 1, 1, c2); M(10, 3, 4, 1, c2); M(14, 4, 1, 1, c2);
        M(7, 3, 1, 1, c3); M(8, 2, 1, 1, c3); M(9, 1, 6, 1, c3); M(15, 2, 1, 1, c3); M(16, 3, 1, 1, c3);
    }
    lid(2, 7, 20, 14, mood, t);
    deck(0, 21, 24);
}
void ui_laptop(int x, int y, int scale, int mood, double t) { B = T; laptop(x, y, scale, mood, t); }

/* plain building blocks, for tools and simple screens */
void ui_win(int x, int y, int w, int h) { B = T; win(x, y, w, h, WHITE); }
void ui_mascot(int x, int y, int scale, int mood, double t) { B = T; mascot(x, y, scale, mood, t); }
void ui_text(int x, int y, const char *s, int dim) { B = T; txt(x, y, s, dim ? DIM : TEXT, (UW - x) / 8); }
uint32_t ui_color(const char *which) {
    if (!strcmp(which, "hilite")) return HILITE;
    if (!strcmp(which, "hitext")) return HITEXT;
    if (!strcmp(which, "text")) return TEXT;
    if (!strcmp(which, "dim")) return DIM;
    if (!strcmp(which, "panel")) return WHITE;
    if (!strcmp(which, "accent")) return PINK;
    if (!strcmp(which, "good")) return GOOD;
    if (!strcmp(which, "warn")) return WARN;
    if (!strcmp(which, "sky")) return SKY;
    if (!strcmp(which, "yellow")) return YELLOW;
    if (!strncmp(which, "bar", 3) && which[3] >= '0' && which[3] <= '6') return TH->bars[which[3] - '0'];
    return NAVY;
}
int ui_text_width(const char *s) { return txtw(s, 80); }
void ui_text_center(int cx, int y, const char *s, int dim) { B = T; txt_center(cx, y, s, dim ? DIM : TEXT, (UW - 8) / 8); }
void ui_text_color(int x, int y, const char *s, uint32_t c, int maxch) { B = T; txt(x, y, s, c, maxch); }

/* ======================= sprites: pixel art in colour roles =======================
   A .spr file is text. Each pixel is a letter naming a colour role, so one drawing works in every theme:
     .  clear        o  outline       p  pink (accent)   d  dark pink    l  light pink (blush)
     s  screen       S  screen shine  m  grey (dim)      w  white        y  yellow
     g  green        t  text          f  feet            F  feet ring    a  antenna
     n  TV static    x  ink (the colour the caller asks for: tab icons)
   File:  sprite <name> <width> <height>   then for each frame:  frame <name>  and <height> rows.
   Built-ins live in /usr/share/okos/sprites; ~/.config/okos/sprites overrides them by name
   ($ATV_SPRITES = other folders, ':'-separated, later ones win). Changed files are picked up within a second. */
#ifdef HOST
static USprite SPR[UI_MAXSPRITES]; static int nspr = 0;
static long spr_sig = -1; static time_t spr_checked = 0;
static const char ROLE_CHARS[] = "opdlsSmwygtfFanx";
#endif
uint32_t ui_role_color(char c, uint32_t ink, int *clear) {
    *clear = 0;
    switch (c) {
    case 'o': return NAVY;   case 'p': return PINK;   case 'd': return PINKD;   case 'l': return BLUSH;
    case 's': return SKY;    case 'S': return SKYL;   case 'm': return DIM;     case 'w': return PILLTX;
    case 'y': return YELLOW; case 'g': return GOOD;   case 't': return TEXT;    case 'x': return ink;
    case 'f': return TH->feet ? TH->feet : NAVY;
    case 'F': if (TH->feet) return NAVY; *clear = 1; return 0;
    case 'a': return LIMB;
    case 'n': { unsigned v = rnd() & 3; return v == 0 ? NAVY : v == 1 ? DIM : v == 2 ? SKYL : PILLTX; }
    default: *clear = 1; return 0;
    }
}
void ui_sprite_draw(const USprite *sp, int frame, int x, int y, int s, uint32_t ink, double t) {
    if (!sp || !sp->px || frame < 0 || frame >= sp->n) return;
    B = T; MX = x; MY = y; MS = s;
    rng = (unsigned)((int)(t * 12) * 7919);
    const char *p = sp->px + (size_t)frame * sp->w * sp->h;
    for (int j = 0; j < sp->h; j++) for (int i = 0; i < sp->w; i++) {
        int clear; uint32_t c = ui_role_color(p[j * sp->w + i], ink, &clear);
        if (!clear) M(i, j, 1, 1, c);
    }
}
int ui_sprite_frame(const USprite *sp, const char *name) {
    if (!sp) return -1;
    for (int i = 0; i < sp->n; i++) if (!strcmp(sp->frame[i], name)) return i;
    return -1;
}
#ifdef HOST
static int spr_parse(const char *path, USprite *out) {
    FILE *f = fopen(path, "r"); if (!f) return -1;
    memset(out, 0, sizeof *out);
    char line[512]; int row = -1;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "sprite ", 7)) {
            if (sscanf(line + 7, "%31s %d %d", out->name, &out->w, &out->h) != 3 || out->w < 1 || out->h < 1 || out->w > 64 || out->h > 64) break;
            out->px = calloc((size_t)UI_MAXFRAMES * out->w * out->h, 1);
            continue;
        }
        if (!out->px || line[0] == '#') continue;
        if (!strncmp(line, "frame ", 6)) {
            if (out->n >= UI_MAXFRAMES) break;
            snprintf(out->frame[out->n], sizeof out->frame[0], "%s", line + 6);
            memset(out->px + (size_t)out->n * out->w * out->h, '.', (size_t)out->w * out->h);
            out->n++; row = 0;
            continue;
        }
        if (row >= 0 && row < out->h && out->n > 0) {
            char *d = out->px + (size_t)(out->n - 1) * out->w * out->h + (size_t)row * out->w;
            for (int i = 0; i < out->w && line[i]; i++) d[i] = strchr(ROLE_CHARS, line[i]) ? line[i] : '.';
            row++;
        }
    }
    fclose(f);
    if (!out->px || !out->n) { free(out->px); out->px = 0; return -1; }
    snprintf(out->path, sizeof out->path, "%s", path);
    return 0;
}
static void spr_dirs(char dirs[4][400], int *nd) {
    *nd = 0;
    const char *env = getenv("ATV_SPRITES");
    if (env && *env) {
        char tmp[1200]; snprintf(tmp, sizeof tmp, "%s", env);
        for (char *tok = strtok(tmp, ":"); tok && *nd < 4; tok = strtok(0, ":")) snprintf(dirs[(*nd)++], 400, "%s", tok);
        return;
    }
    snprintf(dirs[(*nd)++], 400, "/usr/share/okos/sprites");
    const char *h = getenv("HOME"); if (h) snprintf(dirs[(*nd)++], 400, "%s/.config/okos/sprites", h);
}
static long spr_signature(void) {
    char dirs[4][400]; int nd; spr_dirs(dirs, &nd);
    long sig = 0;
    for (int d = 0; d < nd; d++) {
        DIR *dp = opendir(dirs[d]); if (!dp) continue;
        struct dirent *e;
        while ((e = readdir(dp))) {
            size_t L = strlen(e->d_name); if (L < 5 || strcmp(e->d_name + L - 4, ".spr")) continue;
            char p[700]; snprintf(p, sizeof p, "%s/%s", dirs[d], e->d_name);
            struct stat st; if (stat(p, &st) == 0) sig = sig * 31 + (long)st.st_mtime * 7 + (long)st.st_size + (long)L * 131 + d;
        }
        closedir(dp);
    }
    return sig;
}
void ui_sprites_reload(void) {
    for (int i = 0; i < nspr; i++) free(SPR[i].px);
    nspr = 0;
    char dirs[4][400]; int nd; spr_dirs(dirs, &nd);
    for (int d = 0; d < nd; d++) {   /* later folders override earlier ones by sprite name */
        DIR *dp = opendir(dirs[d]); if (!dp) continue;
        struct dirent *e;
        while ((e = readdir(dp))) {
            size_t L = strlen(e->d_name); if (L < 5 || strcmp(e->d_name + L - 4, ".spr")) continue;
            char p[700]; snprintf(p, sizeof p, "%s/%s", dirs[d], e->d_name);
            USprite tmp; if (spr_parse(p, &tmp) < 0) continue;
            tmp.user = d > 0;
            int k = -1; for (int i = 0; i < nspr; i++) if (!strcmp(SPR[i].name, tmp.name)) k = i;
            if (k >= 0) { free(SPR[k].px); SPR[k] = tmp; }
            else if (nspr < UI_MAXSPRITES) SPR[nspr++] = tmp;
            else free(tmp.px);
        }
        closedir(dp);
    }
    spr_sig = spr_signature();
}
void ui_sprites_check(void) {
    time_t now = time(0);
    if (now == spr_checked) return;
    spr_checked = now;
    if (spr_signature() != spr_sig) ui_sprites_reload();
}
int ui_sprite_count(void) { return nspr; }
USprite *ui_sprite_at(int i) { return i >= 0 && i < nspr ? &SPR[i] : 0; }
USprite *ui_sprite_find(const char *name) { for (int i = 0; i < nspr; i++) if (!strcmp(SPR[i].name, name)) return &SPR[i]; return 0; }
int ui_sprite_save(const USprite *sp, const char *path) {
    char tmp[600]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w"); if (!f) return -1;
    fprintf(f, "# okOS sprite. Letters are colour roles: . clear  o outline  p pink  d dark pink  l light pink\n"
               "# s screen  S screen shine  m grey  w white  y yellow  g green  t text  f feet  F feet ring\n"
               "# a antenna  n TV static  x ink\n");
    fprintf(f, "sprite %s %d %d\n", sp->name, sp->w, sp->h);
    for (int k = 0; k < sp->n; k++) {
        fprintf(f, "frame %s\n", sp->frame[k]);
        const char *p = sp->px + (size_t)k * sp->w * sp->h;
        for (int j = 0; j < sp->h; j++) { fwrite(p + j * sp->w, 1, (size_t)sp->w, f); fputc('\n', f); }
    }
    if (fclose(f) != 0) { remove(tmp); return -1; }
    return rename(tmp, path);
}
/* picks the frame for a mood, like the drawn mascots animate */
static int sprite_mascot(int x, int y, int s, int mood, double t) {
    int lap = ui_mascot_style == 1;
    USprite *sp = ui_sprite_find(lap ? "laptop" : "tv");
    if (!sp) return 0;
    int tick = (int)(t * 6); char b[24]; const char *f = "happy";
    if (mood == MOOD_STATIC) { if (lap) { snprintf(b, sizeof b, "busy%d", (int)(t * 5) % 4); f = b; } else f = "static"; }
    else if (mood == MOOD_SLEEP) f = "sleep";
    else if (mood == MOOD_SAD) f = "sad";
    else if (mood == MOOD_WOW) f = "wow";
    else if ((tick % 15) == 0) f = "blink";
    else if (mood == MOOD_TALK) f = ((int)(t * 10) & 1) ? "talk1" : "talk2";
    else if (!lap && (tick % 40) < 3) f = (tick % 2) ? "wiggle2" : "wiggle1";
    int k = ui_sprite_frame(sp, f); if (k < 0) k = ui_sprite_frame(sp, "happy"); if (k < 0) k = 0;
    ui_sprite_draw(sp, k, lap ? x - 1 : x, y, s, NAVY, t);
    return 1;
}
/* ---- exporting the drawn mascots and icons as sprite files (tools/export_sprites) ---- */
static Theme ROLE;
static char role_char(uint32_t c) {
    static const struct { uint32_t c; char ch; } M_[] = { { C(1,0,1), 'o' }, { C(1,0,2), 'p' }, { C(1,0,3), 'd' }, { C(1,0,4), 'l' }, { C(1,0,5), 's' },
        { C(1,0,6), 'S' }, { C(1,0,7), 'm' }, { C(1,0,8), 'w' }, { C(1,0,9), 'y' }, { C(1,0,10), 'g' }, { C(1,0,11), 'f' }, { C(1,0,12), 'a' },
        { C(1,0,13), 'n' }, { C(1,0,14), 'F' }, { C(1,0,15), 't' } };
    for (unsigned i = 0; i < sizeof M_ / sizeof M_[0]; i++) if (M_[i].c == c) return M_[i].ch;
    return '.';
}
static void export_one(FILE *f, int w, int h, const char *frame, int lap, int mood, double t) {
    uint32_t buf[64 * 64];
    for (int i = 0; i < 64 * 64; i++) buf[i] = 0xFF00FF;
    uint32_t *oT = T; int oRW = RW, oRH = RH, oVS = UI_VS;
    T = buf; B = buf; RW = 64; RH = 64; UI_VS = 1;
    if (lap) laptop(0, 0, 1, mood, t); else { int st = ui_mascot_style; ui_mascot_style = 0; mascot(0, 0, 1, mood, t); ui_mascot_style = st; }
    T = oT; B = oT; RW = oRW; RH = oRH; UI_VS = oVS;
    fprintf(f, "frame %s\n", frame);
    for (int j = 0; j < h; j++) { for (int i = 0; i < w; i++) fputc(buf[j * 64 + i] == 0xFF00FF ? '.' : role_char(buf[j * 64 + i]), f); fputc('\n', f); }
}
int ui_export_sprites(const char *dir) {
    memset(&ROLE, 0, sizeof ROLE);
    ROLE.name = "roles";
    ROLE.outline = C(1,0,1); ROLE.accent = C(1,0,2); ROLE.accentd = C(1,0,3); ROLE.accentl = C(1,0,4); ROLE.sky = C(1,0,5);
    ROLE.skyl = C(1,0,6); ROLE.dim = C(1,0,7); ROLE.pilltext = C(1,0,8); ROLE.yellow = C(1,0,9); ROLE.good = C(1,0,10);
    ROLE.feet = C(1,0,11); ROLE.limb = C(1,0,12); ROLE.text = C(1,0,15);
    const Theme *old = TH; TH = &ROLE; role_mode = 1;
    char p[600]; FILE *f;
    static const char *HDR = "# okOS sprite. Letters are colour roles: . clear  o outline  p pink  d dark pink  l light pink\n"
                             "# s screen  S screen shine  m grey  w white  y yellow  g green  t text  f feet  F feet ring\n"
                             "# a antenna  n TV static  x ink\n";
    /* the TV: frame times picked so each shows one thing (no blink, no antenna wiggle unless asked) */
    snprintf(p, sizeof p, "%s/tv.spr", dir); f = fopen(p, "w"); if (!f) goto fail;
    fprintf(f, "%ssprite tv 22 27\n", HDR);
    export_one(f, 22, 27, "happy", 0, MOOD_HAPPY, 3.5 / 6);
    export_one(f, 22, 27, "blink", 0, MOOD_HAPPY, 15.5 / 6);
    export_one(f, 22, 27, "talk1", 0, MOOD_TALK, 0.35);
    export_one(f, 22, 27, "talk2", 0, MOOD_TALK, 0.45);
    export_one(f, 22, 27, "wow", 0, MOOD_WOW, 0.35);
    export_one(f, 22, 27, "sad", 0, MOOD_SAD, 0.35);
    export_one(f, 22, 27, "sleep", 0, MOOD_SLEEP, 0.35);
    export_one(f, 22, 27, "static", 0, MOOD_STATIC, 0.35);
    export_one(f, 22, 27, "wiggle1", 0, MOOD_HAPPY, 40.5 / 6);
    export_one(f, 22, 27, "wiggle2", 0, MOOD_HAPPY, 41.5 / 6);
    fclose(f);
    snprintf(p, sizeof p, "%s/laptop.spr", dir); f = fopen(p, "w"); if (!f) goto fail;
    fprintf(f, "%ssprite laptop 24 27\n", HDR);
    export_one(f, 24, 27, "happy", 1, MOOD_HAPPY, 3.5 / 6);
    export_one(f, 24, 27, "blink", 1, MOOD_HAPPY, 15.5 / 6);
    export_one(f, 24, 27, "talk1", 1, MOOD_TALK, 0.35);
    export_one(f, 24, 27, "talk2", 1, MOOD_TALK, 0.45);
    export_one(f, 24, 27, "wow", 1, MOOD_WOW, 0.35);
    export_one(f, 24, 27, "sad", 1, MOOD_SAD, 0.35);
    export_one(f, 24, 27, "sleep", 1, MOOD_SLEEP, 0.35);
    for (int k = 0; k < 4; k++) { char nm[16]; snprintf(nm, sizeof nm, "busy%d", k); export_one(f, 24, 27, nm, 1, MOOD_STATIC, k / 5.0 + 0.05); }
    fclose(f);
    {   /* tab icons */
        static const char *G[10] = { "...##...", ".#.##.#.", "########", ".##..##.", "##....##", "##....##", ".##..##.", "########", ".#.##.#.", "...##..." };
        static const char *S9[9] = { "....#....", "....#....", "...###...", "#########", ".#######.", "..#####..", ".###.###.", ".##...##.", ".#.....#." };
        snprintf(p, sizeof p, "%s/gear.spr", dir); f = fopen(p, "w"); if (!f) goto fail;
        fprintf(f, "%ssprite gear 8 10\nframe icon\n", HDR);
        for (int j = 0; j < 10; j++) { for (int i = 0; i < 8; i++) fputc(G[j][i] == '#' ? 'x' : '.', f); fputc('\n', f); }
        fclose(f);
        snprintf(p, sizeof p, "%s/star.spr", dir); f = fopen(p, "w"); if (!f) goto fail;
        fprintf(f, "%ssprite star 9 9\nframe icon\n", HDR);
        for (int j = 0; j < 9; j++) { for (int i = 0; i < 9; i++) fputc(S9[j][i] == '#' ? 'x' : '.', f); fputc('\n', f); }
        fclose(f);
    }
    TH = old; role_mode = 0;
    return 0;
fail:
    TH = old; role_mode = 0;
    return -1;
}
#else
void ui_sprites_check(void) {}
USprite *ui_sprite_find(const char *name) { (void)name; return 0; }
static int sprite_mascot(int x, int y, int s, int mood, double t) { (void)x; (void)y; (void)s; (void)mood; (void)t; return 0; }
#endif

uint32_t *ui_target(int *w, int *h) { if (w) *w = RW; if (h) *h = RH; return T; }
