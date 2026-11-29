/* Store for okOS - installs okOS apps from a catalog, Mixtape-style, in the ArchiveTV look.
   The catalog is a plain text file (see store/catalog.txt):
       [Radio]
       id = radio
       version = 0.2
       category = Apps
       by = @0kCyb0rg
       description = Internet radio from around the world
       url = radio-0.2.tar.gz          (relative to the catalog, or a full https:// URL)
       size = 1234567
       sha256 = ...
   A package is a .tar.gz of an Onion-style app folder (config.json + launch.sh + files).
   Installed apps go to ~/Apps/<id>/ with a .store file holding the version.
   The catalog comes from $OKOS_STORE_URL, /etc/okos/store.url or the built-in default; the last good copy is
   cached, and /usr/share/okos/store/catalog.txt is used when offline. Downloads use curl.
   Usage: store <app_dir> <data_dir> */
#include "sys_linux.h"
#include "ui.h"

#define DEFAULT_CATALOG "https://okcyborg.com/okos/catalog.txt"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], datadir[512], homedir[512], catalog_url[512];
static int g_theme = 1, g_quit = 0;
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void present(void) {
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}

/* ---------------- sounds ---------------- */
enum { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_TOGGLE, SFX_ERROR, SFX_DONE, SFX_N };
static const char *SFXN[SFX_N] = { "move", "select", "back", "tab", "toggle", "error", "done" };
static int16_t *sfx_d[SFX_N]; static int sfx_n[SFX_N], audio_ok = 0;
static struct { const int16_t *d; int n, p; } voice[3];
static void mix_cb(void *u, Uint8 *out, int len) {
    (void)u; int16_t *o = (int16_t *)out;
    for (int i = 0; i < len / 4; i++) {
        int l = 0; for (int v = 0; v < 3; v++) if (voice[v].p < voice[v].n) l += voice[v].d[voice[v].p++] * 140 >> 8;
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

/* ---------------- running things ---------------- */
static int run(char *const argv[], char *out, size_t cap) {
    int pfd[2]; if (pipe(pfd)) return -1;
    pid_t pid = fork();
    if (pid == 0) { dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[0]); close(pfd[1]); execvp(argv[0], argv); _exit(127); }
    close(pfd[1]);
    size_t n = 0; if (out && cap) out[0] = 0;
    for (;;) { char t[1024]; ssize_t r = read(pfd[0], t, sizeof t); if (r <= 0) break; if (out && n + 1 < cap) { size_t k = (size_t)r; if (k > cap - 1 - n) k = cap - 1 - n; memcpy(out + n, t, k); n += k; out[n] = 0; } }
    close(pfd[0]);
    int st = 0; waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
typedef struct { char *argv[16]; char store[16][600]; char out[4096]; int code; volatile int done; pthread_t th; } Job;
static void *job_main(void *a) { Job *j = (Job *)a; j->code = run(j->argv, j->out, sizeof j->out); j->done = 1; return 0; }
static void job_start(Job *j, const char *const *args) {
    memset(j, 0, sizeof *j);
    int i = 0; for (; args[i] && i < 15; i++) { snprintf(j->store[i], sizeof j->store[i], "%s", args[i]); j->argv[i] = j->store[i]; }
    j->argv[i] = 0;
    if (pthread_create(&j->th, 0, job_main, j)) { j->code = -1; j->done = 1; } else pthread_detach(j->th);
}

/* ---------------- the catalog ---------------- */
typedef struct { char name[64], id[48], version[24], category[24], by[48], desc[200], url[600], sha[80]; long long size; } Pkg;
static Pkg pkgs[200]; static int npkgs = 0;
static char catalog_from[64] = "";
static void trim(char *s) { char *p = s; while (*p == ' ' || *p == '\t') p++; memmove(s, p, strlen(p) + 1); size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0; }
static int parse_catalog(const char *path) {
    FILE *f = fopen(path, "r"); if (!f) return -1;
    int n = 0; Pkg *p = 0; char line[1024];
    while (fgets(line, sizeof line, f)) {
        trim(line);
        if (!line[0] || line[0] == '#') continue;
        if (line[0] == '[') {
            if (n >= 200) break;
            p = &pkgs[n++]; memset(p, 0, sizeof *p);
            char *e = strchr(line, ']'); if (e) *e = 0;
            snprintf(p->name, sizeof p->name, "%s", line + 1);
            snprintf(p->category, sizeof p->category, "Apps");
            continue;
        }
        if (!p) continue;
        char *eq = strchr(line, '='); if (!eq) continue;
        *eq = 0; char *k = line, *v = eq + 1; trim(k); trim(v);
        if (!strcmp(k, "id")) snprintf(p->id, sizeof p->id, "%s", v);
        else if (!strcmp(k, "version")) snprintf(p->version, sizeof p->version, "%s", v);
        else if (!strcmp(k, "category")) snprintf(p->category, sizeof p->category, "%s", v);
        else if (!strcmp(k, "by")) snprintf(p->by, sizeof p->by, "%s", v);
        else if (!strcmp(k, "description")) snprintf(p->desc, sizeof p->desc, "%s", v);
        else if (!strcmp(k, "url")) snprintf(p->url, sizeof p->url, "%s", v);
        else if (!strcmp(k, "sha256")) snprintf(p->sha, sizeof p->sha, "%s", v);
        else if (!strcmp(k, "size")) p->size = atoll(v);
    }
    fclose(f);
    /* an entry needs an id (safe as a folder name) and a url */
    int k = 0;
    for (int i = 0; i < n; i++) {
        int ok = pkgs[i].id[0] && pkgs[i].url[0];
        for (char *c = pkgs[i].id; *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_')) ok = 0;
        if (ok) pkgs[k++] = pkgs[i];
    }
    npkgs = k;
    return k;
}
/* fetches the catalog (in a thread, while the screen animates) */
static int load_catalog(int online) {
    char cache[700], tmp[720]; snprintf(cache, sizeof cache, "%s/catalog.txt", datadir); snprintf(tmp, sizeof tmp, "%s.part", cache);
    if (online) {
        const char *a[] = { "curl", "-sSfL", "--max-time", "20", "-A", "okOS-Store/0.1", "-o", tmp, catalog_url, 0 };
        static Job j; job_start(&j, a);
        SDL_Event e;
        while (!j.done) { ui_message("Store", "Looking for apps...", catalog_url, MOOD_STATIC, 0, now_s()); present(); usleep(60000); while (SDL_PollEvent(&e)) {} }
        if (j.code == 0 && parse_catalog(tmp) > 0) { rename(tmp, cache); snprintf(catalog_from, sizeof catalog_from, "online"); return npkgs; }
        unlink(tmp);
        fprintf(stderr, "catalog %s: curl %d %s\n", catalog_url, j.code, j.out);
    }
    if (parse_catalog(cache) > 0) { snprintf(catalog_from, sizeof catalog_from, "saved copy"); return npkgs; }
    if (parse_catalog("/usr/share/okos/store/catalog.txt") > 0) { snprintf(catalog_from, sizeof catalog_from, "built-in list"); return npkgs; }
    char p[700]; snprintf(p, sizeof p, "%s/catalog.txt", appdir);
    if (parse_catalog(p) > 0) { snprintf(catalog_from, sizeof catalog_from, "built-in list"); return npkgs; }
    return 0;
}

/* ---------------- what's installed ---------------- */
/* version installed in ~/Apps/<id> (store), "built-in" for /opt/okos/apps/<dir>, or "" */
static void installed_version(const Pkg *p, char *v, size_t cap, int *user) {
    char path[900]; v[0] = 0; *user = 0;
    snprintf(path, sizeof path, "%s/Apps/%s/.store", homedir, p->id);
    FILE *f = fopen(path, "r");
    if (f) { if (fgets(v, (int)cap, f)) trim(v); fclose(f); *user = 1; return; }
    snprintf(path, sizeof path, "%s/Apps/%s/config.json", homedir, p->id);
    if (access(path, F_OK) == 0) { snprintf(v, cap, "?"); *user = 1; return; }
    DIR *d = opendir("/opt/okos/apps");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) if (e->d_name[0] != '.' && !strcasecmp(e->d_name, p->id)) { snprintf(v, cap, "built-in"); break; }
        closedir(d);
    }
}
/* numeric-aware: 1 if a is newer than b */
static int newer(const char *a, const char *b) {
    while (*a || *b) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x > y;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if (!isdigit((unsigned char)*a) && !isdigit((unsigned char)*b)) break;
    }
    return 0;
}
enum { S_NONE, S_INSTALLED, S_UPDATE, S_BUILTIN };
static int status_of(const Pkg *p, char *ver, size_t cap) {
    int user; installed_version(p, ver, cap, &user);
    if (!ver[0]) return S_NONE;
    if (!user) return S_BUILTIN;
    if (!strcmp(ver, "?") || newer(p->version, ver)) return S_UPDATE;
    return S_INSTALLED;
}

