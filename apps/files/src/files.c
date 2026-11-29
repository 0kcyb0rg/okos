/* Files for okOS - browse your folders and USB sticks in the okOS look.
   Pictures open in a viewer, text files in a reader, music in Radio's music player, videos in ArchiveTV.
   Copy, move, rename, new folder, and delete (to the trash, with "Put back").
     D-pad move   A open   B up a folder   X actions   L/R tab (Files, Drives)   SELECT theme
   Usage: files <app_dir> [start_folder] */
#include "sys_linux.h"
#include "ui.h"
#include <sys/statvfs.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], home_dir[512], cfg_path[700], trash_files[700], trash_info[700];
static int g_theme = 1, g_hidden = 0, g_quit = 0;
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
        if (sfx_d[i]) continue;
        char p[700]; snprintf(p, sizeof p, "%s/sfx/%s.raw", appdir, SFXN[i]);
        FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        sfx_d[i] = malloc((size_t)n);
        if (sfx_d[i] && fread(sfx_d[i], 1, (size_t)n, f) == (size_t)n) sfx_n[i] = (int)(n / 2);
        fclose(f);
    }
    memset(voice, 0, sizeof voice);
    SDL_AudioSpec want, got; memset(&want, 0, sizeof want);
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 512; want.callback = mix_cb;
    if (SDL_OpenAudio(&want, &got) == 0) { audio_ok = 1; SDL_PauseAudio(0); }
}
static void sound_down(void) { if (audio_ok) { SDL_CloseAudio(); audio_ok = 0; } }

/* ---------------- small helpers ---------------- */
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
/* UTF-8 -> Latin-1 (the m5x7 font) */
static void l1(char *dst, size_t cap, const char *src) {
    const unsigned char *p = (const unsigned char *)src; size_t o = 0;
    while (*p && o + 1 < cap) {
        unsigned c = *p++;
        if (c >= 0x80) {
            int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            c &= n == 3 ? 7 : n == 2 ? 15 : 31;
            for (int i = 0; i < n && (*p & 0xC0) == 0x80; i++) c = (c << 6) | (*p++ & 63);
            if (!n) c = '?';
        }
        if (c == 0x2018 || c == 0x2019) c = '\''; else if (c == 0x201C || c == 0x201D) c = '"'; else if (c == 0x2013 || c == 0x2014) c = '-';
        if (c == '\t') c = ' ';
        if (c < 32) c = ' ';
        dst[o++] = (char)(c < 256 ? c : '?');
    }
    dst[o] = 0;
}
static void human(char *d, size_t cap, long long b) {
    if (b < 1000) snprintf(d, cap, "%lld B", b);
    else if (b < 1000000) snprintf(d, cap, "%.0f KB", b / 1e3);
    else if (b < 1000000000LL) snprintf(d, cap, "%.1f MB", b / 1e6);
    else snprintf(d, cap, "%.1f GB", b / 1e9);
}
static const char *base_name(const char *p) { const char *b = strrchr(p, '/'); return b && b[1] ? b + 1 : p; }
/* "~/Music" instead of "/home/okos/Music" */
static void pretty_path(char *d, size_t cap, const char *p) {
    size_t L = strlen(home_dir);
    char tmp[1100];
    if (!strncmp(p, trash_files, strlen(trash_files))) snprintf(tmp, sizeof tmp, "Trash%s", p + strlen(trash_files));
    else if (!strncmp(p, "/media/okos/", 12)) snprintf(tmp, sizeof tmp, "%s", p + 12);
    else if (!strncmp(p, home_dir, L) && (p[L] == '/' || !p[L])) snprintf(tmp, sizeof tmp, "Home%s", p + L);
    else snprintf(tmp, sizeof tmp, "%s", p);
    l1(d, cap, tmp);
}
static int run_sh(const char *cmd, char *out, size_t cap) {
    FILE *f = popen(cmd, "r"); if (!f) return -1;
    size_t n = 0;
    if (out && cap) { n = fread(out, 1, cap - 1, f); out[n] = 0; }
    else { char b[256]; while (fread(b, 1, sizeof b, f) > 0) {} }
    int st = pclose(f);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
/* 'it'\''s' -> safe inside single quotes */
static void shq(char *d, size_t cap, const char *s) {
    size_t o = 0; if (cap < 3) return;
    d[o++] = '\'';
    for (; *s && o + 5 < cap; s++) { if (*s == '\'') { memcpy(d + o, "'\\''", 4); o += 4; } else d[o++] = *s; }
    d[o++] = '\''; d[o] = 0;
}
static int is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static int exists(const char *p) { struct stat st; return lstat(p, &st) == 0; }

/* ---------------- file kinds ---------------- */
enum { FK_DIR, FK_MUSIC, FK_VIDEO, FK_IMAGE, FK_TEXT, FK_OTHER };
static const char *KIND_ICON[] = { "file-folder", "file-music", "file-video", "file-image", "file-text", "file-other" };
static int ext_in(const char *name, const char *list) {
    const char *dot = strrchr(name, '.'); if (!dot || dot == name) return 0;
    char e[16]; size_t n = 0; for (dot++; *dot && n < sizeof e - 1; dot++) e[n++] = (char)tolower((unsigned char)*dot); e[n] = 0;
    char pat[24]; snprintf(pat, sizeof pat, " %s ", e);
    return strstr(list, pat) != 0;
}
static int kind_of(const char *name, int dir) {
    if (dir) return FK_DIR;
    if (ext_in(name, " mp3 ogg oga flac wav m4a aac opus wma mp2 alac aif aiff ")) return FK_MUSIC;
    if (ext_in(name, " mp4 m4v mkv avi webm mov mpg mpeg ts flv wmv ogv 3gp vob divx ")) return FK_VIDEO;
    if (ext_in(name, " png jpg jpeg gif bmp tga psd pnm ppm pgm ")) return FK_IMAGE;
    if (ext_in(name, " txt md log json conf cfg ini sh c h cpp py js lua m3u pls spr csv xml html css yml yaml toml nfo srt sub cue diz ")) return FK_TEXT;
    if (!strchr(name, '.') || !strcmp(name, "README") || !strcmp(name, "LICENSE")) return FK_TEXT;   /* likely plain text */
    return FK_OTHER;
}

/* ---------------- the folder ---------------- */
typedef struct { char name[256], disp[160]; int dir, kind; long long size; time_t mtime; } Ent;
static Ent *ents; static int nents, capents;
static char cwd[1024];
static int ent_cmp(const void *a, const void *b) {
    const Ent *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}
static int scan(const char *path) {
    DIR *d = opendir(path); if (!d) return -1;
    nents = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (e->d_name[0] == '.' && !g_hidden) continue;
        if (nents == capents) { capents = capents ? capents * 2 : 256; ents = realloc(ents, sizeof(Ent) * (size_t)capents); }
        Ent *t = &ents[nents];
        snprintf(t->name, sizeof t->name, "%s", e->d_name);
        char p[1300]; snprintf(p, sizeof p, "%s/%s", path, e->d_name);
        struct stat st; t->dir = 0; t->size = 0; t->mtime = 0;
        if (stat(p, &st) == 0) { t->dir = S_ISDIR(st.st_mode); t->size = st.st_size; t->mtime = st.st_mtime; }
        t->kind = kind_of(t->name, t->dir);
        l1(t->disp, sizeof t->disp, t->name);
        nents++;
    }
    closedir(d);
    qsort(ents, (size_t)nents, sizeof(Ent), ent_cmp);
    return 0;
}
static void ent_path(char *d, size_t cap, int i) { snprintf(d, cap, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", ents[i].name); }

static void cfg_save(void) {
    FILE *f = fopen(cfg_path, "w"); if (!f) return;
    fprintf(f, "path %s\nhidden %d\n", cwd, g_hidden); fclose(f);
}
static void cfg_load(void) {
    FILE *f = fopen(cfg_path, "r"); if (!f) return;
    char line[1100];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "path ", 5) && is_dir(line + 5)) snprintf(cwd, sizeof cwd, "%s", line + 5);
        else if (!strncmp(line, "hidden ", 7)) g_hidden = atoi(line + 7) != 0;
    }
    fclose(f);
}

