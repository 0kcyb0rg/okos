/* Games for okOS - every game in one list: PlayStation discs and Linux games side by side.
   Pick one and it plays: the right emulator is built in (libretro cores loaded straight into this
   program, no emulator menus). Leaving a game remembers exactly where you were; next time it carries on.

   Where games come from:
     ~/Games (any folders inside), and a "Games"/"roms" folder... anywhere on a USB drive
     PlayStation: .cue .chd .pbp .m3u (and .bin .iso .img .exe inside a folder called psx/ps1/playstation)
     Linux games: a folder with launch.sh in it, or an installed program whose .desktop says it's a game
   PlayStation BIOS files (optional, better compatibility): ~/Games/bios
   Saves: ~/Games/saves/<system>/ (memory cards .srm, resume points .state)

   Usage: games <app_dir> [--play <file>]   (Files uses --play) */
#include "sys_linux.h"
#include "ui.h"
#include "libretro.h"
#include <dlfcn.h>

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], home_dir[512], games_dir[600], cfg_dir[600];
static int g_theme = 1, g_quit = 0;
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void present(void) {
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}
static void flush_keys(void) { SDL_Event e; while (SDL_PollEvent(&e)) {} }
static void mkdirs(const char *path) {
    char p[1100]; snprintf(p, sizeof p, "%s", path);
    for (char *q = p + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(p, 0755); *q = '/'; }
    mkdir(p, 0755);
}

