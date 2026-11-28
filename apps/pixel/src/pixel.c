/* Pixel for okOS - edit the OS's pixel art (the laptop, ArchiveTV's TV, the tab icons) in the OS's own look.
   Pixels are colour roles, so one drawing works in every theme; the right side previews the frame in all four.
   Saving writes ~/.config/okos/sprites/<name>.spr; every running okOS app picks it up within a second.
     D-pad move   A paint (hold A and move to draw lines)   X erase   B pick the colour under the cursor
     Y undo       L/R colour   L2/R2 frame   SELECT paint on all frames   START save   MENU more
   Usage: pixel <app_dir> */
#include "sys_linux.h"
#include "ui.h"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], userdir[600];
static int g_theme = 1;
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void present(void) {
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}

/* ---------------- sounds ---------------- */
enum { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_TYPE, SFX_TOGGLE, SFX_ERROR, SFX_DONE, SFX_N };
static const char *SFXN[SFX_N] = { "move", "select", "back", "tab", "type", "toggle", "error", "done" };
static int16_t *sfx_d[SFX_N]; static int sfx_n[SFX_N], audio_ok = 0;
static struct { const int16_t *d; int n, p; } voice[3];
static void mix_cb(void *u, Uint8 *out, int len) {
    (void)u; int16_t *o = (int16_t *)out;
    for (int i = 0; i < len / 4; i++) {
        int l = 0; for (int v = 0; v < 3; v++) if (voice[v].p < voice[v].n) l += voice[v].d[voice[v].p++] * 120 >> 8;
        o[2 * i] = o[2 * i + 1] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
    }
}
static void sfx(int id) {
    if (!audio_ok || !sfx_d[id]) return;
    SDL_LockAudio();
    int v = 0; for (int i = 0; i < 3; i++) if (voice[i].p >= voice[i].n) { v = i; break; }
    voice[v].d = sfx_d[id]; voice[v].n = sfx_n[id]; voice[v].p = 0;
    SDL_UnlockAudio();
}
static void sound_up(void) {
    for (int i = 0; i < SFX_N; i++) {
        char p[700]; snprintf(p, sizeof p, "%s/sfx/%s.raw", appdir, SFXN[i]);
        FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        sfx_d[i] = malloc((size_t)n);
        if (sfx_d[i] && fread(sfx_d[i], 1, (size_t)n, f) == (size_t)n) sfx_n[i] = (int)(n / 2);
        fclose(f);
    }
    SDL_AudioSpec want, got; memset(&want, 0, sizeof want);
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 512; want.callback = mix_cb;
    if (SDL_OpenAudio(&want, &got) == 0) { audio_ok = 1; SDL_PauseAudio(0); }
}

/* ---------------- the colour roles ---------------- */
typedef struct { char c; const char *name; } Role;
static const Role ROLES[] = {
    { 'o', "Outline" }, { 'p', "Pink" }, { 'd', "Dark pink" }, { 'l', "Light pink" }, { 's', "Screen" }, { 'S', "Shine" },
    { 'm', "Grey" }, { 'w', "White" }, { 'y', "Yellow" }, { 'g', "Green" }, { 't', "Text" }, { 'f', "Feet" },
    { 'F', "Feet ring" }, { 'a', "Antenna" }, { 'n', "TV static" }, { 'x', "Ink" }, { '.', "Clear" },
};
#define NROLES ((int)(sizeof ROLES / sizeof ROLES[0]))
static int role_index(char c) { for (int i = 0; i < NROLES; i++) if (ROLES[i].c == c) return i; return NROLES - 1; }

/* ---------------- the sprite being edited (a private copy) ---------------- */
static USprite E;
static size_t fsize(void) { return (size_t)E.w * E.h; }
#define UNDO 64
static char *undo_buf[UNDO]; static int undo_n = 0;
static int dirty = 0;
static void undo_push(void) {
    if (undo_n == UNDO) { free(undo_buf[0]); memmove(undo_buf, undo_buf + 1, sizeof undo_buf[0] * (UNDO - 1)); undo_n--; }
    undo_buf[undo_n] = malloc(fsize() * E.n); memcpy(undo_buf[undo_n], E.px, fsize() * E.n); undo_n++;
}
static int undo_pop(void) {
    if (!undo_n) return 0;
    undo_n--; memcpy(E.px, undo_buf[undo_n], fsize() * E.n); free(undo_buf[undo_n]);
    return 1;
}
static void undo_clear(void) { while (undo_n) free(undo_buf[--undo_n]); }
static int open_sprite(const USprite *src) {
    free(E.px); E = *src;
    E.px = malloc(fsize() * UI_MAXFRAMES);
    memcpy(E.px, src->px, fsize() * src->n);
    undo_clear(); dirty = 0;
    return 0;
}
static char *px_at(int frame, int x, int y) { return E.px + (size_t)frame * fsize() + (size_t)y * E.w + x; }

