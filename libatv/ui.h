/* ArchiveTV GBA-style UI: everything is drawn on a 320x240 "virtual" canvas, each virtual pixel = 2x2 real pixels. */
#pragma once
#include <stdint.h>

extern int UW, UH, UVIS;
extern int UI_VS, UI_TS;   /* real px per virtual px / per font px; set before ui_init */   /* virtual screen size (real / 2) and list rows; set by ui_init */
#define UROWH 18

typedef struct { const char *main, *side; int tone; const char *icon; } URow;   /* tone: 0 normal, 1 good, 2 warn, 3 dim, 4 "more"; icon: sprite name or 0 */

void ui_init(uint32_t *target, int real_w, int real_h);
void ui_bg(double t);
void ui_header(const char *title, const char *right, double t, int mood);
void ui_footer(const char *hints);
void ui_toast(const char *msg);
void ui_list(const URow *rows, int n, int sel, int top, int marquee_off, double t, const char *empty);
void ui_message(const char *title, const char *l1, const char *l2, int mood, const char *hints, double t);
void ui_progress(float f);   /* after ui_message: a bar along its window's bottom */
extern double ui_play_at;
extern int ui_marquee_extra;
extern double ui_osd_avail;
void ui_download(const char *name, long long got, long long total, double rate, const char *eta, int cancelling, double t, const char *hints);
void ui_osd(uint32_t *buf, const char *title, double pos, double dur, int paused, const char *clock, double t);
void ui_rect(int x, int y, int w, int h, uint32_t c);

enum { MOOD_HAPPY, MOOD_SAD, MOOD_STATIC, MOOD_WOW, MOOD_SLEEP, MOOD_TALK };
extern const char *ui_kb_hint;   /* grey text in an empty box; 0 = the default */
void ui_keyboard(const char *title, const char *text, int kx, int ky, double t, const char *action, int caps);
int ui_kb_char(int kx, int ky);
int ui_kb_special(int kx);
void ui_badge(const char *msg, double t);
/* tab labels: "\1" = a gear, "\2" = a star */
void ui_header_tabs(const char *const *tabs, int n, int sel, const char *right, double t);
void ui_menu(const char *title, const char *const *items, int n, int sel, double t);
int ui_app_menu(const char *app, void (*present)(void));   /* MENU at an app's top level: 0 back, 1 home screen, 2 quit (in plat_linux.c) */
uint32_t *ui_target(int *w, int *h);
int ui_theme_count(void);
const char *ui_theme_name(int i);
void ui_set_theme(int i);
void ui_footer_badge(const char *b);
void ui_hello(const char *say, int shown, const char *hints, double t);   /* shown = letters typed so far */
void ui_about(double t);
extern const char *ui_hello_text[4];   /* hello screen: title, header right, two lines under the bubble */
void ui_info(const char *title, const char *right, const char *head, const char *sub, const char *const *keys, const char *const *vals, int n, const char *hints, double t);

/* touch support: while drawing, ui_* functions record tappable places in virtual pixels.
   The platform layer calls ui_hits_commit() when a frame is shown and turns taps into button presses. */
enum { UK_NONE, UK_UP, UK_DOWN, UK_LEFT, UK_RIGHT, UK_A, UK_B, UK_X, UK_Y, UK_L1, UK_R1, UK_L2, UK_R2, UK_START, UK_SELECT, UK_MENU };
#define UI_MAXHITS 1024
typedef struct { short x, y, w, h, mv1, n1, mv2, n2, act; } UHit;
extern UHit ui_hits_live[UI_MAXHITS]; extern int ui_nhits_live, ui_nhits;
void ui_hits_reset(void);
void ui_hits_commit(void);
void ui_hit(int x, int y, int w, int h, int mv1, int n1, int mv2, int n2, int act);
int ui_key_from_name(const char *name);   /* "A", "B", "SELECT", "L/R"... -> UK_* */
void ui_win(int x, int y, int w, int h);
void ui_mascot(int x, int y, int scale, int mood, double t);
void ui_text(int x, int y, const char *s, int dim);
uint32_t ui_color(const char *which);   /* text, dim, hilite, accent, good, warn, sky, yellow, bar0..bar6 ... */
int ui_text_width(const char *s);
void ui_text_center(int cx, int y, const char *s, int dim);
void ui_text_color(int x, int y, const char *s, uint32_t c, int maxch);
void ui_laptop(int x, int y, int scale, int mood, double t);   /* okOS's mascot (24 x 26 units) */
extern int ui_mascot_style;   /* 0 = the TV (ArchiveTV), 1 = the laptop (okOS and its own apps) */
extern int (*ui_task_icons)(const char **icons, int max, int *cur);   /* okOS: the running apps' icon sprites for the header (cur = this app) */
extern int ui_keynames;       /* 1 = show keyboard keys (Enter, Esc, Tab...) in the hints instead of the handheld's buttons */

/* sprites: pixel art stored as colour roles (see ui.c), editable with the Pixel app */
#define UI_MAXFRAMES 24
#define UI_MAXSPRITES 64
typedef struct { char name[32]; int w, h, n; char frame[UI_MAXFRAMES][24]; char *px; char path[512]; int user; } USprite;
void ui_sprites_reload(void);
void ui_sprites_check(void);            /* called by ui_bg: reloads changed sprite files, at most once a second */
int ui_sprite_count(void);
USprite *ui_sprite_at(int i);
USprite *ui_sprite_find(const char *name);
int ui_sprite_frame(const USprite *s, const char *name);
void ui_sprite_draw(const USprite *s, int frame, int x, int y, int scale, uint32_t ink, double t);
uint32_t ui_role_color(char c, uint32_t ink, int *clear);
int ui_sprite_save(const USprite *s, const char *path);
int ui_export_sprites(const char *dir);   /* writes tv, laptop, gear and star .spr files from the built-in drawings */