/* ---------------- sound: menu sounds, or the game's sound through a ring buffer ---------------- */
enum { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_TOGGLE, SFX_ERROR, SFX_N };
static const char *SFXN[SFX_N] = { "move", "select", "back", "tab", "toggle", "error" };
static int16_t *sfx_d[SFX_N]; static int sfx_n[SFX_N], audio_ok = 0;
static struct { const int16_t *d; int n, p; } voice[3];
#define RING 16384   /* stereo frames */
static int16_t ring[RING * 2];
static volatile int ring_r, ring_w;   /* the game writes, the sound thread reads */
static volatile int emu_audio = 0, emu_mute = 0;
static int ring_fill(void) { return (ring_w - ring_r + RING) % RING; }
static void mix_cb(void *u, Uint8 *out, int len) {
    (void)u; int16_t *o = (int16_t *)out; int n = len / 4;
    if (emu_audio) {
        int i = 0, r = ring_r, w = __atomic_load_n(&ring_w, __ATOMIC_ACQUIRE);
        for (; i < n && r != w; i++) { o[2 * i] = ring[2 * r]; o[2 * i + 1] = ring[2 * r + 1]; r = (r + 1) % RING; }
        __atomic_store_n(&ring_r, r, __ATOMIC_RELEASE);
        for (; i < n; i++) o[2 * i] = o[2 * i + 1] = 0;
        if (emu_mute) memset(out, 0, (size_t)len);
        return;
    }
    for (int i = 0; i < n; i++) {
        int l = 0; for (int v = 0; v < 3; v++) if (voice[v].p < voice[v].n) l += voice[v].d[voice[v].p++] * 100 >> 8;
        o[2 * i] = o[2 * i + 1] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
    }
}
static void sfx(int id) {
    if (!audio_ok || !sfx_d[id] || emu_audio) return;
    SDL_LockAudio();
    int v = 0; for (int i = 0; i < 3; i++) if (voice[i].p >= voice[i].n) { v = i; break; }
    voice[v].d = sfx_d[id]; voice[v].n = sfx_n[id]; voice[v].p = 0;
    SDL_UnlockAudio();
}
static void sound_up(void) {
    for (int i = 0; i < SFX_N && !sfx_d[i]; i++) {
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
static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static const char *ext_of(const char *p) { const char *b = base_name(p), *d = strrchr(b, '.'); return d ? d + 1 : ""; }
static int word_in(const char *word, const char *list) {   /* "cue" in "cue chd pbp" (any case) */
    size_t n = strlen(word); if (!n) return 0;
    for (const char *p = list; *p; ) {
        while (*p == ' ') p++;
        const char *e = p; while (*e && *e != ' ') e++;
        if ((size_t)(e - p) == n && !strncasecmp(p, word, n)) return 1;
        p = e;
    }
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
            if (k == K_A || k == K_START) { sfx(SFX_SELECT); return 1; }
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); return 0; }
        }
        usleep(30000);
    }
}
static int menu_pick(const char *title, const char *const *items, int n, int sel) {
    uint32_t *saved = malloc((size_t)W * H * 4);
    if (saved) memcpy(saved, back, (size_t)W * H * 4);
    SDL_EnableKeyRepeat(300, 80); flush_keys();
    for (;;) {
        if (saved) memcpy(back, saved, (size_t)W * H * 4);
        ui_menu(title, items, n, sel, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { free(saved); return -2; }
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

/* ---------------- systems ---------------- */
typedef struct {
    const char *id, *name, *tab, *core;
    const char *exts;          /* files that are always this system's games */
    const char *folder_exts;   /* ...and these too, when they sit in one of the folders below */
    const char *folders;       /* folder names that mean this system */
    const char *icon;
} Sys;
static const Sys SYS[] = {
    { "psx", "PlayStation", "PS1", "pcsx_rearmed", "cue chd pbp m3u", "bin iso img exe", "psx ps1 psone playstation ps", "game-psx" },
};
#define NSYS (int)(sizeof SYS / sizeof SYS[0])
#define SYS_LINUX NSYS   /* the "system" of Linux games */

/* ---------------- the game list ---------------- */
typedef struct { char name[128], path[1024], cmd[1024], dir[1024]; int sys; long played; } Game;
static Game *games; static int ngames, capgames;
static Game *add_game(void) {
    if (ngames == capgames) { capgames = capgames ? capgames * 2 : 64; games = realloc(games, sizeof(Game) * (size_t)capgames); }
    Game *g = &games[ngames++]; memset(g, 0, sizeof *g); return g;
}
/* "Crash Bandicoot (USA) [!].cue" -> "Crash Bandicoot"; "(Disc 2)" stays */
static void clean_title(char *dst, size_t cap, const char *file) {
    char raw[256]; snprintf(raw, sizeof raw, "%s", base_name(file));
    char *dot = strrchr(raw, '.'); if (dot && dot != raw) *dot = 0;
    size_t o = 0; int depth = 0;
    for (const char *p = raw; *p && o + 1 < cap; p++) {
        if ((*p == '(' || *p == '[') && strncasecmp(p, "(Disc", 5)) { depth++; continue; }
        if (depth && (*p == ')' || *p == ']')) { depth--; continue; }
        if (depth) continue;
        char c = *p == '_' ? ' ' : *p;
        if (c == ' ' && (o == 0 || dst[o - 1] == ' ')) continue;
        dst[o++] = c;
    }
    while (o && dst[o - 1] == ' ') o--;
    dst[o] = 0;
    if (!o) { snprintf(dst, cap, "%s", raw); }
}
static int folder_sys(const char *name) {
    for (int s = 0; s < NSYS; s++) if (word_in(name, SYS[s].folders)) return s;
    return -1;
}
static void scan_dir(const char *dir, int depth, int hint) {
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[1024]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st; if (stat(p, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!strcasecmp(e->d_name, "bios") || !strcasecmp(e->d_name, "saves") || !strcasecmp(e->d_name, "states")) continue;
            char l[1100]; snprintf(l, sizeof l, "%s/launch.sh", p);
            if (access(l, F_OK) == 0) {   /* a Linux game in a folder */
                Game *g = add_game(); g->sys = SYS_LINUX;
                snprintf(g->name, sizeof g->name, "%s", e->d_name);
                for (char *q = g->name; *q; q++) if (*q == '_') *q = ' ';
                snprintf(g->path, sizeof g->path, "%s", l);
                snprintf(g->cmd, sizeof g->cmd, "sh ./launch.sh");
                snprintf(g->dir, sizeof g->dir, "%s", p);
                continue;
            }
            if (depth < 4) { int fs = folder_sys(e->d_name); scan_dir(p, depth + 1, fs >= 0 ? fs : hint); }
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        const char *x = ext_of(e->d_name);
        int sys = -1;
        for (int s = 0; s < NSYS && sys < 0; s++) if (word_in(x, SYS[s].exts)) sys = s;
        if (sys < 0 && hint >= 0 && word_in(x, SYS[hint].folder_exts)) sys = hint;
        if (sys < 0) continue;
        if (!strcasecmp(x, "exe") && st.st_size > 2 * 1024 * 1024) continue;   /* a PlayStation program is small; this is something else */
        Game *g = add_game(); g->sys = sys;
        clean_title(g->name, sizeof g->name, e->d_name);
        snprintf(g->path, sizeof g->path, "%s", p);
        snprintf(g->dir, sizeof g->dir, "%s", dir);
    }
    closedir(d);
}
/* files a .cue or .m3u points at are parts of another game: hide them */
static int referenced(const char *path) {
    char dir[1024]; snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/'); if (!sl) return 0; *sl = 0;
    const char *me = base_name(path);
    for (int i = 0; i < ngames; i++) {
        const char *x = ext_of(games[i].path);
        if (strcasecmp(x, "cue") && strcasecmp(x, "m3u")) continue;
        if (!strcmp(games[i].path, path) || strcmp(games[i].dir, dir)) continue;
        FILE *f = fopen(games[i].path, "r"); if (!f) continue;
        char line[1200]; int hit = 0;
        while (!hit && fgets(line, sizeof line, f)) {
            char *s = line; while (*s == ' ' || *s == '\t') s++;
            char name[1024] = "";
            if (!strcasecmp(x, "cue")) {
                if (strncasecmp(s, "FILE", 4)) continue;
                char *q1 = strchr(s, '"'), *q2 = q1 ? strchr(q1 + 1, '"') : 0;
                if (q1 && q2) { snprintf(name, sizeof name, "%.*s", (int)(q2 - q1 - 1), q1 + 1); }
                else { sscanf(s + 4, " %1023s", name); }
            } else {
                if (*s == '#') continue;
                snprintf(name, sizeof name, "%s", s);
                name[strcspn(name, "\r\n")] = 0;
            }
            if (name[0] && !strcmp(base_name(name), me)) hit = 1;
        }
        fclose(f);
        if (hit) return 1;
    }
    /* a .bin with a .cue of the same name */
    if (!strcasecmp(ext_of(path), "bin")) {
        char c[1100]; snprintf(c, sizeof c, "%s", path); strcpy(c + strlen(c) - 3, "cue");
        if (access(c, F_OK) == 0) return 1;
        strcpy(c + strlen(c) - 3, "CUE"); if (access(c, F_OK) == 0) return 1;
    }
    return 0;
}
static void scan_desktop(const char *dir) {
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n < 9 || strcmp(e->d_name + n - 8, ".desktop")) continue;
        char p[1024]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        FILE *f = fopen(p, "r"); if (!f) continue;
        char line[1200], name[128] = "", exec[1024] = "", cats[512] = ""; int in = 0, hide = 0;
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] == '[') { in = !strcmp(line, "[Desktop Entry]"); continue; }
            if (!in) continue;
            if (!strncmp(line, "Name=", 5) && !name[0]) snprintf(name, sizeof name, "%s", line + 5);
            else if (!strncmp(line, "Exec=", 5)) snprintf(exec, sizeof exec, "%s", line + 5);
            else if (!strncmp(line, "Categories=", 11)) snprintf(cats, sizeof cats, "%s", line + 11);
            else if (!strcmp(line, "NoDisplay=true") || !strcmp(line, "Hidden=true") || !strcmp(line, "Terminal=true")) hide = 1;
        }
        fclose(f);
        if (hide || !name[0] || !exec[0] || !strstr(cats, "Game")) continue;
        /* drop %f %U ... field codes */
        char clean[1024]; size_t o = 0;
        for (const char *q = exec; *q && o + 1 < sizeof clean; q++) {
            if (*q == '%' && q[1]) { q++; continue; }
            clean[o++] = *q;
        }
        clean[o] = 0;
        Game *g = add_game(); g->sys = SYS_LINUX;
        snprintf(g->name, sizeof g->name, "%s", name);
        snprintf(g->path, sizeof g->path, "%s", p);
        snprintf(g->cmd, sizeof g->cmd, "%s", clean);
        snprintf(g->dir, sizeof g->dir, "%s", home_dir);
    }
    closedir(d);
}
/* last played: ~/.config/okos/games-played, "<time> <path>" lines */
static void played_load(void) {
    char p[700]; snprintf(p, sizeof p, "%s/games-played", cfg_dir);
    FILE *f = fopen(p, "r"); if (!f) return;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *sp = strchr(line, ' '); if (!sp) continue; *sp = 0;
        for (int i = 0; i < ngames; i++) if (!strcmp(games[i].path, sp + 1)) games[i].played = atol(line);
    }
    fclose(f);
}
static void played_mark(Game *g) {
    g->played = (long)time(0);
    char p[700], tmp[720]; snprintf(p, sizeof p, "%s/games-played", cfg_dir); snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *in = fopen(p, "r"), *out = fopen(tmp, "w"); if (!out) { if (in) fclose(in); return; }
    fprintf(out, "%ld %s\n", g->played, g->path);
    char line[1200]; int n = 0;
    while (in && fgets(line, sizeof line, in) && n < 500) {
        char *sp = strchr(line, ' ');
        if (sp) { char q[1100]; snprintf(q, sizeof q, "%s", sp + 1); q[strcspn(q, "\n")] = 0; if (!strcmp(q, g->path)) continue; }
        fputs(line, out); n++;
    }
    if (in) fclose(in);
    fclose(out); rename(tmp, p);
}
static int game_cmp(const void *a, const void *b) { return strcasecmp(((const Game *)a)->name, ((const Game *)b)->name); }
static void games_scan(void) {
    ngames = 0;
    scan_dir(games_dir, 0, -1);
    { char p[700]; snprintf(p, sizeof p, "%s/demos", appdir); scan_dir(p, 1, 0); }   /* the pad test that comes with okOS */
    const char *user = getenv("USER"); if (!user) user = "okos";
    const char *roots[2] = { "/media", "/run/media" };
    for (int r = 0; r < 2; r++) {   /* USB drives: their Games/roms/<system> folders */
        char m[300]; snprintf(m, sizeof m, "%s/%s", roots[r], user);
        DIR *d = opendir(m); if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char p[700]; snprintf(p, sizeof p, "%s/%s", m, e->d_name);
            DIR *d2 = opendir(p); if (!d2) continue;
            struct dirent *e2;
            while ((e2 = readdir(d2))) {
                int fs = folder_sys(e2->d_name);
                if (fs < 0 && strcasecmp(e2->d_name, "Games") && strcasecmp(e2->d_name, "roms")) continue;
                char q[1000]; snprintf(q, sizeof q, "%s/%s", p, e2->d_name);
                scan_dir(q, 1, fs);
            }
            closedir(d2);
        }
        closedir(d);
    }
    scan_desktop("/usr/share/applications");
    char p[700]; snprintf(p, sizeof p, "%s/.local/share/applications", home_dir); scan_desktop(p);
    /* hide disc parts */
    int o = 0;
    for (int i = 0; i < ngames; i++) {
        if (games[i].sys < NSYS && referenced(games[i].path)) continue;
        games[o++] = games[i];
    }
    ngames = o;
    qsort(games, (size_t)ngames, sizeof(Game), game_cmp);
    played_load();
}