static int save_sprite(void) {
    char cmd[700]; snprintf(cmd, sizeof cmd, "mkdir -p '%s'", userdir); if (system(cmd)) {}
    char p[700]; snprintf(p, sizeof p, "%s/%s.spr", userdir, E.name);
    if (ui_sprite_save(&E, p) != 0) return -1;
    dirty = 0;
    ui_sprites_reload();
    return 0;
}

/* ---------------- dialogs ---------------- */
static int ask(const char *title, const char *l1, const char *l2, int mood, const char *hints) {
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    for (;;) {
        ui_message(title, l1, l2, mood, hints, now_s()); present();
        while (SDL_PollEvent(&e)) {
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k == K_A || k == K_START) { sfx(SFX_SELECT); return 1; }
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); return 0; }
        }
        usleep(40000);
    }
}
static int menu_pick(const char *title, const char *const *items, int n) {
    int sel = 0;
    uint32_t *saved = malloc((size_t)W * H * 4); memcpy(saved, back, (size_t)W * H * 4);
    SDL_EnableKeyRepeat(300, 80);
    for (;;) {
        memcpy(back, saved, (size_t)W * H * 4);
        ui_menu(title, items, n, sel, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: sel = (sel + n - 1) % n; sfx(SFX_MOVE); break;
            case K_DOWN: sel = (sel + 1) % n; sfx(SFX_MOVE); break;
            case K_A: case K_START: sfx(SFX_SELECT); free(saved); return sel;
            case K_B: case K_MENU: sfx(SFX_BACK); free(saved); return -1;
            }
        }
        usleep(30000);
    }
}

/* ---------------- the editor ---------------- */
static int cx = 0, cy = 0, frame = 0, color = 0, all_frames = 0, a_held = 0;
static const char *status = 0; static double status_until = 0;
static void say(const char *s) { status = s; status_until = now_s() + 1.6; }

