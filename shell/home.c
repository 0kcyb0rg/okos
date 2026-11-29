/* okos-home - the home screen of okOS, drawn with ArchiveTV's UI (libatv/ui.c).
   Tabs: (gear) Settings | Apps | Wi-Fi.  Apps are Onion-style folders with a config.json
   ({"label", "description", "launch"}) in /opt/okos/apps and ~/Apps. Launching one hands the screen,
   keys and sound over (plat_suspend), waits for it, and takes them back (plat_resume). */
#include <ctype.h>
#include <sys/ioctl.h>
#include <linux/kd.h>
#include <math.h>
#include "sys_linux.h"
#include "ui.h"

#define OS_NAME "okOS"
#define OS_VERSION "0.13.2"
/* the installed okOS version: /usr/share/okos/version (okos-update keeps it); OS_VERSION is the fallback */
static const char *os_version(void) {
    static char v[32];
    if (!v[0]) {
        FILE *f = fopen("/usr/share/okos/version", "r"); char l[200];   /* okOS's own (os-release can turn into Ubuntu's) */
        if (f) { if (fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; if (l[0]) snprintf(v, sizeof v, "v%s", l); } fclose(f); }
        if (!v[0]) snprintf(v, sizeof v, "v%s", OS_VERSION);
    }
    return v;
}

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char home_dir[512], cfg_dir[600], data_dir[512] = "/usr/share/okos";
static int g_theme = 1, g_sounds = 1, g_tab = 1, g_quit = 0, g_saver = 1;   /* battery saver: 0 off, 1 auto (on battery), 2 always */

static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void logf_(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); }

static void present(void) {
    if (!scr) return;
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}

/* ---------------- sounds (the same menu sounds as ArchiveTV) ---------------- */
enum { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_TYPE, SFX_TOGGLE, SFX_ERROR, SFX_DONE, SFX_HELLO, SFX_N };
static const char *SFX_NAMES[SFX_N] = { "move", "select", "back", "tab", "type", "toggle", "error", "done", "hello" };
static int16_t *sfx_buf[SFX_N]; static int sfx_len[SFX_N];
static struct { const int16_t *d; int n, p; } voice[4];
static int audio_on = 0;
static void mix_cb(void *u, Uint8 *out, int len) {
    (void)u;
    int16_t *o = (int16_t *)out;
    for (int i = 0; i < len / 4; i++) {
        int l = 0;
        for (int v = 0; v < 4; v++) if (voice[v].p < voice[v].n) l += voice[v].d[voice[v].p++] * 140 >> 8;
        int16_t s = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        o[2 * i] = o[2 * i + 1] = s;
    }
}
static void audio_start(void) {
    if (audio_on || !g_sounds) return;
    SDL_AudioSpec want, got; memset(&want, 0, sizeof want);
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 512; want.callback = mix_cb;
    if (SDL_OpenAudio(&want, &got) == 0) { audio_on = 1; SDL_PauseAudio(0); }
}
static void audio_stop(void) { if (audio_on) { SDL_CloseAudio(); audio_on = 0; } }
static void sfx_load(void) {
    for (int i = 0; i < SFX_N; i++) {
        char p[700]; snprintf(p, sizeof p, "%s/sfx/%s.raw", data_dir, SFX_NAMES[i]);
        FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        sfx_buf[i] = malloc((size_t)n);
        if (sfx_buf[i] && fread(sfx_buf[i], 1, (size_t)n, f) == (size_t)n) sfx_len[i] = (int)(n / 2);   /* 16-bit mono, 44.1 kHz */
        fclose(f);
    }
}
static void sfx(int id) {
    if (!audio_on || !g_sounds || !sfx_buf[id]) return;
    SDL_LockAudio();
    int v = 0;
    for (int i = 0; i < 4; i++) if (voice[i].p >= voice[i].n) { v = i; break; }
    voice[v].d = sfx_buf[id]; voice[v].n = sfx_len[id]; voice[v].p = 0;
    SDL_UnlockAudio();
}

/* ---------------- settings ---------------- */
static void settings_save(void) {
    char p[700]; snprintf(p, sizeof p, "%s/settings.txt", cfg_dir);
    FILE *f = fopen(p, "w"); if (f) { fprintf(f, "theme %d\nsounds %d\ntab %d\nsaver %d\n", g_theme, g_sounds, g_tab, g_saver); fclose(f); }
    snprintf(p, sizeof p, "%s/theme", cfg_dir);   /* shared with every app (ATV_THEME_FILE) */
    f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", g_theme); fclose(f); }
}
static void settings_load(void) {
    char p[700]; snprintf(p, sizeof p, "%s/settings.txt", cfg_dir);
    FILE *f = fopen(p, "r");
    if (f) {
        char line[80];
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, "theme ", 6)) g_theme = atoi(line + 6);
            else if (!strncmp(line, "sounds ", 7)) g_sounds = atoi(line + 7) != 0;
            else if (!strncmp(line, "tab ", 4)) g_tab = atoi(line + 4);
            else if (!strncmp(line, "saver ", 6)) g_saver = atoi(line + 6);
        }
        fclose(f);
    }
    snprintf(p, sizeof p, "%s/theme", cfg_dir);   /* an app may have changed the theme */
    f = fopen(p, "r"); if (f) { int t; if (fscanf(f, "%d", &t) == 1) g_theme = t; fclose(f); }
    if (g_tab < 0 || g_tab > 2) g_tab = 1;
    if (g_saver < 0 || g_saver > 2) g_saver = 1;
}

/* ---------------- running commands ---------------- */
/* runs argv (no shell), captures up to cap bytes of output, returns the exit code (-1 = couldn't run) */
static int run_cap(char *const argv[], char *out, size_t cap) {
    int pfd[2]; if (pipe(pfd)) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[0]); close(pfd[1]);
        execvp(argv[0], argv); _exit(127);
    }
    close(pfd[1]);
    size_t n = 0;
    if (out && cap) out[0] = 0;
    for (;;) {
        char tmp[1024]; ssize_t r = read(pfd[0], tmp, sizeof tmp);
        if (r <= 0) break;
        if (out && n + 1 < cap) { size_t k = (size_t)r; if (k > cap - 1 - n) k = cap - 1 - n; memcpy(out + n, tmp, k); n += k; out[n] = 0; }
    }
    close(pfd[0]);
    int st = 0; waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static int run_quiet(const char *cmd) { int r = system(cmd); return r; }

/* a command on a worker thread, while the screen keeps animating */
typedef struct { char *argv[12]; char store[12][160]; char out[16384]; int code, done; pthread_t th; } Job;
static void *job_main(void *a) { Job *j = (Job *)a; j->code = run_cap(j->argv, j->out, sizeof j->out); j->done = 1; return 0; }
static void job_start(Job *j, const char *const *args) {
    memset(j, 0, sizeof *j);
    int i = 0;
    for (; args[i] && i < 11; i++) { snprintf(j->store[i], sizeof j->store[i], "%s", args[i]); j->argv[i] = j->store[i]; }
    j->argv[i] = 0;
    if (pthread_create(&j->th, 0, job_main, j)) { j->code = -1; j->done = 1; } else pthread_detach(j->th);
}

/* ---------------- status: clock + battery ---------------- */
static void status_text(char *d, size_t cap) {
    time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
    char bat[16] = "";
    DIR *dir = opendir("/sys/class/power_supply");
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir))) {
            if (strncmp(e->d_name, "BAT", 3)) continue;
            char p[300], v[32] = "", s[32] = "";
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
            FILE *f = fopen(p, "r"); if (f) { if (!fgets(v, sizeof v, f)) v[0] = 0; fclose(f); }
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name);
            f = fopen(p, "r"); if (f) { if (!fgets(s, sizeof s, f)) s[0] = 0; fclose(f); }
            if (v[0]) snprintf(bat, sizeof bat, "%s%d%%  ", !strncmp(s, "Charging", 8) ? "+" : "", atoi(v));
            break;
        }
        closedir(dir);
    }
    snprintf(d, cap, "%s%02d:%02d", bat, tmv.tm_hour, tmv.tm_min);
}

/* ---------------- common screens ---------------- */
static const char *TABS[3] = { "\1", "Apps", "Wi-Fi" };
static void draw_home_frame(const URow *rows, int n, int sel, int top, double t, const char *empty, const char *hints, const char *badge, double sel_t) {
    char st[40]; status_text(st, sizeof st);
    ui_bg(t);
    ui_header_tabs(TABS, 3, g_tab, st, t);
    ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t, empty);
    ui_footer_badge(badge ? badge : "");
    ui_footer(hints);
}
static void message(const char *title, const char *l1, const char *l2, int mood, const char *hints) {
    ui_message(title, l1, l2, mood, hints, now_s()); present();
}
/* yes/no question; returns 1 for A */
static int ask(const char *title, const char *l1, const char *l2, int mood, const char *hints) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {}
    for (;;) {
        ui_message(title, l1, l2, mood, hints, now_s()); present();
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) return 0;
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
    uint32_t *saved = malloc((size_t)W * H * 4);
    if (saved) memcpy(saved, back, (size_t)W * H * 4);
    SDL_EnableKeyRepeat(300, 80);
    for (;;) {
        if (saved) memcpy(back, saved, (size_t)W * H * 4);
        ui_menu(title, items, n, sel, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: sel = (sel + n - 1) % n; sfx(SFX_MOVE); break;
            case K_DOWN: sel = (sel + 1) % n; sfx(SFX_MOVE); break;
            case K_A: case K_START: sfx(SFX_SELECT); SDL_EnableKeyRepeat(0, 0); free(saved); return sel;
            case K_B: case K_MENU: sfx(SFX_BACK); SDL_EnableKeyRepeat(0, 0); free(saved); return -1;
            }
        }
        usleep(30000);
    }
}
/* on-screen keyboard (a real keyboard types too); returns 1 when confirmed */
static const int SPX[4] = { 0, 2, 6, 8 };
static int keyboard(const char *title, char *text, size_t cap, const char *action) {
    int kx = 0, ky = 0, caps = 0;
    plat_text_mode(1);
    SDL_EnableKeyRepeat(300, 80);
    SDL_Event e;
    while (SDL_PollEvent(&e)) {}
    int result = -1;
    while (result < 0) {
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { result = 0; break; }
            if (e.type != SDL_KEYDOWN) continue;
            size_t n = strlen(text);
            int k = e.key.keysym.sym;
            if (k & K_TEXT) { if (n + 1 < cap) { text[n] = (char)(k & 0xFF); text[n + 1] = 0; sfx(SFX_TYPE); } continue; }
            switch (k) {
            case K_UP: ky = (ky + 4) % 5; sfx(SFX_MOVE); break;
            case K_DOWN: ky = (ky + 1) % 5; sfx(SFX_MOVE); break;
            case K_LEFT: sfx(SFX_MOVE); if (ky == 4) kx = SPX[(ui_kb_special(kx) + 3) % 4]; else kx = (kx + 9) % 10; break;
            case K_RIGHT: sfx(SFX_MOVE); if (ky == 4) kx = SPX[(ui_kb_special(kx) + 1) % 4]; else kx = (kx + 1) % 10; break;
            case K_A:
                if (ky < 4) {
                    if (n + 1 < cap) { char ch = (char)ui_kb_char(kx, ky); if (caps && ch >= 'a' && ch <= 'z') ch = (char)(ch - 32); text[n] = ch; text[n + 1] = 0; sfx(SFX_TYPE); }
                } else {
                    int sp = ui_kb_special(kx);
                    if (sp == 0) { caps = !caps; sfx(SFX_TOGGLE); }
                    else if (sp == 1) { if (n + 1 < cap) { text[n] = ' '; text[n + 1] = 0; sfx(SFX_TYPE); } }
                    else if (sp == 2) { if (n) { text[n - 1] = 0; sfx(SFX_BACK); } }
                    else { sfx(SFX_SELECT); result = 1; }
                }
                break;
            case K_SELECT: caps = !caps; sfx(SFX_TOGGLE); break;
            case K_Y: if (n + 1 < cap) { text[n] = ' '; text[n + 1] = 0; sfx(SFX_TYPE); } break;
            case K_B: sfx(SFX_BACK); if (n) text[n - 1] = 0; else result = 0; break;
            case K_START: sfx(SFX_SELECT); result = 1; break;
            case K_MENU: sfx(SFX_BACK); result = 0; break;
            }
        }
        ui_keyboard(title, text, kx, ky, now_s(), action, caps); present();
        usleep(30000);
    }
    SDL_EnableKeyRepeat(0, 0);
    plat_text_mode(0);
    return result;
}