/* ======================= the player: a small libretro frontend ======================= */
static struct {
    void *h;
    void (*init)(void); void (*deinit)(void);
    void (*get_system_info)(struct retro_system_info *); void (*get_system_av_info)(struct retro_system_av_info *);
    void (*set_environment)(retro_environment_t); void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t); void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t); void (*set_input_state)(retro_input_state_t);
    void (*set_controller_port_device)(unsigned, unsigned);
    void (*reset)(void); void (*run)(void);
    size_t (*serialize_size)(void); bool (*serialize)(void *, size_t); bool (*unserialize)(const void *, size_t);
    bool (*load_game)(const struct retro_game_info *); void (*unload_game)(void);
    void *(*get_memory_data)(unsigned); size_t (*get_memory_size)(unsigned);
} C;
static char bios_dir[700], save_dir[800], core_name[64];
static enum retro_pixel_format pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
static struct retro_system_av_info av;
static retro_audio_buffer_status_callback_t audio_status_cb;
static struct retro_disk_control_callback disk;
static int have_disk;
/* the newest picture, as the core gave it */
static uint8_t *raw; static size_t raw_cap; static unsigned raw_w, raw_h; static size_t raw_pitch; static int raw_new;
static uint32_t lut565[65536];
static int borders = 2;   /* clear the bars round the picture for this many frames (two screen buffers) */
static int held_mask;     /* RETRO_DEVICE_ID_JOYPAD_* bits */
static char msg_text[200]; static double msg_until;
static double rate_step = 1.0, rate_pos = 0;   /* resampling when the core's rate isn't 44.1 kHz */

/* core options: the core's defaults, overridden by cores/<core>.opt and ~/.config/okos/games/<core>.opt */
typedef struct { char key[96], val[96]; } Opt;
static Opt opts[256]; static int nopts;
static void opt_set(const char *k, const char *v) {
    for (int i = 0; i < nopts; i++) if (!strcmp(opts[i].key, k)) { snprintf(opts[i].val, sizeof opts[i].val, "%s", v); return; }
    if (nopts < 256) { snprintf(opts[nopts].key, sizeof opts[0].key, "%s", k); snprintf(opts[nopts].val, sizeof opts[0].val, "%s", v); nopts++; }
}
static const char *opt_get(const char *k) { for (int i = 0; i < nopts; i++) if (!strcmp(opts[i].key, k)) return opts[i].val; return 0; }
static int overrides_n; static Opt overrides[64];
static void opt_file(const char *path) {
    FILE *f = fopen(path, "r"); if (!f) return;
    char line[300];
    while (fgets(line, sizeof line, f) && overrides_n < 64) {
        if (line[0] == '#') continue;
        char *eq = strchr(line, '='); if (!eq) continue;
        *eq = 0; char *k = line, *v = eq + 1;
        while (*k == ' ') k++; char *ke = k + strlen(k); while (ke > k && ke[-1] == ' ') *--ke = 0;
        while (*v == ' ' || *v == '"') v++; v[strcspn(v, "\"\r\n")] = 0; char *ve = v + strlen(v); while (ve > v && ve[-1] == ' ') *--ve = 0;
        snprintf(overrides[overrides_n].key, sizeof overrides[0].key, "%s", k);
        snprintf(overrides[overrides_n].val, sizeof overrides[0].val, "%s", v); overrides_n++;
    }
    fclose(f);
}