/* ---------------- install / remove ---------------- */
static void resolve_url(const Pkg *p, char *out, size_t cap) {
    if (strstr(p->url, "://") || p->url[0] == '/') { snprintf(out, cap, "%s", p->url); return; }
    char base[512]; snprintf(base, sizeof base, "%s", catalog_url);
    char *s = strrchr(base, '/'); if (s) s[1] = 0;
    snprintf(out, cap, "%s%s", base, p->url);
}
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
static void say(const char *title, const char *l1, const char *l2, int mood) { ask(title, l1, l2, mood, "A:OK"); }
static int install(const Pkg *p) {
    char url[700], tmp[800], dir[900], stage[920], old[920];
    resolve_url(p, url, sizeof url);
    snprintf(tmp, sizeof tmp, "%s/%s.tar.gz", datadir, p->id);
    unlink(tmp);
    const char *a[] = { "curl", "-sSfL", "--max-time", "1800", "-A", "okOS-Store/0.1", "-o", tmp, url, 0 };
    static Job j; job_start(&j, a);
    double t0 = now_s(); int cancel = 0;
    SDL_Event e;
    while (!j.done) {
        struct stat st; long long got = stat(tmp, &st) == 0 ? st.st_size : 0;
        double el = now_s() - t0, rate = el > 0.5 ? got / el : 0;
        char eta[32] = "";
        if (rate > 0 && p->size > got) { int s = (int)((p->size - got) / rate); snprintf(eta, sizeof eta, "%d:%02d left", s / 60, s % 60); }
        ui_download(p->name, got, p->size, rate, eta, cancel, now_s(), "B:Cancel"); present();
        while (SDL_PollEvent(&e)) if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == K_B || e.key.keysym.sym == K_MENU) && !cancel) { cancel = 1; if (system("pkill -f 'okOS-Store/0.1 -o' 2>/dev/null")) {} }
        usleep(80000);
    }
    if (cancel) { unlink(tmp); sfx(SFX_BACK); return -1; }
    if (j.code != 0) { unlink(tmp); sfx(SFX_ERROR); say(p->name, "The download didn't work.", "Is the Wi-Fi on?", MOOD_SAD); return -1; }
    if (p->sha[0]) {
        char out[200] = ""; char *const s[] = { "sha256sum", tmp, 0 };
        run(s, out, sizeof out);
        if (strncasecmp(out, p->sha, 64)) { unlink(tmp); sfx(SFX_ERROR); say(p->name, "The download is damaged.", "(its checksum doesn't match)", MOOD_SAD); return -1; }
    }
    /* unpack next to the old one, then swap, so a failed install never breaks a working app */
    snprintf(dir, sizeof dir, "%s/Apps/%s", homedir, p->id);
    snprintf(stage, sizeof stage, "%s.new", dir); snprintf(old, sizeof old, "%s.old", dir);
    char apps[700]; snprintf(apps, sizeof apps, "%s/Apps", homedir); mkdir(apps, 0755);
    { char *const r1[] = { "rm", "-rf", stage, old, 0 }; run(r1, 0, 0); }
    mkdir(stage, 0755);
    ui_message(p->name, "Unpacking...", 0, MOOD_WOW, 0, now_s()); present();
    char out[2048];
    char *const x[] = { "tar", "-xzf", tmp, "-C", stage, "--no-same-owner", 0 };
    int r = run(x, out, sizeof out);
    unlink(tmp);
    /* packages may have the folder at the top level or not */
    char cfg[1000]; snprintf(cfg, sizeof cfg, "%s/config.json", stage);
    if (r == 0 && access(cfg, F_OK) != 0) {
        DIR *d = opendir(stage); struct dirent *e2; char sub[600] = ""; int count = 0;
        while (d && (e2 = readdir(d))) if (e2->d_name[0] != '.') { count++; snprintf(sub, sizeof sub, "%s", e2->d_name); }
        if (d) closedir(d);
        if (count == 1) {
            char inner[1600], flat[1000]; snprintf(inner, sizeof inner, "%s/%s", stage, sub); snprintf(flat, sizeof flat, "%s.flat", dir);
            if (rename(inner, flat) == 0) { char *const r2[] = { "rm", "-rf", stage, 0 }; run(r2, 0, 0); rename(flat, stage); }
        }
    }
    if (r != 0 || access(cfg, F_OK) != 0) {
        char *const r3[] = { "rm", "-rf", stage, 0 }; run(r3, 0, 0);
        sfx(SFX_ERROR); say(p->name, "That package isn't an okOS app.", "(no config.json inside)", MOOD_SAD); return -1;
    }
    char vf[1000]; snprintf(vf, sizeof vf, "%s/.store", stage);
    FILE *f = fopen(vf, "w"); if (f) { fprintf(f, "%s\n", p->version); fclose(f); }
    if (access(dir, F_OK) == 0) rename(dir, old);
    if (rename(stage, dir) != 0) { rename(old, dir); sfx(SFX_ERROR); say(p->name, "Couldn't install it.", 0, MOOD_SAD); return -1; }
    { char *const r4[] = { "rm", "-rf", old, 0 }; run(r4, 0, 0); }
    { char *const c[] = { "chmod", "-R", "u+rwX", dir, 0 }; run(c, 0, 0); }
    sfx(SFX_DONE);
    say(p->name, "Installed!", "It's in Apps on the home screen.", MOOD_WOW);
    return 0;
}
static int remove_app(const Pkg *p) {
    char dir[900]; snprintf(dir, sizeof dir, "%s/Apps/%s", homedir, p->id);
    if (!ask(p->name, "Remove this app?", "(its saved files stay in ~/.local/share)", MOOD_SAD, "A:Remove  B:Keep")) return -1;
    char *const r[] = { "rm", "-rf", dir, 0 };
    int ok = run(r, 0, 0) == 0;
    sfx(ok ? SFX_DONE : SFX_ERROR);
    return ok ? 0 : -1;
}