/* ---------------- apps ---------------- */
typedef struct { char dir[512], label[64], desc[96], launch[128], icon[40]; } App;
static App apps[64]; static int napps = 0;
static void json_str(const char *js, const char *key, char *out, size_t cap) {
    out[0] = 0;
    char k[64]; snprintf(k, sizeof k, "\"%s\"", key);
    const char *p = strstr(js, k); if (!p) return;
    p = strchr(p + strlen(k), ':'); if (!p) return;
    p = strchr(p, '"'); if (!p) return;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) { if (*p == '\\' && p[1]) p++; out[n++] = *p++; }
    out[n] = 0;
}
static int app_cmp(const void *a, const void *b) { return strcasecmp(((const App *)a)->label, ((const App *)b)->label); }
static void apps_scan_dir(const char *root) {
    DIR *d = opendir(root); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && napps < 63) {
        if (e->d_name[0] == '.') continue;
        int dup = 0;
        for (int i = 0; i < napps; i++) { const char *b = strrchr(apps[i].dir, '/'); if (b && !strcasecmp(b + 1, e->d_name)) dup = 1; }
        if (dup || strstr(e->d_name, ".new") || strstr(e->d_name, ".old")) continue;
        char p[1100]; snprintf(p, sizeof p, "%s/%s/config.json", root, e->d_name);
        FILE *f = fopen(p, "r"); if (!f) continue;
        char js[4096]; size_t n = fread(js, 1, sizeof js - 1, f); js[n] = 0; fclose(f);
        App *a = &apps[napps];
        snprintf(a->dir, sizeof a->dir, "%s/%s", root, e->d_name);
        json_str(js, "label", a->label, sizeof a->label);
        json_str(js, "description", a->desc, sizeof a->desc);
        json_str(js, "launch", a->launch, sizeof a->launch);
        if (!a->label[0]) snprintf(a->label, sizeof a->label, "%s", e->d_name);
        if (!a->launch[0]) snprintf(a->launch, sizeof a->launch, "launch.sh");
        json_str(js, "sprite", a->icon, sizeof a->icon);   /* a sprite name; default app-<folder> */
        if (!a->icon[0]) {
            snprintf(a->icon, sizeof a->icon, "app-%s", e->d_name);
            for (char *q = a->icon; *q; q++) *q = (char)tolower((unsigned char)*q);
        }
        napps++;
    }
    closedir(d);
}
static void apps_scan(void) {
    napps = 0;
    char p[600]; snprintf(p, sizeof p, "%s/Apps", home_dir); apps_scan_dir(p);   /* store installs win over built-ins */
    apps_scan_dir("/opt/okos/apps");
    const char *extra = getenv("OKOS_APPS"); if (extra) apps_scan_dir(extra);
    qsort(apps, (size_t)napps, sizeof apps[0], app_cmp);
}

/* ---------------- running apps ----------------
   An app can step into the background (Windows key / Ctrl+Esc): it tells us with SIGUSR1 and keeps
   running; we take the screen back. SIGUSR2 brings it forward again. */
typedef struct { pid_t pid; char label[64], icon[40], dir[512]; } Task;
static Task tasks[8]; static int ntasks;
static volatile sig_atomic_t child_bg_pid;
static void on_child_bg(int s, siginfo_t *si, void *u) { (void)s; (void)u; child_bg_pid = si ? si->si_pid : -1; }
static void tasks_setup(void) {
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_child_bg; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR1, &sa, 0);
}
static void task_forget(int i) {
    char p[96]; snprintf(p, sizeof p, "/tmp/okos-tasks-%d/%d", (int)getuid(), (int)tasks[i].pid); unlink(p);
    memmove(&tasks[i], &tasks[i + 1], sizeof(Task) * (size_t)(ntasks - i - 1)); ntasks--;
}
static void tasks_reap(void) {
    for (int i = 0; i < ntasks; i++) { int st; if (waitpid(tasks[i].pid, &st, WNOHANG) == tasks[i].pid) { task_forget(i); i--; } }
}
static int task_find(const char *label) { for (int i = 0; i < ntasks; i++) if (!strcmp(tasks[i].label, label)) return i; return -1; }
/* waits until the child quits (returns its exit status) or steps into the background (returns -2) */
static int wait_child(pid_t pid) {
    for (;;) {
        int st = 0; pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        if (r < 0 && errno == ECHILD) return -1;
        if (child_bg_pid == pid) { child_bg_pid = 0; return -2; }
        usleep(20000);
    }
}
static int after_child_resume(int r) {
    if (access("/tmp/okos-restart-home", F_OK) == 0) { unlink("/tmp/okos-restart-home"); settings_save(); exit(0); }   /* Files installed an okOS update */
    if (plat_resume() < 0) logf_("could not take the screen back");
    audio_start();
    settings_load();
    ui_set_theme(g_theme);
    return r;
}
static int after_child(pid_t pid, int r, const char *label, const char *icon, const char *dir) {
    if (r == -2) {   /* it's still running, in the background */
        int i = -1; for (int j = 0; j < ntasks; j++) if (tasks[j].pid == pid) i = j;
        if (i >= 0) return after_child_resume(r);   /* already on the list (it was brought back, then stepped aside again) */
        if (ntasks < 8) { Task *k = &tasks[ntasks++]; memset(k, 0, sizeof *k); k->pid = pid;
            snprintf(k->label, sizeof k->label, "%s", label); snprintf(k->icon, sizeof k->icon, "%s", icon ? icon : "app-default"); snprintf(k->dir, sizeof k->dir, "%s", dir ? dir : ""); }
        for (int a = 1; a < ntasks; a++) for (int b = a; b > 0 && tasks[b].pid < tasks[b - 1].pid; b--) { Task tmp = tasks[b]; tasks[b] = tasks[b - 1]; tasks[b - 1] = tmp; }   /* oldest first, like the header */
    } else { int i = -1; for (int j = 0; j < ntasks; j++) if (tasks[j].pid == pid) i = j; if (i >= 0) task_forget(i); }
    return after_child_resume(r);
}
static void follow_switch(void);
/* hands everything to a child program and waits for it (or for it to step into the background) */
static int run_app_task(const char *dir, const char *cmd, const char *logname, const char *icon) {
    audio_stop();
    plat_suspend();
    child_bg_pid = 0;
    pid_t pid = fork();
    if (pid == 0) {
        if (dir && chdir(dir)) {}
        char logp[800]; snprintf(logp, sizeof logp, "%s/%s.log", cfg_dir, logname);
        int lf = open(logp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); close(lf); }
        char th[16]; snprintf(th, sizeof th, "%d", g_theme);
        setenv("ATV_THEME", th, 1);
        char tf[700]; snprintf(tf, sizeof tf, "%s/theme", cfg_dir); setenv("ATV_THEME_FILE", tf, 1);
        setenv("OKOS", "1", 1);
        if (icon) {   /* it may step into the background */
            char hp[16]; snprintf(hp, sizeof hp, "%d", (int)getppid());
            setenv("OKOS_HOME_PID", hp, 1); setenv("OKOS_TASK_LABEL", logname, 1); setenv("OKOS_TASK_ICON", icon, 1);
        }
        signal(SIGUSR1, SIG_DFL);
        unsetenv("OKOS_IS_HOME");
        execl("/bin/sh", "sh", "-c", cmd, (char *)0);
        _exit(127);
    }
    int r = pid > 0 ? wait_child(pid) : -1;
    r = after_child(pid, r, logname, icon, dir);
    if (r == -2) follow_switch();
    return r;
}
static int run_app(const char *dir, const char *cmd, const char *logname) { return run_app_task(dir, cmd, logname, 0); }
/* an app that stepped aside with Win+number / Win+Tab left the app it wants next in the switch file */
static char want_drive[64];   /* "drive /dev/sdb1" in the switch file: show that drive's menu once home */
static int switch_wanted(void) {
    char p[96]; snprintf(p, sizeof p, "/tmp/okos-tasks-%d/switch", (int)getuid());
    FILE *f = fopen(p, "r"); if (!f) return -1;
    char line[128] = ""; if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); unlink(p);
    if (!strncmp(line, "drive ", 6)) { snprintf(want_drive, sizeof want_drive, "%s", line + 6); want_drive[strcspn(want_drive, "\n")] = 0; return -1; }
    int pid = atoi(line);
    return line[0] ? pid : -1;
}
static void task_resume(int i);
static void follow_switch(void) {
    for (int hops = 0; hops < 20; hops++) {
        int pid = switch_wanted(); if (pid <= 0) return;
        int i = -1; for (int j = 0; j < ntasks; j++) if (tasks[j].pid == pid) i = j;
        if (i < 0) return;
        Task k = tasks[i];
        audio_stop(); plat_suspend(); child_bg_pid = 0;
        if (kill(k.pid, SIGUSR2) != 0) { task_forget(i); plat_resume(); audio_start(); return; }
        int r = wait_child(k.pid);
        after_child(k.pid, r, k.label, k.icon, k.dir);
    }
}
static void task_resume(int i) {
    Task k = tasks[i];
    audio_stop();
    plat_suspend();
    child_bg_pid = 0;
    if (kill(k.pid, SIGUSR2) != 0) { task_forget(i); plat_resume(); audio_start(); return; }
    int r = wait_child(k.pid);
    after_child(k.pid, r, k.label, k.icon, k.dir);
    if (r == -2) follow_switch();
}
static void task_stop(int i) {
    pid_t pid = tasks[i].pid;
    kill(pid, SIGTERM);
    for (int w = 0; w < 30; w++) { int st; if (waitpid(pid, &st, WNOHANG) == pid) { task_forget(i); return; } usleep(100000); }
    kill(pid, SIGKILL); waitpid(pid, 0, 0); task_forget(i);
}

