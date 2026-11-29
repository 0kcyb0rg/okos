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
#include <sys/statvfs.h>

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
    { "psp", "PSP", "PSP", "ppsspp", "cso", "iso pbp chd elf prx", "psp", "game-psp" },
};
#define SYS_PSX 0
#define SYS_PSP 1
/* .pbp and .iso can be either: look inside */
static int sniff_sys(const char *path, int guess) {
    const char *x = strrchr(path, '.'); if (!x) return guess;
    FILE *f = fopen(path, "rb"); if (!f) return guess;
    unsigned char h[40]; int r = guess;
    if (!strcasecmp(x, ".pbp") && fread(h, 1, 40, f) == 40 && !memcmp(h, "\0PBP", 4)) {
        unsigned psar = h[36] | h[37] << 8 | h[38] << 16 | (unsigned)h[39] << 24;   /* DATA.PSAR offset */
        char m[8] = { 0 };
        if (fseek(f, psar, SEEK_SET) == 0 && fread(m, 1, 8, f) == 8)
            r = (!memcmp(m, "PSISOIMG", 8) || !memcmp(m, "PSTITLEI", 8)) ? SYS_PSX : SYS_PSP;   /* PS1 classics vs PSP */
        else r = SYS_PSP;
    } else if (!strcasecmp(x, ".iso")) {
        char buf[2048];   /* ISO9660 primary volume: a PSP disc says PSP GAME */
        if (fseek(f, 0x8000, SEEK_SET) == 0 && fread(buf, 1, sizeof buf, f) == sizeof buf) {
            for (int i = 0; i + 8 <= (int)sizeof buf; i++) if (!memcmp(buf + i, "PSP GAME", 8)) { r = SYS_PSP; break; }
        }
    }
    fclose(f);
    return r;
}
#define NSYS (int)(sizeof SYS / sizeof SYS[0])
#define SYS_LINUX NSYS   /* the "system" of Linux games */

/* ---------------- the game list ---------------- */
typedef struct { char name[128], path[1024], cmd[1024], dir[1024]; int sys; long played; int drive; } Game;   /* drive: -1 = this computer */
static Game *games; static int ngames, capgames;
static int scan_drive = -1;   /* the drive being scanned */
static Game *add_game(void) {
    if (ngames == capgames) { capgames = capgames ? capgames * 2 : 64; games = realloc(games, sizeof(Game) * (size_t)capgames); }
    Game *g = &games[ngames++]; memset(g, 0, sizeof *g); g->drive = scan_drive; return g;
}