/* ---------------- screens ---------------- */
static void theme_cycle(void) {
    g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); sfx(SFX_TOGGLE);
    const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "w") : 0; if (f) { fprintf(f, "%d\n", g_theme); fclose(f); }
}
static void fmt_size(char *d, size_t cap, long long b) {
    if (b <= 0) snprintf(d, cap, "?");
    else if (b < 1024 * 1024) snprintf(d, cap, "%lld KB", b / 1024 + 1);
    else snprintf(d, cap, "%.1f MB", b / 1048576.0);
}
static void details(const Pkg *p) {
    for (;;) {
        char ver[32]; int s = status_of(p, ver, sizeof ver);
        char size[24]; fmt_size(size, sizeof size, p->size);
        char inst[48];
        if (s == S_NONE) snprintf(inst, sizeof inst, "not installed");
        else if (s == S_BUILTIN) snprintf(inst, sizeof inst, "built into okOS");
        else if (s == S_UPDATE) snprintf(inst, sizeof inst, "%s (update: %s)", ver, p->version);
        else snprintf(inst, sizeof inst, "%s (up to date)", ver);
        const char *keys[] = { "Version", "Size", "Kind", "Made by", "Installed" };
        const char *vals[] = { p->version, size, p->category, p->by[0] ? p->by : "?", inst };
        const char *hints = s == S_NONE ? "A:Install  B:Back" : s == S_UPDATE ? "A:Update  X:Remove  B:Back" : s == S_BUILTIN ? "A:Install a copy  B:Back" : "A:Reinstall  X:Remove  B:Back";
        ui_info(p->name, p->version, p->name, p->desc, keys, vals, 5, hints, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; return; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); return; }
            if (k == K_A || k == K_START) { sfx(SFX_SELECT); install(p); }
            if (k == K_X && (s == S_INSTALLED || s == S_UPDATE)) { if (remove_app(p) == 0) return; }
            if (k == K_SELECT) theme_cycle();
        }
        usleep(40000);
    }
}
static void store(void) {
    static const char *TABS[4] = { "All", "Apps", "Games", "Installed" };
    int tab = 0, sel[4] = { 0 }, top[4] = { 0 }; double sel_t = now_s();
    int idx[200]; URow rows[40] = { 0 }; char side[40][40];
    SDL_EnableKeyRepeat(300, 70);
    while (!g_quit) {
        double t = now_s();
        int n = 0;
        for (int i = 0; i < npkgs; i++) {
            char v[32]; int s = status_of(&pkgs[i], v, sizeof v);
            int show = tab == 0 || (tab == 1 && strcasecmp(pkgs[i].category, "Games")) || (tab == 2 && !strcasecmp(pkgs[i].category, "Games")) || (tab == 3 && s != S_NONE);
            if (show) idx[n++] = i;
        }
        int *s = &sel[tab], *tp = &top[tab];
        if (*s >= n) *s = n ? n - 1 : 0;
        if (*s < *tp) *tp = *s;
        if (*s >= *tp + UVIS) *tp = *s - UVIS + 1;
        int vis = n - *tp < UVIS ? n - *tp : UVIS; if (vis < 0) vis = 0;
        for (int i = 0; i < vis; i++) {
            Pkg *p = &pkgs[idx[*tp + i]]; char v[32]; int st = status_of(p, v, sizeof v);
            snprintf(side[i], 40, "%s", st == S_UPDATE ? "update!" : st == S_INSTALLED ? "installed" : st == S_BUILTIN ? "built-in" : p->version);
            rows[i].main = p->name; rows[i].side = side[i]; rows[i].tone = st == S_UPDATE ? 2 : st == S_NONE ? 0 : 1;
        }
        char badge[48]; snprintf(badge, sizeof badge, "%s", catalog_from);
        ui_bg(t);
        ui_header_tabs(TABS, 4, tab, "Store", t);
        ui_list(rows, n, *s, *tp, (int)((t - sel_t) * 1000), t, npkgs ? "Nothing here yet." : "No catalog.\nY: try again");
        ui_footer_badge(badge);
        ui_footer("A:Open  Y:Refresh  L/R:Tab  B:Quit");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: if (n) { *s = (*s + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { *s = (*s + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_LEFT: *s = *s - UVIS < 0 ? 0 : *s - UVIS; sfx(SFX_MOVE); break;
            case K_RIGHT: if (n) { *s = *s + UVIS >= n ? n - 1 : *s + UVIS; sfx(SFX_MOVE); } break;
            case K_L1: tab = (tab + 3) % 4; sfx(SFX_TAB); break;
            case K_R1: tab = (tab + 1) % 4; sfx(SFX_TAB); break;
            case K_Y: sfx(SFX_SELECT); load_catalog(1); break;
            case K_SELECT: theme_cycle(); break;
            case K_B: sfx(SFX_BACK); g_quit = 1; break;
            case K_MENU: { int r = ui_app_menu("Store", present); if (r == 1) plat_go_home(); else if (r == 2) { sfx(SFX_BACK); g_quit = 1; } break; }
            case K_A: case K_START: if (n) { sfx(SFX_SELECT); details(&pkgs[idx[*s]]); SDL_EnableKeyRepeat(300, 70); } break;
            }
        }
        usleep(1000000 / 20);
    }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: store <app_dir> <data_dir>\n"); return 2; }
    snprintf(appdir, sizeof appdir, "%s", argv[1]); snprintf(datadir, sizeof datadir, "%s", argv[2]);
    const char *h = getenv("HOME"); snprintf(homedir, sizeof homedir, "%s", h ? h : "/tmp");
    mkdir(datadir, 0755);
    const char *u = getenv("OKOS_STORE_URL");
    if (u && *u) snprintf(catalog_url, sizeof catalog_url, "%s", u);
    else {
        FILE *f = fopen("/etc/okos/store.url", "r");
        if (f && fgets(catalog_url, sizeof catalog_url, f)) trim(catalog_url); else snprintf(catalog_url, sizeof catalog_url, "%s", DEFAULT_CATALOG);
        if (f) fclose(f);
    }
    signal(SIGPIPE, SIG_IGN);
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    sound_up();
    load_catalog(1);
    store();
    if (audio_ok) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