static void launch(App *a);
static void launch_card(const char *label, const char *icon, const char *desc);
static void apps_scan(void);
static int app_find(const char *folder) {   /* an app by its folder name, e.g. "Games" */
    if (!napps) apps_scan();
    for (int i = 0; i < napps; i++) { const char *b = strrchr(apps[i].dir, '/'); if (b && !strcasecmp(b + 1, folder)) return i; }
    return -1;
}
/* Win+number on a card or stick in the header: what to do with it */
static void drive_sheet(const char *dev) {
    PlatDrive ds[4]; int n = plat_drives(ds, 4), i = -1;
    for (int j = 0; j < n; j++) if (!strcmp(ds[j].dev, dev)) i = j;
    if (i < 0) { sfx(SFX_ERROR); ask("Drives", "That drive isn't there any more.", "", MOOD_SAD, "A:OK"); return; }
    PlatDrive d = ds[i];
    char title[100]; snprintf(title, sizeof title, "%s%s%s", d.label[0] ? d.label : d.sd ? "SD card" : "USB stick", d.size[0] ? "  " : "", d.size);
    const char *items[4] = { "Copy games to this computer", "Open in Files", "Eject", "Back" };
    int r = menu_pick(title, items, 4);
    if (r == 0) {   /* Games does the looking and copying */
        char p[96]; snprintf(p, sizeof p, "/tmp/okos-tasks-%d", (int)getuid()); mkdir(p, 0700);
        snprintf(p, sizeof p, "/tmp/okos-tasks-%d/games-copy", (int)getuid());
        FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", d.dev); fclose(f); }
        int ai = app_find("Games");
        if (ai >= 0) launch(&apps[ai]); else { sfx(SFX_ERROR); ask("Drives", "The Games app isn't installed.", "", MOOD_SAD, "A:OK"); }
    } else if (r == 1) {
        if (plat_drive_mount(&d) != 0) { sfx(SFX_ERROR); ask("Drives", "Couldn't open that drive.", d.label, MOOD_SAD, "A:OK"); return; }
        int ai = app_find("Files");
        if (ai < 0) return;
        App *a = &apps[ai];
        int ti = task_find(a->label); if (ti >= 0) task_stop(ti);   /* a fresh Files, opened right there */
        launch_card(a->label, ui_sprite_find(a->icon) ? a->icon : "app-default", a->desc);
        char cmd[900]; snprintf(cmd, sizeof cmd, "exec ./%s '%s'", a->launch, d.mnt);
        run_app_task(a->dir, cmd, a->label, ui_sprite_find(a->icon) ? a->icon : "app-default");
    } else if (r == 2) {
        ui_message("Drives", "Finishing up...", d.label, MOOD_STATIC, "", now_s()); present();
        if (plat_drive_eject(&d) == 0) { sfx(SFX_DONE); ask("Drives", "It's safe to take it out now.", d.label, MOOD_HAPPY, "A:OK"); }
        else { sfx(SFX_ERROR); ask("Drives", "It's still busy.", "Close what's using it, then try again.", MOOD_SAD, "A:OK"); }
    }
}
static void launch_card(const char *label, const char *icon, const char *desc) {
    USprite *ic = icon ? ui_sprite_find(icon) : 0;
    if (!ic) ic = ui_sprite_find("app-default");
    double t0 = now_s();
    for (;;) {
        double t = now_s(), k = (t - t0) / 0.28; if (k > 1) k = 1;
        double e = 1 - (1 - k) * (1 - k) * (1 - k);                          /* ease out */
        ui_bg(t);
        ui_header(label, "", t, MOOD_WOW);
        ui_win(4, 38, UW - 8, UH - 38 - 30);
        if (ic) {
            int s = 1 + (int)(e * 6 + 0.5); if (s < 1) s = 1;
            int x = UW / 2 - ic->w * s / 2, y = (UH - 30 + 38) / 2 - ic->h * s / 2 - 12;
            ui_sprite_draw(ic, 0, x, y, s, ui_color("text"), t);
        }
        char line[96]; snprintf(line, sizeof line, "Opening %s...", label);
        if (k >= 1) { ui_text_center(UW / 2, UH - 30 - 34, line, 0); if (desc && *desc) ui_text_center(UW / 2, UH - 30 - 21, desc, 1); }
        ui_footer("");
        present();
        if (k >= 1) break;
        usleep(1000000 / 60);
    }
}
static void launch(App *a) {
    int ti = task_find(a->label);
    if (ti >= 0) { task_resume(ti); return; }   /* it's already running: bring it back */
    launch_card(a->label, ui_sprite_find(a->icon) ? a->icon : "app-default", a->desc);
    char cmd[800]; snprintf(cmd, sizeof cmd, "exec ./%s", a->launch);
    if (a->launch[0] == '/') snprintf(cmd, sizeof cmd, "exec %s", a->launch);
    int r = run_app_task(a->dir, cmd, a->label, ui_sprite_find(a->icon) ? a->icon : "app-default");
    if (r == 127) { sfx(SFX_ERROR); ask(a->label, "That app didn't start.", "(see ~/.config/okos/*.log)", MOOD_SAD, "A:OK"); }
}
static void console(void) {
    /* the text console on tty2; Alt+F1 comes back */
    audio_stop();
    plat_suspend();
    {
        char name[40] = "", cmd[200], p[300]; snprintf(p, sizeof p, "%s/console/order.txt", data_dir);
        FILE *f = fopen(p, "r");
        if (f) { for (int i = 0; i <= g_theme && fgets(name, sizeof name, f); i++) {} fclose(f); name[strcspn(name, "\n")] = 0; }
        if (name[0]) { snprintf(cmd, sizeof cmd, "sudo -n setvtrgb %s/console/%s.vtrgb 2>/dev/null", data_dir, name); if (system(cmd)) {} }
    }
    ioctl(0, KDSETMODE, KD_TEXT);   /* the kernel ignores VT switches away from a graphics-mode console */
    if (system("sudo -n /usr/bin/chvt 2 2>/dev/null")) {}
    usleep(500000);
    for (;;) {
        char a[16] = ""; FILE *f = fopen("/sys/class/tty/tty0/active", "r");
        if (f) { if (!fgets(a, sizeof a, f)) a[0] = 0; fclose(f); }
        if (!strncmp(a, "tty1", 4) || !a[0]) break;
        usleep(300000);
    }
    plat_resume();
    audio_start();
}