static void RETRO_CALLCONV log_cb(enum retro_log_level level, const char *fmt, ...) {
    if (level < RETRO_LOG_INFO) return;
    va_list ap; va_start(ap, fmt); fprintf(stderr, "[%s] ", core_name); vfprintf(stderr, fmt, ap); va_end(ap);
}
static bool env_cb(unsigned cmd, void *data) {
    switch (cmd & ~RETRO_ENVIRONMENT_EXPERIMENTAL) {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **)data = bios_dir; return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = save_dir; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
        if (f != RETRO_PIXEL_FORMAT_RGB565 && f != RETRO_PIXEL_FORMAT_XRGB8888 && f != RETRO_PIXEL_FORMAT_0RGB1555) return false;
        pixfmt = f; return true;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log = log_cb; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES: {   /* "Description; default|other|..." */
        for (const struct retro_variable *v = data; v && v->key; v++) {
            const char *semi = v->value ? strchr(v->value, ';') : 0; if (!semi) continue;
            semi++; while (*semi == ' ') semi++;
            char def[96]; snprintf(def, sizeof def, "%.*s", (int)strcspn(semi, "|"), semi);
            if (!opt_get(v->key)) opt_set(v->key, def);
        }
        for (int i = 0; i < overrides_n; i++) opt_set(overrides[i].key, overrides[i].val);
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        v->value = opt_get(v->key);
        if (!v->value) for (int i = 0; i < overrides_n; i++) if (!strcmp(overrides[i].key, v->key)) v->value = overrides[i].val;
        return v->value != 0;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *(unsigned *)data = 0; return true;   /* plain SET_VARIABLES, please */
    case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK: {
        const struct retro_audio_buffer_status_callback *cb = data;
        audio_status_cb = cb ? cb->callback : 0; return true;
    }
    case RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY: return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: av.geometry = *(const struct retro_game_geometry *)data; borders = 2; return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: av = *(const struct retro_system_av_info *)data; borders = 2;
        rate_step = av.timing.sample_rate > 0 ? av.timing.sample_rate / 44100.0 : 1.0; return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: {
        const struct retro_message *m = data;
        snprintf(msg_text, sizeof msg_text, "%s", m->msg); msg_until = now_s() + (m->frames ? m->frames / 60.0 : 2.0); return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT: {
        const struct retro_message_ext *m = data;
        if (m->target == RETRO_MESSAGE_TARGET_LOG) return true;
        if (strstr(m->msg, "BIOS")) return true;   /* we say it our own way */
        snprintf(msg_text, sizeof msg_text, "%s", m->msg); msg_until = now_s() + (m->duration ? m->duration / 1000.0 : 2.0); return true;
    }
    case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION: *(unsigned *)data = 1; return true;
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE: disk = *(const struct retro_disk_control_callback *)data; have_disk = 1; return true;
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE: {
        const struct retro_disk_control_ext_callback *x = data;
        disk.set_eject_state = x->set_eject_state; disk.get_eject_state = x->get_eject_state;
        disk.get_image_index = x->get_image_index; disk.set_image_index = x->set_image_index;
        disk.get_num_images = x->get_num_images; disk.replace_image_index = x->replace_image_index; disk.add_image_index = x->add_image_index;
        have_disk = 1; return true;
    }
    case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION: *(unsigned *)data = 1; return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE: *(unsigned *)data = RETRO_LANGUAGE_ENGLISH; return true;
    case RETRO_ENVIRONMENT_GET_USERNAME: *(const char **)data = "okOS"; return true;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO: case RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL: case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME: case RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE:
    case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS: case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS: case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
        return true;
    default: return false;
    }
}
static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch) {
    if (!data || !w || !h) return;   /* the same picture again */
    size_t need = (size_t)pitch * h;
    if (need > raw_cap) { raw = realloc(raw, need); raw_cap = need; }
    memcpy(raw, data, need);
    if (w != raw_w || h != raw_h) borders = 2;
    raw_w = w; raw_h = h; raw_pitch = pitch; raw_new = 1;
}
static void ring_put(int16_t l, int16_t r) {
    int w = ring_w, nw = (w + 1) % RING;
    if (nw == __atomic_load_n(&ring_r, __ATOMIC_ACQUIRE)) return;   /* full: drop */
    ring[2 * w] = l; ring[2 * w + 1] = r;
    __atomic_store_n(&ring_w, nw, __ATOMIC_RELEASE);
}
static FILE *wav_dump;   /* OKOS_GAMES_WAV=file: keep the raw sound (for testing) */
static size_t audio_batch_cb(const int16_t *d, size_t frames) {
    if (wav_dump) fwrite(d, 4, frames, wav_dump);
    if (!audio_ok) return frames;
    if (rate_step == 1.0) { for (size_t i = 0; i < frames; i++) ring_put(d[2 * i], d[2 * i + 1]); return frames; }
    for (; rate_pos < frames; rate_pos += rate_step) { size_t i = (size_t)rate_pos; ring_put(d[2 * i], d[2 * i + 1]); }
    rate_pos -= frames;
    return frames;
}
static void audio_cb(int16_t l, int16_t r) { int16_t s[2] = { l, r }; audio_batch_cb(s, 1); }
static void input_poll_cb(void) {}
static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id) {
    (void)index;
    if (port != 0 || (device & RETRO_DEVICE_MASK) != RETRO_DEVICE_JOYPAD) return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)held_mask;
    return (held_mask >> id) & 1;
}
/* okOS buttons -> the controller. Positions match: south (A) is the PlayStation's cross, east (B) circle... */
static int retro_id(int k) {
    switch (k) {
    case K_UP: return RETRO_DEVICE_ID_JOYPAD_UP; case K_DOWN: return RETRO_DEVICE_ID_JOYPAD_DOWN;
    case K_LEFT: return RETRO_DEVICE_ID_JOYPAD_LEFT; case K_RIGHT: return RETRO_DEVICE_ID_JOYPAD_RIGHT;
    case K_A: return RETRO_DEVICE_ID_JOYPAD_B; case K_B: return RETRO_DEVICE_ID_JOYPAD_A;
    case K_X: return RETRO_DEVICE_ID_JOYPAD_Y; case K_Y: return RETRO_DEVICE_ID_JOYPAD_X;
    case K_L1: return RETRO_DEVICE_ID_JOYPAD_L; case K_R1: return RETRO_DEVICE_ID_JOYPAD_R;
    case K_L2: return RETRO_DEVICE_ID_JOYPAD_L2; case K_R2: return RETRO_DEVICE_ID_JOYPAD_R2;
    case K_START: return RETRO_DEVICE_ID_JOYPAD_START; case K_SELECT: return RETRO_DEVICE_ID_JOYPAD_SELECT;
    default: return -1;
    }
}