/* ---------------- dialogs ---------------- */
static int ask(const char *title, const char *l1s, const char *l2s, int mood, const char *hints) {
    flush_keys();
    for (;;) {
        ui_message(title, l1s, l2s, mood, hints, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; return 0; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k == K_A || k == K_START) { sfx(SFX_SELECT); return 1; }
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); return 0; }
        }
        usleep(30000);
    }
}
static void oops(const char *l1s, const char *l2s) { sfx(SFX_ERROR); ask("Files", l1s, l2s, MOOD_SAD, "A:OK"); }
static int menu_pick(const char *title, const char *const *items, int n) {
    int sel = 0;
    uint32_t *saved = malloc((size_t)W * H * 4);
    if (saved) memcpy(saved, back, (size_t)W * H * 4);
    SDL_EnableKeyRepeat(300, 80); flush_keys();
    for (;;) {
        if (saved) memcpy(back, saved, (size_t)W * H * 4);
        ui_menu(title, items, n, sel, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; free(saved); return -1; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: sel = (sel + n - 1) % n; sfx(SFX_MOVE); break;
            case K_DOWN: sel = (sel + 1) % n; sfx(SFX_MOVE); break;
            case K_A: case K_START: sfx(SFX_SELECT); free(saved); return sel;
            case K_B: case K_MENU: case K_X: sfx(SFX_BACK); free(saved); return -1;
            }
        }
        usleep(30000);
    }
}
static int keyboard(const char *title, char *text, size_t cap, const char *hint, const char *action) {
    static const int SPX[4] = { 0, 2, 6, 8 };
    int kx = 0, ky = 0, caps = 0, result = -1;
    plat_text_mode(1); SDL_EnableKeyRepeat(300, 80); flush_keys();
    while (result < 0) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { result = 0; g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            size_t n = strlen(text); int k = e.key.keysym.sym;
            if (k & K_TEXT) { char ch = (char)(k & 0xFF); if (ch != '/' && n + 1 < cap) { text[n] = ch; text[n + 1] = 0; sfx(SFX_TYPE); } continue; }
            switch (k) {
            case K_UP: ky = (ky + 4) % 5; sfx(SFX_MOVE); break;
            case K_DOWN: ky = (ky + 1) % 5; sfx(SFX_MOVE); break;
            case K_LEFT: sfx(SFX_MOVE); if (ky == 4) kx = SPX[(ui_kb_special(kx) + 3) % 4]; else kx = (kx + 9) % 10; break;
            case K_RIGHT: sfx(SFX_MOVE); if (ky == 4) kx = SPX[(ui_kb_special(kx) + 1) % 4]; else kx = (kx + 1) % 10; break;
            case K_A:
                if (ky < 4) { char ch = (char)ui_kb_char(kx, ky); if (caps && ch >= 'a' && ch <= 'z') ch -= 32; if (ch != '/' && n + 1 < cap) { text[n] = ch; text[n + 1] = 0; sfx(SFX_TYPE); } }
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
        ui_kb_hint = hint;
        char shown[300]; l1(shown, sizeof shown, text);
        ui_keyboard(title, shown, kx, ky, now_s(), action, caps); present();
        usleep(30000);
    }
    SDL_EnableKeyRepeat(300, 70); plat_text_mode(0);
    while (strlen(text) && text[strlen(text) - 1] == ' ') text[strlen(text) - 1] = 0;
    return result;
}

/* ---------------- running a command with a progress screen ---------------- */
static long long tree_size(const char *p, int depth) {
    struct stat st; if (lstat(p, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode) || depth > 40) return st.st_size;
    long long sum = 0; DIR *d = opendir(p); if (!d) return 0;
    struct dirent *e; char c[2048];
    while ((e = readdir(d))) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; snprintf(c, sizeof c, "%s/%s", p, e->d_name); sum += tree_size(c, depth + 1); }
    closedir(d); return sum;
}
/* runs argv in the background; follows how much of `watch` exists against `total` bytes */
static int run_busy(const char *title, const char *line1, char *const argv[], const char *watch, long long total) {
    pid_t pid = fork();
    if (pid == 0) { int nul = open("/dev/null", O_WRONLY); if (nul >= 0) { dup2(nul, 1); } execvp(argv[0], argv); _exit(127); }
    if (pid < 0) return -1;
    int st = 0; double t0 = now_s(), lastm = 0; long long got = 0;
    for (;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) break;
        double t = now_s();
        if (watch && total > 0 && t - lastm > 0.7) { got = tree_size(watch, 0); lastm = t; }
        char l2[64]; int sec = (int)(t - t0);
        if (watch && total > 0) { char a[24], b[24]; human(a, sizeof a, got > total ? total : got); human(b, sizeof b, total); snprintf(l2, sizeof l2, "%s of %s   %d:%02d", a, b, sec / 60, sec % 60); }
        else snprintf(l2, sizeof l2, "%d:%02d", sec / 60, sec % 60);
        ui_message(title, line1, l2, MOOD_STATIC, 0, t); present();
        flush_keys();
        usleep(80000);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* a free name in `dir` for `name`: "photo.jpg" -> "photo copy.jpg", "photo copy 2.jpg"... */
static void free_name(char *out, size_t cap, const char *dir, const char *name) {
    char p[2048]; snprintf(p, sizeof p, "%s/%s", dir, name);
    if (!exists(p)) { snprintf(out, cap, "%s", name); return; }
    char stem[256], ext[64] = ""; snprintf(stem, sizeof stem, "%s", name);
    char *dot = strrchr(stem, '.'); if (dot && dot != stem) { snprintf(ext, sizeof ext, "%s", dot); *dot = 0; }
    for (int i = 1; i < 1000; i++) {
        if (i == 1) snprintf(out, cap, "%s copy%s", stem, ext); else snprintf(out, cap, "%s copy %d%s", stem, i, ext);
        snprintf(p, sizeof p, "%s/%s", dir, out);
        if (!exists(p)) return;
    }
}

/* ---------------- trash (freedesktop layout, so it's a normal Linux trash) ---------------- */
static int in_trash(void) { return !strcmp(cwd, trash_files); }
static int trash_put(const char *path) {
    char name[256]; free_name(name, sizeof name, trash_files, base_name(path));
    char dst[1100]; snprintf(dst, sizeof dst, "%s/%s", trash_files, name);
    if (rename(path, dst) != 0) return errno == EXDEV ? 1 : -1;
    char ip[1100]; snprintf(ip, sizeof ip, "%s/%s.trashinfo", trash_info, name);
    FILE *f = fopen(ip, "w");
    if (f) {
        time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
        fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%04d-%02d-%02dT%02d:%02d:%02d\n", path, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
        fclose(f);
    }
    return 0;
}
static int trash_origin(const char *name, char *out, size_t cap) {
    char ip[1100]; snprintf(ip, sizeof ip, "%s/%s.trashinfo", trash_info, name);
    FILE *f = fopen(ip, "r"); if (!f) return -1;
    char line[1200]; int ok = -1;
    while (fgets(line, sizeof line, f)) if (!strncmp(line, "Path=", 5)) { line[strcspn(line, "\n")] = 0; snprintf(out, cap, "%s", line + 5); ok = 0; }
    fclose(f); return ok;
}
static void trash_forget(const char *name) { char ip[1100]; snprintf(ip, sizeof ip, "%s/%s.trashinfo", trash_info, name); unlink(ip); }

/* ---------------- handing files to other apps ---------------- */
static int find_app(const char *label, char *out, size_t cap) {
    snprintf(out, cap, "%s/Apps/%s", home_dir, label); if (is_dir(out)) return 0;
    snprintf(out, cap, "/opt/okos/apps/%s", label); if (is_dir(out)) return 0;
    const char *extra = getenv("OKOS_APPS"); if (extra) { snprintf(out, cap, "%s/%s", extra, label); if (is_dir(out)) return 0; }
    return -1;
}
static int run_app(const char *dir, char *const argv[], const char *play_env) {
    sound_down();
    plat_suspend();
    pid_t pid = fork();
    if (pid == 0) {
        if (dir && chdir(dir)) {}
        if (play_env) setenv("ATV_PLAY", play_env, 1);
        char th[16]; snprintf(th, sizeof th, "%d", g_theme); setenv("ATV_THEME", th, 1);
        execv(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    if (pid > 0) waitpid(pid, &st, 0);
    plat_resume();
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) {} fclose(f); } }
    ui_set_theme(g_theme);
    sound_up();
    flush_keys();
    return pid > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static void play_music(int idx) {
    char dir[600]; if (find_app("Radio", dir, sizeof dir)) { oops("Music needs the Radio app.", "(get it back from the Store)"); return; }
    char pl[300]; snprintf(pl, sizeof pl, "/tmp/okos-files-%d.m3u", (int)getuid());
    FILE *f = fopen(pl, "w"); if (!f) { oops("Couldn't make the playlist.", 0); return; }
    int at = 0, k = 0;
    fprintf(f, "#EXTM3U\n");
    for (int i = 0; i < nents; i++) {
        if (ents[i].kind != FK_MUSIC) continue;
        if (i == idx) at = k;
        char p[1300]; ent_path(p, sizeof p, i);
        char nm[256]; snprintf(nm, sizeof nm, "%s", ents[i].disp); char *dot = strrchr(nm, '.'); if (dot && dot != nm) *dot = 0;
        fprintf(f, "#EXTINF:-1,%s\n%s\n", nm, p); k++;
    }
    fclose(f);
    char launch[700], ats[16]; snprintf(launch, sizeof launch, "%s/launch.sh", dir); snprintf(ats, sizeof ats, "%d", at);
    char *const argv[] = { launch, "--play", pl, ats, 0 };
    ui_message("Music", "Getting the tapes ready...", 0, MOOD_WOW, 0, now_s()); present();
    if (run_app(dir, argv, 0) == 127) oops("Radio didn't start.", 0);
}
static void play_video(const char *path) {
    char dir[600]; if (find_app("ArchiveTV", dir, sizeof dir)) { oops("Videos need the ArchiveTV app.", 0); return; }
    char launch[700]; snprintf(launch, sizeof launch, "%s/launch.sh", dir);
    char *const argv[] = { launch, 0 };
    ui_message("ArchiveTV", "Tuning in...", 0, MOOD_WOW, 0, now_s()); present();
    if (run_app(dir, argv, path) == 127) oops("ArchiveTV didn't start.", 0);
}

/* ---------------- text reader ---------------- */
static void view_text(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) { oops("Couldn't open that file.", strerror(errno)); return; }
    size_t cap = 512 * 1024; char *raw = malloc(cap + 1); size_t n = fread(raw, 1, cap, f); fclose(f); raw[n] = 0;
    int binary = 0; for (size_t i = 0; i < n && i < 4096; i++) if (raw[i] == 0) { binary = 1; break; }
    if (binary && !ask("Files", "This doesn't look like text.", "Show it anyway?", MOOD_WOW, "A:Show  B:Back")) { free(raw); return; }
    for (size_t i = 0; i < n; i++) if (raw[i] == 0) raw[i] = ' ';
    static int cwid[256]; if (!cwid['M']) for (int i = 32; i < 256; i++) { char s2[2] = { (char)i, 0 }; cwid[i] = ui_text_width(s2); }
    int x = 4, y = 38, w = UW - 8, h = UH - 38 - 30, lh = 13;
    int maxw = w - 26, rows = (h - 12) / lh, cols = 400;
    /* wrap into lines (Latin-1, tabs = 4 spaces) */
    int nl = 0, capl = 1024; char **lines = malloc(sizeof(char *) * (size_t)capl);
    char *p = raw;
    while (*p || nl == 0) {
        char *e = strchr(p, '\n'); size_t L = e ? (size_t)(e - p) : strlen(p);
        char *src = malloc(L + 1); memcpy(src, p, L); src[L] = 0;
        char *tab; while ((tab = strchr(src, '\t'))) *tab = ' ';
        size_t cr = strlen(src); if (cr && src[cr - 1] == '\r') src[cr - 1] = 0;
        char *lat = malloc(L + 2); l1(lat, L + 2, src); free(src);
        size_t LL = strlen(lat), off = 0;
        do {
            if (nl == capl) { capl *= 2; lines = realloc(lines, sizeof(char *) * (size_t)capl); }
            size_t take = 0; int px = 0;   /* as many letters as fit the width */
            while (off + take < LL && px + cwid[(unsigned char)lat[off + take]] <= maxw) px += cwid[(unsigned char)lat[off + take++]];
            if (!take && off < LL) take = 1;
            if (off + take < LL) {   /* break at a space when we can */
                size_t sp = take; while (sp > take / 2 && lat[off + sp] != ' ') sp--;
                if (sp > take / 2) take = sp + 1;
            }
            lines[nl] = malloc(take + 1); memcpy(lines[nl], lat + off, take); lines[nl][take] = 0; nl++;
            off += take;
        } while (off < LL);
        free(lat);
        if (!e) break;
        p = e + 1;
    }
    free(raw);
    int top = 0, done = 0; char title[160]; l1(title, sizeof title, base_name(path));
    SDL_EnableKeyRepeat(250, 40); flush_keys();
    while (!done && !g_quit) {
        int maxtop = nl - rows > 0 ? nl - rows : 0;
        if (top > maxtop) top = maxtop; if (top < 0) top = 0;
        double t = now_s();
        char right[40]; snprintf(right, sizeof right, "%d/%d", nl ? top + 1 : 0, nl);
        ui_bg(t);
        ui_header(title, right, t, MOOD_HAPPY);
        ui_win(x, y, w, h);
        for (int i = 0; i < rows && top + i < nl; i++) ui_text_color(x + 10, y + 6 + i * lh, lines[top + i], ui_color("text"), cols);
        if (nl > rows) {   /* scrollbar */
            int tx = x + w - 8, ty = y + 6, th = h - 12, bh = th * rows / nl; if (bh < 8) bh = 8;
            ui_rect(tx, ty, 3, th, ui_color("panel"));
            ui_rect(tx, ty + (th - bh) * top / (maxtop ? maxtop : 1), 3, bh, ui_color("accent"));
        }
        ui_hit(x, y, w, h / 2, UK_UP, rows / 2, 0, 0, 0);
        ui_hit(x, y + h / 2, w, h - h / 2, UK_DOWN, rows / 2, 0, 0, 0);
        ui_footer_badge(""); ui_footer("B:Back  L/R:Page  L2/R2:Top/End  SELECT:Theme");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: top--; break;
            case K_DOWN: top++; break;
            case K_LEFT: case K_L1: top -= rows - 1; break;
            case K_RIGHT: case K_R1: case K_A: top += rows - 1; break;
            case K_L2: top = 0; break;
            case K_R2: top = maxtop; break;
            case K_SELECT: next_theme(); break;
            case K_B: case K_MENU: sfx(SFX_BACK); done = 1; break;
            }
        }
        usleep(1000000 / 30);
    }
    for (int i = 0; i < nl; i++) free(lines[i]);
    free(lines);
    SDL_EnableKeyRepeat(300, 70);
}