/* ---------------- Wi-Fi (NetworkManager) ---------------- */
typedef struct { char ssid[64]; int signal, secure, inuse, saved; } Net;
static Net nets[48]; static int nnets = 0, wifi_on = 1, wifi_ok = 1;
static Job scan_job; static int scanning = 0; static double scan_t = -100;
static const char *NMCLI[] = { "sudo", "-n", "/usr/bin/nmcli" };
static void nm_args(const char **out, const char *const *rest) {
    int i = 0;
    for (; i < 3; i++) out[i] = NMCLI[i];
    for (int k = 0; rest[k] && i < 11; k++) out[i++] = rest[k];
    out[i] = 0;
}
static void wifi_scan_start(int rescan) {
    if (scanning) return;
    const char *rest[] = { "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list", "--rescan", rescan ? "yes" : "auto", 0 };
    const char *args[12]; nm_args(args, rest);
    job_start(&scan_job, args);
    scanning = 1; scan_t = now_s();
}
/* nmcli -t escapes ':' in values as "\:" */
static int split_t(char *line, char **f, int max) {
    int n = 0; char *p = line, *w = line; f[n++] = w;
    while (*p) {
        if (*p == '\\' && p[1]) { *w++ = p[1]; p += 2; continue; }
        if (*p == ':' && n < max) { *w++ = 0; p++; f[n++] = w; continue; }
        *w++ = *p++;
    }
    *w = 0;
    return n;
}
static void wifi_scan_finish(void) {
    if (!scanning || !scan_job.done) return;
    scanning = 0;
    if (scan_job.code == 127 || scan_job.code == -1) { wifi_ok = 0; return; }
    wifi_ok = 1;
    /* saved profiles */
    char saved[8192] = "";
    { const char *rest[] = { "-t", "-f", "NAME,TYPE", "connection", "show", 0 }; const char *args[12]; nm_args(args, rest); run_cap((char *const *)args, saved, sizeof saved); }
    { char radio[64] = ""; const char *rest[] = { "radio", "wifi", 0 }; const char *args[12]; nm_args(args, rest); run_cap((char *const *)args, radio, sizeof radio); wifi_on = strncmp(radio, "disabled", 8) != 0; }
    nnets = 0;
    char *save_ptr = 0;
    for (char *line = strtok_r(scan_job.out, "\n", &save_ptr); line && nnets < 48; line = strtok_r(0, "\n", &save_ptr)) {
        char *f[6]; int n = split_t(line, f, 6);
        if (n < 4 || !f[1][0]) continue;
        int dup = -1; for (int i = 0; i < nnets; i++) if (!strcmp(nets[i].ssid, f[1])) dup = i;
        Net *x = dup >= 0 ? &nets[dup] : &nets[nnets];
        int sig = atoi(f[2]), inuse = f[0][0] == '*';
        if (dup >= 0 && x->signal >= sig && !inuse) continue;
        snprintf(x->ssid, sizeof x->ssid, "%s", f[1]);
        x->signal = sig; x->secure = f[3][0] && strcmp(f[3], "--"); x->inuse = inuse || (dup >= 0 && x->inuse);
        char k[80]; snprintf(k, sizeof k, "%s:802-11-wireless", f[1]); x->saved = strstr(saved, k) != 0;
        if (dup < 0) nnets++;
    }
    /* connected first, then by signal */
    for (int i = 0; i < nnets; i++) for (int j = i + 1; j < nnets; j++) {
        int si = nets[i].inuse * 1000 + nets[i].signal, sj = nets[j].inuse * 1000 + nets[j].signal;
        if (sj > si) { Net t = nets[i]; nets[i] = nets[j]; nets[j] = t; }
    }
}
/* runs nmcli with the screen animating; returns its exit code, output in out */
static int nm_busy(const char *title, const char *l1, const char *l2, const char *const *rest, char *out, size_t cap) {
    static Job j; const char *args[12]; nm_args(args, rest);
    job_start(&j, args);
    while (!j.done) { message(title, l1, l2, MOOD_STATIC, 0); usleep(60000); SDL_Event e; while (SDL_PollEvent(&e)) {} }
    if (out) snprintf(out, cap, "%s", j.out);
    return j.code;
}
static void wifi_pick(Net *n) {
    const char *items[3]; int act[3], k = 0;
    if (n->inuse) { items[k] = "Disconnect"; act[k++] = 1; }
    else { items[k] = "Connect"; act[k++] = 0; }
    if (n->saved) { items[k] = "Forget this network"; act[k++] = 2; }
    items[k] = "Cancel"; act[k++] = 3;
    int c = menu_pick(n->ssid, items, k);
    if (c < 0 || act[c] == 3) return;
    char out[2048];
    if (act[c] == 1) {
        const char *rest[] = { "connection", "down", "id", n->ssid, 0 };
        nm_busy("Wi-Fi", "Disconnecting...", n->ssid, rest, out, sizeof out);
    } else if (act[c] == 2) {
        const char *rest[] = { "connection", "delete", "id", n->ssid, 0 };
        nm_busy("Wi-Fi", "Forgetting...", n->ssid, rest, out, sizeof out);
    } else {
        char pw[80] = "";
        int r;
        if (n->secure && !n->saved) {
            if (!keyboard("Wi-Fi password", pw, sizeof pw, "JOIN") || !pw[0]) return;
            const char *rest[] = { "device", "wifi", "connect", n->ssid, "password", pw, 0 };
            r = nm_busy("Wi-Fi", "Connecting...", n->ssid, rest, out, sizeof out);
        } else {
            const char *rest[] = { "device", "wifi", "connect", n->ssid, 0 };
            r = nm_busy("Wi-Fi", "Connecting...", n->ssid, rest, out, sizeof out);
        }
        if (r == 0) { sfx(SFX_DONE); ask("Wi-Fi", "Connected!", n->ssid, MOOD_WOW, "A:Yay"); }
        else {
            sfx(SFX_ERROR);
            char *nl = strchr(out, '\n'); if (nl) *nl = 0;
            const char *why = strstr(out, "Secrets were required") || strstr(out, "802-1X") ? "Wrong password?" : out[0] ? out : "No answer";
            ask("Wi-Fi", "Could not connect.", why, MOOD_SAD, "A:OK");
        }
    }
    wifi_scan_start(0);
}

/* ---------------- settings tab ---------------- */
static int volume_get(void) {
    char out[2048] = ""; char *const a[] = { "amixer", "sget", "Master", 0 };
    if (run_cap(a, out, sizeof out) != 0) return -1;
    char *p = strchr(out, '['); return p ? atoi(p + 1) : -1;
}
static int bright_get(void) {
    char out[64] = ""; char *const a[] = { "atv-brightness", "get", 0 };
    if (run_cap(a, out, sizeof out) != 0) return -1;
    return atoi(out);
}
static void about(void) {
    char kern[128] = "?", mem[64] = "?", cpu[128] = "?";
    FILE *f = fopen("/proc/sys/kernel/osrelease", "r"); if (f) { if (fgets(kern, sizeof kern, f)) kern[strcspn(kern, "\n")] = 0; fclose(f); }
    f = fopen("/proc/meminfo", "r"); if (f) { char l[128]; if (fgets(l, sizeof l, f)) snprintf(mem, sizeof mem, "%ld MB", strtol(l + 9, 0, 10) / 1024); fclose(f); }
    f = fopen("/proc/cpuinfo", "r");
    if (f) { char l[256]; while (fgets(l, sizeof l, f)) if (!strncmp(l, "model name", 10)) { char *c = strchr(l, ':'); if (c) { c += 2; c[strcspn(c, "\n")] = 0; char *a = strstr(c, "(R)"); while (a) { memmove(a, a + 3, strlen(a + 3) + 1); a = strstr(c, "(R)"); } snprintf(cpu, sizeof cpu, "%s", c); } break; } fclose(f); }
    char scr_s[32]; snprintf(scr_s, sizeof scr_s, "%dx%d (%dx)", W, H, UI_VS);
    const char *keys[] = { "Made by", "Web", "System", "Kernel", "CPU", "Memory", "Screen", "Font" };
    const char *vals[] = { "@0kCyb0rg", "okcyborg.com", "Ubuntu 24.04 base", kern, cpu, mem, scr_s, "m5x7 by Daniel Linssen" };
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    for (;;) {
        ui_info("About", os_version(), OS_NAME, "Old-TV comfort for small laptops.", keys, vals, 8, "B:Back", now_s()); present();
        int done = 0;
        while (SDL_PollEvent(&e)) if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == K_B || e.key.keysym.sym == K_A || e.key.keysym.sym == K_MENU)) done = 1;
        if (done) { sfx(SFX_BACK); return; }
        usleep(40000);
    }
}
/* ---------------- remote login (SSH) ---------------- */
static int ssh_on(void) { char out[64] = ""; char *const a[] = { "systemctl", "is-active", "ssh.service", 0 }; run_cap(a, out, sizeof out); return !strncmp(out, "active", 6); }
static void my_ip(char *d, size_t cap) {
    char out[256] = ""; char *const a[] = { "hostname", "-I", 0 }; run_cap(a, out, sizeof out);
    char *sp = strpbrk(out, " \n"); if (sp) *sp = 0;
    snprintf(d, cap, "%s", out[0] ? out : "(no network yet)");
}
static void ssh_info(const char *pw) {
    char ip[64]; my_ip(ip, sizeof ip);
    char cmd[96]; snprintf(cmd, sizeof cmd, "ssh okos@%s", ip);
    const char *keys[] = { "Address", "User", "Password", "On a Mac", "", "Turn off" };
    const char *vals[] = { ip, "okos", pw ? pw : "(shown when you turned it on)", cmd, "(type that in Terminal)", "Settings > Remote login" };
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    for (;;) {
        ui_info("Remote login", "SSH", "Remote login is on", "Computers on this Wi-Fi can log in.", keys, vals, 6, "A:OK", now_s()); present();
        int done = 0; while (SDL_PollEvent(&e)) if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == K_A || e.key.keysym.sym == K_B)) done = 1;
        if (done) { sfx(SFX_SELECT); return; }
        usleep(40000);
    }
}
static void ssh_toggle(void) {
    if (ssh_on()) {
        if (!ask("Remote login", "Turn remote login off?", 0, MOOD_HAPPY, "A:Turn off  B:Cancel")) return;
        if (run_quiet("sudo -n systemctl stop ssh.service ssh.socket >/dev/null 2>&1")) {}
        sfx(SFX_TOGGLE);
        return;
    }
    if (!ask("Remote login", "Let other computers log in", "with a new password (SSH)?", MOOD_WOW, "A:Turn on  B:Cancel")) return;
    /* a fresh, easy-to-type password every time it's turned on */
    static const char *WORDS[] = { "tv", "pixel", "radio", "tape", "neon", "palm", "moon", "robot", "disco", "comet", "mango", "boba", "kiwi", "sushi", "lofi", "zine" };
    unsigned char r[4] = { 0 };
    FILE *f = fopen("/dev/urandom", "rb"); if (f) { if (fread(r, 1, 4, f) != 4) {} fclose(f); }
    char pw[40]; snprintf(pw, sizeof pw, "%s-%s-%02d%02d", WORDS[r[0] % 16], WORDS[r[1] % 16], r[2] % 100, r[3] % 100);
    char cmd[200]; snprintf(cmd, sizeof cmd, "echo 'okos:%s' | sudo -n chpasswd && sudo -n systemctl start ssh.service >/dev/null 2>&1", pw);
    message("Remote login", "Starting...", 0, MOOD_STATIC, 0);
    if (run_quiet(cmd) != 0 || !ssh_on()) { sfx(SFX_ERROR); ask("Remote login", "It didn't start.", "(see ~/.config/okos/home.log)", MOOD_SAD, "A:OK"); return; }
    sfx(SFX_DONE);
    ssh_info(pw);
}