static int core_open(const char *name) {
    memset(&C, 0, sizeof C);
    char p[800]; snprintf(p, sizeof p, "%s/cores/%s_libretro.so", appdir, name);
    C.h = dlopen(p, RTLD_NOW | RTLD_LOCAL);
    if (!C.h) { fprintf(stderr, "games: %s\n", dlerror()); return -1; }
#define SYM(f, n) if (!(*(void **)&C.f = dlsym(C.h, n))) { fprintf(stderr, "games: %s has no %s\n", p, n); dlclose(C.h); C.h = 0; return -1; }
    SYM(init, "retro_init") SYM(deinit, "retro_deinit") SYM(get_system_info, "retro_get_system_info") SYM(get_system_av_info, "retro_get_system_av_info")
    SYM(set_environment, "retro_set_environment") SYM(set_video_refresh, "retro_set_video_refresh") SYM(set_audio_sample, "retro_set_audio_sample")
    SYM(set_audio_sample_batch, "retro_set_audio_sample_batch") SYM(set_input_poll, "retro_set_input_poll") SYM(set_input_state, "retro_set_input_state")
    SYM(set_controller_port_device, "retro_set_controller_port_device") SYM(reset, "retro_reset") SYM(run, "retro_run")
    SYM(serialize_size, "retro_serialize_size") SYM(serialize, "retro_serialize") SYM(unserialize, "retro_unserialize")
    SYM(load_game, "retro_load_game") SYM(unload_game, "retro_unload_game") SYM(get_memory_data, "retro_get_memory_data") SYM(get_memory_size, "retro_get_memory_size")
#undef SYM
    return 0;
}

/* the picture, scaled to fill the screen's height at the game's shape (nearest pixel) */
static int map_w = -1, map_dw = -1; static int *xmap;
static void draw_game(uint8_t *dst, int dpitch, int dim) {
    if (!raw_w || !raw_h) { for (int y = 0; y < H; y++) memset(dst + (size_t)y * dpitch, 0, (size_t)W * 4); return; }
    double aspect = av.geometry.aspect_ratio > 0 ? av.geometry.aspect_ratio : (double)raw_w / raw_h;
    int dh = H, dw = (int)(dh * aspect + 0.5);
    if (dw > W) { dw = W; dh = (int)(W / aspect + 0.5); }
    int dx = (W - dw) / 2, dy = (H - dh) / 2;
    if (borders > 0 || dim) {
        for (int y = 0; y < H; y++) memset(dst + (size_t)y * dpitch, 0, (size_t)W * 4);
        if (!dim) borders--;
    }
    if ((int)raw_w != map_w || dw != map_dw) {
        xmap = realloc(xmap, sizeof(int) * (size_t)dw);
        for (int x = 0; x < dw; x++) xmap[x] = (int)((long long)x * raw_w / dw);
        map_w = (int)raw_w; map_dw = dw;
    }
    for (int y = 0; y < dh; y++) {
        int sy = (int)((long long)y * raw_h / dh);
        uint32_t *o = (uint32_t *)(dst + (size_t)(dy + y) * dpitch) + dx;
        const uint8_t *row = raw + (size_t)sy * raw_pitch;
        if (pixfmt == RETRO_PIXEL_FORMAT_XRGB8888) {
            const uint32_t *s = (const uint32_t *)row;
            for (int x = 0; x < dw; x++) o[x] = s[xmap[x]];
        } else if (pixfmt == RETRO_PIXEL_FORMAT_RGB565) {
            const uint16_t *s = (const uint16_t *)row;
            for (int x = 0; x < dw; x++) o[x] = lut565[s[xmap[x]]];
        } else {
            const uint16_t *s = (const uint16_t *)row;
            for (int x = 0; x < dw; x++) { uint16_t v = s[xmap[x]]; o[x] = ((v >> 10 & 31) * 255 / 31) << 16 | ((v >> 5 & 31) * 255 / 31) << 8 | (v & 31) * 255 / 31; }
        }
        if (dim) for (int x = 0; x < dw; x++) o[x] = (o[x] >> 2) & 0x3F3F3F;
    }
}

/* saves: memory card (save RAM) and the resume point */
static char st_base[1100];
static int write_file(const char *path, const void *d, size_t n) {
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb"); if (!f) return -1;
    int ok = fwrite(d, 1, n, f) == n; ok &= fclose(f) == 0;
    if (ok) rename(tmp, path); else unlink(tmp);
    return ok ? 0 : -1;
}
static void *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    void *d = sz > 0 ? malloc((size_t)sz) : 0;
    if (d && fread(d, 1, (size_t)sz, f) != (size_t)sz) { free(d); d = 0; }
    fclose(f); *n = d ? (size_t)sz : 0; return d;
}
static uint8_t *sram_last; static size_t sram_last_n;
static void save_sram(int force) {
    void *d = C.get_memory_data(RETRO_MEMORY_SAVE_RAM); size_t n = C.get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (!d || !n) return;
    if (!force && sram_last && sram_last_n == n && !memcmp(sram_last, d, n)) return;
    char p[1200]; snprintf(p, sizeof p, "%s.srm", st_base);
    if (write_file(p, d, n) == 0) { sram_last = realloc(sram_last, n); memcpy(sram_last, d, n); sram_last_n = n; }
}
static void load_sram(void) {
    void *d = C.get_memory_data(RETRO_MEMORY_SAVE_RAM); size_t n = C.get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (!d || !n) return;
    char p[1200]; snprintf(p, sizeof p, "%s.srm", st_base);
    size_t got; void *f = read_file(p, &got);
    if (f && got == n) memcpy(d, f, n);
    free(f);
    sram_last = realloc(sram_last, n); memcpy(sram_last, d, n); sram_last_n = n;
}
static void save_state(void) {
    size_t n = C.serialize_size(); if (!n) return;
    void *d = malloc(n);
    if (d && C.serialize(d, n)) { char p[1200]; snprintf(p, sizeof p, "%s.state", st_base); write_file(p, d, n); }
    free(d);
}
static int load_state(void) {
    char p[1200]; snprintf(p, sizeof p, "%s.state", st_base);
    size_t n; void *d = read_file(p, &n); if (!d) return 0;
    int ok = C.unserialize(d, n);
    free(d);
    return ok;
}
static void state_path(const Game *g, char *out, size_t cap) {
    char b[256]; snprintf(b, sizeof b, "%s", base_name(g->path));
    char *dot = strrchr(b, '.'); if (dot && dot != b) *dot = 0;
    snprintf(out, cap, "%s/saves/%s/%s", games_dir, SYS[g->sys].id, b);
}
static int has_state(const Game *g) {
    if (g->sys >= NSYS) return 0;
    char b[1100], p[1200]; state_path(g, b, sizeof b); snprintf(p, sizeof p, "%s.state", b);
    return access(p, F_OK) == 0;
}