/* ---------------- picture viewer ---------------- */
typedef struct { uint32_t *px; int w, h, iw, ih; char err[96]; } Pic;
/* fit into aw x ah real pixels: whole-number zoom for small pictures (pixel art stays crisp), box filter for big ones */
static void pic_load(Pic *pc, const char *path, int aw, int ah) {
    memset(pc, 0, sizeof *pc);
    int w, h, n;
    unsigned char *d = stbi_load(path, &w, &h, &n, 4);
    if (!d) { snprintf(pc->err, sizeof pc->err, "%s", stbi_failure_reason() ? stbi_failure_reason() : "Can't read this picture"); return; }
    pc->iw = w; pc->ih = h;
    double s = (double)aw / w; if ((double)ah / h < s) s = (double)ah / h;
    if (s >= 1) { int k = (int)s; if (k < 1) k = 1; if (k > 16) k = 16; s = k; }
    int ow = (int)(w * s), oh = (int)(h * s); if (ow < 1) ow = 1; if (oh < 1) oh = 1;
    pc->px = malloc((size_t)ow * oh * 4); pc->w = ow; pc->h = oh;
    uint32_t bg = ui_color("panel");
    int br = bg >> 16 & 255, bgc = bg >> 8 & 255, bb = bg & 255;
    for (int y = 0; y < oh; y++) {
        int y0 = (int)((long long)y * h / oh), y1 = (int)((long long)(y + 1) * h / oh); if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < ow; x++) {
            int x0 = (int)((long long)x * w / ow), x1 = (int)((long long)(x + 1) * w / ow); if (x1 <= x0) x1 = x0 + 1;
            unsigned r = 0, g = 0, b = 0, a = 0, cnt = 0;
            int sy = (y1 - y0 + 3) / 4, sx = (x1 - x0 + 3) / 4;   /* sample at most ~4x4 per pixel: quick on a Core 2 */
            if (sy < 1) sy = 1; if (sx < 1) sx = 1;
            for (int yy = y0; yy < y1; yy += sy) for (int xx = x0; xx < x1; xx += sx) {
                const unsigned char *q = d + ((size_t)yy * w + xx) * 4;
                r += q[0]; g += q[1]; b += q[2]; a += q[3]; cnt++;
            }
            r /= cnt; g /= cnt; b /= cnt; a /= cnt;
            r = (r * a + br * (255 - a)) / 255; g = (g * a + bgc * (255 - a)) / 255; b = (b * a + bb * (255 - a)) / 255;
            pc->px[(size_t)y * ow + x] = r << 16 | g << 8 | b;
        }
    }
    stbi_image_free(d);
}
static void view_picture(int idx) {
    int x = 4, y = 38, w = UW - 8, h = UH - 38 - 30;
    int aw = (w - 8) * UI_VS, ah = (h - 8) * UI_VS;
    Pic pc = { 0 }; int loaded = -1, done = 0;
    flush_keys(); SDL_EnableKeyRepeat(0, 0);
    while (!done && !g_quit) {
        double t = now_s();
        char p[1300]; ent_path(p, sizeof p, idx);
        if (loaded != idx) {
            free(pc.px); pc.px = 0;
            ui_message(ents[idx].disp, "Developing the picture...", 0, MOOD_STATIC, 0, t); present();
            pic_load(&pc, p, aw, ah); loaded = idx;
        }
        int pos = 0, cnt = 0; for (int i = 0; i < nents; i++) if (ents[i].kind == FK_IMAGE) { cnt++; if (i <= idx) pos = cnt; }
        char right[40]; snprintf(right, sizeof right, "%d/%d", pos, cnt);
        ui_bg(t);
        ui_header(ents[idx].disp, right, t, pc.px ? MOOD_HAPPY : MOOD_SAD);
        ui_win(x, y, w, h);
        if (pc.px) {
            int ox = (x + 4) * UI_VS + (aw - pc.w) / 2, oy = (y + 4) * UI_VS + (ah - pc.h) / 2;
            for (int j = 0; j < pc.h; j++) { int yy = oy + j; if (yy < 0 || yy >= H) continue; memcpy(back + (size_t)yy * W + ox, pc.px + (size_t)j * pc.w, (size_t)pc.w * 4); }
        } else {
            ui_mascot(UW / 2 - 33, y + 20, 3, MOOD_SAD, t);
            ui_text_center(UW / 2, y + 110, "Can't show this picture.", 1);
        }
        char badge[48] = ""; if (pc.iw) snprintf(badge, sizeof badge, "%dx%d", pc.iw, pc.ih);
        ui_hit(0, y, UW / 3, h, UK_LEFT, 1, 0, 0, 0);
        ui_hit(UW * 2 / 3, y, UW / 3, h, UK_RIGHT, 1, 0, 0, 0);
        ui_footer_badge(badge); ui_footer("B:Back  L/R:Previous/Next  SELECT:Theme");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym, d = 0;
            if (k == K_LEFT || k == K_L1 || k == K_UP) d = -1;
            else if (k == K_RIGHT || k == K_R1 || k == K_DOWN || k == K_A) d = 1;
            else if (k == K_SELECT) { next_theme(); loaded = -1; }   /* transparent pictures sit on the theme's colour */
            else if (k == K_B || k == K_MENU) { sfx(SFX_BACK); done = 1; }
            if (d) {
                int j = idx; do { j += d; } while (j >= 0 && j < nents && ents[j].kind != FK_IMAGE);
                if (j >= 0 && j < nents) { idx = j; sfx(SFX_MOVE); } else sfx(SFX_ERROR);
            }
        }
        usleep(1000000 / 30);
    }
    free(pc.px);
    SDL_EnableKeyRepeat(300, 70);
}