/* ---------------- installing okOS on the computer's own disk ---------------- */
static int is_live(void) {
    static int live = -1;
    if (live < 0) { char c[1024] = ""; FILE *f = fopen("/proc/cmdline", "r"); if (f) { if (!fgets(c, sizeof c, f)) c[0] = 0; fclose(f); } live = strstr(c, "boot=casper") != 0; }
    return live;
}
static void human_size(char *d, size_t cap, long long b) {
    if (b >= 1000000000000LL) snprintf(d, cap, "%.1f TB", b / 1e12);
    else snprintf(d, cap, "%lld GB", b / 1000000000LL);
}
static void install_flow(void) {
    char out[4096] = "";
    char *const a[] = { "sudo", "-n", "/usr/bin/okos-install", "--list", 0 };
    run_cap(a, out, sizeof out);
    char dev[8][64], lab[8][120]; const char *items[9]; int n = 0;
    char *sp = 0;
    for (char *line = strtok_r(out, "\n", &sp); line && n < 8; line = strtok_r(0, "\n", &sp)) {
        char *f[4] = { 0 }; int k = 0; f[k++] = line;
        for (char *p = line; *p && k < 4; p++) if (*p == '|') { *p = 0; f[k++] = p + 1; }
        if (k < 3 || strncmp(f[0], "/dev/", 5)) continue;
        char sz[24]; human_size(sz, sizeof sz, atoll(f[1]));
        snprintf(dev[n], sizeof dev[n], "%s", f[0]);
        snprintf(lab[n], sizeof lab[n], "%s  %s%s%s", f[2], sz, f[3] && f[3][0] ? "  " : "", f[3] ? f[3] : "");
        items[n] = lab[n]; n++;
    }
    if (!n) { sfx(SFX_ERROR); ask("Install " OS_NAME, "No disk to install on.", "(the USB stick okOS runs from isn't offered)", MOOD_SAD, "A:OK"); return; }
    int c = menu_pick("Install on which disk?", items, n);
    if (c < 0) return;
    if (!ask("Install " OS_NAME, "Everything on this disk will be erased:", lab[c], MOOD_WOW, "A:Next  B:Cancel")) return;
    if (!ask("Last check", "Erase it and install " OS_NAME "?", "Your files here come along.", MOOD_SAD, "A:Erase and install  B:Cancel")) return;
    char cmd[300];
    snprintf(cmd, sizeof cmd, "sudo -n /usr/bin/okos-install %s > /tmp/okos-install.log 2>&1 &", dev[c]);
    if (run_quiet("sudo -n rm -f /run/okos-install.status")) {}
    if (run_quiet(cmd)) {}
    /* follow /run/okos-install.status until DONE or FAIL */
    char step[160] = "Starting...", pct[32] = "", fail_[200] = ""; int done = 0;
    SDL_Event e;
    double t0 = now_s();
    while (!done) {
        FILE *f = fopen("/run/okos-install.status", "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof line, f)) {
                line[strcspn(line, "\n")] = 0;
                if (!strncmp(line, "STEP ", 5)) { int a1, b1; char txt[160] = ""; if (sscanf(line + 5, "%d %d %159[^\n]", &a1, &b1, txt) == 3) { snprintf(step, sizeof step, "%d of %d: %s", a1, b1, txt); pct[0] = 0; } }
                else if (!strncmp(line, "PCT ", 4)) snprintf(pct, sizeof pct, "%s%% copied", line + 4);
                else if (!strcmp(line, "DONE")) done = 1;
                else if (!strncmp(line, "FAIL ", 5)) { snprintf(fail_, sizeof fail_, "%s", line + 5); done = 2; }
            }
            fclose(f);
        } else if (now_s() - t0 > 20) { snprintf(fail_, sizeof fail_, "The installer didn't start."); done = 2; }
        char el[48]; int sec = (int)(now_s() - t0); snprintf(el, sizeof el, "%s%s%d:%02d", pct, pct[0] ? "   " : "", sec / 60, sec % 60);
        ui_message("Installing " OS_NAME, step, el, MOOD_STATIC, 0, now_s()); present();
        while (SDL_PollEvent(&e)) {}   /* no cancelling halfway through */
        usleep(200000);
    }
    if (done == 2) { sfx(SFX_ERROR); ask("Install didn't finish", fail_, "(details: /tmp/okos-install.log)", MOOD_SAD, "A:OK"); return; }
    sfx(SFX_DONE);
    if (ask(OS_NAME " is installed!", "Take out the USB stick,", "then restart.", MOOD_WOW, "A:Restart  B:Later")) {
        settings_save(); message("See you soon!", "Restarting...", 0, MOOD_SLEEP, 0); audio_stop(); sync();
        if (run_quiet("sudo -n /usr/bin/systemctl reboot")) {}
        sleep(10);
    }
}



/* ---------------- time zone ---------------- */
static void tz_current(char *d, size_t cap) {
    char buf[256] = ""; ssize_t n = readlink("/etc/localtime", buf, sizeof buf - 1);
    if (n > 0) { buf[n] = 0; char *z = strstr(buf, "zoneinfo/"); snprintf(d, cap, "%s", z ? z + 9 : buf); }
    else snprintf(d, cap, "UTC");
}
static void tz_city(char *d, size_t cap, const char *zone) {   /* "America/Los_Angeles" -> "Los Angeles" */
    const char *c = strrchr(zone, '/'); snprintf(d, cap, "%s", c ? c + 1 : zone);
    for (char *q = d; *q; q++) if (*q == '_') *q = ' ';
}
static int str_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
/* a full-screen list to choose from (for lists longer than a menu) */
static int pick_list(const char *title, const char *const *items, int n, int sel) {
    URow rows[64]; int top = 0; double sel_t = now_s();
    SDL_EnableKeyRepeat(300, 60); plat_text_mode(1);
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    for (;;) {
        double t = now_s();
        if (sel < top) top = sel;
        if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        for (int i = 0; i < UVIS && top + i < n; i++) rows[i].main = items[top + i];
        char st[40]; status_text(st, sizeof st);
        ui_bg(t); ui_header(title, st, t, MOOD_HAPPY);
        ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t, 0);
        ui_footer_badge(""); ui_footer("A:Choose  B:Back  L/R:Page  Type a letter to jump");
        present();
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; plat_text_mode(0); return -1; }
            if (e.type != SDL_KEYDOWN) continue;
            int kk = e.key.keysym.sym;
            if (kk & K_TEXT) {   /* typing a letter jumps to the first entry starting with it */
                int ch = tolower(kk & 0xFF);
                for (int j = 1; j <= n; j++) { int q = (sel + j) % n; if (tolower((unsigned char)items[q][0]) == ch) { sel = q; sfx(SFX_MOVE); sel_t = t; break; } }
                continue;
            }
            switch (kk) {
            case K_UP: sel = (sel + n - 1) % n; sfx(SFX_MOVE); sel_t = t; break;
            case K_DOWN: sel = (sel + 1) % n; sfx(SFX_MOVE); sel_t = t; break;
            case K_LEFT: case K_L1: sel = sel - UVIS < 0 ? 0 : sel - UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_RIGHT: case K_R1: sel = sel + UVIS >= n ? n - 1 : sel + UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_A: case K_START: sfx(SFX_SELECT); plat_text_mode(0); return sel;
            case K_B: case K_MENU: sfx(SFX_BACK); plat_text_mode(0); return -1;
            }
        }
        usleep(1000000 / 20);
    }
}
static void tz_collect(const char *dir, const char *prefix, char ***v, int *n, int *cap) {
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "posix") || !strcmp(e->d_name, "right")) continue;
        char p[600], z[200]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        snprintf(z, sizeof z, "%s%s%s", prefix, prefix[0] ? "/" : "", e->d_name);
        struct stat st; if (stat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) tz_collect(p, z, v, n, cap);
        else { if (*n == *cap) { *cap = *cap ? *cap * 2 : 128; *v = realloc(*v, sizeof(char *) * (size_t)*cap); } (*v)[(*n)++] = strdup(z); }
    }
    closedir(d);
}
static void tz_pick(void) {
    static const char *REG[] = { "America", "Europe", "Asia", "Australia", "Pacific", "Africa", "Atlantic", "Indian", "UTC" };
    int nreg = sizeof REG / sizeof REG[0];
    char cur[200]; tz_current(cur, sizeof cur);
    int rsel = 0; for (int i = 0; i < nreg; i++) if (!strncmp(cur, REG[i], strlen(REG[i]))) rsel = i;
    int r = pick_list("Time zone: region", REG, nreg, rsel);
    if (r < 0) return;
    char zone[200];
    if (!strcmp(REG[r], "UTC")) snprintf(zone, sizeof zone, "UTC");
    else {
        char **v = 0; int n = 0, cap = 0; char dir[300]; snprintf(dir, sizeof dir, "/usr/share/zoneinfo/%s", REG[r]);
        tz_collect(dir, "", &v, &n, &cap);
        if (!n) { free(v); return; }
        qsort(v, (size_t)n, sizeof(char *), str_cmp);
        char **lab = malloc(sizeof(char *) * (size_t)n); int csel = 0;
        for (int i = 0; i < n; i++) {
            lab[i] = strdup(v[i]); for (char *q = lab[i]; *q; q++) if (*q == '_') *q = ' ';
            char full[300]; snprintf(full, sizeof full, "%s/%s", REG[r], v[i]); if (!strcmp(full, cur)) csel = i;
        }
        char title[64]; snprintf(title, sizeof title, "Time zone: %s", REG[r]);
        int c = pick_list(title, (const char *const *)lab, n, csel);
        if (c >= 0) snprintf(zone, sizeof zone, "%s/%s", REG[r], v[c]);
        for (int i = 0; i < n; i++) { free(v[i]); free(lab[i]); }
        free(v); free(lab);
        if (c < 0) return;
    }
    char cmd[400];
    snprintf(cmd, sizeof cmd, "sudo -n timedatectl set-timezone '%s' >/dev/null 2>&1 || sudo -n ln -sf '/usr/share/zoneinfo/%s' /etc/localtime", zone, zone);
    if (run_quiet(cmd)) {}
    snprintf(cmd, sizeof cmd, "echo '%s' | sudo -n tee /etc/timezone >/dev/null 2>&1", zone); if (run_quiet(cmd)) {}
    setenv("TZ", zone, 1); tzset();   /* this process and every app started from now on */
    if (run_quiet("sudo -n timedatectl set-ntp true >/dev/null 2>&1")) {}
    sfx(SFX_DONE);
}

/* ---------------- battery saver + lid ---------------- */
static int saver_applied = -1, saver_bright = -1;
static void saver_apply(int force) {
    int dis = 0; plat_battery(&dis);
    int want = g_saver == 2 || (g_saver == 1 && dis);
    if (want == saver_applied && !force) return;
    static char normal[32] = "", slow[32] = "";
    if (!normal[0]) {   /* what this CPU offers: the gentlest "slow" and Ubuntu's usual "normal" */
        char av[256] = ""; FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors", "r");
        if (f) { if (!fgets(av, sizeof av, f)) av[0] = 0; fclose(f); }
        snprintf(normal, sizeof normal, "%s", strstr(av, "schedutil") ? "schedutil" : strstr(av, "ondemand") ? "ondemand" : "performance");
        snprintf(slow, sizeof slow, "%s", strstr(av, "conservative") ? "conservative" : "powersave");
        if (!av[0]) { normal[0] = 'x'; normal[1] = 0; slow[0] = 0; }   /* no cpufreq (a VM): nothing to switch */
    }
    if (slow[0]) {
        char cmd[300]; snprintf(cmd, sizeof cmd, "sudo -n sh -c 'for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do echo %s > $g; done' >/dev/null 2>&1", want ? slow : normal);
        if (run_quiet(cmd)) {}
    }
    if (want && saver_applied != 1) {   /* dim to 40% at most, and remember where it was */
        int b = bright_get();
        if (b > 40) { saver_bright = b; if (run_quiet("atv-brightness 40 >/dev/null 2>&1")) {} }
    } else if (!want && saver_applied == 1 && saver_bright > 0) {
        char cmd[64]; snprintf(cmd, sizeof cmd, "atv-brightness %d >/dev/null 2>&1", saver_bright); if (run_quiet(cmd)) {}
        saver_bright = -1;
    }
    saver_applied = want;
}
static const char *LIDCONF = "/etc/systemd/logind.conf.d/okos-lid.conf";
static int lid_sleeps(void) {   /* 1 = closing the lid sleeps (the default), 0 = keeps running */
    FILE *f = fopen(LIDCONF, "r"); if (!f) return 1;
    char l[128]; int r = 1; while (fgets(l, sizeof l, f)) if (!strncmp(l, "HandleLidSwitch=ignore", 22)) r = 0;
    fclose(f); return r;
}
static void lid_set(int sleeps) {
    const char *v = sleeps ? "suspend" : "ignore";
    char cmd[600];
    snprintf(cmd, sizeof cmd, "printf '[Login]\\nHandleLidSwitch=%s\\nHandleLidSwitchExternalPower=%s\\nHandleLidSwitchDocked=ignore\\n' | sudo -n tee %s >/dev/null 2>&1 && sudo -n systemctl kill -s HUP systemd-logind >/dev/null 2>&1", v, v, LIDCONF);
    if (run_quiet(cmd)) {}
}