static void paint(char c) {
    char *p = px_at(frame, cx, cy);
    int changed = *p != c;
    if (all_frames) for (int k = 0; k < E.n && !changed; k++) if (*px_at(k, cx, cy) != c) changed = 1;
    if (!changed) return;
    undo_push();
    if (all_frames) for (int k = 0; k < E.n; k++) *px_at(k, cx, cy) = c;
    else *p = c;
    dirty = 1;
}
static uint32_t mix(uint32_t a, uint32_t b) { return ((a >> 1) & 0x7F7F7F) + ((b >> 1) & 0x7F7F7F); }
static void draw(double t) {
    char title[48], right[48];
    snprintf(title, sizeof title, "Pixel: %s", E.name);
    snprintf(right, sizeof right, "%s %d/%d", E.frame[frame], frame + 1, E.n);
    ui_bg(t);
    ui_header(title, right, t, MOOD_HAPPY);
    uint32_t ink = ui_color("text");
    /* canvas */
    int top = 38, avail_h = UH - top - 30, cw = UW * 45 / 100;
    int z = (cw - 10) / E.w; if ((avail_h - 10) / E.h < z) z = (avail_h - 10) / E.h; if (z < 1) z = 1;
    int gw = E.w * z, gh = E.h * z, gx = 4 + (cw - gw) / 2, gy = top + (avail_h - gh) / 2;
    ui_win(4, top, cw, avail_h);
    uint32_t chk1 = ui_color("panel"), chk2 = mix(ui_color("panel"), ui_color("dim"));
    for (int j = 0; j < E.h; j++) for (int i = 0; i < E.w; i++) {
        char c = *px_at(frame, i, j); int clear;
        uint32_t col = ui_role_color(c, ink, &clear);
        ui_rect(gx + i * z, gy + j * z, z, z, clear ? (((i + j) & 1) ? chk2 : chk1) : col);
        /* every pixel is tappable: move the cursor there, then paint */
        ui_hit(gx + i * z, gy + j * z, z, z, j > cy ? UK_DOWN : UK_UP, j - cy, i > cx ? UK_RIGHT : UK_LEFT, i - cx, UK_A);
    }
    if (((int)(t * 4) & 1) || a_held) {   /* blinking cursor */
        uint32_t cc = ui_color("accent");
        ui_rect(gx + cx * z - 1, gy + cy * z - 1, z + 2, 1, cc); ui_rect(gx + cx * z - 1, gy + cy * z + z, z + 2, 1, cc);
        ui_rect(gx + cx * z - 1, gy + cy * z - 1, 1, z + 2, cc); ui_rect(gx + cx * z + z, gy + cy * z - 1, 1, z + 2, cc);
    }
    /* colours: a grid of swatches, the chosen one's name underneath */
    int px0 = 4 + cw + 4, pw = 70, cols = 3, sz = (pw - 8) / cols;
    ui_win(px0, top, pw, avail_h);
    for (int i = 0; i < NROLES; i++) {
        int sx = px0 + 4 + (i % cols) * sz, sy = top + 5 + (i / cols) * sz, clear;
        uint32_t c = ui_role_color(ROLES[i].c, ink, &clear);
        if (i == color) ui_rect(sx - 1, sy - 1, sz, sz, ui_color("accent"));
        ui_rect(sx + 1, sy + 1, sz - 4, sz - 4, ui_color("outline"));
        if (clear) { ui_rect(sx + 2, sy + 2, sz - 6, sz - 6, chk1); ui_rect(sx + 2, sy + 2, (sz - 6) / 2, (sz - 6) / 2, chk2); ui_rect(sx + 2 + (sz - 6) / 2, sy + 2 + (sz - 6) / 2, sz - 6 - (sz - 6) / 2, sz - 6 - (sz - 6) / 2, chk2); }
        else ui_rect(sx + 2, sy + 2, sz - 6, sz - 6, c);
        ui_hit(sx - 1, sy - 1, sz, sz, i > color ? UK_R1 : UK_L1, i - color, 0, 0, 0);
    }
    int rows = (NROLES + cols - 1) / cols;
    ui_text_center(px0 + pw / 2, top + 8 + rows * sz + 4, ROLES[color].name, 0);
    ui_text_center(px0 + pw / 2, top + 8 + rows * sz + 17, "L/R: color", 1);
    /* previews: big in this theme, small in all four */
    int rx = px0 + pw + 4, rw = UW - rx - 4;
    ui_win(rx, top, rw, avail_h);
    int big = rw / (E.w + 4); if (big > 3) big = 3; if ((avail_h / 2) / (E.h + 2) < big) big = (avail_h / 2) / (E.h + 2); if (big < 1) big = 1;
    ui_sprite_draw(&E, frame, rx + (rw - E.w * big) / 2, top + 8, big, ink, t);
    int th0 = g_theme, sw = (rw - 8) / 4, sy = top + 12 + E.h * big + 4;
    for (int k = 0; k < 4; k++) {
        ui_set_theme(k);
        int bx = rx + 4 + k * sw;
        ui_win(bx, sy, sw - 2, E.h + 10);
        ui_sprite_draw(&E, frame, bx + (sw - 2 - E.w) / 2, sy + 5, 1, ui_color("text"), t);
    }
    ui_set_theme(th0);
    ui_text_center(rx + rw / 2, sy + E.h + 18, "L2/R2: frame", 1);
    ui_text_center(rx + rw / 2, sy + E.h + 31, all_frames ? "ALL frames: on" : "SELECT: all frames", !all_frames);
    ui_footer_badge(dirty ? "unsaved" : "");
    ui_footer("A:Paint  X:Erase  B:Pick  Y:Undo  MENU:More");
    if (status && t < status_until) ui_toast(status);
}