static void show_controls(void) {
    static const char *K[] = { "D-pad", "Cross / Circle", "Square / Triangle", "L1 / R1", "L2 / R2", "Start / Select", "Menu", "Home screen" };
    static const char *V[] = { "Arrows (or a gamepad)", "Z (or Space) / X", "A / S", "Q / W", "E / R", "Enter / Right Shift", "Esc, or Select+Start on a pad", "Windows key, or the pad's home button" };
    flush_keys();
    for (;;) {
        ui_info("Controls", "", "Keyboard keys for the controller", plat_pads() ? "A gamepad works as it is" : "Gamepads work too: just plug one in", K, V, 8, "B:Back", now_s());
        present();
        SDL_Event e; int done = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) done = 1;
            if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == K_B || e.key.keysym.sym == K_A || e.key.keysym.sym == K_MENU)) done = 1;
        }
        if (done) { sfx(SFX_BACK); return; }
        usleep(30000);
    }
}

/* in-game menu: returns 1 to quit the game */
static int pause_menu(const Game *g) {
    emu_mute = 1;
    save_sram(0);
    plat_text_mode(0);
    int sel = 0;
    for (;;) {
        draw_game((uint8_t *)back, W * 4, 1);
        const char *items[6]; int act[6], n = 0;
        items[n] = "Resume"; act[n++] = 0;
        items[n] = "Start over"; act[n++] = 1;
        char disc[40] = "";
        if (have_disk && disk.get_num_images && disk.get_num_images() > 1) {
            snprintf(disc, sizeof disc, "Change disc (%u of %u)", disk.get_image_index() + 1, disk.get_num_images());
            items[n] = disc; act[n++] = 2;
        }
        items[n] = "Controls"; act[n++] = 3;
        items[n] = "Home screen"; act[n++] = 4;
        items[n] = "Save and quit"; act[n++] = 5;
        emu_audio = 0; int r = menu_pick(g->name, items, n, sel); emu_audio = 1;
        if (r == -2) { g_quit = 1; r = n - 1; }
        if (r < 0) break;
        sel = r;
        if (act[r] == 0) break;
        if (act[r] == 1) {
            if (ask("Start over?", "Go back to the very beginning.", "Memory card saves stay.", MOOD_WOW, "A:Start over  B:Cancel")) { C.reset(); break; }
            continue;
        }
        if (act[r] == 2) {
            unsigned cur = disk.get_image_index(), nimg = disk.get_num_images();
            disk.set_eject_state(true); disk.set_image_index((cur + 1) % nimg); disk.set_eject_state(false);
            snprintf(msg_text, sizeof msg_text, "Disc %u in", (cur + 1) % nimg + 1); msg_until = now_s() + 2;
            break;
        }
        if (act[r] == 3) { show_controls(); continue; }
        if (act[r] == 4) { save_state(); plat_go_home(); break; }
        if (act[r] == 5) { plat_text_mode(4); emu_mute = 0; return 1; }
    }
    flush_keys(); held_mask = 0; borders = 2;
    plat_text_mode(4); SDL_EnableKeyRepeat(0, 0);
    emu_mute = 0;
    return 0;
}

static void say_error(const char *l1, const char *l2) { sfx(SFX_ERROR); ask("Games", l1, l2, MOOD_SAD, "A:OK"); }