/* ---------------- sleep screen ---------------- */
/* after a few idle minutes the laptop dozes off and drifts around; later the backlight goes off.
   Any key wakes it (that key is swallowed). OKOS_DOZE / OKOS_DARK = seconds, for testing. */
static double doze_after(void) { const char *e = getenv("OKOS_DOZE"); return e ? atof(e) : 180; }
static double dark_after(void) { const char *e = getenv("OKOS_DARK"); return e ? atof(e) : 600; }
static void doze(double idle_since) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {}
    double last = now_s(), x = UW / 2 - 36, y = UH / 2 - 52, dx = 7, dy = 4.5;
    int dark = 0, woke = 0;
    while (!woke && !g_quit) {
        double t = now_s(), dt = t - last; last = t;
        if (dt > 0.5) dt = 0.5;
        if (!dark && t - idle_since > dark_after()) dark = run_quiet("atv-brightness off >/dev/null 2>&1") == 0 ? 1 : -1;
        if (dark != 1) {
            x += dx * dt; y += dy * dt;
            if (x < 6) { x = 6; dx = -dx; } if (x > UW - 80) { x = UW - 80; dx = -dx; }
            if (y < 16) { y = 16; dy = -dy; } if (y > UH - 112) { y = UH - 112; dy = -dy; }
            ui_bg(t);
            ui_mascot((int)x, (int)y, 3, MOOD_SLEEP, t);
            for (int k = 0; k < 3; k++) {   /* little z's floating up */
                double ph = fmod(t * 0.5 + k / 3.0, 1.0);
                int zx = (int)x + 66 + (int)(ph * 14) + (int)(sin(t * 2 + k) * 2), zy = (int)y + 10 - (int)(ph * 26);
                ui_text_color(zx, zy, ph < 0.4 ? "z" : "Z", ui_color(ph > 0.8 ? "dim" : "text"), 2);
            }
            char st[40]; status_text(st, sizeof st);
            ui_text_center((int)x + 36, (int)y + 88, st, 1);
            present();
        }
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type == SDL_KEYDOWN) woke = 1;
        }
        usleep(dark == 1 ? 150000 : 1000000 / 20);
    }
    if (dark == 1) { if (run_quiet("atv-brightness restore >/dev/null 2>&1")) {} }
    usleep(150000);
    while (SDL_PollEvent(&e)) {}
}

/* ---------------- battery ---------------- */
static void battery_watch(void) {
    static int warned = 101; static double next = 0;
    double t = now_s(); if (t < next) return; next = t + 15;
    saver_apply(0);
    int dis = 0, pct = plat_battery(&dis);
    if (pct < 0) return;
    if (!dis) { warned = 101; return; }   /* plugged in: warn again next time */
    int level = pct <= 5 ? 5 : pct <= 15 ? 15 : 101;
    if (level >= warned) return;
    warned = level;
    char l1[64]; snprintf(l1, sizeof l1, "Battery is at %d%%.", pct);
    sfx(SFX_ERROR);
    ask(level == 5 ? "Battery almost empty" : "Battery low", l1, level == 5 ? "Plug in now, or it will turn off soon." : "Time to find the charger.", MOOD_SAD, "A:OK");
}

/* ---------------- system updates (installed systems only) ---------------- */
static int sh_cap(const char *cmd, char *out, size_t cap) { char *const a[] = { "sh", "-c", (char *)cmd, 0 }; return run_cap(a, out, cap); }
static int count_lines(const char *path, const char *prefix) {
    FILE *f = fopen(path, "r"); if (!f) return 0;
    char l[512]; int n = 0; size_t L = strlen(prefix);
    while (fgets(l, sizeof l, f)) if (!strncmp(l, prefix, L)) n++;
    fclose(f); return n;
}

/* ---------------- okOS updates (okos-update: GitHub releases, or a bundle file) ---------------- */
static char okos_new[32];               /* a newer okOS that's ready to download, "" if none known */
static long long okos_new_size;
static volatile int okos_check_now;      /* set when Settings opens: look again soon */
static void *okos_check_thread(void *a) {
    (void)a;
    for (;;) {
        okos_check_now = 0;
        char out[256] = ""; char *const args[] = { "okos-update", "check", 0 };
        if (run_cap(args, out, sizeof out) == 0 && !strncmp(out, "UPDATE ", 7)) {
            char v[32] = ""; long long z = 0;
            if (sscanf(out + 7, "%31s %lld", v, &z) >= 1) { snprintf(okos_new, sizeof okos_new, "%s", v); okos_new_size = z; }
        } else if (!strncmp(out, "UPTODATE", 8)) okos_new[0] = 0;
        int wait = strncmp(out, "OFFLINE", 7) ? 6 * 3600 : 600;   /* offline: try again in 10 minutes */
        for (int i = 0; i < wait && !(okos_check_now && i >= 60); i++) sleep(1);   /* Settings opening looks again (at most once a minute) */
    }
    return 0;
}
static void okos_check_start(void) {
    static int started = 0; if (started) return; started = 1;
    pthread_t th; if (pthread_create(&th, 0, okos_check_thread, 0) == 0) pthread_detach(th);
}
static void restart_home(void) {   /* the session brings the new home screen straight back */
    settings_save(); audio_stop(); plat_suspend(); exit(0);
}
/* runs okos-update install [file] in the background and shows its progress; 1 = installed */
static int okos_install(const char *file) {
    if (run_quiet("sudo -n rm -f /run/okos-update.status")) {}
    char cmd[900];
    if (file) { char q[700]; size_t o = 0; q[o++] = '\'';
        for (const char *s = file; *s && o + 5 < sizeof q; s++) { if (*s == '\'') { memcpy(q + o, "'\\''", 4); o += 4; } else q[o++] = *s; }
        q[o++] = '\''; q[o] = 0;
        snprintf(cmd, sizeof cmd, "sudo -n okos-update install %s >/dev/null 2>&1 &", q); }
    else snprintf(cmd, sizeof cmd, "sudo -n okos-update install >/dev/null 2>&1 &");
    if (run_quiet(cmd)) {}
    char step[120] = "Getting ready...", ver[32] = ""; int pct = -1, done = 0, failed = 0; double t0 = now_s();
    while (!done && !failed) {
        FILE *f = fopen("/run/okos-update.status", "r");
        if (f) {
            char l[200];
            while (fgets(l, sizeof l, f)) {
                l[strcspn(l, "\n")] = 0;
                if (!strncmp(l, "STEP ", 5)) { snprintf(step, sizeof step, "%s...", l + 5); pct = -1; }
                else if (!strncmp(l, "PCT ", 4)) pct = atoi(l + 4);
                else if (!strncmp(l, "DONE ", 5)) { done = 1; snprintf(ver, sizeof ver, "%s", l + 5); }
                else if (!strncmp(l, "FAIL ", 5)) { failed = 1; snprintf(step, sizeof step, "%s", l + 5); }
            }
            fclose(f);
        }
        if (now_s() - t0 > 3600) { failed = 1; snprintf(step, sizeof step, "It took too long."); }
        char l2[48] = ""; if (pct >= 0 && pct <= 100) snprintf(l2, sizeof l2, "%d%%", pct);
        ui_message("okOS update", step, l2, MOOD_STATIC, 0, now_s()); present();
        SDL_Event e; while (SDL_PollEvent(&e)) {}   /* no stopping halfway */
        usleep(200000);
    }
    if (failed) { sfx(SFX_ERROR); ask("okOS update", "The update didn't finish.", step, MOOD_SAD, "A:OK"); return 0; }
    okos_new[0] = 0;
    char l1[64]; snprintf(l1, sizeof l1, "okOS %s is installed!", ver);
    sfx(SFX_DONE); ask("okOS update", l1, "A fresh start for the home screen...", MOOD_HAPPY, "A:OK");
    return 1;
}