/* ---------------- drives ---------------- */
typedef struct { char dev[64], label[80], fstype[24], size[16], mnt[400]; int kind; } Drive;   /* kind: 0 place, 1 removable */
static Drive drives[24]; static int ndrives;
static void lsblk_val(const char *line, const char *key, char *out, size_t cap) {
    char pat[32]; snprintf(pat, sizeof pat, "%s=\"", key);
    const char *p = strstr(line, pat); out[0] = 0; if (!p) return;
    p += strlen(pat); size_t o = 0;
    while (*p && *p != '"' && o + 1 < cap) {
        if (p[0] == '\\' && p[1] == 'x' && isxdigit((unsigned char)p[2]) && isxdigit((unsigned char)p[3])) { char hx[3] = { p[2], p[3], 0 }; out[o++] = (char)strtol(hx, 0, 16); p += 4; }
        else out[o++] = *p++;
    }
    out[o] = 0;
}
static void drives_scan(void) {
    ndrives = 0;
    Drive *d;
    d = &drives[ndrives++]; memset(d, 0, sizeof *d); snprintf(d->label, sizeof d->label, "Home"); snprintf(d->mnt, sizeof d->mnt, "%s", home_dir);
    d = &drives[ndrives++]; memset(d, 0, sizeof *d); snprintf(d->label, sizeof d->label, "Trash"); snprintf(d->mnt, sizeof d->mnt, "%s", trash_files);
    d = &drives[ndrives++]; memset(d, 0, sizeof *d); snprintf(d->label, sizeof d->label, "Whole computer"); snprintf(d->mnt, sizeof d->mnt, "/");
    char out[16384] = "";
    run_sh("lsblk -Ppno NAME,PKNAME,TYPE,RM,HOTPLUG,TRAN,FSTYPE,SIZE,LABEL,MOUNTPOINT 2>/dev/null", out, sizeof out);
    /* first pass: which disks are USB / removable, and which disks have partitions */
    char usb[16][64], parent[64][64]; int nusb = 0, npar = 0;
    { char tmp[16384]; snprintf(tmp, sizeof tmp, "%s", out); char *sp = 0;
      for (char *line = strtok_r(tmp, "\n", &sp); line; line = strtok_r(0, "\n", &sp)) {
          char name[64], pk[64], type[16], rm[4], hp[4], tr[16];
          lsblk_val(line, "NAME", name, sizeof name); lsblk_val(line, "PKNAME", pk, sizeof pk); lsblk_val(line, "TYPE", type, sizeof type);
          lsblk_val(line, "RM", rm, sizeof rm); lsblk_val(line, "HOTPLUG", hp, sizeof hp); lsblk_val(line, "TRAN", tr, sizeof tr);
          if (!strcmp(type, "disk") && (!strcmp(rm, "1") || !strcmp(hp, "1") || !strcmp(tr, "usb") || !strcmp(tr, "mmc")) && nusb < 16) snprintf(usb[nusb++], 64, "%s", name);
          if (!strcmp(type, "part") && pk[0] && npar < 64) snprintf(parent[npar++], 64, "%s", pk);
      } }
    char *sp = 0;
    for (char *line = strtok_r(out, "\n", &sp); line && ndrives < 24; line = strtok_r(0, "\n", &sp)) {
        char name[64], pk[64], type[16], fs[24], sz[16], lab[80], mp[400];
        lsblk_val(line, "NAME", name, sizeof name); lsblk_val(line, "PKNAME", pk, sizeof pk); lsblk_val(line, "TYPE", type, sizeof type);
        lsblk_val(line, "FSTYPE", fs, sizeof fs); lsblk_val(line, "SIZE", sz, sizeof sz);
        lsblk_val(line, "LABEL", lab, sizeof lab); lsblk_val(line, "MOUNTPOINT", mp, sizeof mp);
        if (!fs[0] || !strcmp(fs, "swap") || !strcmp(fs, "iso9660") || !strcmp(fs, "squashfs")) continue;
        const char *disk = !strcmp(type, "part") ? pk : !strcmp(type, "disk") ? name : 0;
        if (!disk) continue;
        int is_usb = 0; for (int i = 0; i < nusb; i++) if (!strcmp(usb[i], disk)) is_usb = 1;
        if (!is_usb) continue;
        if (!strcmp(type, "disk")) { int has = 0; for (int i = 0; i < npar; i++) if (!strcmp(parent[i], name)) has = 1; if (has) continue; }
        if (!strcmp(mp, "/") || !strncmp(mp, "/cdrom", 6) || !strncmp(mp, "/boot", 5) || !strncmp(mp, "/run/", 5)) continue;
        Drive *d = &drives[ndrives++]; memset(d, 0, sizeof *d); d->kind = 1;
        snprintf(d->dev, sizeof d->dev, "%s", name); snprintf(d->fstype, sizeof d->fstype, "%s", fs);
        snprintf(d->size, sizeof d->size, "%s", sz); snprintf(d->mnt, sizeof d->mnt, "%s", mp);
        char tmp[80]; l1(tmp, sizeof tmp, lab[0] ? lab : "USB drive"); snprintf(d->label, sizeof d->label, "%s", tmp);
    }
}
static int drive_mount(Drive *d) {
    if (d->mnt[0]) return 0;
    char name[80]; size_t o = 0;
    for (const char *p = d->label; *p && o + 1 < sizeof name; p++) name[o++] = isalnum((unsigned char)*p) || *p == '-' || *p == '_' ? *p : '_';
    name[o] = 0; if (!o || !strcmp(name, "USB_drive")) snprintf(name, sizeof name, "%s", base_name(d->dev));
    char dir[200]; snprintf(dir, sizeof dir, "/media/okos/%s", name);
    const char *fs = d->fstype;
    char opts[80] = "";
    if (!strcmp(fs, "vfat") || !strcmp(fs, "exfat") || !strcmp(fs, "ntfs") || !strcmp(fs, "ntfs3")) snprintf(opts, sizeof opts, "-o uid=%d,gid=%d,umask=022%s", (int)getuid(), (int)getgid(), !strcmp(fs, "vfat") ? ",utf8" : "");
    char qd[300], qv[120], cmd[900];
    shq(qd, sizeof qd, dir); shq(qv, sizeof qv, d->dev);
    snprintf(cmd, sizeof cmd, "sudo -n mkdir -p %s && sudo -n mount %s %s%s %s %s 2>&1", qd, opts, !strcmp(fs, "ntfs") ? "-t ntfs3 " : "", qv, qd, "");
    ui_message("Drives", "Opening the drive...", d->label, MOOD_STATIC, 0, now_s()); present();
    char out[512] = "";
    if (run_sh(cmd, out, sizeof out) != 0) { out[strcspn(out, "\n")] = 0; char m[80]; l1(m, sizeof m, out); oops("Couldn't open that drive.", m); return -1; }
    snprintf(d->mnt, sizeof d->mnt, "%s", dir);
    return 0;
}
static void drive_eject(Drive *d) {
    if (!d->mnt[0]) { sfx(SFX_SELECT); ask("Drives", "It's safe to unplug.", d->label, MOOD_HAPPY, "A:OK"); return; }
    char qd[500], cmd[1200], out[512] = "";
    shq(qd, sizeof qd, d->mnt);
    snprintf(cmd, sizeof cmd, "sync; sudo -n umount %s 2>&1 && sudo -n rmdir %s 2>/dev/null; true", qd, qd);
    ui_message("Drives", "Finishing up...", d->label, MOOD_STATIC, 0, now_s()); present();
    run_sh(cmd, out, sizeof out);
    char chk[1000]; snprintf(chk, sizeof chk, "findmnt -rn %s >/dev/null 2>&1", qd);
    if (run_sh(chk, 0, 0) == 0) { oops("The drive is still busy.", "Close what's using it, then try again."); return; }
    if (!strncmp(cwd, d->mnt, strlen(d->mnt))) snprintf(cwd, sizeof cwd, "%s", home_dir);
    d->mnt[0] = 0;
    {   /* the header's drive icon goes away (in every okOS app) until it's plugged in again */
        char p[96]; snprintf(p, sizeof p, "/tmp/okos-tasks-%d", (int)getuid()); mkdir(p, 0700);
        snprintf(p, sizeof p, "/tmp/okos-tasks-%d/ejected", (int)getuid());
        FILE *f = fopen(p, "a"); if (f) { fprintf(f, "%s\n", d->dev); fclose(f); }
    }
    sfx(SFX_DONE); ask("Drives", "It's safe to unplug now.", d->label, MOOD_HAPPY, "A:OK");
}