static void play_rom(Game *g) {
    const Sys *s = &SYS[g->sys];
    snprintf(core_name, sizeof core_name, "%s", s->core);
    snprintf(bios_dir, sizeof bios_dir, "%s/bios", games_dir); mkdirs(bios_dir);
    snprintf(save_dir, sizeof save_dir, "%s/saves/%s", games_dir, s->id); mkdirs(save_dir);
    state_path(g, st_base, sizeof st_base);
    nopts = 0; overrides_n = 0;
    char p[900];
    snprintf(p, sizeof p, "%s/cores/%s.opt", appdir, s->core); opt_file(p);
    snprintf(p, sizeof p, "%s/games/%s.opt", cfg_dir, s->core); opt_file(p);
    if (core_open(s->core) != 0) { say_error("The emulator didn't load.", "Try updating okOS."); return; }
    memset(&av, 0, sizeof av); memset(&disk, 0, sizeof disk); have_disk = 0; audio_status_cb = 0;
    pixfmt = RETRO_PIXEL_FORMAT_0RGB1555; raw_w = raw_h = 0; rate_step = 1.0; rate_pos = 0;
    C.set_environment(env_cb);
    C.init();
    C.set_video_refresh(video_cb); C.set_audio_sample(audio_cb); C.set_audio_sample_batch(audio_batch_cb);
    C.set_input_poll(input_poll_cb); C.set_input_state(input_state_cb);
    struct retro_game_info gi = { .path = g->path, .data = 0, .size = 0, .meta = 0 };
    /* a loading card while the disc opens */
    ui_message(g->name, "Loading...", "", MOOD_STATIC, "", now_s()); present();
    if (!C.load_game(&gi)) {
        C.deinit(); dlclose(C.h); C.h = 0;
        say_error("This game didn't start.", "The file may be incomplete, or need its .bin files next to it.");
        return;
    }
    C.get_system_av_info(&av);
    rate_step = av.timing.sample_rate > 0 ? av.timing.sample_rate / 44100.0 : 1.0;
    C.set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    load_sram();
    played_mark(g);
    {   /* last played, for the list's starting place */
        char lp[700]; snprintf(lp, sizeof lp, "%s/games-last", cfg_dir);
        FILE *f = fopen(lp, "w"); if (f) { fprintf(f, "%s\n", g->path); fclose(f); }
    }
    int resumed = 0;
    char sp[1200]; snprintf(sp, sizeof sp, "%s.state", st_base);
    if (access(sp, F_OK) == 0) {
        C.run();   /* cores settle on their first frame; a state goes in after it */
        resumed = load_state();
    }
    if (resumed) { snprintf(msg_text, sizeof msg_text, "Carrying on where you left off"); msg_until = now_s() + 2.5; }
    else if (!plat_pads()) { snprintf(msg_text, sizeof msg_text, "Esc: menu and controls"); msg_until = now_s() + 3; }
    else { snprintf(msg_text, sizeof msg_text, "Select+Start: menu"); msg_until = now_s() + 3; }

    { const char *wd = getenv("OKOS_GAMES_WAV"); if (wd) wav_dump = fopen(wd, "wb"); }
    ring_r = ring_w = 0; emu_audio = 1; emu_mute = 0;
    plat_text_mode(4); SDL_EnableKeyRepeat(0, 0); flush_keys();
    held_mask = 0; borders = 2;
    double fps = av.timing.fps > 1 ? av.timing.fps : 60, clock_t0 = now_s(); long frames_run = 0;
    int target = 44100 * 6 / 100;   /* keep about 60 ms of sound ready */
    int was_bg = 0, quit = 0; double last_sram = now_s();
    while (!quit && !g_quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { quit = 1; break; }
            if (e.type != SDL_KEYDOWN && e.type != SDL_KEYUP) continue;
            int k = e.key.keysym.sym, down = e.type == SDL_KEYDOWN;
            if (k == K_MENU && down) { if (pause_menu(g)) quit = 1; clock_t0 = now_s(); frames_run = 0; continue; }
            int id = retro_id(k); if (id < 0) continue;
            if (down) held_mask |= 1 << id; else held_mask &= ~(1 << id);
            int both = (1 << RETRO_DEVICE_ID_JOYPAD_SELECT) | (1 << RETRO_DEVICE_ID_JOYPAD_START);
            if (down && (held_mask & both) == both) { held_mask = 0; if (pause_menu(g)) quit = 1; clock_t0 = now_s(); frames_run = 0; }
        }
        if (quit || g_quit) break;
        if (plat_background()) {   /* home screen on top: hold still, quietly */
            if (!was_bg) { was_bg = 1; emu_mute = 1; held_mask = 0; save_sram(0); save_state(); }
            SDL_Flip(scr);
            continue;
        }
        if (was_bg) { was_bg = 0; emu_mute = 0; borders = 2; ring_r = ring_w = 0; clock_t0 = now_s(); frames_run = 0; flush_keys(); }
        /* run as many frames as the sound needs (or the clock, with no sound card) */
        int runs = 0;
        for (;;) {
            int need;
            if (audio_ok) need = ring_fill() < target;
            else need = frames_run < (long)((now_s() - clock_t0) * fps);
            if (!need || runs >= 3) break;
            if (audio_status_cb && audio_ok) { int f = ring_fill(); audio_status_cb(true, (unsigned)(f * 100 / (target * 2) > 100 ? 100 : f * 100 / (target * 2)), f < target / 3); }
            C.run(); runs++; frames_run++;
        }
        if (!audio_ok && runs == 3) { clock_t0 = now_s(); frames_run = 0; }   /* too slow: don't try to catch up forever */
        double t = now_s();
        if (t < msg_until) {
            draw_game((uint8_t *)back, W * 4, 0);
            ui_toast(msg_text);
            borders = 2; present();
        } else {
            SDL_LockSurface(scr); draw_game(scr->pixels, scr->pitch, 0); SDL_UnlockSurface(scr);
            SDL_Flip(scr);
        }
        if (t - last_sram > 30) { save_sram(0); last_sram = t; }
    }
    if (wav_dump) { fclose(wav_dump); wav_dump = 0; }
    /* leaving: keep the card and the place */
    save_sram(0); save_state();
    emu_audio = 0; emu_mute = 0;
    C.unload_game(); C.deinit(); dlclose(C.h); C.h = 0;
    free(sram_last); sram_last = 0; sram_last_n = 0;
    plat_text_mode(0); SDL_EnableKeyRepeat(300, 70); flush_keys();
}

static void play_linux(Game *g) {
    played_mark(g);
    ui_message(g->name, "Starting...", "", MOOD_STATIC, "", now_s()); present();
    if (audio_ok) { SDL_CloseAudio(); audio_ok = 0; }
    plat_suspend();
    pid_t pid = fork();
    if (pid == 0) {
        if (chdir(g->dir)) {}
        setenv("SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS", "0", 1);
        /* cage: a one-window Wayland screen (with Xwayland for X11 games); -s lets Ctrl+Alt+F-keys switch away */
        execlp("cage", "cage", "-s", "--", "sh", "-c", g->cmd, (char *)0);
        _exit(127);
    }
    int st = 0; double t0 = now_s();
    if (pid > 0) waitpid(pid, &st, 0);
    plat_resume();
    sound_up();
    flush_keys();
    if (pid < 0 || (WIFEXITED(st) && WEXITSTATUS(st) == 127) || (now_s() - t0 < 2 && WIFEXITED(st) && WEXITSTATUS(st) != 0))
        say_error("That game didn't start.", "Games.log in .local/share has the details.");
}

static void play(Game *g) {
    if (g->sys == SYS_LINUX) play_linux(g); else play_rom(g);
}

