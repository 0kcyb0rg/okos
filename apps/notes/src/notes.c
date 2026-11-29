/* Notes for okOS - little text notes in ~/Notes, typed on the laptop's keyboard, in the okOS look.
   List: A opens, X deletes (to the trash), first row makes a new note.
   Editor: type away; arrows move, Home/End line start/end, PgUp/PgDn page, Ctrl+S saves,
   Esc saves and goes back, F10 menu (on-screen keyboard for touch, delete, theme). Notes save by themselves too.
   Usage: notes <app_dir> [file]   (a file opens straight in the editor; Files uses this for "Edit") */
#include "sys_linux.h"
#include "ui.h"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], notes_dir[600], home_dir[512];
static int g_theme = 1, g_quit = 0;
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void present(void) {
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}
static void flush_keys(void) { SDL_Event e; while (SDL_PollEvent(&e)) {} }

/* ---------------- sounds ---------------- */
enum { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_TYPE, SFX_TOGGLE, SFX_ERROR, SFX_DONE, SFX_N };
static const char *SFXN[SFX_N] = { "move", "select", "back", "tab", "type", "toggle", "error", "done" };
static int16_t *sfx_d[SFX_N]; static int sfx_n[SFX_N], audio_ok = 0;
static struct { const int16_t *d; int n, p; } voice[3];
static void mix_cb(void *u, Uint8 *out, int len) {
    (void)u; int16_t *o = (int16_t *)out;
    for (int i = 0; i < len / 4; i++) {
        int l = 0; for (int v = 0; v < 3; v++) if (voice[v].p < voice[v].n) l += voice[v].d[voice[v].p++] * 100 >> 8;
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

/* ---------------- helpers ---------------- */
static void theme_save(void) {
    const char *tf = getenv("ATV_THEME_FILE"); if (!tf) return;
    FILE *f = fopen(tf, "w"); if (f) { fprintf(f, "%d\n", g_theme); fclose(f); }
}
static void next_theme(void) { g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); theme_save(); sfx(SFX_TOGGLE); }
static void status_text(char *d, size_t cap) {
    time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
    int dis = 0, pct = plat_battery(&dis);
    if (pct >= 0) snprintf(d, cap, "%s%d%%  %02d:%02d", dis ? "" : "+", pct, tmv.tm_hour, tmv.tm_min);
    else snprintf(d, cap, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
}
/* the font is Latin-1; files are UTF-8 */
static size_t utf8_to_l1(char *dst, size_t cap, const char *src, size_t n) {
    const unsigned char *p = (const unsigned char *)src, *end = p + n; size_t o = 0;
    while (p < end && o + 1 < cap) {
        unsigned c = *p++;
        if (c >= 0x80) {
            int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            c &= k == 3 ? 7 : k == 2 ? 15 : 31;
            for (int i = 0; i < k && p < end && (*p & 0xC0) == 0x80; i++) c = (c << 6) | (*p++ & 63);
            if (!k) c = '?';
            if (c == 0x2018 || c == 0x2019) c = '\''; else if (c == 0x201C || c == 0x201D) c = '"'; else if (c == 0x2013 || c == 0x2014) c = '-';
            else if (c == 0x2026) c = '.';
            if (c > 255) c = '?';
        }
        if (c == '\r') continue;
        if (c == '\t') { if (o + 3 < cap) { dst[o++] = ' '; dst[o++] = ' '; dst[o++] = ' '; dst[o++] = ' '; } continue; }
        if (c < 32 && c != '\n') c = ' ';
        dst[o++] = (char)c;
    }
    dst[o] = 0; return o;
}
static int write_utf8(const char *path, const char *s, size_t n) {
    char tmp[800]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb"); if (!f) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) fputc(c, f); else { fputc(0xC0 | c >> 6, f); fputc(0x80 | (c & 63), f); }
    }
    if (n && s[n - 1] != '\n') fputc('\n', f);
    int ok = fclose(f) == 0;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}
static int ask(const char *title, const char *l1s, const char *l2s, int mood, const char *hints) {
    flush_keys();
    for (;;) {
        ui_message(title, l1s, l2s, mood, hints, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; return 0; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k == K_A || k == K_START || k == (K_TEXT | '\n')) { sfx(SFX_SELECT); return 1; }
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); return 0; }
        }
        usleep(30000);
    }
}
static int menu_pick(const char *title, const char *const *items, int n) {
    int sel = 0;
    uint32_t *saved = malloc((size_t)W * H * 4);
    if (saved) memcpy(saved, back, (size_t)W * H * 4);
    flush_keys();
    for (;;) {
        if (saved) memcpy(back, saved, (size_t)W * H * 4);
        ui_menu(title, items, n, sel, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; free(saved); return -1; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k == K_UP) { sel = (sel + n - 1) % n; sfx(SFX_MOVE); }
            else if (k == K_DOWN) { sel = (sel + 1) % n; sfx(SFX_MOVE); }
            else if (k == K_A || k == K_START || k == (K_TEXT | '\n')) { sfx(SFX_SELECT); free(saved); return sel; }
            else if (k == K_B || k == K_MENU) { sfx(SFX_BACK); free(saved); return -1; }
        }
        usleep(30000);
    }
}
/* the on-screen keyboard (for the touchscreen); returns 1 when confirmed */
static int keyboard(const char *title, char *text, size_t cap) {
    static const int SPX[4] = { 0, 2, 6, 8 };
    int kx = 0, ky = 0, caps = 0, result = -1;
    plat_text_mode(1); flush_keys();
    while (result < 0) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { result = 0; g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            size_t n = strlen(text); int k = e.key.keysym.sym;
            if (k & K_TEXT) { if (n + 1 < cap) { text[n] = (char)(k & 0xFF); text[n + 1] = 0; sfx(SFX_TYPE); } continue; }
            switch (k) {
            case K_UP: ky = (ky + 4) % 5; sfx(SFX_MOVE); break;
            case K_DOWN: ky = (ky + 1) % 5; sfx(SFX_MOVE); break;
            case K_LEFT: sfx(SFX_MOVE); if (ky == 4) kx = SPX[(ui_kb_special(kx) + 3) % 4]; else kx = (kx + 9) % 10; break;
            case K_RIGHT: sfx(SFX_MOVE); if (ky == 4) kx = SPX[(ui_kb_special(kx) + 1) % 4]; else kx = (kx + 1) % 10; break;
            case K_A:
                if (ky < 4) { if (n + 1 < cap) { char ch = (char)ui_kb_char(kx, ky); if (caps && ch >= 'a' && ch <= 'z') ch -= 32; text[n] = ch; text[n + 1] = 0; sfx(SFX_TYPE); } }
                else { int sp = ui_kb_special(kx);
                    if (sp == 0) { caps = !caps; sfx(SFX_TOGGLE); }
                    else if (sp == 1) { if (n + 1 < cap) { text[n] = ' '; text[n + 1] = 0; sfx(SFX_TYPE); } }
                    else if (sp == 2) { if (n) { text[n - 1] = 0; sfx(SFX_BACK); } }
                    else { sfx(SFX_SELECT); result = 1; } }
                break;
            case K_Y: if (n + 1 < cap) { text[n] = ' '; text[n + 1] = 0; sfx(SFX_TYPE); } break;
            case K_B: sfx(SFX_BACK); if (n) text[n - 1] = 0; else result = 0; break;
            case K_START: sfx(SFX_SELECT); result = 1; break;
            case K_MENU: sfx(SFX_BACK); result = 0; break;
            }
        }
        ui_kb_hint = "words to add to the note";
        ui_keyboard(title, text, kx, ky, now_s(), "ADD", caps); present();
        usleep(30000);
    }
    plat_text_mode(0);
    return result;
}
/* to the freedesktop trash, like Files */
static int trash(const char *path) {
    char tf[700], ti[700]; snprintf(tf, sizeof tf, "%s/.local/share/Trash/files", home_dir); snprintf(ti, sizeof ti, "%s/.local/share/Trash/info", home_dir);
    char cmd[1600]; snprintf(cmd, sizeof cmd, "mkdir -p '%s' '%s'", tf, ti); if (system(cmd)) {}
    const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
    char dst[1000], name[300]; snprintf(name, sizeof name, "%s", b);
    snprintf(dst, sizeof dst, "%s/%s", tf, name);
    for (int i = 2; access(dst, F_OK) == 0 && i < 1000; i++) { snprintf(name, sizeof name, "%d %s", i, b); snprintf(dst, sizeof dst, "%s/%s", tf, name); }
    if (rename(path, dst) != 0) return -1;
    char ip[1000]; snprintf(ip, sizeof ip, "%s/%s.trashinfo", ti, name);
    FILE *f = fopen(ip, "w");
    if (f) { time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
        fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%04d-%02d-%02dT%02d:%02d:%02d\n", path, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec); fclose(f); }
    return 0;
}

/* ---------------- the editor ---------------- */
static char *buf; static size_t blen, bcap;
static int cwid[256];
static void ins(size_t at, const char *s, size_t n) {
    if (blen + n + 1 > bcap) { bcap = (blen + n + 1) * 2; buf = realloc(buf, bcap); }
    memmove(buf + at + n, buf + at, blen - at); memcpy(buf + at, s, n); blen += n; buf[blen] = 0;
}
static void del(size_t at, size_t n) { if (at + n > blen) n = blen - at; memmove(buf + at, buf + at + n, blen - at - n); blen -= n; buf[blen] = 0; }
/* visual rows: start offset and length (without the newline), wrapped at maxw virtual px, breaking at spaces */
typedef struct { size_t s, n; } VRow;
static VRow *vr; static int nvr, capvr;
static void layout(int maxw) {
    nvr = 0;
    size_t i = 0;
    for (;;) {
        size_t s = i; int px = 0;
        while (i < blen && buf[i] != '\n' && px + cwid[(unsigned char)buf[i]] <= maxw) px += cwid[(unsigned char)buf[i++]];
        if (i < blen && buf[i] != '\n') {   /* too long: back up to a space */
            size_t sp = i; while (sp > s && buf[sp - 1] != ' ') sp--;
            if (sp > s) i = sp;
            if (i == s) i++;
        }
        if (nvr == capvr) { capvr = capvr ? capvr * 2 : 256; vr = realloc(vr, sizeof(VRow) * (size_t)capvr); }
        vr[nvr].s = s; vr[nvr].n = i - s; nvr++;
        if (i >= blen) break;
        if (buf[i] == '\n') { i++; if (i >= blen) { if (nvr == capvr) { capvr *= 2; vr = realloc(vr, sizeof(VRow) * (size_t)capvr); } vr[nvr].s = i; vr[nvr].n = 0; nvr++; break; } }
    }
}
static int row_of(size_t cur) {   /* the visual row the cursor is on (end of a wrapped row belongs to the next one) */
    for (int r = nvr - 1; r >= 0; r--) if (cur >= vr[r].s) return r;
    return 0;
}
static int px_at(int r, size_t cur) { int px = 0; for (size_t i = vr[r].s; i < cur && i < vr[r].s + vr[r].n; i++) px += cwid[(unsigned char)buf[i]]; return px; }
static size_t at_px(int r, int want) {
    size_t i = vr[r].s; int px = 0;
    while (i < vr[r].s + vr[r].n && px + cwid[(unsigned char)buf[i]] / 2 < want) px += cwid[(unsigned char)buf[i++]];
    return i;
}
static void title_of(char *d, size_t cap, const char *s, size_t n) {   /* the first line that has something on it */
    size_t i = 0; while (i < n && (s[i] == '\n' || s[i] == ' ')) i++;
    size_t o = 0; while (i < n && s[i] != '\n' && o + 1 < cap) d[o++] = s[i++];
    while (o && d[o - 1] == ' ') o--;
    d[o] = 0; if (!o) snprintf(d, cap, "Empty note");
}
/* returns 1 if the note was deleted */
static int edit(const char *path) {
    blen = 0; if (!buf) { bcap = 4096; buf = malloc(bcap); } buf[0] = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        if (n > 4 * 1024 * 1024) { fclose(f); sfx(SFX_ERROR); ask("Notes", "That file is too big for Notes.", "(4 MB at most)", MOOD_SAD, "A:OK"); return 0; }
        char *raw = malloc((size_t)n + 1); size_t got = fread(raw, 1, (size_t)n, f); fclose(f);
        for (size_t i = 0; i < got && i < 4096; i++) if (raw[i] == 0) { free(raw); sfx(SFX_ERROR); ask("Notes", "That isn't a text file.", 0, MOOD_SAD, "A:OK"); return 0; }
        bcap = got * 2 + 4096; buf = realloc(buf, bcap); blen = utf8_to_l1(buf, bcap, raw, got); free(raw);
        if (blen && buf[blen - 1] == '\n') buf[--blen] = 0;   /* the file's last newline comes back on save */
    }
    size_t cur = blen; int top = 0, dirty = 0, want_px = -1, deleted = 0;
    double last_edit = 0, saved_at = -10, last_type = 0;
    int x = 4, y = 38, w = UW - 8, h = UH - 38 - 30, lh = 13;
    int maxw = w - 30, rows = (h - 12) / lh;
    plat_text_mode(2); SDL_EnableKeyRepeat(300, 40); flush_keys();
    for (int done = 0; !done && !g_quit; ) {
        double t = now_s();
        layout(maxw);
        int cr = row_of(cur);
        if (cr < top) top = cr; if (cr >= top + rows) top = cr - rows + 1;
        if (dirty && t - last_edit > 4) { if (write_utf8(path, buf, blen) == 0) { dirty = 0; saved_at = t; } }
        char title[80]; title_of(title, sizeof title, buf, blen);
        char right[48], st[40]; status_text(st, sizeof st);
        snprintf(right, sizeof right, "%s%s", dirty ? "* " : t - saved_at < 1.5 ? "Saved  " : "", st);
        ui_bg(t);
        ui_header(title, right, t, t - last_type < 0.4 ? MOOD_TALK : MOOD_HAPPY);
        ui_win(x, y, w, h);
        uint32_t ink = ui_color("text");
        for (int i = 0; i < rows && top + i < nvr; i++) {
            char line[600]; size_t n = vr[top + i].n; if (n >= sizeof line) n = sizeof line - 1;
            memcpy(line, buf + vr[top + i].s, n); line[n] = 0;
            ui_text_color(x + 10, y + 6 + i * lh, line, ink, 600);
        }
        if (!blen) ui_text_color(x + 12, y + 6, "Start typing...", ui_color("dim"), 60);
        if (((long)(t * 2.5) & 1) || t - last_type < 0.6) {   /* the cursor */
            int cx = x + 10 + px_at(cr, cur), cy = y + 6 + (cr - top) * lh;
            ui_rect(cx, cy + 1, 1, lh - 2, ui_color("accent"));
        }
        if (nvr > rows) {
            int tx = x + w - 8, ty = y + 6, th = h - 12, bh = th * rows / nvr; if (bh < 8) bh = 8;
            int mt = nvr - rows;
            ui_rect(tx, ty, 3, th, ui_color("panel")); ui_rect(tx, ty + (th - bh) * (top > mt ? mt : top) / (mt ? mt : 1), 3, bh, ui_color("accent"));
        }
        char badge[40];
        { int wc = 0, inw = 0; for (size_t i = 0; i < blen; i++) { int sp = buf[i] == ' ' || buf[i] == '\n'; if (!sp && !inw) wc++; inw = !sp; } snprintf(badge, sizeof badge, "%d word%s", wc, wc == 1 ? "" : "s"); }
        ui_footer_badge(badge);
        ui_footer("Esc:Done  Ctrl+S:Save  F10:Menu");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym, edited = 0, keep_px = 0;
            if (k & K_TEXT) {
                int ch = k & 0xFF;
                if (ch == 8) { if (cur) { del(cur - 1, 1); cur--; edited = 1; } }
                else if (ch == 127) { if (cur < blen) { del(cur, 1); edited = 1; } }
                else if (ch == '\t') { ins(cur, "    ", 4); cur += 4; edited = 1; }
                else { char c1 = (char)ch; ins(cur, &c1, 1); cur++; edited = 1; }
                if (edited) { sfx(SFX_TYPE); last_type = t; }
            } else switch (k) {
            case K_LEFT: if (cur) cur--; break;
            case K_RIGHT: if (cur < blen) cur++; break;
            case K_UP: case K_DOWN: case K_L1: case K_R1: {
                int r = row_of(cur); if (want_px < 0) want_px = px_at(r, cur);
                int d = k == K_UP ? -1 : k == K_DOWN ? 1 : k == K_L1 ? -(rows - 1) : rows - 1;
                int nr = r + d; if (nr < 0) nr = 0; if (nr >= nvr) nr = nvr - 1;
                if (nr == r) cur = d < 0 ? 0 : blen; else cur = at_px(nr, want_px);
                keep_px = 1; break; }
            case K_L2: cur = vr[row_of(cur)].s; break;
            case K_R2: { int r = row_of(cur); cur = vr[r].s + vr[r].n;
                if (r + 1 < nvr && vr[r + 1].s == cur && cur > vr[r].s) cur--;   /* a wrapped row: stay on it, before its last space */
                break; }
            case K_START: if (write_utf8(path, buf, blen) == 0) { dirty = 0; saved_at = t; sfx(SFX_DONE); } else { sfx(SFX_ERROR); } break;
            case K_SELECT: next_theme(); break;
            case K_B: done = 1; sfx(SFX_BACK); break;
            case K_MENU: {
                plat_text_mode(0);
                const char *items[] = { "Keyboard (to type by touch)", "Save", "Delete this note", "Change theme", "Done" };
                int c = menu_pick("Note", items, 5);
                if (c == 0) {
                    char add[200] = "";
                    if (keyboard("Add to the note", add, sizeof add) && add[0]) { ins(cur, add, strlen(add)); cur += strlen(add); edited = 1; }
                } else if (c == 1) { if (write_utf8(path, buf, blen) == 0) { dirty = 0; saved_at = now_s(); sfx(SFX_DONE); } }
                else if (c == 2) {
                    if (ask("Delete this note?", title, "It goes to the trash.", MOOD_SAD, "A:Delete  B:Keep it")) {
                        if (access(path, F_OK) == 0 && trash(path) != 0) { sfx(SFX_ERROR); ask("Notes", "Couldn't delete it.", strerror(errno), MOOD_SAD, "A:OK"); }
                        else { deleted = 1; done = 1; dirty = 0; sfx(SFX_DONE); }
                    }
                } else if (c == 3) next_theme();
                else if (c == 4) done = 1;
                plat_text_mode(2); flush_keys();
                break; }
            }
            if (!keep_px) want_px = -1;
            if (edited) { dirty = 1; last_edit = t; }
        }
        usleep(1000000 / 40);
    }
    plat_text_mode(0); SDL_EnableKeyRepeat(300, 70);
    if (dirty && !deleted) {
        if (blen == 0 && access(path, F_OK) != 0) {}   /* a new note left empty: nothing to keep */
        else if (write_utf8(path, buf, blen) != 0) { sfx(SFX_ERROR); ask("Notes", "Couldn't save the note!", strerror(errno), MOOD_SAD, "A:OK"); }
    }
    if (!deleted && blen == 0 && access(path, F_OK) == 0) { struct stat st; if (stat(path, &st) == 0 && st.st_size <= 1) unlink(path); }   /* don't keep empty notes */
    return deleted;
}