/* ---------------- actions ---------------- */
static char clip[1100], last_pasted[256]; static int clip_move = 0;
static void do_paste(void) {
    if (!clip[0] || !exists(clip)) { clip[0] = 0; oops("Nothing to paste.", 0); return; }
    char name[256]; free_name(name, sizeof name, cwd, base_name(clip));
    snprintf(last_pasted, sizeof last_pasted, "%s", name);
    char dst[1400]; snprintf(dst, sizeof dst, "%s/%s", cwd, name);
    size_t cl = strlen(clip);
    if (!strncmp(dst, clip, cl) && dst[cl] == '/') { oops("A folder can't go inside itself.", 0); return; }
    char disp[120]; l1(disp, sizeof disp, name);
    if (clip_move && rename(clip, dst) == 0) { clip[0] = 0; sfx(SFX_DONE); return; }
    long long total = tree_size(clip, 0);
    struct statvfs vs;
    if (statvfs(cwd, &vs) == 0 && (long long)vs.f_bavail * vs.f_frsize < total) { char a[24]; human(a, sizeof a, total); char m[80]; snprintf(m, sizeof m, "It needs %s.", a); oops("Not enough space here.", m); return; }
    char *const cp[] = { "cp", "-a", "--", clip, dst, 0 };
    int r = run_busy(clip_move ? "Moving" : "Copying", disp, cp, dst, total);
    if (r != 0) { oops(clip_move ? "Couldn't move that." : "Couldn't copy that.", "(is the drive full or read-only?)"); return; }
    if (clip_move) { char *const rmv[] = { "rm", "-rf", "--", clip, 0 }; run_busy("Moving", "Tidying up...", rmv, 0, 0); clip[0] = 0; }
    sfx(SFX_DONE);
}
static void do_delete(int i) {
    char p[1300]; ent_path(p, sizeof p, i);
    if (in_trash()) {
        if (!ask("Delete for good?", ents[i].disp, "This can't be undone.", MOOD_SAD, "A:Delete  B:Cancel")) return;
        char *const rmv[] = { "rm", "-rf", "--", p, 0 };
        run_busy("Deleting", ents[i].disp, rmv, 0, 0); trash_forget(ents[i].name); sfx(SFX_DONE); return;
    }
    int r = trash_put(p);
    if (r == 0) { sfx(SFX_DONE); return; }
    if (r == 1) {   /* another drive: no trash there */
        if (!ask("Delete for good?", ents[i].disp, "This drive has no trash.", MOOD_SAD, "A:Delete  B:Cancel")) return;
        char *const rmv[] = { "rm", "-rf", "--", p, 0 };
        if (run_busy("Deleting", ents[i].disp, rmv, 0, 0) == 0) sfx(SFX_DONE); else oops("Couldn't delete that.", 0);
        return;
    }
    oops("Couldn't delete that.", strerror(errno));
}
static void do_put_back(int i) {
    char from[1300], to[1100]; ent_path(from, sizeof from, i);
    if (trash_origin(ents[i].name, to, sizeof to) != 0) { oops("Don't know where that came from.", "(move it with Copy/Move instead)"); return; }
    char dir[1100]; snprintf(dir, sizeof dir, "%s", to); char *sl = strrchr(dir, '/'); if (sl) { if (sl == dir) sl[1] = 0; else *sl = 0; }
    if (!is_dir(dir)) { char q[1200], cmd[1300]; shq(q, sizeof q, dir); snprintf(cmd, sizeof cmd, "mkdir -p %s", q); run_sh(cmd, 0, 0); }
    char name[256]; free_name(name, sizeof name, dir, base_name(to));
    char dst[1400]; snprintf(dst, sizeof dst, "%s/%s", dir, name);
    if (rename(from, dst) != 0) { oops("Couldn't put it back.", strerror(errno)); return; }
    trash_forget(ents[i].name);
    char m[120]; pretty_path(m, sizeof m, dir);
    char m2[140]; snprintf(m2, sizeof m2, "is back in %s", m);
    sfx(SFX_DONE); ask("Put back", ents[i].disp, m2, MOOD_HAPPY, "A:OK");
}
static void do_info(int i) {
    char p[1300]; ent_path(p, sizeof p, i);
    struct stat st; if (stat(p, &st) != 0) return;
    static const char *KN[] = { "Folder", "Music", "Video", "Picture", "Text", "File" };
    char sz[32], when[40], where[120], perm[16];
    if (ents[i].dir) { ui_message("Info", "Measuring...", 0, MOOD_STATIC, 0, now_s()); present(); human(sz, sizeof sz, tree_size(p, 0)); }
    else human(sz, sizeof sz, st.st_size);
    struct tm tmv; localtime_r(&st.st_mtime, &tmv); strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tmv);
    pretty_path(where, sizeof where, cwd);
    snprintf(perm, sizeof perm, "%c%c%c", st.st_mode & S_IRUSR ? 'r' : '-', st.st_mode & S_IWUSR ? 'w' : '-', st.st_mode & S_IXUSR ? 'x' : '-');
    const char *keys[] = { "Kind", "Size", "Changed", "In", "You can" };
    char can[40]; snprintf(can, sizeof can, "%s%s%s", st.st_mode & S_IRUSR ? "read " : "", st.st_mode & S_IWUSR ? "write " : "", st.st_mode & S_IXUSR && !ents[i].dir ? "run" : "");
    (void)perm;
    const char *vals[] = { KN[ents[i].kind], sz, when, where, can };
    flush_keys();
    for (;;) {
        ui_info("Info", "", ents[i].disp, 0, keys, vals, 5, "B:Back", now_s()); present();
        SDL_Event e; int out = 0;
        while (SDL_PollEvent(&e)) if (e.type == SDL_KEYDOWN) out = 1; else if (e.type == SDL_QUIT) { g_quit = 1; out = 1; }
        if (out) { sfx(SFX_BACK); break; }
        usleep(30000);
    }
}
static void open_ent(int i, int as_text) {
    char p[1300]; ent_path(p, sizeof p, i);
    if (ents[i].dir) return;
    int k = as_text ? FK_TEXT : ents[i].kind;
    if (!as_text && ext_in(ents[i].name, " cue chd pbp ")) {   /* a PlayStation game: the Games app plays it */
        char dir[600];
        if (find_app("Games", dir, sizeof dir) == 0) {
            char launch[700]; snprintf(launch, sizeof launch, "%s/launch.sh", dir);
            char *const argv[] = { launch, "--play", p, 0 };
            if (run_app(dir, argv, 0) != 127) return;
        }
    }
    if (!as_text && ext_in(ents[i].name, " epub ")) {   /* a book: Books reads it */
        char dir[600];
        if (find_app("Books", dir, sizeof dir) == 0) {
            char launch[700]; snprintf(launch, sizeof launch, "%s/launch.sh", dir);
            char *const argv[] = { launch, p, 0 };
            if (run_app(dir, argv, 0) != 127) return;
        }
    }
    if (k == FK_TEXT) view_text(p);
    else if (k == FK_IMAGE) view_picture(i);
    else if (k == FK_MUSIC) play_music(i);
    else if (k == FK_VIDEO) play_video(p);
    else if (ask("Files", "There's no app for this kind of file.", "Show it as text?", MOOD_WOW, "A:Show  B:Back")) view_text(p);
}