static void choose_sprite(void) {
    const char *items[UI_MAXSPRITES]; char lab[UI_MAXSPRITES][64]; int n = ui_sprite_count();
    for (int i = 0; i < n; i++) {
        USprite *s = ui_sprite_at(i);
        const char *what = !strcmp(s->name, "laptop") ? "okOS mascot" : !strcmp(s->name, "tv") ? "ArchiveTV mascot" : "icon";
        snprintf(lab[i], sizeof lab[i], "%s  (%s%s)", s->name, what, s->user ? ", edited" : "");
        items[i] = lab[i];
    }
    int c = menu_pick("Open", items, n);
    if (c < 0) return;
    if (dirty && !ask("Pixel", "Open another one?", "Changes here aren't saved.", MOOD_SAD, "A:Open  B:Stay")) return;
    open_sprite(ui_sprite_at(c)); frame = 0; cx = cy = 0;
}
static void copy_from(void) {
    const char *items[UI_MAXFRAMES]; int n = 0, map[UI_MAXFRAMES];
    for (int k = 0; k < E.n; k++) if (k != frame) { items[n] = E.frame[k]; map[n++] = k; }
    if (!n) return;
    int c = menu_pick("Copy which frame here?", items, n);
    if (c < 0) return;
    undo_push(); memcpy(E.px + (size_t)frame * fsize(), E.px + (size_t)map[c] * fsize(), fsize()); dirty = 1;
    say("Copied");
}
static void more(int *quit) {
    const char *items[] = { "Save (START)", "Open another...", "Copy a frame into this one...", "Mirror left/right", "Clear this frame", "Back to the original", "Quit" };
    int c = menu_pick("Pixel", items, 7);
    if (c == 0) { if (save_sprite() == 0) { sfx(SFX_DONE); say("Saved! okOS uses it now"); } else { sfx(SFX_ERROR); say("Couldn't save"); } }
    else if (c == 1) choose_sprite();
    else if (c == 2) copy_from();
    else if (c == 3) {
        undo_push();
        for (int k = 0; k < E.n; k++) if (all_frames || k == frame)
            for (int j = 0; j < E.h; j++) for (int i = 0; i < E.w / 2; i++) { char *a = px_at(k, i, j), *b = px_at(k, E.w - 1 - i, j); char tmp = *a; *a = *b; *b = tmp; }
        dirty = 1;
    } else if (c == 4) { undo_push(); memset(E.px + (size_t)frame * fsize(), '.', fsize()); dirty = 1; }
    else if (c == 5) {
        char p[700]; snprintf(p, sizeof p, "%s/%s.spr", userdir, E.name);
        if (access(p, F_OK) != 0 && !dirty) { say("It's already the original"); return; }
        if (!ask("Back to the original?", "Your changes to this one go away.", 0, MOOD_SAD, "A:Yes  B:No")) return;
        unlink(p); ui_sprites_reload();
        USprite *s = ui_sprite_find(E.name);
        if (s) { char nm[32]; snprintf(nm, sizeof nm, "%s", E.name); open_sprite(s); (void)nm; }
        if (frame >= E.n) frame = 0;
        sfx(SFX_DONE); say("Back to the original");
    } else if (c == 6) {
        if (dirty) {
            int s = ask("Pixel", "Save before quitting?", 0, MOOD_WOW, "A:Save  B:Don't save");
            if (s) save_sprite();
        }
        *quit = 1;
    }
}

int main(int argc, char **argv) {
    snprintf(appdir, sizeof appdir, "%s", argc > 1 ? argv[1] : ".");
    const char *h = getenv("HOME"); snprintf(userdir, sizeof userdir, "%s/.config/okos/sprites", h ? h : "/tmp");
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    ui_sprites_reload();
    sound_up();
    USprite *first = ui_sprite_find("laptop"); if (!first) first = ui_sprite_at(0);
    if (!first) { ask("Pixel", "No pixel art found.", "(looked in /usr/share/okos/sprites)", MOOD_SAD, "A:OK"); SDL_Quit(); return 1; }
    open_sprite(first);
    SDL_EnableKeyRepeat(250, 60);
    int quit = 0;
    while (!quit) {
        double t = now_s();
        draw(t); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { quit = 1; break; }
            int k = e.key.keysym.sym;
            if (e.type == SDL_KEYUP) { if (k == K_A) a_held = 0; continue; }
            if (e.type != SDL_KEYDOWN) continue;
            int moved = 0;
            switch (k) {
            case K_UP: cy = (cy + E.h - 1) % E.h; moved = 1; break;
            case K_DOWN: cy = (cy + 1) % E.h; moved = 1; break;
            case K_LEFT: cx = (cx + E.w - 1) % E.w; moved = 1; break;
            case K_RIGHT: cx = (cx + 1) % E.w; moved = 1; break;
            case K_A: if (!a_held) { a_held = 1; paint(ROLES[color].c); sfx(SFX_TYPE); } break;
            case K_X: paint('.'); sfx(SFX_BACK); break;
            case K_B: color = role_index(*px_at(frame, cx, cy)); sfx(SFX_TOGGLE); break;
            case K_Y: if (undo_pop()) { dirty = 1; sfx(SFX_BACK); } else say("Nothing to undo"); break;
            case K_L1: color = (color + NROLES - 1) % NROLES; sfx(SFX_MOVE); break;
            case K_R1: color = (color + 1) % NROLES; sfx(SFX_MOVE); break;
            case K_L2: frame = (frame + E.n - 1) % E.n; sfx(SFX_TAB); break;
            case K_R2: frame = (frame + 1) % E.n; sfx(SFX_TAB); break;
            case K_SELECT: all_frames = !all_frames; sfx(SFX_TOGGLE); say(all_frames ? "Painting on ALL frames" : "Painting on this frame"); break;
            case K_START: if (save_sprite() == 0) { sfx(SFX_DONE); say("Saved! okOS uses it now"); } else { sfx(SFX_ERROR); say("Couldn't save"); } break;
            case K_MENU: more(&quit); SDL_EnableKeyRepeat(250, 60); a_held = 0; break;
            }
            if (moved) { if (a_held) paint(ROLES[color].c); }
        }
        usleep(1000000 / 30);
    }
    if (audio_ok) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