/* ---------------- the list ---------------- */
typedef struct { char path[800], title[80]; time_t mtime; } Note;
static Note *notes; static int nnotes, capnotes;
static int note_cmp(const void *a, const void *b) { const Note *x = a, *y = b; return x->mtime < y->mtime ? 1 : x->mtime > y->mtime ? -1 : 0; }
static void scan(void) {
    nnotes = 0;
    DIR *d = opendir(notes_dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t L = strlen(e->d_name);
        if (e->d_name[0] == '.' || L < 5 || (strcmp(e->d_name + L - 4, ".txt") && strcmp(e->d_name + L - 3, ".md"))) continue;
        if (nnotes == capnotes) { capnotes = capnotes ? capnotes * 2 : 64; notes = realloc(notes, sizeof(Note) * (size_t)capnotes); }
        Note *n = &notes[nnotes];
        snprintf(n->path, sizeof n->path, "%s/%s", notes_dir, e->d_name);
        struct stat st; n->mtime = stat(n->path, &st) == 0 ? st.st_mtime : 0;
        char raw[400] = "", l1s[400]; FILE *f = fopen(n->path, "rb");
        size_t got = 0; if (f) { got = fread(raw, 1, sizeof raw - 1, f); fclose(f); }
        size_t ln = utf8_to_l1(l1s, sizeof l1s, raw, got);
        title_of(n->title, sizeof n->title, l1s, ln);
        nnotes++;
    }
    closedir(d);
    qsort(notes, (size_t)nnotes, sizeof(Note), note_cmp);
}
static void when(char *d, size_t cap, time_t m) {
    time_t now = time(0); struct tm a, b; localtime_r(&m, &a); localtime_r(&now, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) strftime(d, cap, "%H:%M", &a);
    else if (a.tm_year == b.tm_year) strftime(d, cap, "%b %d", &a);
    else strftime(d, cap, "%Y-%m-%d", &a);
}
static void new_note(void) {
    time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
    char stamp[40]; strftime(stamp, sizeof stamp, "%Y-%m-%d %H.%M.%S", &tmv);
    char p[800]; snprintf(p, sizeof p, "%s/Note %s.txt", notes_dir, stamp);
    edit(p);
}
static void list(void) {
    int sel = 0, top = 0; double sel_t = now_s();
    URow rows[64]; char side[64][24];
    SDL_EnableKeyRepeat(300, 70);
    scan();
    while (!g_quit) {
        double t = now_s();
        int n = nnotes + 1;
        if (sel >= n) sel = n - 1; if (sel < top) top = sel; if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        for (int i = 0; i < UVIS && top + i < n; i++) {
            int j = top + i;
            if (j == 0) { rows[i].main = "+ New note"; rows[i].side = ""; rows[i].tone = 4; rows[i].icon = "file-text"; continue; }
            Note *no = &notes[j - 1];
            when(side[i], sizeof side[i], no->mtime);
            rows[i].main = no->title; rows[i].side = side[i]; rows[i].icon = "file-text";
        }
        char st[40]; status_text(st, sizeof st);
        char badge[32]; snprintf(badge, sizeof badge, "%d note%s", nnotes, nnotes == 1 ? "" : "s");
        ui_bg(t);
        ui_header("Notes", st, t, MOOD_HAPPY);
        ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t, 0);
        ui_footer_badge(badge);
        ui_footer(sel ? "A:Open  X:Delete  B:Quit  SELECT:Theme" : "A:New note  B:Quit  SELECT:Theme");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: sel = (sel + n - 1) % n; sfx(SFX_MOVE); sel_t = t; break;
            case K_DOWN: sel = (sel + 1) % n; sfx(SFX_MOVE); sel_t = t; break;
            case K_LEFT: case K_L1: sel = sel - UVIS < 0 ? 0 : sel - UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_RIGHT: case K_R1: sel = sel + UVIS >= n ? n - 1 : sel + UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_SELECT: next_theme(); break;
            case K_B: sfx(SFX_BACK); g_quit = 1; break;
            case K_MENU: { int r = ui_app_menu("Notes", present); if (r == 1) plat_go_home(); else if (r == 2) { sfx(SFX_BACK); g_quit = 1; } break; }
            case K_X:
                if (sel > 0 && ask("Delete this note?", notes[sel - 1].title, "It goes to the trash.", MOOD_SAD, "A:Delete  B:Keep it")) {
                    if (trash(notes[sel - 1].path) == 0) sfx(SFX_DONE); else sfx(SFX_ERROR);
                    scan();
                }
                break;
            case K_A: case K_START:
                sfx(SFX_SELECT);
                if (sel == 0) new_note(); else edit(notes[sel - 1].path);
                scan(); sel = sel == 0 && nnotes ? 1 : sel; sel_t = now_s();
                SDL_EnableKeyRepeat(300, 70);
                break;
            }
        }
        usleep(1000000 / 20);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: notes <app_dir> [file]\n"); return 2; }
    snprintf(appdir, sizeof appdir, "%s", argv[1]);
    const char *h = getenv("HOME"); snprintf(home_dir, sizeof home_dir, "%s", h && *h ? h : "/tmp");
    snprintf(notes_dir, sizeof notes_dir, "%s/Notes", home_dir); mkdir(notes_dir, 0755);
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    for (int i = 32; i < 256; i++) { char s2[2] = { (char)i, 0 }; cwid[i] = ui_text_width(s2); }
    sound_up();
    if (argc > 2) edit(argv[2]); else list();
    if (audio_ok) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