/* ---------------- USB sticks and SD cards ---------------- */
typedef struct { char dev[64], label[80], mnt[400], kind[12]; int ours, uncopied, asked; char bios[4][1024]; int nbios; } Drive;
static Drive drives[8]; static int ndrives;
static int run_out(const char *cmd, char *out, size_t cap) {
    FILE *f = popen(cmd, "r"); if (!f) return -1;
    size_t n = 0; if (out && cap) { n = fread(out, 1, cap - 1, f); out[n] = 0; } else { char b[256]; while (fread(b, 1, sizeof b, f) > 0) {} }
    int st = pclose(f); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static void shq(char *o, size_t cap, const char *s) {   /* 'single-quoted' for sh */
    size_t n = 0; if (cap < 3) { if (cap) o[0] = 0; return; }
    o[n++] = '\'';
    for (; *s && n + 5 < cap; s++) { if (*s == '\'') { memcpy(o + n, "'\\''", 4); n += 4; } else o[n++] = *s; }
    o[n++] = '\''; o[n] = 0;
}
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
/* finds plugged-in sticks and cards, and opens (mounts) any that aren't open yet */
static char ejected[8][64]; static int nejected;   /* ejected: don't open again until it's unplugged (shared with every okOS app) */
static void ejected_io(int save) {
    char p[96]; snprintf(p, sizeof p, "/tmp/okos-tasks-%d", (int)getuid()); if (save) mkdir(p, 0700);
    snprintf(p, sizeof p, "/tmp/okos-tasks-%d/ejected", (int)getuid());
    FILE *f = fopen(p, save ? "w" : "r");
    if (!save) { nejected = 0; if (!f) return; while (nejected < 8 && fgets(ejected[nejected], 64, f)) { ejected[nejected][strcspn(ejected[nejected], "\n")] = 0; if (ejected[nejected][0]) nejected++; } fclose(f); return; }
    if (f) { for (int i = 0; i < nejected; i++) fprintf(f, "%s\n", ejected[i]); fclose(f); }
}
static void drives_scan(void) {
    Drive old[8]; int nold = ndrives; memcpy(old, drives, sizeof old);
    char still[8][64]; int nstill = 0;
    ejected_io(0);
    ndrives = 0;
    char out[16384] = "";
    run_out("lsblk -Ppno NAME,PKNAME,TYPE,RM,HOTPLUG,TRAN,FSTYPE,LABEL,MOUNTPOINT 2>/dev/null", out, sizeof out);
    char usb[16][64], tran[16][12], parent[64][64]; int nusb = 0, npar = 0;
    { char tmp[16384]; snprintf(tmp, sizeof tmp, "%s", out); char *sp = 0;
      for (char *line = strtok_r(tmp, "\n", &sp); line; line = strtok_r(0, "\n", &sp)) {
          char name[64], pk[64], type[16], rm[4], hp[4], tr[16];
          lsblk_val(line, "NAME", name, sizeof name); lsblk_val(line, "PKNAME", pk, sizeof pk); lsblk_val(line, "TYPE", type, sizeof type);
          lsblk_val(line, "RM", rm, sizeof rm); lsblk_val(line, "HOTPLUG", hp, sizeof hp); lsblk_val(line, "TRAN", tr, sizeof tr);
          if (!strcmp(type, "disk") && (!strcmp(rm, "1") || !strcmp(hp, "1") || !strcmp(tr, "usb") || !strcmp(tr, "mmc") || !strncmp(name, "/dev/mmcblk", 11)) && nusb < 16) {
              snprintf(usb[nusb], 64, "%s", name); snprintf(tran[nusb], 12, "%s", !strcmp(tr, "mmc") || !strncmp(name, "/dev/mmcblk", 11) || (!strcmp(rm, "1") && strcmp(hp, "1")) ? "SD card" : "USB stick"); nusb++;
          }
          if (!strcmp(type, "part") && pk[0] && npar < 64) snprintf(parent[npar++], 64, "%s", pk);
      } }
    const char *user = getenv("USER"); if (!user || !*user) user = "okos";
    char *sp = 0;
    for (char *line = strtok_r(out, "\n", &sp); line && ndrives < 8; line = strtok_r(0, "\n", &sp)) {
        char name[64], pk[64], type[16], fs[24], lab[80], mp[400];
        lsblk_val(line, "NAME", name, sizeof name); lsblk_val(line, "PKNAME", pk, sizeof pk); lsblk_val(line, "TYPE", type, sizeof type);
        lsblk_val(line, "FSTYPE", fs, sizeof fs); lsblk_val(line, "LABEL", lab, sizeof lab); lsblk_val(line, "MOUNTPOINT", mp, sizeof mp);
        if (!fs[0] || !strcmp(fs, "swap") || !strcmp(fs, "iso9660") || !strcmp(fs, "squashfs") || !strcmp(fs, "crypto_LUKS")) continue;
        const char *disk = !strcmp(type, "part") ? pk : !strcmp(type, "disk") ? name : 0;
        if (!disk) continue;
        int u = -1; for (int i = 0; i < nusb; i++) if (!strcmp(usb[i], disk)) u = i;
        if (u < 0) continue;
        if (!strcmp(type, "disk")) { int has = 0; for (int i = 0; i < npar; i++) if (!strcmp(parent[i], name)) has = 1; if (has) continue; }
        if (!strcmp(mp, "/") || !strncmp(mp, "/cdrom", 6) || !strncmp(mp, "/boot", 5) || !strncmp(mp, "/run/live", 9) || !strcmp(mp, "[SWAP]")) continue;
        int gone = 0; for (int i = 0; i < nejected; i++) if (!strcmp(ejected[i], name)) gone = 1;
        if (gone && !mp[0]) { still[nstill++ % 8][0] = 0; snprintf(still[(nstill - 1) % 8], 64, "%s", name); continue; }   /* ejected, still plugged in */
        Drive *d = &drives[ndrives]; memset(d, 0, sizeof *d);
        snprintf(d->dev, sizeof d->dev, "%s", name); snprintf(d->label, sizeof d->label, "%s", lab[0] ? lab : tran[u]);
        snprintf(d->kind, sizeof d->kind, "%s", tran[u]);
        for (int i = 0; i < nold; i++) if (!strcmp(old[i].dev, name)) { d->asked = old[i].asked; d->ours = old[i].ours; }
        if (mp[0]) snprintf(d->mnt, sizeof d->mnt, "%s", mp);
        else {   /* open it, as Files would */
            char nm[80]; size_t o = 0;
            for (const char *q = lab[0] ? lab : base_name(name); *q && o + 1 < sizeof nm; q++) nm[o++] = isalnum((unsigned char)*q) || *q == '-' || *q == '_' ? *q : '_';
            nm[o] = 0;
            char dir[300]; snprintf(dir, sizeof dir, "/media/%s/%s", user, nm);
            char opts[100] = "";
            if (!strcmp(fs, "vfat") || !strcmp(fs, "exfat") || !strcmp(fs, "ntfs") || !strcmp(fs, "ntfs3"))
                snprintf(opts, sizeof opts, "-o uid=%d,gid=%d,umask=022%s", (int)getuid(), (int)getgid(), !strcmp(fs, "vfat") ? ",utf8" : "");
            char qd[400], qv[120], cmd[1000];
            shq(qd, sizeof qd, dir); shq(qv, sizeof qv, name);
            snprintf(cmd, sizeof cmd, "sudo -n mkdir -p %s && sudo -n mount %s %s%s %s 2>&1", qd, opts, !strcmp(fs, "ntfs") ? "-t ntfs3 " : "", qv, qd);
            char mo[400] = "";
            if (run_out(cmd, mo, sizeof mo) != 0) { mo[strcspn(mo, "\n")] = 0; fprintf(stderr, "games: couldn't open %s (%s): %s\n", name, fs, mo); continue; }
            snprintf(d->mnt, sizeof d->mnt, "%s", dir); d->ours = 1;
        }
        ndrives++;
    }
    {   /* OKOS_GAMES_TEST_DRIVE=/some/folder pretends that folder is an SD card (for testing) */
        const char *td = getenv("OKOS_GAMES_TEST_DRIVE");
        if (td && *td && ndrives < 8 && access(td, F_OK) == 0) {
            int gone = 0; for (int i = 0; i < nejected; i++) if (!strcmp(ejected[i], "test")) gone = 1;
            if (!gone) {
                Drive *d = &drives[ndrives]; memset(d, 0, sizeof *d);
                snprintf(d->dev, sizeof d->dev, "test"); snprintf(d->label, sizeof d->label, "TESTCARD"); snprintf(d->kind, sizeof d->kind, "SD card");
                snprintf(d->mnt, sizeof d->mnt, "%s", td);
                for (int i = 0; i < nold; i++) if (!strcmp(old[i].dev, "test")) d->asked = old[i].asked;
                ndrives++;
            }
        }
    }
    {   /* what we saw, for Games.log */
        static char lastlog[2048];
        char lg[2048] = ""; size_t o = 0;
        for (int i = 0; i < ndrives && o < sizeof lg - 200; i++) o += (size_t)snprintf(lg + o, sizeof lg - o, " [%s %s %s at %s]", drives[i].kind, drives[i].dev, drives[i].label, drives[i].mnt);
        if (strcmp(lg, lastlog)) { fprintf(stderr, "games: drives:%s\n", lg[0] ? lg : " none"); snprintf(lastlog, sizeof lastlog, "%s", lg); }
    }
    /* forget ejected drives once they're unplugged */
    int ne = 0;
    for (int i = 0; i < nejected; i++) { int keep = 0; for (int j = 0; j < nstill && j < 8; j++) if (!strcmp(still[j], ejected[i])) keep = 1; if (keep) memcpy(ejected[ne++], ejected[i], 64); }
    if (ne != nejected) { nejected = ne; ejected_io(1); }
}
static int drive_eject(Drive *d) {
    ejected_io(0);
    if (nejected < 8) snprintf(ejected[nejected++], 64, "%s", d->dev);
    ejected_io(1);
    if (!strcmp(d->dev, "test")) return 0;
    char qd[500], cmd[1200];
    shq(qd, sizeof qd, d->mnt);
    snprintf(cmd, sizeof cmd, "sync; sudo -n umount %s 2>&1 && sudo -n rmdir %s 2>/dev/null; findmnt -rn %s >/dev/null 2>&1 && exit 1; exit 0", qd, qd, qd);
    return run_out(cmd, 0, 0);
}
/* a signature of what's plugged in, to notice a card going in or out */
static unsigned drives_sig(void) {
    unsigned h = 5381; DIR *d = opendir("/sys/class/block"); if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) for (const char *q = e->d_name; *q; q++) h = h * 33 + (unsigned char)*q;
    closedir(d); return h;
}
static int is_bios_name(const char *n) {
    return (!strncasecmp(n, "scph", 4) && !strcasecmp(ext_of(n), "bin")) || !strcasecmp(n, "psxonpsp660.bin") || !strcasecmp(n, "ps1_rom.bin");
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
            if (!strcasecmp(e->d_name, "bios")) {   /* a card's BIOS folder: worth copying along */
                if (scan_drive >= 0) {
                    DIR *b = opendir(p); struct dirent *be; Drive *dv = &drives[scan_drive];
                    while (b && (be = readdir(b)) && dv->nbios < 4)
                        if (is_bios_name(be->d_name)) snprintf(dv->bios[dv->nbios++], sizeof dv->bios[0], "%s/%s", p, be->d_name);
                    if (b) closedir(b);
                }
                continue;
            }
            if (!strcasecmp(e->d_name, "saves") || !strcasecmp(e->d_name, "states") || !strcasecmp(e->d_name, "System Volume Information")) continue;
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
        if (hint >= 0 && (word_in(x, SYS[hint].exts) || word_in(x, SYS[hint].folder_exts))) sys = hint;   /* the folder says which system */
        for (int s = 0; s < NSYS && sys < 0; s++) if (word_in(x, SYS[s].exts)) sys = s;
        if (sys < 0) continue;
        if (!strcasecmp(x, "exe") && st.st_size > 2 * 1024 * 1024) continue;   /* a PlayStation program is small; this is something else */
        if (!strcasecmp(x, "pbp") || !strcasecmp(x, "iso")) sys = sniff_sys(p, sys);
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
    drives_scan();
    for (int i = 0; i < ndrives; i++) { scan_drive = i; drives[i].nbios = 0; scan_dir(drives[i].mnt, 0, -1); }
    scan_drive = -1;
    scan_desktop("/usr/share/applications");
    char p[700]; snprintf(p, sizeof p, "%s/.local/share/applications", home_dir); scan_desktop(p);
    /* hide disc parts */
    int o = 0;
    for (int i = 0; i < ngames; i++) {
        if (games[i].sys < NSYS && referenced(games[i].path)) continue;
        games[o++] = games[i];
    }
    ngames = o;
    /* a game on a card that's already on this computer (same file name) shows once: the copy here */
    for (int i = 0; i < ndrives; i++) drives[i].uncopied = 0;
    o = 0;
    for (int i = 0; i < ngames; i++) {
        if (games[i].drive >= 0) {
            int dup = 0;
            for (int j = 0; j < ngames && !dup; j++)
                if (games[j].drive < 0 && !strcasecmp(base_name(games[j].path), base_name(games[i].path))) dup = 1;
            if (dup) continue;
            if (games[i].sys < NSYS) drives[games[i].drive].uncopied++;
        }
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
    if (!strcmp(s->core, "ppsspp")) {   /* PPSSPP's own files (fonts, compat.ini...) come with the app */
        char l[800], t[800]; snprintf(l, sizeof l, "%s/PPSSPP", bios_dir); snprintf(t, sizeof t, "%s/cores/PPSSPP", appdir);
        struct stat lst; if (lstat(l, &lst) != 0 && symlink(t, l) != 0) fprintf(stderr, "games: couldn't link %s\n", l);
    }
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
    if (getenv("OKOS_GAMES_BENCH")) {   /* run flat out for a few seconds and say how fast (testing) */
        double b0 = now_s(); long nf = 0; struct timespec c0, c1; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0);
        while (now_s() - b0 < atof(getenv("OKOS_GAMES_BENCH"))) { C.run(); nf++; }
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1);
        double wall = now_s() - b0, cpu = (c1.tv_sec - c0.tv_sec) + (c1.tv_nsec - c0.tv_nsec) / 1e9;
        fprintf(stderr, "games: bench %ld frames in %.2f s = %.1f fps (cpu %.2f s, %.2f ms/frame)\n", nf, wall, nf / wall, cpu, cpu * 1000 / nf);
    }
    ring_r = ring_w = 0; emu_audio = 1; emu_mute = 0;
    plat_text_mode(4); SDL_EnableKeyRepeat(0, 0); flush_keys();
    held_mask = 0; borders = 2;
    double fps = av.timing.fps > 1 ? av.timing.fps : 60, clock_t0 = now_s(); long frames_run = 0;
    int target = 44100 * 6 / 100;   /* keep about 60 ms of sound ready */
    int was_bg = 0, quit = 0; double last_sram = now_s();
    while (!quit && !g_quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { quit = 1; g_quit = 1; break; }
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
    ui_footer_badge("");
    if (g->sys == SYS_LINUX) play_linux(g); else play_rom(g);
}