/* ---------------- main screen ---------------- */
static int g_tab = 0, sel = 0, top = 0;
static void go(const char *path, const char *select_name) {
    if (scan(path) != 0) { oops("Couldn't open that folder.", strerror(errno)); scan(cwd); return; }
    if (path != cwd) snprintf(cwd, sizeof cwd, "%s", path);
    sel = 0; top = 0;
    if (select_name) for (int i = 0; i < nents; i++) if (!strcmp(ents[i].name, select_name)) { sel = i; break; }
    cfg_save();
}
static void go_up(void) {
    if (!strcmp(cwd, "/")) { sfx(SFX_ERROR); return; }
    char from[256]; snprintf(from, sizeof from, "%s", base_name(cwd));
    char up[1024]; snprintf(up, sizeof up, "%s", cwd);
    char *sl = strrchr(up, '/'); if (sl == up) up[1] = 0; else if (sl) *sl = 0;
    sfx(SFX_BACK); go(up, from);
}
static void actions(void) {
    const char *items[16]; int act[16], n = 0;
    enum { A_UPDATE, A_OPEN, A_TEXT, A_EDIT, A_COPY, A_MOVE, A_PASTE, A_RENAME, A_DELETE, A_PUTBACK, A_NEWDIR, A_EMPTY, A_HIDDEN, A_INFO };
    int has = nents > 0;
    char pastel[80] = "";
    if (has) {
        if (!ents[sel].dir && !strncmp(ents[sel].name, "okos-update-", 12) && strstr(ents[sel].name, ".tar.gz") && !in_trash()) { items[n] = "Install this okOS update"; act[n++] = A_UPDATE; }
        if (!ents[sel].dir) { items[n] = "Open"; act[n++] = A_OPEN; if (ents[sel].kind != FK_TEXT) { items[n] = "Open as text"; act[n++] = A_TEXT; }
            if (ents[sel].kind == FK_TEXT && !in_trash()) { items[n] = "Edit in Notes"; act[n++] = A_EDIT; } }
        if (in_trash()) { items[n] = "Put back"; act[n++] = A_PUTBACK; }
        items[n] = "Copy"; act[n++] = A_COPY;
        if (!in_trash()) { items[n] = "Move"; act[n++] = A_MOVE; }
    }
    if (clip[0] && !in_trash()) { char b[60]; l1(b, sizeof b, base_name(clip)); snprintf(pastel, sizeof pastel, "Paste \"%.40s\" here", b); items[n] = pastel; act[n++] = A_PASTE; }
    if (has && !in_trash()) { items[n] = "Rename..."; act[n++] = A_RENAME; }
    if (has) { items[n] = in_trash() ? "Delete for good" : "Delete"; act[n++] = A_DELETE; }
    if (!in_trash()) { items[n] = "New folder..."; act[n++] = A_NEWDIR; }
    if (in_trash() && has) { items[n] = "Empty the trash"; act[n++] = A_EMPTY; }
    items[n] = g_hidden ? "Hide hidden files" : "Show hidden files"; act[n++] = A_HIDDEN;
    if (has) { items[n] = "Info"; act[n++] = A_INFO; }
    int c = menu_pick(has ? ents[sel].disp : "This folder", items, n);
    if (c < 0) return;
    char p[1300]; if (has) ent_path(p, sizeof p, sel);
    char keep[256] = ""; if (has) snprintf(keep, sizeof keep, "%s", ents[sel].name);
    switch (act[c]) {
    case A_OPEN: open_ent(sel, 0); break;
    case A_UPDATE:
        if (ask("Install this okOS update?", ents[sel].disp, "Your files and settings stay.", MOOD_WOW, "A:Install  B:Cancel")) {
            char *const up[] = { "sudo", "-n", "okos-update", "install", p, 0 };
            int r = run_busy("okOS update", "Installing...", up, 0, 0);
            if (r == 0) {
                sfx(SFX_DONE); ask("okOS update", "Installed!", "okOS starts fresh now.", MOOD_HAPPY, "A:OK");
                FILE *f = fopen("/tmp/okos-restart-home", "w"); if (f) fclose(f);
                g_quit = 1;
            } else {
                char why[120] = "Something went wrong.";
                FILE *f = fopen("/run/okos-update.status", "r");
                if (f) { char l[200]; while (fgets(l, sizeof l, f)) if (!strncmp(l, "FAIL ", 5)) { l[strcspn(l, "\n")] = 0; snprintf(why, sizeof why, "%s", l + 5); } fclose(f); }
                oops("The update didn't install.", why);
            }
        }
        break;
    case A_TEXT: open_ent(sel, 1); break;
    case A_EDIT: {
        char dir[600]; if (find_app("Notes", dir, sizeof dir)) { oops("Editing needs the Notes app.", 0); break; }
        char launch[700]; snprintf(launch, sizeof launch, "%s/launch.sh", dir);
        char *const argv[] = { launch, p, 0 };
        if (run_app(dir, argv, 0) == 127) oops("Notes didn't start.", 0);
        break; }
    case A_COPY: case A_MOVE: snprintf(clip, sizeof clip, "%s", p); clip_move = act[c] == A_MOVE; sfx(SFX_DONE); break;
    case A_PASTE: last_pasted[0] = 0; do_paste(); snprintf(keep, sizeof keep, "%s", last_pasted); break;
    case A_RENAME: {
        char nm[256]; snprintf(nm, sizeof nm, "%s", ents[sel].name);
        if (keyboard("New name", nm, sizeof nm, "a new name", "RENAME") && nm[0] && strcmp(nm, ents[sel].name)) {
            char dst[1400]; snprintf(dst, sizeof dst, "%s/%s", cwd, nm);
            if (exists(dst)) oops("Something already has that name.", 0);
            else if (rename(p, dst) != 0) oops("Couldn't rename that.", strerror(errno));
            else { sfx(SFX_DONE); snprintf(keep, sizeof keep, "%s", nm); }
        }
        break; }
    case A_DELETE: do_delete(sel); break;
    case A_PUTBACK: do_put_back(sel); break;
    case A_NEWDIR: {
        char nm[256] = "";
        if (keyboard("New folder", nm, sizeof nm, "the folder's name", "MAKE") && nm[0]) {
            char dst[1400]; snprintf(dst, sizeof dst, "%s/%s", cwd, nm);
            if (mkdir(dst, 0755) != 0) oops("Couldn't make that folder.", strerror(errno)); else { sfx(SFX_DONE); snprintf(keep, sizeof keep, "%s", nm); }
        }
        break; }
    case A_EMPTY:
        if (ask("Empty the trash?", "Everything in it goes for good.", 0, MOOD_SAD, "A:Empty  B:Cancel")) {
            char cmd[1600], a[800], b[800]; shq(a, sizeof a, trash_files); shq(b, sizeof b, trash_info);
            snprintf(cmd, sizeof cmd, "rm -rf %s %s && mkdir -p %s %s", a, b, a, b);
            char *const sh[] = { "sh", "-c", cmd, 0 };
            run_busy("Trash", "Emptying...", sh, 0, 0); sfx(SFX_DONE);
        }
        break;
    case A_HIDDEN: g_hidden = !g_hidden; sfx(SFX_TOGGLE); break;
    case A_INFO: do_info(sel); break;
    }
    go(cwd, keep[0] ? keep : 0);
}
static void browse(void) {
    static const char *TABS[2] = { "Files", "Drives" };
    double sel_t = now_s(), drives_t = -10;
    int dsel = 0, dtop = 0;
    URow rows[64]; char side[64][40];
    SDL_EnableKeyRepeat(300, 70);
    go(cwd, 0);
    while (!g_quit) {
        double t = now_s();
        int n, *s, *tp;
        if (g_tab == 1) { if (t - drives_t > 3) { drives_scan(); drives_t = t; } n = ndrives; s = &dsel; tp = &dtop; }
        else { n = nents; s = &sel; tp = &top; }
        if (*s >= n) *s = n ? n - 1 : 0;
        if (*s < *tp) *tp = *s;
        if (*s >= *tp + UVIS) *tp = *s - UVIS + 1;
        memset(rows, 0, sizeof rows);
        int vis = n - *tp < UVIS ? n - *tp : UVIS; if (vis < 0) vis = 0;
        const char *hints, *empty = 0; char badge[120] = "";
        for (int i = 0; i < vis && i < 64; i++) {
            int j = *tp + i;
            if (g_tab == 0) {
                Ent *e = &ents[j];
                rows[i].main = e->disp; rows[i].icon = KIND_ICON[e->kind];
                if (e->dir) side[i][0] = 0; else human(side[i], sizeof side[i], e->size);
                rows[i].side = side[i];
                rows[i].tone = clip[0] && clip_move && !strncmp(clip, cwd, strlen(cwd)) && !strcmp(base_name(clip), e->name) ? 3 : 0;
            } else {
                Drive *d = &drives[j];
                rows[i].main = d->label;
                rows[i].icon = d->kind ? "file-drive" : j == 1 ? "file-trash" : j == 0 ? "file-home" : "file-drive";
                if (d->kind) snprintf(side[i], sizeof side[i], "%s  %s", d->size, d->mnt[0] ? "open" : "");
                else side[i][0] = 0;
                rows[i].side = side[i]; rows[i].tone = d->kind && d->mnt[0] ? 1 : 0;
            }
        }
        if (g_tab == 0) {
            pretty_path(badge, sizeof badge, cwd);
            empty = in_trash() ? "The trash is empty." : "This folder is empty.\nX: New folder";
            hints = "A:Open  B:Up  X:Actions  L/R:Tab";
        } else {
            if (ndrives == 3) snprintf(badge, sizeof badge, "No USB drives");
            else snprintf(badge, sizeof badge, "%d USB drive%s", ndrives - 3, ndrives - 3 == 1 ? "" : "s");
            hints = "A:Open  X:Eject  L/R:Tab  B:Quit";
        }
        char st[40]; status_text(st, sizeof st);
        ui_bg(t);
        ui_header_tabs(TABS, 2, g_tab, st, t);
        ui_list(rows, n, *s, *tp, (int)((t - sel_t) * 1000), t, empty);
        ui_footer_badge(badge); ui_footer(hints);
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            switch (k) {
            case K_UP: if (n) { *s = (*s + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { *s = (*s + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_LEFT: if (n) { *s = *s - UVIS < 0 ? 0 : *s - UVIS; sfx(SFX_MOVE); sel_t = t; } break;
            case K_RIGHT: if (n) { *s = *s + UVIS >= n ? n - 1 : *s + UVIS; sfx(SFX_MOVE); sel_t = t; } break;
            case K_L2: *s = 0; sel_t = t; break;
            case K_R2: *s = n ? n - 1 : 0; sel_t = t; break;
            case K_L1: case K_R1: g_tab = !g_tab; sfx(SFX_TAB); sel_t = t; drives_t = -10; if (!g_tab) { char nm[256] = ""; if (nents && sel < nents) snprintf(nm, sizeof nm, "%s", ents[sel].name); go(cwd, nm[0] ? nm : 0); } break;
            case K_SELECT: next_theme(); break;
            case K_MENU: { int r = ui_app_menu("Files", present); if (r == 1) plat_go_home(); else if (r == 2) { sfx(SFX_BACK); g_quit = 1; } break; }
            case K_B:
                if (g_tab == 0 && strcmp(cwd, "/")) go_up();
                else { sfx(SFX_BACK); g_quit = 1; }
                sel_t = t; break;
            case K_X:
                if (g_tab == 0) { sfx(SFX_SELECT); actions(); }
                else if (n && drives[*s].kind) { sfx(SFX_SELECT); drive_eject(&drives[*s]); drives_t = -10; }
                sel_t = t; break;
            case K_A: case K_START:
                if (!n) break;
                sfx(SFX_SELECT);
                if (g_tab == 0) {
                    if (ents[*s].dir) { char p[1300]; ent_path(p, sizeof p, *s); go(p, 0); }
                    else { int keep = *s; open_ent(*s, 0); char nm[256]; snprintf(nm, sizeof nm, "%s", ents[keep].name); go(cwd, nm); }
                } else {
                    Drive *d = &drives[*s];
                    if (d->kind && drive_mount(d) != 0) break;
                    if (!d->kind && *s == 1) { mkdir(trash_files, 0700); }
                    char p[1024]; snprintf(p, sizeof p, "%s", d->mnt);
                    g_tab = 0; go(p, 0);
                }
                SDL_EnableKeyRepeat(300, 70);
                sel_t = now_s(); break;
            }
        }
        usleep(1000000 / 20);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: files <app_dir> [folder]\n"); return 2; }
    snprintf(appdir, sizeof appdir, "%s", argv[1]);
    const char *h = getenv("HOME"); snprintf(home_dir, sizeof home_dir, "%s", h && *h ? h : "/");
    char cfgd[600]; snprintf(cfgd, sizeof cfgd, "%s/.config/okos", home_dir); mkdir(cfgd, 0755);
    snprintf(cfg_path, sizeof cfg_path, "%s/files.txt", cfgd);
    char tr[600]; snprintf(tr, sizeof tr, "%s/.local", home_dir); mkdir(tr, 0755);
    snprintf(tr, sizeof tr, "%s/.local/share", home_dir); mkdir(tr, 0755);
    snprintf(tr, sizeof tr, "%s/.local/share/Trash", home_dir); mkdir(tr, 0700);
    snprintf(trash_files, sizeof trash_files, "%s/files", tr); mkdir(trash_files, 0700);
    snprintf(trash_info, sizeof trash_info, "%s/info", tr); mkdir(trash_info, 0700);
    snprintf(cwd, sizeof cwd, "%s", home_dir);
    cfg_load();
    if (argc > 2 && is_dir(argv[2])) snprintf(cwd, sizeof cwd, "%s", argv[2]);
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    signal(SIGPIPE, SIG_IGN);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    sound_up();
    browse();
    cfg_save();
    sound_down();
    SDL_Quit();
    return 0;
}