static void system_updates(void) {
    {   /* okOS itself first */
        char out[256] = "";
        static Job oj; const char *oa[] = { "okos-update", "check", 0 };
        job_start(&oj, oa);
        while (!oj.done) { message("System updates", "Looking for a new okOS...", "(this needs the internet)", MOOD_STATIC, 0); usleep(60000); SDL_Event e; while (SDL_PollEvent(&e)) {} }
        snprintf(out, sizeof out, "%s", oj.out);
        if (!strncmp(out, "UPDATE ", 7)) {
            char v[32] = ""; long long z = 0; sscanf(out + 7, "%31s %lld", v, &z);
            char l1[80], l2[80]; snprintf(l1, sizeof l1, "okOS %s is ready!", v);
            if (z > 0) snprintf(l2, sizeof l2, "Install it now? (%.0f MB, keeps your files)", z / 1e6); else snprintf(l2, sizeof l2, "Install it now? (keeps your files)");
            if (ask("System updates", l1, l2, MOOD_WOW, "A:Install  B:Later")) { if (okos_install(0)) restart_home(); return; }
            if (is_live()) return;
        } else if (strncmp(out, "UPTODATE", 8)) {   /* OFFLINE, or no okos-update: say so instead of a quiet "up to date" */
            sfx(SFX_ERROR);
            ask("System updates", "Couldn't reach okOS updates on GitHub.", "Check Wi-Fi and the clock, then try again.", MOOD_SAD, "A:OK");
        }
    }
    if (is_live()) {   /* running from the USB stick: Ubuntu's updates would only fill the RAM */
        sfx(SFX_DONE); ask("System updates", "okOS is up to date.", "(Running from the USB stick: updates last until restart.)", MOOD_HAPPY, "A:OK");
        return;
    }
    static Job j;
    const char *args[] = { "sudo", "-n", "apt-get", "-q", "update", 0 };
    job_start(&j, args);
    while (!j.done) { message("System updates", "Checking for updates...", "(this needs the internet)", MOOD_STATIC, 0); usleep(60000); SDL_Event e; while (SDL_PollEvent(&e)) {} }
    if (j.code != 0 || strstr(j.out, "Err:") || strstr(j.out, "Could not resolve")) { sfx(SFX_ERROR); ask("System updates", "Couldn't reach the update server.", "Check Wi-Fi and try again.", MOOD_SAD, "A:OK"); return; }
    char out[256] = "";
    sh_cap("apt-get -s -q upgrade 2>/dev/null | grep -c '^Inst '", out, sizeof out);
    int n = atoi(out);
    if (n <= 0) { sfx(SFX_DONE); ask("System updates", "Everything is up to date.", 0, MOOD_HAPPY, "A:OK"); return; }
    char l1[80]; snprintf(l1, sizeof l1, "%d update%s ready.", n, n == 1 ? " is" : "s are");
    if (!ask("System updates", l1, "Install them now? (keep it plugged in)", MOOD_WOW, "A:Install  B:Later")) return;
    if (run_quiet("rm -f /tmp/okos-apt.log /tmp/okos-apt.done")) {}
    if (run_quiet("sudo -n sh -c 'DEBIAN_FRONTEND=noninteractive apt-get -y -q -o Dpkg::Options::=--force-confdef -o Dpkg::Options::=--force-confold upgrade "
                  "> /tmp/okos-apt.log 2>&1; echo $? > /tmp/okos-apt.done' >/dev/null 2>&1 &")) {}
    double t0 = now_s(); int code = -1;
    for (;;) {
        FILE *f = fopen("/tmp/okos-apt.done", "r");
        if (f) { if (fscanf(f, "%d", &code) != 1) code = 1; fclose(f); break; }
        int got = count_lines("/tmp/okos-apt.log", "Get:"), set = count_lines("/tmp/okos-apt.log", "Setting up ");
        char l1b[80], l2b[48]; int sec = (int)(now_s() - t0);
        if (set > 0) snprintf(l1b, sizeof l1b, "Installing... %d of %d", set > n ? n : set, n);
        else if (got > 0) snprintf(l1b, sizeof l1b, "Downloading... %d of %d", got > n ? n : got, n);
        else snprintf(l1b, sizeof l1b, "Getting ready...");
        snprintf(l2b, sizeof l2b, "%d:%02d", sec / 60, sec % 60);
        ui_message("System updates", l1b, l2b, MOOD_STATIC, 0, now_s()); present();
        SDL_Event e; while (SDL_PollEvent(&e)) {}   /* no stopping halfway */
        usleep(250000);
    }
    if (code != 0) { sfx(SFX_ERROR); ask("Updates didn't finish", "Something went wrong.", "(details: /tmp/okos-apt.log)", MOOD_SAD, "A:OK"); return; }
    sfx(SFX_DONE);
    if (access("/var/run/reboot-required", F_OK) == 0) {
        if (ask("Updates installed!", "A restart finishes the job.", 0, MOOD_WOW, "A:Restart  B:Later")) {
            settings_save(); message("See you soon!", "Restarting...", 0, MOOD_SLEEP, 0); audio_stop(); sync();
            if (run_quiet("sudo -n /usr/bin/systemctl reboot")) {}
            sleep(10);
        }
    } else ask("Updates installed!", "All done.", 0, MOOD_HAPPY, "A:OK");
}

static void power_menu(void) {
    const char *items[] = { "Power off", "Restart", "Sleep", "Cancel" };
    int c = menu_pick("Power", items, 4);
    if (c == 0 && ask("Power off?", "Turn the computer off?", 0, MOOD_SLEEP, "A:Power off  B:Cancel")) {
        settings_save(); message("Good night!", "Turning off...", 0, MOOD_SLEEP, 0); audio_stop(); sync();
        if (run_quiet("sudo -n /usr/bin/systemctl poweroff")) {}
        sleep(10);
    } else if (c == 1 && ask("Restart?", "Restart the computer?", 0, MOOD_SLEEP, "A:Restart  B:Cancel")) {
        settings_save(); message("See you soon!", "Restarting...", 0, MOOD_SLEEP, 0); audio_stop(); sync();
        if (run_quiet("sudo -n /usr/bin/systemctl reboot")) {}
        sleep(10);
    } else if (c == 2) {
        message("Sleepy time", "Going to sleep...", 0, MOOD_SLEEP, 0); usleep(400000);
        if (run_quiet("sudo -n /usr/bin/systemctl suspend")) {}
    }
}