/* ======================= copying games off a card ======================= */
typedef struct { char src[1100], dst[1200]; long long size; } CopyItem;
static CopyItem *citems; static int ncitems, capcitems;
static void human(char *o, size_t cap, long long b) {
    if (b >= 1000LL * 1000 * 1000) snprintf(o, cap, "%.1f GB", b / 1e9);
    else if (b >= 1000 * 1000) snprintf(o, cap, "%lld MB", b / 1000000);
    else snprintf(o, cap, "%lld KB", (b + 999) / 1000);
}
static void citem_add(const char *src, const char *dst) {
    for (int i = 0; i < ncitems; i++) if (!strcmp(citems[i].src, src)) return;
    struct stat st; if (stat(src, &st) != 0 || !S_ISREG(st.st_mode)) return;
    if (ncitems == capcitems) { capcitems = capcitems ? capcitems * 2 : 32; citems = realloc(citems, sizeof(CopyItem) * (size_t)capcitems); }
    CopyItem *c = &citems[ncitems++];
    snprintf(c->src, sizeof c->src, "%s", src); snprintf(c->dst, sizeof c->dst, "%s", dst); c->size = st.st_size;
}
/* the files a .cue or .m3u names (relative to it) */
static int list_refs(const char *file, char names[][512], int max) {
    const char *x = ext_of(file); int n = 0;
    FILE *f = fopen(file, "r"); if (!f) return 0;
    char line[1200];
    while (n < max && fgets(line, sizeof line, f)) {
        char *s2 = line; while (*s2 == ' ' || *s2 == '\t') s2++;
        s2[strcspn(s2, "\r\n")] = 0;
        if (!strcasecmp(x, "cue")) {
            if (strncasecmp(s2, "FILE", 4)) continue;
            char *q1 = strchr(s2, '"'), *q2 = q1 ? strchr(q1 + 1, '"') : 0;
            if (q1 && q2) snprintf(names[n], 512, "%.*s", (int)(q2 - q1 - 1), q1 + 1);
            else if (sscanf(s2 + 4, " %511s", names[n]) != 1) continue;
        } else {
            if (!*s2 || *s2 == '#') continue;
            snprintf(names[n], 512, "%s", s2);
        }
        if (strstr(names[n], "..") || names[n][0] == '/') continue;   /* stay inside the game's folder */
        n++;
    }
    fclose(f);
    return n;
}
/* every file of one game, into ~/Games/<system>/ (games made of several files get a folder of their own) */
static void plan_game(const Game *g) {
    char dir[1100]; snprintf(dir, sizeof dir, "%s", g->path); char *sl = strrchr(dir, '/'); if (sl) *sl = 0;
    const char *x = ext_of(g->path);
    char refs[64][512]; int nr = 0;
    if (!strcasecmp(x, "cue") || !strcasecmp(x, "m3u")) nr = list_refs(g->path, refs, 64);
    char dst[1200], stem[256]; snprintf(stem, sizeof stem, "%s", base_name(g->path));
    char *dot = strrchr(stem, '.'); if (dot && dot != stem) *dot = 0;
    if (nr) snprintf(dst, sizeof dst, "%s/%s/%s", games_dir, SYS[g->sys].id, stem);
    else snprintf(dst, sizeof dst, "%s/%s", games_dir, SYS[g->sys].id);
    char a[1300], b[1300];
    snprintf(a, sizeof a, "%s/%s", dst, base_name(g->path)); citem_add(g->path, a);
    for (int i = 0; i < nr; i++) {
        snprintf(a, sizeof a, "%s/%s", dir, refs[i]); snprintf(b, sizeof b, "%s/%s", dst, refs[i]);
        citem_add(a, b);
        if (!strcasecmp(ext_of(refs[i]), "cue")) {   /* an .m3u of .cue discs: their tracks too */
            char sub[64][512]; int ns = list_refs(a, sub, 64);
            char rdir[512]; snprintf(rdir, sizeof rdir, "%s", refs[i]); char *s3 = strrchr(rdir, '/'); if (s3) s3[1] = 0; else rdir[0] = 0;
            for (int j = 0; j < ns; j++) {
                char sa[1400], sb[1400];
                snprintf(sa, sizeof sa, "%s/%s%s", dir, rdir, sub[j]); snprintf(sb, sizeof sb, "%s/%s%s", dst, rdir, sub[j]);
                citem_add(sa, sb);
            }
        }
    }
}
static int ask3(const char *title, const char *l1s, const char *l2s, const char *hints) {   /* A = 1, X = 2, B = 0 */
    flush_keys();
    for (;;) {
        ui_message(title, l1s, l2s, MOOD_HAPPY, hints, now_s()); present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; return 0; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k == K_A || k == K_START) { sfx(SFX_SELECT); return 1; }
            if (k == K_X) { sfx(SFX_SELECT); return 2; }
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); return 0; }
        }
        usleep(30000);
    }
}
/* copies citems with a progress screen. Returns files copied, or -1 if stopped or failed */
static int copy_run(const char *title) {
    long long total = 0; for (int i = 0; i < ncitems; i++) total += citems[i].size;
    struct statvfs vf;
    if (statvfs(games_dir, &vf) == 0 && (long long)vf.f_bavail * (long long)vf.f_frsize < total + 64LL * 1000 * 1000) {
        char need[32], have[32]; human(need, sizeof need, total); human(have, sizeof have, (long long)vf.f_bavail * (long long)vf.f_frsize);
        char l2[96]; snprintf(l2, sizeof l2, "They need %s; there's %s free.", need, have);
        sfx(SFX_ERROR); ask(title, "Not enough room on this computer.", l2, MOOD_SAD, "A:OK");
        return -1;
    }
    static char buf[1 << 20];
    long long done = 0; double t0 = now_s(), last = 0; int copied = 0;
    for (int i = 0; i < ncitems; i++) {
        CopyItem *c = &citems[i];
        struct stat st;
        if (stat(c->dst, &st) == 0 && st.st_size == c->size) { done += c->size; continue; }   /* already here */
        char dd[1200]; snprintf(dd, sizeof dd, "%s", c->dst); char *sl = strrchr(dd, '/'); if (sl) { *sl = 0; mkdirs(dd); }
        char part[1300]; snprintf(part, sizeof part, "%s.part", c->dst);
        int in = open(c->src, O_RDONLY), out = in >= 0 ? open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
        int ok = in >= 0 && out >= 0;
        while (ok) {
            ssize_t n = read(in, buf, sizeof buf);
            if (n < 0) { ok = 0; break; }
            if (n == 0) break;
            for (ssize_t w = 0; w < n; ) { ssize_t m = write(out, buf + w, (size_t)(n - w)); if (m <= 0) { ok = 0; break; } w += m; }
            done += n;
            double t = now_s();
            if (t - last > 0.1) {
                last = t;
                char a[24], b[24], l1s[160], l2s[96], nm[100];
                snprintf(nm, sizeof nm, "%s", base_name(c->src)); if (strlen(nm) > 34) strcpy(nm + 31, "...");
                human(a, sizeof a, done); human(b, sizeof b, total);
                int sec = (int)(t - t0), left = done > 0 && t - t0 > 2 ? (int)((t - t0) * (total - done) / done) : -1;
                snprintf(l1s, sizeof l1s, "Copying %s", nm);
                if (left >= 0) snprintf(l2s, sizeof l2s, "%s of %s   about %d:%02d to go", a, b, left / 60, left % 60);
                else snprintf(l2s, sizeof l2s, "%s of %s   %d:%02d", a, b, sec / 60, sec % 60);
                ui_message(title, l1s, l2s, MOOD_STATIC, "B:Stop", t);
                ui_progress(total > 0 ? (float)done / (float)total : 0);
                present();
                SDL_Event e; int stop = 0;
                while (SDL_PollEvent(&e)) {
                    if (e.type == SDL_QUIT) stop = 1;
                    if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == K_B || e.key.keysym.sym == K_MENU)) stop = 1;
                }
                if (stop && ask(title, "Stop copying?", "Games already copied stay.", MOOD_WOW, "A:Stop  B:Keep going")) {
                    close(in); close(out); unlink(part); return -1;
                }
            }
        }
        if (ok && fsync(out) != 0) ok = 0;
        if (in >= 0) close(in);
        if (out >= 0 && close(out) != 0) ok = 0;
        if (!ok || rename(part, c->dst) != 0) {
            unlink(part);
            char l2[120]; snprintf(l2, sizeof l2, "%s", base_name(c->src));
            sfx(SFX_ERROR); ask(title, "A file didn't copy. Is the card still in?", l2, MOOD_SAD, "A:OK");
            return -1;
        }
        copied++;
    }
    return copied;
}
/* copy these games (and the card's PlayStation BIOS, if this computer has none) */
static void copy_games(int drive, const int *idx, int n) {
    Drive *d = &drives[drive];
    ncitems = 0;
    for (int i = 0; i < n; i++) plan_game(&games[idx[i]]);
    char bdir[700]; snprintf(bdir, sizeof bdir, "%s/bios", games_dir);
    for (int i = 0; i < d->nbios; i++) {
        char dst[1300]; snprintf(dst, sizeof dst, "%s/%s", bdir, base_name(d->bios[i]));
        if (access(dst, F_OK) != 0) citem_add(d->bios[i], dst);
    }
    if (!ncitems) return;
    char title[100]; snprintf(title, sizeof title, "Copying from %s", d->label);
    int r = copy_run(title);
    if (r < 0) return;
    sfx(SFX_SELECT);
    char l1s[100]; snprintf(l1s, sizeof l1s, "%d game%s copied to this computer.", n, n == 1 ? "" : "s");
    int left = d->uncopied - n;
    char l2s[100];
    if (left > 0) snprintf(l2s, sizeof l2s, "%d more still on the %s.", left, d->kind);
    else snprintf(l2s, sizeof l2s, "Eject the %s before taking it out.", !strcmp(d->kind, "SD card") ? "card" : "stick");
    if (ask3("All done", l1s, l2s, "A:OK  X:Eject") == 2) {
        ui_message("All done", "Ejecting...", d->label, MOOD_STATIC, "", now_s()); present();
        if (drive_eject(d) == 0) { sfx(SFX_SELECT); ask("All done", "It's safe to take it out now.", d->label, MOOD_HAPPY, "A:OK"); }
        else { sfx(SFX_ERROR); ask("All done", "It's still busy.", "Leave the game that's using it, then try again.", MOOD_SAD, "A:OK"); }
    }
}
/* pick which games to copy */
static int choose_games(int drive, int *idx) {
    int n = 0; for (int i = 0; i < ngames; i++) if (games[i].drive == drive && games[i].sys < NSYS) idx[n++] = i;
    char *on = calloc((size_t)n + 1, 1); for (int i = 0; i < n; i++) on[i] = 1;
    long long *gsz = calloc((size_t)n + 1, sizeof(long long));
    for (int i = 0; i < n; i++) { ncitems = 0; plan_game(&games[idx[i]]); for (int j = 0; j < ncitems; j++) gsz[i] += citems[j].size; }
    int sel = 0, top = 0; double sel_t = now_s();
    URow rows[64]; char side[64][24];
    flush_keys(); SDL_EnableKeyRepeat(300, 70);
    for (;;) {
        double t = now_s();
        if (sel < top) top = sel; if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        long long bytes = 0; int k = 0;
        for (int i = 0; i < n; i++) if (on[i]) { k++; bytes += gsz[i]; }
        for (int i = 0; i < UVIS && top + i < n; i++) {
            Game *g = &games[idx[top + i]];
            rows[i].main = g->name; rows[i].icon = SYS[g->sys].icon;
            snprintf(side[i], sizeof side[i], "%s", on[top + i] ? "Copy" : "Skip");
            rows[i].side = side[i]; rows[i].tone = on[top + i] ? 1 : 3;
        }
        char hdr[100], badge[60], sz[24]; human(sz, sizeof sz, bytes);
        snprintf(hdr, sizeof hdr, "From %s", drives[drive].label);
        snprintf(badge, sizeof badge, "%s", sz);
        ui_bg(t); ui_header(hdr, "", t, MOOD_HAPPY);
        ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t, "");
        ui_footer_badge(badge);
        ui_footer(k ? "A:Pick  Y:All  X:Copy  B:Back" : "A:Pick  Y:All  B:Back");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; free(on); free(gsz); return 0; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: if (n) { sel = (sel + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { sel = (sel + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_LEFT: sel = sel - UVIS < 0 ? 0 : sel - UVIS; sel_t = t; break;
            case K_RIGHT: sel = sel + UVIS >= n ? n - 1 : sel + UVIS; sel_t = t; break;
            case K_A: if (n) { on[sel] = !on[sel]; sfx(SFX_TOGGLE); } break;
            case K_Y: { int all = 1; for (int i = 0; i < n; i++) if (!on[i]) all = 0; for (int i = 0; i < n; i++) on[i] = !all; sfx(SFX_TOGGLE); break; }
            case K_START: case K_X: {
                ui_footer_badge("");
                int m = 0; for (int i = 0; i < n; i++) if (on[i]) idx[m++] = idx[i];
                free(on); free(gsz); sfx(SFX_SELECT); return m;
            }
            case K_B: case K_MENU: sfx(SFX_BACK); free(on); free(gsz); ui_footer_badge(""); return 0;
            }
        }
        usleep(16000);
    }
}
/* "Found 12 games on the SD card": copy all, choose, or not now */
static void offer_copy(int drive) {
    Drive *d = &drives[drive]; d->asked = 1;
    ui_footer_badge("");
    int n = d->uncopied; if (n <= 0) return;
    char l1s[120], l2s[80], title[60];
    snprintf(title, sizeof title, "Games on the %s", d->kind);
    snprintf(l1s, sizeof l1s, "Found %d game%s on %s.", n, n == 1 ? "" : "s", d->label);
    snprintf(l2s, sizeof l2s, "Copy %s to this computer?", n == 1 ? "it" : "them");
    int r = ask3(title, l1s, l2s, n == 1 ? "A:Copy  B:Not now" : "A:Copy all  X:Choose  B:Not now");
    if (!r) return;
    int *idx = malloc(sizeof(int) * (size_t)(ngames + 1)), m = 0;
    if (r == 1) { for (int i = 0; i < ngames; i++) if (games[i].drive == drive && games[i].sys < NSYS) idx[m++] = i; }
    else m = choose_games(drive, idx);
    if (m > 0) copy_games(drive, idx, m);
    free(idx);
}

/* ======================= the list ======================= */
static const char *force_dev;
static void browse(void) {
    const char *tabs[NSYS + 2]; int tabsys[NSYS + 2], ntabs = 0, tab = 0;
    int sel = 0, top = 0; double sel_t = now_s();
    static int *view; int nview = 0;   /* view[i] >= 0: a game; -(d+1): "Copy games from drive d" */
    URow rows[64]; char side[64][24], mains[64][100];
    char last[1100] = "";
    { char lp[700]; snprintf(lp, sizeof lp, "%s/games-last", cfg_dir); FILE *f = fopen(lp, "r"); if (f) { if (fgets(last, sizeof last, f)) last[strcspn(last, "\n")] = 0; fclose(f); } }
    int rescan = 1; unsigned sig = drives_sig(); double sig_t = 0, rescan_at = 0;
    SDL_EnableKeyRepeat(300, 70);
    while (!g_quit) {
        double t = now_s();
        if (t - sig_t > 1.5) {   /* a card or stick going in or out */
            sig_t = t; unsigned ns = drives_sig();
            if (ns != sig) { sig = ns; rescan_at = t + 1.2; }
        }
        if (rescan_at && t >= rescan_at) { rescan_at = 0; rescan = 1; }
        {   /* okos-home's card menu: "Copy games to this computer" */
            static char want[64]; char rp[96]; snprintf(rp, sizeof rp, "/tmp/okos-tasks-%d/games-copy", (int)getuid());
            FILE *f = fopen(rp, "r");
            if (f) { if (!fgets(want, sizeof want, f)) want[0] = 0; fclose(f); unlink(rp); want[strcspn(want, "\n")] = 0; force_dev = want; rescan = 1; }
        }
        if (rescan) {
            char keep[1100] = "";
            if (nview > 0 && sel < nview && view[sel] >= 0) snprintf(keep, sizeof keep, "%s", games[view[sel]].path); else snprintf(keep, sizeof keep, "%s", last);
            if (!ngames) { ui_message("Games", "Looking for games...", "", MOOD_STATIC, "", t); present(); }
            games_scan();
            view = realloc(view, sizeof(int) * (size_t)(ngames + 9));
            int has[NSYS + 1] = { 0 }; for (int i = 0; i < ngames; i++) has[games[i].sys] = 1;
            int cur_sys = tab < ntabs ? tabsys[tab] : -1;
            ntabs = 0; tabs[ntabs] = "All"; tabsys[ntabs++] = -1;
            for (int s2 = 0; s2 < NSYS; s2++) if (has[s2]) { tabs[ntabs] = SYS[s2].tab; tabsys[ntabs++] = s2; }
            if (has[SYS_LINUX]) { tabs[ntabs] = "Linux"; tabsys[ntabs++] = SYS_LINUX; }
            tab = 0; for (int i = 0; i < ntabs; i++) if (tabsys[i] == cur_sys) tab = i;
            rescan = 0; nview = -1;
            snprintf(last, sizeof last, "%s", keep);
            if (force_dev && *force_dev) {   /* asked for this drive in particular */
                int d = -1; for (int j = 0; j < ndrives; j++) if (!strcmp(drives[j].dev, force_dev)) d = j;
                force_dev = 0;
                if (d >= 0 && drives[d].uncopied > 0) { offer_copy(d); rescan = 1; continue; }
                char l1s[120]; snprintf(l1s, sizeof l1s, d >= 0 ? "No new games on %s." : "Couldn't open %s.", d >= 0 ? drives[d].label : "that drive");
                sfx(SFX_ERROR);
                ask("Games", l1s, d >= 0 ? "Looking for .cue .chd .pbp .m3u files" : "", MOOD_SAD, "A:OK");
                for (int j = 0; j < ndrives; j++) drives[j].asked = 1;
            }
            /* a newly found card with games: offer to copy them, once */
            for (int d = 0; d < ndrives && !g_quit; d++)
                if (drives[d].uncopied > 0 && !drives[d].asked) {
                    offer_copy(d);
                    rescan = 1;   /* show what's here now */
                    break;
                }
            if (rescan) continue;
        }
        if (nview < 0) {   /* (re)build what this tab shows */
            nview = 0;
            if (tabsys[tab] != SYS_LINUX) for (int d = 0; d < ndrives; d++) if (drives[d].uncopied > 0) view[nview++] = -(d + 1);
            for (int i = 0; i < ngames; i++) if (tabsys[tab] < 0 || games[i].sys == tabsys[tab]) view[nview++] = i;
            sel = 0;
            for (int i = 0; i < nview; i++) if (view[i] >= 0 && last[0] && !strcmp(games[view[i]].path, last)) sel = i;
        }
        int n = nview, ng = 0; for (int i = 0; i < n; i++) if (view[i] >= 0) ng++;
        if (sel >= n) sel = n ? n - 1 : 0;
        if (sel < top) top = sel;
        if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        int vis = n - top < UVIS ? n - top : UVIS; if (vis < 0) vis = 0;
        for (int i = 0; i < vis && i < 64; i++) {
            int v = view[top + i];
            if (v < 0) {
                Drive *d = &drives[-v - 1];
                snprintf(mains[i], sizeof mains[i], "Copy %d game%s from %s", d->uncopied, d->uncopied == 1 ? "" : "s", d->label);
                rows[i].main = mains[i]; rows[i].icon = "file-folder"; rows[i].side = d->kind; rows[i].tone = 1;
                continue;
            }
            Game *g = &games[v];
            rows[i].main = g->name;
            rows[i].icon = g->sys == SYS_LINUX ? "game-linux" : SYS[g->sys].icon;
            if (g->drive >= 0) { snprintf(side[i], sizeof side[i], "%s", drives[g->drive].kind); rows[i].tone = 3; }
            else snprintf(side[i], sizeof side[i], "%s", g->sys == SYS_LINUX ? "Linux" : SYS[g->sys].tab);
            rows[i].side = side[i];
        }
        char st[40], badge[60]; status_text(st, sizeof st);
        if (ng) snprintf(badge, sizeof badge, "%d game%s", ng, ng == 1 ? "" : "s"); else badge[0] = 0;
        int on_copy = n && view[sel] < 0;
        ui_bg(t);
        ui_header_tabs(tabs, ntabs, tab, st, t);
        ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t,
                "No games yet.\nPut them in the Games folder\nin your home folder, or plug in\na USB stick or SD card with games.");
        ui_footer_badge(badge);
        ui_footer(on_copy ? "A:Copy  B:Quit" : n ? (ntabs > 1 ? "A:Play  X:Options  L/R:Filter  B:Quit" : "A:Play  X:Options  B:Quit") : "X:Look again  B:Quit");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (k & K_SWITCH) continue;
            if (on_copy && (k == K_A || k == K_START || k == K_X)) {
                sfx(SFX_SELECT); offer_copy(-view[sel] - 1); rescan = 1; sel_t = now_s(); break;
            }
            switch (k) {
            case K_UP: if (n) { sel = (sel + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { sel = (sel + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_LEFT: if (n) { sel = sel - UVIS < 0 ? 0 : sel - UVIS; sfx(SFX_MOVE); sel_t = t; } break;
            case K_RIGHT: if (n) { sel = sel + UVIS >= n ? n - 1 : sel + UVIS; sfx(SFX_MOVE); sel_t = t; } break;
            case K_L2: sel = 0; sel_t = t; break;
            case K_R2: sel = n ? n - 1 : 0; sel_t = t; break;
            case K_L1: case K_R1:
                if (ntabs > 1) {
                    if (n && view[sel] >= 0) snprintf(last, sizeof last, "%s", games[view[sel]].path);
                    tab = (tab + (k == K_R1 ? 1 : ntabs - 1)) % ntabs; nview = -1; sfx(SFX_TAB); sel_t = t;
                }
                break;
            case K_SELECT: next_theme(); break;
            case K_B: sfx(SFX_BACK); g_quit = 1; break;
            case K_MENU: { int r = ui_app_menu("Games", present); if (r == 1) plat_go_home(); else if (r == 2) { sfx(SFX_BACK); g_quit = 1; } break; }
            case K_X: {
                sfx(SFX_SELECT);
                if (!n) { rescan = 1; break; }
                Game *g = &games[view[sel]];
                const char *items[5]; int act[5], m = 0;
                items[m] = "Play"; act[m++] = 0;
                if (g->drive >= 0 && g->sys < NSYS) { items[m] = "Copy to this computer"; act[m++] = 3; }
                if (has_state(g)) { items[m] = "Play from the start"; act[m++] = 1; }
                items[m] = "Look for new games"; act[m++] = 2;
                int r = menu_pick(g->name, items, m, 0);
                if (r == -2) { g_quit = 1; break; }
                if (r < 0) break;
                if (act[r] == 2) { rescan = 1; break; }
                if (act[r] == 3) { ui_footer_badge(""); int one = view[sel]; snprintf(last, sizeof last, "%s", g->path); copy_games(g->drive, &one, 1); rescan = 1; break; }
                if (act[r] == 1) { char bb[1100], pp[1200]; state_path(g, bb, sizeof bb); snprintf(pp, sizeof pp, "%s.state", bb); unlink(pp); }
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
        for (int s = 0; s < NSYS; s++) if (word_in(ext_of(one.path), SYS[s].exts)) { one.sys = s; break; }
        if (strstr(one.path, "/psp/") || strstr(one.path, "/PSP/")) one.sys = SYS_PSP;
        one.sys = sniff_sys(one.path, one.sys);
        play(&one);
    } else browse();
    if (audio_ok) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