/* ======================= the list ======================= */
static void browse(void) {
    const char *tabs[NSYS + 2]; int tabsys[NSYS + 2], ntabs = 0, tab = 0;
    int sel = 0, top = 0; double sel_t = now_s();
    static int *view; int nview = 0;
    URow rows[64]; char side[64][24];
    char last[1100] = "";
    { char lp[700]; snprintf(lp, sizeof lp, "%s/games-last", cfg_dir); FILE *f = fopen(lp, "r"); if (f) { if (fgets(last, sizeof last, f)) last[strcspn(last, "\n")] = 0; fclose(f); } }
    int rescan = 1;
    SDL_EnableKeyRepeat(300, 70);
    while (!g_quit) {
        double t = now_s();
        if (rescan) {
            char keep[1100] = ""; if (nview && sel < nview) snprintf(keep, sizeof keep, "%s", games[view[sel]].path); else snprintf(keep, sizeof keep, "%s", last);
            games_scan();
            view = realloc(view, sizeof(int) * (size_t)(ngames + 1));
            /* tabs: All, each system that has games, Linux */
            int has[NSYS + 1] = { 0 }; for (int i = 0; i < ngames; i++) has[games[i].sys] = 1;
            int cur_sys = tab < ntabs ? tabsys[tab] : -1;
            ntabs = 0; tabs[ntabs] = "All"; tabsys[ntabs++] = -1;
            for (int s = 0; s < NSYS; s++) if (has[s]) { tabs[ntabs] = SYS[s].tab; tabsys[ntabs++] = s; }
            if (has[SYS_LINUX]) { tabs[ntabs] = "Linux"; tabsys[ntabs++] = SYS_LINUX; }
            tab = 0; for (int i = 0; i < ntabs; i++) if (tabsys[i] == cur_sys) tab = i;
            rescan = 0; nview = -1;
            snprintf(last, sizeof last, "%s", keep);
        }
        if (nview < 0) {   /* (re)build what this tab shows */
            nview = 0;
            for (int i = 0; i < ngames; i++) if (tabsys[tab] < 0 || games[i].sys == tabsys[tab]) view[nview++] = i;
            sel = 0;
            for (int i = 0; i < nview; i++) if (last[0] && !strcmp(games[view[i]].path, last)) sel = i;
        }
        int n = nview;
        if (sel >= n) sel = n ? n - 1 : 0;
        if (sel < top) top = sel;
        if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        int vis = n - top < UVIS ? n - top : UVIS; if (vis < 0) vis = 0;
        for (int i = 0; i < vis && i < 64; i++) {
            Game *g = &games[view[top + i]];
            rows[i].main = g->name;
            rows[i].icon = g->sys == SYS_LINUX ? "game-linux" : SYS[g->sys].icon;
            snprintf(side[i], sizeof side[i], "%s", g->sys == SYS_LINUX ? "Linux" : SYS[g->sys].tab);
            rows[i].side = side[i];
        }
        char st[40], badge[60]; status_text(st, sizeof st);
        if (ngames) snprintf(badge, sizeof badge, "%d game%s", n, n == 1 ? "" : "s"); else badge[0] = 0;
        ui_bg(t);
        ui_header_tabs(tabs, ntabs, tab, st, t);
        ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t,
                "No games yet.\nPut them in the Games folder\nin your home folder, or on a USB\ndrive. PlayStation: .cue .chd .pbp");
        ui_footer_badge(badge);
        ui_footer(n ? (ntabs > 1 ? "A:Play  X:Options  L/R:Filter  B:Quit" : "A:Play  X:Options  B:Quit") : "X:Look again  B:Quit");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k & K_SWITCH) continue;
            switch (k) {
            case K_UP: if (n) { sel = (sel + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { sel = (sel + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_LEFT: if (n) { sel = sel - UVIS < 0 ? 0 : sel - UVIS; sfx(SFX_MOVE); sel_t = t; } break;
            case K_RIGHT: if (n) { sel = sel + UVIS >= n ? n - 1 : sel + UVIS; sfx(SFX_MOVE); sel_t = t; } break;
            case K_L2: sel = 0; sel_t = t; break;
            case K_R2: sel = n ? n - 1 : 0; sel_t = t; break;
            case K_L1: case K_R1:
                if (ntabs > 1) {
                    if (n) snprintf(last, sizeof last, "%s", games[view[sel]].path);
                    tab = (tab + (k == K_R1 ? 1 : ntabs - 1)) % ntabs; nview = -1; sfx(SFX_TAB); sel_t = t;
                }
                break;
            case K_SELECT: next_theme(); break;
            case K_B: case K_MENU: sfx(SFX_BACK); g_quit = 1; break;
            case K_X: {
                sfx(SFX_SELECT);
                if (!n) { rescan = 1; break; }
                Game *g = &games[view[sel]];
                const char *items[4]; int act[4], m = 0;
                items[m] = "Play"; act[m++] = 0;
                if (has_state(g)) { items[m] = "Play from the start"; act[m++] = 1; }
                items[m] = "Look for new games"; act[m++] = 2;
                int r = menu_pick(g->name, items, m, 0);
                if (r == -2) { g_quit = 1; break; }
                if (r < 0) break;
                if (act[r] == 2) { rescan = 1; break; }
                if (act[r] == 1) { char b[1100], p[1200]; state_path(g, b, sizeof b); snprintf(p, sizeof p, "%s.state", b); unlink(p); }
                snprintf(last, sizeof last, "%s", g->path);
                play(g); rescan = 1; sel_t = now_s();
                break;
            }
            case K_A: case K_START:
                if (!n) break;
                sfx(SFX_SELECT);
                snprintf(last, sizeof last, "%s", games[view[sel]].path);
                play(&games[view[sel]]); rescan = 1; sel_t = now_s();
                break;
            }
            if (rescan || nview < 0) break;
        }
        usleep(16000);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: games <app_dir> [--play <file>]\n"); return 2; }
    snprintf(appdir, sizeof appdir, "%s", argv[1]);
    const char *h = getenv("HOME"); snprintf(home_dir, sizeof home_dir, "%s", h && *h ? h : "/tmp");
    const char *gd = getenv("OKOS_GAMES_DIR");
    if (gd && *gd) snprintf(games_dir, sizeof games_dir, "%s", gd); else snprintf(games_dir, sizeof games_dir, "%s/Games", home_dir);
    mkdirs(games_dir);
    snprintf(cfg_dir, sizeof cfg_dir, "%s/.config/okos", home_dir); mkdirs(cfg_dir);
    for (int i = 0; i < 65536; i++) {
        int r = i >> 11 & 31, g = i >> 5 & 63, b = i & 31;
        lut565[i] = (uint32_t)((r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2));
    }
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    sound_up();
    if (argc > 3 && !strcmp(argv[2], "--play")) {
        games_scan();
        Game one; memset(&one, 0, sizeof one);
        snprintf(one.path, sizeof one.path, "%s", argv[3]);
        if (argv[3][0] != '/') { char cwd[512]; if (getcwd(cwd, sizeof cwd)) snprintf(one.path, sizeof one.path, "%s/%s", cwd, argv[3]); }
        clean_title(one.name, sizeof one.name, one.path);
        one.sys = 0;
        for (int s = 0; s < NSYS; s++) if (word_in(ext_of(one.path), SYS[s].exts) || word_in(ext_of(one.path), SYS[s].folder_exts)) { one.sys = s; break; }
        play(&one);
    } else browse();
    if (audio_ok) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