/* ---------------- the home screen ---------------- */
static void home(void) {
    int sel[3] = { 0, 0, 0 }, top[3] = { 0, 0, 0 };
    double sel_t = now_s();
    char sidebuf[64][40];
    URow rows[64]; int sact[64] = { 0 };
    enum { S_THEME, S_SOUNDS, S_VOL, S_BRI, S_TZ, S_SAVER, S_LID, S_SSH, S_INSTALL, S_UPDATES, S_ABOUT, S_POWER };
    const char *status = 0; double status_until = 0;
    apps_scan();
    wifi_scan_start(0);
    SDL_EnableKeyRepeat(300, 70);
    double idle_since = now_s();
    okos_check_start();
    while (!g_quit) {
        double t = now_s();
        wifi_scan_finish();
        battery_watch();
        if (t - idle_since > doze_after()) { doze(idle_since); idle_since = now_s(); continue; }
        memset(rows, 0, sizeof rows);
        int n = 0; const char *hints = "A:Open  L/R:Tab  SELECT:Theme", *empty = 0, *badge = 0;
        int vol = -2, bri = -2;
        int nrun = 0;
        static int runmap[64];   /* Apps rows: >= 0 a running task (Win+N), -1 not running */
        if (g_tab == 1) {   /* Apps: each app once; a running one says so (Win+N). Running things that aren't in the list come first */
            static int last_ntasks = 0, last_orph = 0;
            tasks_reap();
            int orph[8], norph = 0;
            for (int i = 0; i < ntasks; i++) {
                int found = 0; for (int a = 0; a < napps; a++) if (!strcmp(apps[a].label, tasks[i].label)) found = 1;
                if (!found) orph[norph++] = i;
            }
            if (ntasks != last_ntasks) { sel[1] += norph - last_orph; if (sel[1] < 0) sel[1] = 0; last_ntasks = ntasks; last_orph = norph; }   /* stay on the same app */
            static char wn[16][16];
            for (int o = 0; o < norph; o++) {
                int i = orph[o];
                snprintf(wn[n], sizeof wn[n], "Win+%d", i + 1);
                rows[n].main = tasks[i].label; rows[n].side = wn[n]; rows[n].tone = 1;
                rows[n].icon = ui_sprite_find(tasks[i].icon) ? tasks[i].icon : "app-default"; runmap[n] = i; n++; nrun++;
            }
            for (int a = 0; a < napps && n < 60; a++) {
                int ti = task_find(apps[a].label);
                rows[n].main = apps[a].label; rows[n].tone = ti >= 0 ? 1 : 0; runmap[n] = ti;
                if (ti >= 0) { snprintf(wn[n], sizeof wn[n], "Win+%d", ti + 1); rows[n].side = wn[n]; } else rows[n].side = "";
                rows[n].icon = ui_sprite_find(apps[a].icon) ? apps[a].icon : "app-default"; n++;
            }
            runmap[n] = -1;
            rows[n].main = "Console"; rows[n].side = ""; rows[n].tone = 4; rows[n].icon = "app-console"; n++;
            empty = "No apps yet.\nPut one in ~/Apps";
            hints = sel[1] < n && runmap[sel[1]] >= 0 ? "A:Back to it  X:Quit it  L/R:Tab  MENU:Power" : "A:Open  L/R:Tab  SELECT:Theme  MENU:Power";
        } else if (g_tab == 2) {   /* Wi-Fi */
            if (!wifi_ok) { empty = "Wi-Fi isn't available here."; }
            else {
                rows[n].main = "Wi-Fi"; rows[n].side = wifi_on ? "On" : "Off"; rows[n].tone = 4; n++;
                for (int i = 0; i < nnets && n < 60; i++) {
                    snprintf(sidebuf[n], sizeof sidebuf[0], "%s%d%%%s", nets[i].inuse ? "connected  " : nets[i].saved ? "saved  " : "", nets[i].signal, nets[i].secure ? " *" : "");
                    rows[n].main = nets[i].ssid; rows[n].side = sidebuf[n]; rows[n].tone = nets[i].inuse ? 1 : 0; n++;
                }
                if (wifi_on && !nnets) { rows[n].main = scanning ? "Looking for networks..." : "No Wi-Fi networks found"; rows[n].side = ""; rows[n].tone = 3; n++; }
            }
            if (scanning) badge = "Scanning";
            hints = "A:Join  X:Scan  L/R:Tab";
            if (!scanning && t - scan_t > 20) wifi_scan_start(0);
        } else {   /* Settings */
            static int vcache = -2, bcache = -2; static double vt = -10;
            if (t - vt > 3) { vcache = volume_get(); bcache = bright_get(); vt = t; }
            vol = vcache; bri = bcache;
            snprintf(sidebuf[0], 40, "%s", ui_theme_name(g_theme));
            int na = 0;
#define SROW(act, ...) do { sact[na++] = act; rows[n++] = (URow){ __VA_ARGS__ }; } while (0)
            SROW(S_THEME, "Theme", sidebuf[0], 0);
            SROW(S_SOUNDS, "Menu sounds", g_sounds ? "On" : "Off", 0);
            if (vol >= 0) snprintf(sidebuf[2], 40, "%d%%", vol); else snprintf(sidebuf[2], 40, "-");
            SROW(S_VOL, "Volume", sidebuf[2], 0);
            if (bri >= 0) snprintf(sidebuf[3], 40, "%d%%", bri); else snprintf(sidebuf[3], 40, "-");
            SROW(S_BRI, "Brightness", sidebuf[3], 0);
            { static char tzs[64]; char z[200]; tz_current(z, sizeof z); tz_city(tzs, sizeof tzs, z);
              SROW(S_TZ, "Time zone", tzs, 0); }
            static const char *SAVER[] = { "Off", "On battery", "Always" };
            SROW(S_SAVER, "Battery saver", SAVER[g_saver], saver_applied == 1 ? 1 : 0);
            SROW(S_LID, "Closing the lid", lid_sleeps() ? "Sleeps" : "Keeps running", 0);
            static int ssh_cache = -1; static double ssh_t = -10; static char ssh_side[64];
            if (t - ssh_t > 3) { ssh_cache = ssh_on(); ssh_t = t; if (ssh_cache) { char ip[48]; my_ip(ip, sizeof ip); snprintf(ssh_side, sizeof ssh_side, "On  %s", ip); } else snprintf(ssh_side, sizeof ssh_side, "Off"); }
            SROW(S_SSH, "Remote login (SSH)", ssh_side, ssh_cache ? 1 : 0);
            if (is_live()) SROW(S_INSTALL, "Install " OS_NAME " on this computer...", "", 4);
            { static char upd[48]; if (okos_new[0]) snprintf(upd, sizeof upd, "okOS %s ready", okos_new); else upd[0] = 0;
              SROW(S_UPDATES, "System updates...", upd, okos_new[0] ? 1 : 4); }
            SROW(S_ABOUT, "About " OS_NAME, "", 0);
            SROW(S_POWER, "Power...", "", 4);
#undef SROW
            hints = "A:Change  L/R:Tab  MENU:Power";
        }
        int tb = g_tab;
        if (sel[tb] >= n) sel[tb] = n ? n - 1 : 0;
        if (sel[tb] < top[tb]) top[tb] = sel[tb];
        if (sel[tb] >= top[tb] + UVIS) top[tb] = sel[tb] - UVIS + 1;
        draw_home_frame(rows + top[tb], n, sel[tb], top[tb], t, empty, hints, badge, sel_t);
        if (t < status_until && status) ui_toast(status);
        present();

        if (want_drive[0]) { char dv[64]; snprintf(dv, sizeof dv, "%s", want_drive); want_drive[0] = 0; drive_sheet(dv); continue; }
        SDL_Event e; int touched = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            touched = 1;
            int k = e.key.keysym.sym, s = sel[tb];
            if (k == K_SWITCH) {
                int pid = plat_take_switch();
                if (pid == -3) { char dv[64]; snprintf(dv, sizeof dv, "%s", plat_take_switch_drive()); drive_sheet(dv); continue; }
                for (int j = 0; j < ntasks; j++) if (tasks[j].pid == pid) { task_resume(j); break; }
                continue;
            }
            switch (k) {
            case K_UP: if (n) { sel[tb] = (s + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { sel[tb] = (s + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_L1: g_tab = (g_tab + 2) % 3; sfx(SFX_TAB); settings_save(); sel_t = t; if (g_tab == 0) okos_check_now = 1; break;
            case K_R1: g_tab = (g_tab + 1) % 3; sfx(SFX_TAB); settings_save(); sel_t = t; if (g_tab == 1) apps_scan(); if (g_tab == 0) okos_check_now = 1; break;
            case K_SELECT: g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); settings_save(); sfx(SFX_TOGGLE);
                status = ui_theme_name(g_theme); status_until = t + 1.2; break;
            case K_MENU: power_menu(); break;
            case K_X:
                if (tb == 2) { wifi_scan_start(1); sfx(SFX_SELECT); }
                else if (tb == 1 && s < n && runmap[s] >= 0) {
                    int ti = runmap[s];
                    char l2[96]; snprintf(l2, sizeof l2, "Quit %s?", tasks[ti].label);
                    if (ask(tasks[ti].label, l2, "It's running in the background.", MOOD_WOW, "A:Quit it  B:Keep it")) { task_stop(ti); sfx(SFX_DONE); }
                }
                break;
            case K_LEFT: case K_RIGHT:
                if (tb == 0 && s < n && sact[s] == S_SAVER) { g_saver = (g_saver + (k == K_RIGHT ? 1 : 2)) % 3; settings_save(); saver_apply(1); sfx(SFX_TOGGLE); }
                else if (tb == 0 && s < n && sact[s] == S_LID) { lid_set(!lid_sleeps()); sfx(SFX_TOGGLE); }
                else if (tb == 0 && (s == 2 || s == 3)) {
                    char cmd[128];
                    if (s == 2) snprintf(cmd, sizeof cmd, "amixer -q sset Master 5%%%c unmute >/dev/null 2>&1", k == K_RIGHT ? '+' : '-');
                    else snprintf(cmd, sizeof cmd, "atv-brightness %s >/dev/null 2>&1", k == K_RIGHT ? "up" : "down");
                    if (run_quiet(cmd)) {}
                    sfx(SFX_MOVE);
                    vol = volume_get(); bri = bright_get();
                } else if (tb == 0 && s == 0) { g_theme = (g_theme + (k == K_RIGHT ? 1 : ui_theme_count() - 1)) % ui_theme_count(); ui_set_theme(g_theme); settings_save(); sfx(SFX_TOGGLE); }
                break;
            case K_A: case K_START:
                if (!n) break;
                sfx(SFX_SELECT);
                if (tb == 1) {
                    if (s < nrun) task_resume(runmap[s]);
                    else if (s - nrun < napps) launch(&apps[s - nrun]); else console();
                    apps_scan(); SDL_EnableKeyRepeat(300, 70);
                } else if (tb == 2) {
                    if (s == 0) {
                        const char *rest[] = { "radio", "wifi", wifi_on ? "off" : "on", 0 };
                        nm_busy("Wi-Fi", wifi_on ? "Turning Wi-Fi off..." : "Turning Wi-Fi on...", 0, rest, 0, 0);
                        wifi_on = !wifi_on; nnets = 0; if (wifi_on) wifi_scan_start(1);
                    } else if (s - 1 < nnets) wifi_pick(&nets[s - 1]);
                    else { wifi_scan_start(1); sfx(SFX_SELECT); }   /* the "no networks" row: look again */
                    SDL_EnableKeyRepeat(300, 70);
                } else {
                    int act = s < n ? sact[s] : -1;
                    if (act == S_THEME) { g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); settings_save(); }
                    else if (act == S_SOUNDS) { g_sounds = !g_sounds; settings_save(); if (g_sounds) audio_start(); }
                    else if (act == S_VOL || act == S_BRI) { /* A = step up */
                        if (run_quiet(act == S_VOL ? "amixer -q sset Master 10%+ unmute >/dev/null 2>&1" : "atv-brightness up >/dev/null 2>&1")) {}
                    }
                    else if (act == S_TZ) tz_pick();
                    else if (act == S_SAVER) { g_saver = (g_saver + 1) % 3; settings_save(); saver_apply(1); }
                    else if (act == S_LID) lid_set(!lid_sleeps());
                    else if (act == S_SSH) ssh_toggle();
                    else if (act == S_INSTALL) install_flow();
                    else if (act == S_UPDATES) system_updates();
                    else if (act == S_ABOUT) about();
                    else if (act == S_POWER) power_menu();
                    SDL_EnableKeyRepeat(300, 70);
                }
                break;
            case K_B: break;
            }
        }
        if (touched) idle_since = now_s();   /* after the action, so time spent in an app doesn't count */
        usleep(1000000 / 15);
    }
}

/* okos-home --splash: the boot screen, shown by okos-splash.service until the session starts */
static int splash(void) {
    const char *tf = getenv("OKOS_THEME_FILE");
    FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); }
    if (SDL_Init(SDL_INIT_VIDEO) < 0) return 1;
    for (int tries = 0; !(scr = SDL_SetVideoMode(640, 480, 32, 0)) && tries < 100; tries++) usleep(100000);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    for (;;) {
        double t = now_s();
        ui_bg(t);
        ui_header(OS_NAME, os_version(), t, MOOD_SLEEP);
        int x = 4, y = 38, w = UW - 8, h = UH - 38 - 8;
        ui_win(x, y, w, h);
        ui_mascot(UW / 2 - 36, y + h / 2 - 50, 3, MOOD_STATIC, t);   /* busy: its Wi-Fi waves go out */
        static const char *dots[4] = { "waking up", "waking up.", "waking up..", "waking up..." };
        ui_text(UW / 2 - 30, y + h / 2 + 40, dots[(int)(t * 2) % 4], 1);
        present();
        usleep(120000);
        if (plat_display_gone()) {   /* the real GPU driver took over from the firmware framebuffer */
            plat_suspend(); usleep(300000);
            for (int tries = 0; plat_resume() < 0 && tries < 50; tries++) usleep(100000);
        }
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--splash")) return splash();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    tasks_setup();
    setenv("OKOS_IS_HOME", "1", 1);   /* plat hands Win+number to us as K_SWITCH */
    const char *hd = getenv("HOME"); snprintf(home_dir, sizeof home_dir, "%s", hd ? hd : "/tmp");
    snprintf(cfg_dir, sizeof cfg_dir, "%s/.config/okos", home_dir);
    { char p[700]; snprintf(p, sizeof p, "%s/.config", home_dir); mkdir(p, 0755); mkdir(cfg_dir, 0755); }
    if (getenv("OKOS_DATA")) snprintf(data_dir, sizeof data_dir, "%s", getenv("OKOS_DATA"));
    settings_load();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) { logf_("no screen"); return 1; }
    W = scr->w; H = scr->h;
    back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H);
    ui_set_theme(g_theme);
    sfx_load();
    audio_start();
    ui_hello_text[0] = OS_NAME; ui_hello_text[1] = "okcyborg.com";
    ui_hello_text[2] = "Your little computer"; ui_hello_text[3] = "@0kCyb0rg";
    static const char *SAY[] = { "Welcome back!", "Ready when you are!", "Let's make something!", "Beep boop. Hi!", "Good to see you!" };
    struct timeval tv; gettimeofday(&tv, 0);
    const char *say = SAY[(unsigned)(tv.tv_sec ^ tv.tv_usec) % (sizeof SAY / sizeof SAY[0])];
    sfx(SFX_HELLO);
    double t_say = now_s() + 0.6, t_end = 0; int last = 0, L = (int)strlen(say);
    for (int go = 0; !go; ) {
        double t = now_s();
        int shown = t < t_say ? 0 : (int)((t - t_say) * 22); if (shown > L) shown = L;
        if (shown > last) { if (say[shown - 1] != ' ' && shown % 2 == 0) sfx(SFX_TYPE); last = shown; }
        if (shown == L && !t_end) t_end = t + 1.6;   /* goes on by itself after a moment */
        ui_hello(say, shown, "A:Let's go!", t); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) if (e.type == SDL_KEYDOWN) { if (shown < L) t_say = -100; else go = 1; }
        if (t_end && t > t_end) go = 1;
        usleep(30000);
    }
    sfx(SFX_SELECT);
    home();
    settings_save();
    audio_stop();
    SDL_Quit();
    return 0;
}
