#include <dirent.h>
/* plat_linux.c - the ATV OS platform layer: the SDL 1.2 subset our apps use, without SDL.
     screen: KMS dumb buffers on /dev/dri/card*, page-flipped on vsync (no GPU driver needed)
     input:  evdev (/dev/input/event*): keyboard keys -> the Miyoo's buttons, touch taps -> ui.c hit regions
     sound:  ALSA "default" device, driven by a callback thread like SDL's
   Headless test mode (no screen): ATV_HEADLESS=1, ATV_SHOT=file.ppm (written on every flip),
   ATV_KEYS="DOWN,DOWN,A,..." (one button every ATV_KEYDELAY ms, default 400). */
#define _GNU_SOURCE
#include "sys_linux.h"
#include "ui.h"
#include <termios.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <signal.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <linux/fb.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <alsa/asoundlib.h>

static double mono(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

/* ======================= events ======================= */
#define EQ 512
static SDL_Event evq[EQ]; static int eq_r, eq_w;
static void push_key(int sym, int down) {
    int n = (eq_w + 1) % EQ; if (n == eq_r) return;
    SDL_Event *e = &evq[eq_w]; memset(e, 0, sizeof *e);
    e->type = down ? SDL_KEYDOWN : SDL_KEYUP; e->key.type = e->type; e->key.keysym.sym = sym;
    eq_w = n;
}
static void push_press(int sym) { push_key(sym, 1); push_key(sym, 0); }
static void push_quit(void) {
    int n = (eq_w + 1) % EQ; if (n == eq_r) return;
    memset(&evq[eq_w], 0, sizeof evq[0]); evq[eq_w].type = SDL_QUIT; eq_w = n;
}
static int uk_to_k(int uk) {
    static const int M[] = { 0, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_A, K_B, K_X, K_Y, K_L1, K_R1, K_L2, K_R2, K_START, K_SELECT, K_MENU };
    return uk > 0 && uk < (int)(sizeof M / sizeof M[0]) ? M[uk] : 0;
}

/* ======================= tty: keep the console quiet while we own the screen ======================= */
static int tty_fd = -1, tty_kbmode = -1, tty_ok = 0;
static struct termios tty_saved;
static int handoff = 0;
static int bg;                      /* running in the background (see "task switching" below) */
static volatile sig_atomic_t want_quit;
static int minimize_req, win_down, win_combo, switch_req;   /* switch_req: 1..9 = that app, -1 = the next one */
static int switch_pid = -1;   /* for okos-home: the app it should bring forward (0 = stay home) */
static uint32_t *bgbuf;
static int can_minimize(void);
static void task_register(void);
static int plat_task_icons(const char **icons, int max, int *cur);
static void do_switch(int req);   /* 1 = another okOS program takes the screen next: keep the picture, no console text in between */
static void tty_restore(void) {
    if (!tty_ok) return;
    if (tty_kbmode >= 0) ioctl(tty_fd, KDSKBMODE, tty_kbmode);
    if (!handoff) ioctl(tty_fd, KDSETMODE, KD_TEXT);
    tcsetattr(tty_fd, TCSANOW, &tty_saved);
    tty_ok = 0;
}
static void tty_setup(void) {
    if (getenv("ATV_HEADLESS")) return;
    tty_fd = 0;
    if (!isatty(tty_fd) || ioctl(tty_fd, KDGKBMODE, &tty_kbmode) < 0) { tty_kbmode = -1; return; }
    tcgetattr(tty_fd, &tty_saved);
    struct termios t = tty_saved; cfmakeraw(&t); tcsetattr(tty_fd, TCSANOW, &t);
    ioctl(tty_fd, KDSKBMODE, K_OFF);          /* keys reach us through evdev only */
    ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);    /* no blinking console cursor over the picture */
    tty_ok = 1;
}

/* ======================= screen: KMS ======================= */
static int headless = 0, drm_fd = -1;
static char drm_path[32];
static uint32_t conn_id, crtc_id;
static drmModeModeInfo mode;
static drmModeCrtc *saved_crtc;
static struct { uint32_t handle, fb, pitch; uint64_t size; uint8_t *map; } fb[2];
static int fb_cur = 0, flip_pending = 0, use_flip = 1;
static int SW = 640, SH = 480;
static uint32_t *shadow;          /* headless */
static SDL_PixelFormat pf = { 0, 32, 4, 0, 0, 0, 8, 16, 8, 0, 24, 0xFF0000, 0xFF00, 0xFF, 0, 0, 255 };
static SDL_Surface surf;

static int dumb_create(int i) {
    struct drm_mode_create_dumb c = { .width = (uint32_t)SW, .height = (uint32_t)SH, .bpp = 32 };
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) < 0) return -1;
    fb[i].handle = c.handle; fb[i].pitch = c.pitch; fb[i].size = c.size;
    if (drmModeAddFB(drm_fd, (uint32_t)SW, (uint32_t)SH, 24, 32, c.pitch, c.handle, &fb[i].fb)) return -1;
    struct drm_mode_map_dumb m = { .handle = c.handle };
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &m) < 0) return -1;
    fb[i].map = mmap(0, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, (off_t)m.offset);
    if (fb[i].map == MAP_FAILED) { fb[i].map = 0; return -1; }
    memset(fb[i].map, 0, c.size);
    return 0;
}
static int pick_mode(drmModeConnector *c, drmModeModeInfo *out) {
    const char *want = getenv("ATV_MODE");   /* e.g. 1280x768 */
    int ww = 0, wh = 0;
    if (want) { ww = atoi(want); const char *x = strchr(want, 'x'); if (x) wh = atoi(x + 1); }
    int best = -1;
    for (int i = 0; i < c->count_modes; i++) {
        drmModeModeInfo *m = &c->modes[i];
        if (ww && m->hdisplay == ww && m->vdisplay == wh) { best = i; break; }
        if (best < 0 || (m->type & DRM_MODE_TYPE_PREFERRED && !(c->modes[best].type & DRM_MODE_TYPE_PREFERRED))) best = i;
    }
    if (best < 0) return -1;
    *out = c->modes[best];
    return 0;
}
static int kms_open(void) {
    char path[32];
    for (int card = 0; card < 4 && drm_fd < 0; card++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", card);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmModeRes *res = drmModeGetResources(fd);
        if (!res) { close(fd); continue; }
        for (int i = 0; i < res->count_connectors && drm_fd < 0; i++) {
            drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
            if (!c) continue;
            if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0 && pick_mode(c, &mode) == 0) {
                uint32_t cr = 0;
                if (c->encoder_id) { drmModeEncoder *e = drmModeGetEncoder(fd, c->encoder_id); if (e) { cr = e->crtc_id; drmModeFreeEncoder(e); } }
                for (int k = 0; !cr && k < c->count_encoders; k++) {
                    drmModeEncoder *e = drmModeGetEncoder(fd, c->encoders[k]);
                    if (!e) continue;
                    for (int j = 0; j < res->count_crtcs; j++) if (e->possible_crtcs & (1u << j)) { cr = res->crtcs[j]; break; }
                    drmModeFreeEncoder(e);
                }
                if (cr) { drm_fd = fd; conn_id = c->connector_id; crtc_id = cr; snprintf(drm_path, sizeof drm_path, "%s", path); }
            }
            drmModeFreeConnector(c);
        }
        drmModeFreeResources(res);
        if (drm_fd < 0) close(fd);
    }
    if (drm_fd < 0) { fprintf(stderr, "plat: no usable display (/dev/dri/card*)\n"); return -1; }
    SW = mode.hdisplay; SH = mode.vdisplay;
    if (dumb_create(0) || dumb_create(1)) { fprintf(stderr, "plat: dumb buffers failed\n"); return -1; }
    saved_crtc = drmModeGetCrtc(drm_fd, crtc_id);
    if (drmModeSetCrtc(drm_fd, crtc_id, fb[0].fb, 0, 0, &conn_id, 1, &mode)) { fprintf(stderr, "plat: SetCrtc failed: %s\n", strerror(errno)); return -1; }
    fb_cur = 0;
    fprintf(stderr, "plat: display %dx%d@%d\n", SW, SH, mode.vrefresh);
    return 0;
}
static void flip_done(int fd, unsigned int seq, unsigned int s, unsigned int us, void *d) { (void)fd; (void)seq; (void)s; (void)us; (void)d; flip_pending = 0; }
static void wait_flip(void) {
    double t0 = mono();
    drmEventContext ev = { .version = 2, .page_flip_handler = flip_done };
    while (flip_pending && mono() - t0 < 0.1) {
        struct pollfd p = { drm_fd, POLLIN, 0 };
        if (poll(&p, 1, 50) > 0) drmHandleEvent(drm_fd, &ev);
    }
    flip_pending = 0;
}
/* leave the picture on the screen while the next program starts: when we let go of the display the
   kernel shows the console's framebuffer again, so put our last frame there first */
static void fbdev_keep_frame(void) {
    const uint8_t *src = fb[fb_cur].map; if (!src) return;
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC); if (fd < 0) return;
    struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && ioctl(fd, FBIOGET_FSCREENINFO, &f) == 0 && v.bits_per_pixel == 32) {
        uint8_t *dst = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (dst != MAP_FAILED) {
            int w = (int)v.xres < SW ? (int)v.xres : SW, h = (int)v.yres < SH ? (int)v.yres : SH;
            size_t off = (size_t)v.yoffset * f.line_length;
            for (int y = 0; y < h; y++) {
                if (off + (size_t)(y + 1) * f.line_length > f.smem_len) break;
                memcpy(dst + off + (size_t)y * f.line_length, src + (size_t)y * fb[fb_cur].pitch, (size_t)w * 4);
            }
            munmap(dst, f.smem_len);
        }
    }
    close(fd);
}
static void kms_close(void) {
    if (drm_fd < 0) return;
    wait_flip();
    if (handoff) fbdev_keep_frame();
    if (saved_crtc) {
        drmModeSetCrtc(drm_fd, saved_crtc->crtc_id, saved_crtc->buffer_id, saved_crtc->x, saved_crtc->y, &conn_id, 1, &saved_crtc->mode);
        drmModeFreeCrtc(saved_crtc); saved_crtc = 0;
    }
    for (int i = 0; i < 2; i++) {
        if (fb[i].map) munmap(fb[i].map, fb[i].size);
        if (fb[i].fb) drmModeRmFB(drm_fd, fb[i].fb);
        struct drm_mode_destroy_dumb d = { .handle = fb[i].handle };
        if (fb[i].handle) drmIoctl(drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
        memset(&fb[i], 0, sizeof fb[i]);
    }
    close(drm_fd); drm_fd = -1;
}

/* ======================= input: evdev ======================= */
#define MAXDEV 16
static struct { int fd; char path[40]; int abs; struct input_absinfo ax, ay; int x, y, down, pending_down; double t0; int x0, y0;
                int pad, hat, stick, dirs; struct input_absinfo sx, sy;
                int rel, tpad, tp_have, tp_lx, tp_ly, tp_moved; double tp_t0; } dev[MAXDEV];   /* rel: a mouse; tpad: a touchpad */   /* pad: a gamepad; hat/stick/dirs: d-pad bits held */
static int ndev = 0;
static double last_scan = -10;
static int mod_shift, mod_ctrl, mod_alt, text_mode = 0;
static int keynames_default = 0;   /* hints name keyboard keys; a gamepad press switches them to button names until a key is typed */
static int rep_delay = 0, rep_int = 0, rep_key = 0, rep_code = 0; static double rep_next = 0;
void plat_text_mode(int on) { text_mode = on; }

#define BIT(a, i) ((a)[(i) / (8 * sizeof(long))] >> ((i) % (8 * sizeof(long))) & 1)
static void scan_inputs(void) {
    last_scan = mono();
    DIR *d = opendir("/dev/input"); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && ndev < MAXDEV) {
        if (strncmp(e->d_name, "event", 5)) continue;
        char p[40]; snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
        int have = 0; for (int i = 0; i < ndev; i++) if (!strcmp(dev[i].path, p)) have = 1;
        if (have) continue;
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long evb[1] = { 0 }, keyb[KEY_MAX / (8 * sizeof(long)) + 1], absb[ABS_MAX / (8 * sizeof(long)) + 1], relb[REL_MAX / (8 * sizeof(long)) + 1];
        memset(keyb, 0, sizeof keyb); memset(absb, 0, sizeof absb); memset(relb, 0, sizeof relb);
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof relb), relb);
        ioctl(fd, EVIOCGBIT(0, sizeof evb), evb);
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keyb), keyb);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof absb), absb);
        int is_pad = BIT(evb, EV_KEY) && (BIT(keyb, BTN_GAMEPAD) || BIT(keyb, BTN_JOYSTICK) || BIT(keyb, BTN_DPAD_UP));
        int is_kbd = BIT(evb, EV_KEY) && (BIT(keyb, KEY_ENTER) || BIT(keyb, KEY_UP) || BIT(keyb, KEY_POWER) || BIT(keyb, KEY_VOLUMEUP) || is_pad);
        unsigned long propb[1] = { 0 }; ioctl(fd, EVIOCGPROP(sizeof propb), propb);
        /* touchscreens and pens (INPUT_PROP_DIRECT) and absolute tablets; touchpads (BTN_TOOL_FINGER, not direct) are skipped */
        int is_abs = BIT(evb, EV_ABS) && BIT(absb, ABS_X) && BIT(absb, ABS_Y) && (BIT(keyb, BTN_TOUCH) || BIT(keyb, BTN_LEFT) || BIT(keyb, BTN_STYLUS))
                     && (BIT(propb, INPUT_PROP_DIRECT) || !BIT(keyb, BTN_TOOL_FINGER));
        int is_rel = BIT(evb, EV_REL) && BIT(relb, REL_X) && BIT(relb, REL_Y);
        int is_tpad = !is_abs && BIT(evb, EV_ABS) && BIT(absb, ABS_X) && BIT(absb, ABS_Y) && BIT(keyb, BTN_TOOL_FINGER);
        if (!is_kbd && !is_abs && !is_rel && !is_tpad) { close(fd); continue; }
        memset(&dev[ndev], 0, sizeof dev[0]);
        dev[ndev].fd = fd; snprintf(dev[ndev].path, sizeof dev[0].path, "%s", p);
        if (is_abs) { dev[ndev].abs = 1; ioctl(fd, EVIOCGABS(ABS_X), &dev[ndev].ax); ioctl(fd, EVIOCGABS(ABS_Y), &dev[ndev].ay); }
        else if (is_tpad) { dev[ndev].tpad = 1; ioctl(fd, EVIOCGABS(ABS_X), &dev[ndev].ax); ioctl(fd, EVIOCGABS(ABS_Y), &dev[ndev].ay); }
        else if (is_rel && !is_kbd) dev[ndev].rel = 1;
        else if (is_pad) {
            dev[ndev].pad = 1;
            if (BIT(absb, ABS_X)) ioctl(fd, EVIOCGABS(ABS_X), &dev[ndev].sx);
            if (BIT(absb, ABS_Y)) ioctl(fd, EVIOCGABS(ABS_Y), &dev[ndev].sy);
        }
        char name[80] = "?"; ioctl(fd, EVIOCGNAME(sizeof name), name);
        fprintf(stderr, "plat: input %s: %s%s\n", p, name, is_abs ? " (touch/pointer)" : is_pad ? " (gamepad)" : dev[ndev].tpad ? " (touchpad)" : dev[ndev].rel ? " (mouse)" : "");
        ndev++;
    }
    closedir(d);
}

/* keyboard key -> button. Arrows = d-pad; Enter/Space/X = A; Esc/Backspace/Z = B; Delete/S = X; Insert/A = Y;
   PgUp/Q/Shift+Tab = L1; PgDn/W/Tab = R1; Home = L2; End = R2; Ctrl+Enter/F5 = START; F1/` = SELECT; F10/Menu/Power = MENU */
/* gamepad buttons, by position (south = A, east = B, west = X, north = Y), in every mode */
static int map_pad(int code) {
    switch (code) {
    case BTN_DPAD_UP: return K_UP; case BTN_DPAD_DOWN: return K_DOWN; case BTN_DPAD_LEFT: return K_LEFT; case BTN_DPAD_RIGHT: return K_RIGHT;
    case BTN_SOUTH: return K_A; case BTN_EAST: return K_B; case BTN_WEST: return K_X; case BTN_NORTH: return K_Y;
    case BTN_TL: return K_L1; case BTN_TR: return K_R1; case BTN_TL2: return K_L2; case BTN_TR2: return K_R2;
    case BTN_START: return K_START; case BTN_SELECT: return K_SELECT;
    /* old-style USB pads (SNES/PS look-alikes) number their buttons instead: the usual order */
    case BTN_TRIGGER: return K_Y; case BTN_THUMB: return K_B; case BTN_THUMB2: return K_A; case BTN_TOP: return K_X;
    case BTN_TOP2: return K_L1; case BTN_PINKIE: return K_R1; case BTN_BASE: return K_L2; case BTN_BASE2: return K_R2;
    case BTN_BASE3: return K_SELECT; case BTN_BASE4: return K_START;
    default: return 0;
    }
}
static int map_key(int code) {
    if (code >= BTN_JOYSTICK && code < BTN_DIGI) return map_pad(code);
    if (code >= BTN_DPAD_UP && code <= BTN_DPAD_RIGHT) return map_pad(code);
    if (text_mode == 4) {   /* a game: the usual emulator keys. Z X A S = the four face buttons, Q W E R = shoulders */
        switch (code) {
        case KEY_UP: return K_UP; case KEY_DOWN: return K_DOWN; case KEY_LEFT: return K_LEFT; case KEY_RIGHT: return K_RIGHT;
        case KEY_Z: case KEY_SPACE: return K_A; case KEY_X: return K_B; case KEY_A: return K_X; case KEY_S: return K_Y;
        case KEY_Q: return K_L1; case KEY_W: return K_R1; case KEY_E: return K_L2; case KEY_R: return K_R2;
        case KEY_ENTER: case KEY_KPENTER: return K_START;
        case KEY_RIGHTSHIFT: case KEY_BACKSPACE: case KEY_F1: return K_SELECT;
        case KEY_ESC: case KEY_F10: case KEY_MENU: case KEY_COMPOSE: case KEY_POWER: return K_MENU;
        default: return 0;
        }
    }
    if (text_mode == 2) {   /* a text editor: only navigation keys are buttons */
        switch (code) {
        case KEY_UP: return K_UP; case KEY_DOWN: return K_DOWN; case KEY_LEFT: return K_LEFT; case KEY_RIGHT: return K_RIGHT;
        case KEY_HOME: return K_L2; case KEY_END: return K_R2; case KEY_PAGEUP: return K_L1; case KEY_PAGEDOWN: return K_R1;
        case KEY_ESC: return K_B;
        case KEY_F10: case KEY_MENU: case KEY_COMPOSE: return K_MENU;
        case KEY_F1: return K_SELECT;
        default: return 0;
        }
    }
    if (text_mode) {
        switch (code) {
        case KEY_UP: return K_UP; case KEY_DOWN: return K_DOWN; case KEY_LEFT: return K_LEFT; case KEY_RIGHT: return K_RIGHT;
        case KEY_ENTER: case KEY_KPENTER: return K_START;
        case KEY_BACKSPACE: return K_B;
        case KEY_ESC: return K_MENU;
        case KEY_SPACE: return K_Y;
        case KEY_F1: return K_SELECT;
        default: return 0;
        }
    }
    switch (code) {
    case KEY_UP: return K_UP; case KEY_DOWN: return K_DOWN; case KEY_LEFT: return K_LEFT; case KEY_RIGHT: return K_RIGHT;
    case KEY_ENTER: case KEY_KPENTER: return mod_ctrl || mod_shift ? K_START : K_A;
    /* the letters match the buttons the hints name: X is X, Y is Y (and A/B work too) */
    case KEY_SPACE: case KEY_A: case BTN_SOUTH: return K_A;
    case KEY_ESC: case KEY_BACKSPACE: case KEY_B: case BTN_EAST: case KEY_BACK: return K_B;
    case KEY_X: case KEY_DELETE: case BTN_WEST: return K_X;
    case KEY_Y: case KEY_INSERT: case BTN_NORTH: return K_Y;
    case KEY_PAGEUP: case KEY_Q: case BTN_TL: return K_L1;
    case KEY_PAGEDOWN: case KEY_W: case BTN_TR: return K_R1;
    case KEY_TAB: return mod_shift ? K_L1 : K_R1;
    case KEY_HOME: case BTN_TL2: return K_L2;
    case KEY_END: case BTN_TR2: return K_R2;
    case KEY_F5: case BTN_START: return K_START;
    case KEY_F1: case KEY_GRAVE: case KEY_RIGHTCTRL: case BTN_SELECT: return K_SELECT;
    case KEY_F10: case KEY_MENU: case KEY_COMPOSE: case BTN_MODE: case KEY_POWER: return K_MENU;
    default: return 0;
    }
}
/* US layout, for typing into search boxes */
static int key_char(int code, int shift) {
    static const char *lo = "\0\0" "1234567890-=" "\0\0" "qwertyuiop[]" "\0\0" "asdfghjkl;'`" "\0" "\\zxcvbnm,./";
    static const char *hi = "\0\0" "!@#$%^&*()_+" "\0\0" "QWERTYUIOP{}" "\0\0" "ASDFGHJKL:\"~" "\0" "|ZXCVBNM<>?";
    if (code >= KEY_1 && code <= KEY_SLASH) { char c = (shift ? hi : lo)[code]; return (unsigned char)c; }
    return 0;
}
static void sys_key(int code) {   /* keys the system handles for every app */
    if (code == KEY_VOLUMEUP) { if (system("amixer -q sset Master 5%+ unmute >/dev/null 2>&1")) {} }
    else if (code == KEY_VOLUMEDOWN) { if (system("amixer -q sset Master 5%- >/dev/null 2>&1")) {} }
    else if (code == KEY_MUTE) { if (system("amixer -q sset Master toggle >/dev/null 2>&1")) {} }
    else if (code == KEY_BRIGHTNESSUP) { if (system("atv-brightness up >/dev/null 2>&1")) {} }
    else if (code == KEY_BRIGHTNESSDOWN) { if (system("atv-brightness down >/dev/null 2>&1")) {} }
}

static void tap(int vx, int vy) {
    for (int i = ui_nhits_live - 1; i >= 0; i--) {
        UHit *h = &ui_hits_live[i];
        if (vx < h->x || vy < h->y || vx >= h->x + h->w || vy >= h->y + h->h) continue;
        for (int k = 0; k < h->n1; k++) push_press(uk_to_k(h->mv1));
        for (int k = 0; k < h->n2; k++) push_press(uk_to_k(h->mv2));
        if (h->act) push_press(uk_to_k(h->act));
        return;
    }
    if (ui_nhits_live == 0) push_press(K_A);   /* nothing tappable drawn (a playing video): tap = A */
}
static void touch_release(int i) {
    int dx = dev[i].x - dev[i].x0, dy = dev[i].y - dev[i].y0;
    double dt = mono() - dev[i].t0;
    int vs = UI_VS > 0 ? UI_VS : 2, row = UROWH * vs;
    if (abs(dx) < SW / 30 && abs(dy) < SH / 30) {
        if (dt > 0.7) push_press(K_Y);             /* long press = Y (save) */
        else tap(dev[i].x0 / vs, dev[i].y0 / vs);
    } else if (abs(dx) > abs(dy)) push_press(dx < 0 ? K_RIGHT : K_LEFT);
    else { int n = abs(dy) / row; if (n < 1) n = 1; if (n > 30) n = 30; for (int k = 0; k < n; k++) push_press(dy < 0 ? K_DOWN : K_UP); }
}
static int scale_abs(int v, struct input_absinfo *a, int size) {
    int range = a->maximum - a->minimum;
    if (range <= 0) return v;
    int r = (int)((long long)(v - a->minimum) * size / range);
    return r < 0 ? 0 : r >= size ? size - 1 : r;
}
/* ======================= pointer mode (a terminal browser and the like) ======================= */
static int ptr_mode, ptr_x = -1, ptr_y = -1, ptr_drawn;   /* ptr_drawn: a mouse or touchpad moved it, so show the arrow */
static int ptr_rdx, ptr_rdy;
void plat_pointer_mode(int on) {
    ptr_mode = on;
    if (on && ptr_x < 0) { ptr_x = SW / 2; ptr_y = SH / 2; }
}
static void push_mouse(int type, int button) {
    if (type != SDL_MOUSEMOTION && !access("/tmp/okos-term-debug", F_OK)) fprintf(stderr, "plat: mouse %d b%d at %d,%d\n", type, button, ptr_x, ptr_y);
    int n = (eq_w + 1) % EQ; if (n == eq_r) return;
    SDL_Event *e = &evq[eq_w]; memset(e, 0, sizeof *e);
    e->mouse.type = (Uint8)type; e->mouse.button = (Uint8)button; e->mouse.x = ptr_x; e->mouse.y = ptr_y;
    eq_w = n;
}
static void ptr_move(int nx, int ny) {
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx >= SW) nx = SW - 1;
    if (ny >= SH) ny = SH - 1;
    if (nx == ptr_x && ny == ptr_y) return;
    ptr_x = nx; ptr_y = ny; push_mouse(SDL_MOUSEMOTION, 0);
}
static void ptr_click(int b) { push_mouse(SDL_MOUSEBUTTONDOWN, b); push_mouse(SDL_MOUSEBUTTONUP, b); }
static int ptr_button_of(int code) { return code == BTN_LEFT ? 1 : code == BTN_RIGHT ? 3 : code == BTN_MIDDLE ? 2 : 0; }
/* returns 1 if the event was a pointer event (used or ignored) */
static int pointer_event(int i, const struct input_event *e) {
    if (dev[i].rel) {
        if (!ptr_mode) return 1;
        if (e->type == EV_REL) {
            if (e->code == REL_X) ptr_rdx += e->value;
            else if (e->code == REL_Y) ptr_rdy += e->value;
            else if (e->code == REL_WHEEL) ptr_click(e->value > 0 ? 4 : 5);
        } else if (e->type == EV_SYN && (ptr_rdx || ptr_rdy)) {
            int s = SH >= 700 ? 2 : 1;
            ptr_drawn = 1; ptr_move(ptr_x + ptr_rdx * s, ptr_y + ptr_rdy * s); ptr_rdx = ptr_rdy = 0;
        } else if (e->type == EV_KEY && ptr_button_of(e->code) && e->value != 2) {
            push_mouse(e->value ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP, ptr_button_of(e->code));
        }
        return 1;
    }
    if (dev[i].tpad) {
        if (!ptr_mode) return 1;
        if (e->type == EV_KEY && e->code == BTN_TOUCH) {
            if (e->value == 1) { dev[i].tp_have = 0; dev[i].tp_moved = 0; dev[i].tp_t0 = mono(); }
            else if (e->value == 0 && !dev[i].tp_moved && mono() - dev[i].tp_t0 < 0.25) ptr_click(1);   /* tap to click */
        } else if (e->type == EV_KEY && ptr_button_of(e->code) && e->value != 2) {
            dev[i].tp_moved = 1;   /* a real button press, not a tap */
            push_mouse(e->value ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP, ptr_button_of(e->code));
        } else if (e->type == EV_ABS && (e->code == ABS_X || e->code == ABS_Y)) {
            int isx = e->code == ABS_X;
            struct input_absinfo *a = isx ? &dev[i].ax : &dev[i].ay;
            int range = a->maximum - a->minimum; if (range <= 0) return 1;
            int *last = isx ? &dev[i].tp_lx : &dev[i].tp_ly;
            if (dev[i].tp_have & (isx ? 1 : 2)) {
                int d = e->value - *last;
                int px = d * (isx ? SW : SH) * 3 / (range * 2);   /* the whole pad = 1.5 screens */
                if (abs(d) * 40 > range) dev[i].tp_moved = 1;
                if (px) { ptr_drawn = 1; if (isx) ptr_move(ptr_x + px, ptr_y); else ptr_move(ptr_x, ptr_y + px); *last = e->value; }
            } else { *last = e->value; dev[i].tp_have |= isx ? 1 : 2; }
        }
        return 1;
    }
    if (dev[i].abs && ptr_mode) {   /* the touchscreen: the finger is the pointer */
        if (e->type == EV_ABS && e->code == ABS_X) dev[i].x = scale_abs(e->value, &dev[i].ax, SW);
        else if (e->type == EV_ABS && e->code == ABS_Y) dev[i].y = scale_abs(e->value, &dev[i].ay, SH);
        else if (e->type == EV_KEY && (e->code == BTN_TOUCH || e->code == BTN_LEFT || e->code == BTN_STYLUS)) {
            if (e->value == 1) dev[i].pending_down = 1;
            else if (e->value == 0) push_mouse(SDL_MOUSEBUTTONUP, 1);
        } else if (e->type == EV_SYN) {
            ptr_drawn = 0; ptr_move(dev[i].x, dev[i].y);
            if (dev[i].pending_down) { dev[i].pending_down = 0; push_mouse(SDL_MOUSEBUTTONDOWN, 1); }
        }
        return 1;
    }
    return 0;
}
/* the arrow, for mice and touchpads */
static void pointer_draw(uint8_t *base, int pitch) {
    if (!ptr_mode || !ptr_drawn || ptr_x < 0) return;
    static const char *A[] = { "X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X", "X..XXXX", "X.X", "XX", "X" };
    int s = SH >= 700 ? 2 : 1;
    for (int j = 0; j < 11; j++) for (int i = 0; A[j][i]; i++) {
        if (A[j][i] == ' ') continue;
        uint32_t c = A[j][i] == 'X' ? 0x1a1a2e : 0xfff4e0;
        for (int yy = 0; yy < s; yy++) for (int xx = 0; xx < s; xx++) {
            int px = ptr_x + i * s + xx, py = ptr_y + j * s + yy;
            if (px < 0 || py < 0 || px >= SW || py >= SH) continue;
            ((uint32_t *)(base + (size_t)py * pitch))[px] = c;
        }
    }
}
static void read_inputs(void) {
    if (mono() - last_scan > 2.0) scan_inputs();
    for (int i = 0; i < ndev; i++) {
        struct input_event ev[32];
        for (;;) {
            ssize_t n = read(dev[i].fd, ev, sizeof ev);
            if (n < 0 && errno == ENODEV) { close(dev[i].fd); dev[i] = dev[--ndev]; i--; break; }
            if (n <= 0) break;
            for (int k = 0; k < (int)(n / (ssize_t)sizeof ev[0]); k++) {
                struct input_event *e = &ev[k];
                if (pointer_event(i, e)) continue;
                if (dev[i].pad && e->value && (e->type == EV_KEY || (e->type == EV_ABS && (e->code == ABS_HAT0X || e->code == ABS_HAT0Y)))) ui_keynames = 0;
                else if (!dev[i].pad && !dev[i].abs && e->type == EV_KEY && e->value == 1) ui_keynames = keynames_default;
                if (e->type == EV_ABS && dev[i].pad) {
                    int v = e->value, bit_neg, bit_pos;   /* bits: 1 up, 2 down, 4 left, 8 right */
                    if (e->code == ABS_HAT0X || e->code == ABS_HAT0Y) {
                        int *h = &dev[i].hat; int y = e->code == ABS_HAT0Y;
                        bit_neg = y ? 1 : 4; bit_pos = y ? 2 : 8;
                        *h &= ~(bit_neg | bit_pos); if (v < 0) *h |= bit_neg; else if (v > 0) *h |= bit_pos;
                    } else if (e->code == ABS_X || e->code == ABS_Y) {
                        struct input_absinfo *a = e->code == ABS_X ? &dev[i].sx : &dev[i].sy;
                        int y = e->code == ABS_Y; bit_neg = y ? 1 : 4; bit_pos = y ? 2 : 8;
                        int mid = (a->minimum + a->maximum) / 2, half = (a->maximum - a->minimum) / 2;
                        if (half <= 0) continue;
                        int pct = (v - mid) * 100 / half, *st = &dev[i].stick;
                        int held = *st & (bit_neg | bit_pos);
                        int on = held ? 35 : 55;   /* a little hysteresis */
                        *st &= ~(bit_neg | bit_pos);
                        if (pct <= -on) *st |= bit_neg; else if (pct >= on) *st |= bit_pos;
                    } else continue;
                    int nd = dev[i].hat | dev[i].stick, od = dev[i].dirs; dev[i].dirs = nd;
                    static const int K4[4] = { K_UP, K_DOWN, K_LEFT, K_RIGHT };
                    for (int b = 0; b < 4; b++) {
                        if (((od ^ nd) >> b & 1) == 0) continue;
                        int dn = nd >> b & 1;
                        push_key(K4[b], dn);
                        if (dn) { rep_key = K4[b]; rep_code = 0; rep_next = mono() + rep_delay / 1000.0; }
                        else if (rep_key == K4[b]) rep_key = 0;
                    }
                } else if (e->type == EV_ABS && dev[i].abs) {
                    if (e->code == ABS_X) dev[i].x = scale_abs(e->value, &dev[i].ax, SW);
                    else if (e->code == ABS_Y) dev[i].y = scale_abs(e->value, &dev[i].ay, SH);
                } else if (e->type == EV_KEY && dev[i].abs && (e->code == BTN_TOUCH || e->code == BTN_LEFT || e->code == BTN_STYLUS)) {
                    if (e->value == 1 && !dev[i].down) { dev[i].down = 1; dev[i].pending_down = 1; }
                    else if (e->value == 0 && dev[i].down) { dev[i].down = 0; touch_release(i); }
                } else if (e->type == EV_SYN && dev[i].pending_down) {   /* position of the press is known by now */
                    dev[i].pending_down = 0; dev[i].x0 = dev[i].x; dev[i].y0 = dev[i].y; dev[i].t0 = mono();
                } else if (e->type == EV_KEY) {
                    int c = e->code;
                    if (c == KEY_LEFTSHIFT || c == KEY_RIGHTSHIFT) mod_shift = e->value != 0;
                    if (c == KEY_LEFTCTRL || c == KEY_RIGHTCTRL) mod_ctrl = e->value != 0;
                    if (c == KEY_LEFTALT || c == KEY_RIGHTALT) mod_alt = e->value != 0;
                    /* the Windows key: tap = home screen, Win+1..9 = that running app, Win+Tab = the next one */
                    if (c == BTN_MODE && dev[i].pad) {   /* a gamepad's home/guide button: the Windows key */
                        if (e->value == 1) { if (can_minimize()) minimize_req = 1; else push_press(K_MENU); }
                        continue;
                    }
                    if (c == KEY_LEFTMETA || c == KEY_RIGHTMETA) {
                        if (e->value == 1) { win_down = 1; win_combo = 0; }
                        else if (e->value == 0) { if (win_down && !win_combo && can_minimize()) minimize_req = 1; win_down = 0; }
                        continue;
                    }
                    if (e->value == 1 && win_down) {
                        win_combo = 1;
                        if (c >= KEY_1 && c <= KEY_9) switch_req = c - KEY_1 + 1;
                        else if (c == KEY_TAB) switch_req = -1;
                        continue;
                    }
                    if (e->value == 1 && mod_alt && c == KEY_TAB) { switch_req = -1; continue; }   /* Alt+Tab too */
                    if (e->value == 2) continue;                    /* our own repeat, like SDL 1.2 */
                    if (e->value == 0 && (rep_key & (K_TEXT | K_TERMKEY)) && c == rep_code) rep_key = 0;   /* a typed key let go */
                    if (text_mode == 3 && e->value == 0) continue;
                    if (e->value == 1) {
                        if (((mod_ctrl && c == KEY_Q) && text_mode != 3) || (mod_alt && c == KEY_F4)) { push_quit(); continue; }
                        sys_key(c);
                        if (c == KEY_SYSRQ || c == KEY_F12) { plat_screenshot(); continue; }
                        if (mod_ctrl && c == KEY_ESC && can_minimize()) { minimize_req = 1; continue; }
                        if (text_mode == 2 && mod_ctrl && c == KEY_S) { push_press(K_START); continue; }
                        if (text_mode == 3) {   /* a terminal: everything goes to the program inside */
                            int ch = (!mod_ctrl && !mod_alt) ? key_char(c, mod_shift) : 0;
                            if (c == KEY_SPACE && !mod_ctrl && !mod_alt) ch = ' ';
                            int sym = ch ? (K_TEXT | ch) : (K_TERMKEY | (mod_shift ? KM_SHIFT : 0) | (mod_ctrl ? KM_CTRL : 0) | (mod_alt ? KM_ALT : 0) | (c & 0xFFF));
                            if (c == KEY_LEFTSHIFT || c == KEY_RIGHTSHIFT || c == KEY_LEFTCTRL || c == KEY_RIGHTCTRL || c == KEY_LEFTALT || c == KEY_RIGHTALT || c == KEY_CAPSLOCK) continue;
                            push_press(sym); rep_key = sym; rep_code = c; rep_next = mono() + rep_delay / 1000.0; continue;
                        }
                        if (text_mode && text_mode != 4 && !mod_ctrl && !mod_alt) {
                            int ch = key_char(c, mod_shift);
                            if (text_mode == 2) {
                                if (c == KEY_SPACE) ch = ' ';
                                else if (c == KEY_ENTER || c == KEY_KPENTER) ch = '\n';
                                else if (c == KEY_BACKSPACE) ch = 8;
                                else if (c == KEY_DELETE) ch = 127;
                                else if (c == KEY_TAB) ch = '\t';
                            }
                            if (ch) { push_press(K_TEXT | ch); rep_key = K_TEXT | ch; rep_code = c; rep_next = mono() + rep_delay / 1000.0; continue; }
                        }
                    }
                    int k2 = map_key(c);
                    if (c == KEY_RIGHTCTRL && !text_mode) k2 = K_SELECT;
                    if (!k2) continue;
                    push_key(k2, e->value != 0);
                    if (e->value == 1) { rep_key = k2; rep_next = mono() + rep_delay / 1000.0; }
                    else if (rep_key == k2) rep_key = 0;
                }
            }
        }
    }
    if (rep_key && rep_delay > 0) {
        double t = mono();
        if (t >= rep_next) { push_key(rep_key, 1); rep_next = t + (rep_int > 0 ? rep_int : 50) / 1000.0; }
    } else if (rep_key && (rep_key & (K_TEXT | K_TERMKEY))) rep_key = 0;
}

/* headless scripted keys */
static const char *hk_list; static double hk_next = 0; static int hk_delay = 400;
static void headless_keys(void) {
    if (!hk_list || !*hk_list || mono() < hk_next) return;
    char tok[40]; int n = 0;
    while (*hk_list && *hk_list != ',' && n < 39) tok[n++] = *hk_list++;
    tok[n] = 0; if (*hk_list == ',') hk_list++;
    hk_next = mono() + hk_delay / 1000.0;
    static const struct { const char *n; int k; } M[] = { { "UP", K_UP }, { "DOWN", K_DOWN }, { "LEFT", K_LEFT }, { "RIGHT", K_RIGHT },
        { "A", K_A }, { "B", K_B }, { "X", K_X }, { "Y", K_Y }, { "L1", K_L1 }, { "R1", K_R1 }, { "L2", K_L2 }, { "R2", K_R2 },
        { "START", K_START }, { "SELECT", K_SELECT }, { "MENU", K_MENU } };
    if (!strcmp(tok, "QUIT")) { push_quit(); return; }
    if (!strcmp(tok, "WAIT")) return;
    if (!strcmp(tok, "SHOT")) { plat_screenshot(); return; }
    if (!strcmp(tok, "BG")) { if (can_minimize()) minimize_req = 1; return; }   /* step into the background */
    if (!strncmp(tok, "SW", 2)) { switch_req = tok[2] ? atoi(tok + 2) : -1; return; }   /* SW1..SW9: Win+number, SW: Win+Tab */
    if (!strncmp(tok, "RAW:", 4)) { push_press(K_TERMKEY | (atoi(tok + 4) & 0xFFF)); return; }   /* a terminal key by Linux key code */
    if (!strcmp(tok, "NL")) { push_press(K_TEXT | '\n'); return; }
    if (!strcmp(tok, "BS")) { push_press(K_TEXT | 8); return; }
    if (tok[0] == 'C' && tok[1] == ':') { for (const char *q = tok + 2; *q; q++) push_press(K_TEXT | (*q == '_' ? ' ' : (unsigned char)*q)); return; }   /* C:text types it */
    if (tok[0] == 'T' && tok[1] == ':') {   /* T:x:y = tap at virtual x,y */
        int x = atoi(tok + 2); const char *c = strchr(tok + 2, ':'); int y = c ? atoi(c + 1) : 0;
        tap(x, y); return;
    }
    int hold = !strncmp(tok, "HOLD:", 5), rel = !strncmp(tok, "REL:", 4);   /* HOLD:RIGHT ... REL:RIGHT keeps a button down */
    const char *nm = hold ? tok + 5 : rel ? tok + 4 : tok;
    for (unsigned i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(nm, M[i].n)) { if (hold) push_key(M[i].k, 1); else if (rel) push_key(M[i].k, 0); else push_press(M[i].k); }
}

/* ======================= SDL 1.2 API ======================= */
static void task_unregister(void);
static void on_signal(int s) {
    if (s == SIGTERM && bg) { want_quit = 1; return; }   /* in the background: quit the app's own way */
    tty_restore(); kms_close(); task_unregister(); signal(s, SIG_DFL); raise(s);
}
int SDL_Init(Uint32 f) {
    headless = getenv("ATV_HEADLESS") != 0;
    if (headless) { hk_list = getenv("ATV_KEYS"); const char *d = getenv("ATV_KEYDELAY"); if (d) hk_delay = atoi(d); hk_next = mono() + 1.0; }
    if (f & SDL_INIT_VIDEO) {
        tty_setup();
        signal(SIGTERM, on_signal); signal(SIGINT, on_signal); signal(SIGSEGV, on_signal); signal(SIGABRT, on_signal); signal(SIGHUP, on_signal);
        if (!headless) scan_inputs();
    }
    return 0;
}
int SDL_InitSubSystem(Uint32 f) { (void)f; return 0; }
void SDL_Quit(void) { if (getenv("OKOS") && !getenv("OKOS_TEXT_AFTER")) handoff = 1; SDL_CloseAudio(); kms_close(); tty_restore(); handoff = 0; for (int i = 0; i < ndev; i++) close(dev[i].fd); ndev = 0; }

SDL_Surface *SDL_SetVideoMode(int w, int h, int bpp, Uint32 flags) {
    ui_keynames = keynames_default = !getenv("OKOS_BUTTONS");   /* a laptop keyboard: name its keys in the hints */
    ui_task_icons = plat_task_icons;
    task_register();
    (void)bpp; (void)flags;
    if (drm_fd < 0 && !shadow) {
        if (headless) {
            const char *r = getenv("ATV_RES");
            SW = r ? atoi(r) : w; SH = r && strchr(r, 'x') ? atoi(strchr(r, 'x') + 1) : h;
            shadow = calloc((size_t)SW * SH, 4);
        } else if (kms_open() < 0) return 0;
    }
    surf.format = &pf; surf.w = SW; surf.h = SH;
    surf.pitch = headless ? SW * 4 : (int)fb[0].pitch;
    surf.pixels = headless ? (void *)shadow : fb[fb_cur ^ 1].map;
    /* 3x on 1280x768-class screens, 2x on the Miyoo's 640x480 */
    if (!getenv("ATV_VS")) UI_VS = SH >= 700 ? 3 : 2; else UI_VS = atoi(getenv("ATV_VS"));
    UI_TS = getenv("ATV_TS") ? atoi(getenv("ATV_TS")) : (UI_VS == 3 ? 4 : UI_VS * 3 / 2);
    return &surf;
}
int SDL_LockSurface(SDL_Surface *s) {
    if (bg) { s->pixels = bgbuf; s->pitch = SW * 4; return 0; }
    if (headless) return 0;
    if (flip_pending) wait_flip();
    s->pixels = fb[fb_cur ^ 1].map; s->pitch = (int)fb[fb_cur ^ 1].pitch;
    return 0;
}
void SDL_UnlockSurface(SDL_Surface *s) { (void)s; }


/* ======================= screenshots ======================= */
/* PrtSc or F12 in any okOS app: the screen as a PNG in ~/Pictures/Screenshots */
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_ZLIB_COMPRESS_LEVEL 5
#include "stb_image_write.h"
typedef struct { unsigned char *rgb; int w, h; char path[600]; } Shot;
static volatile double shot_flash = -10; static volatile int shot_ok = 1;
static void *shot_thread(void *a) {
    Shot *s = a;
    shot_ok = stbi_write_png(s->path, s->w, s->h, 3, s->rgb, s->w * 3) != 0;
    if (shot_ok) fprintf(stderr, "plat: screenshot %s\n", s->path);
    free(s->rgb); free(s);
    return 0;
}
void plat_screenshot(void) {
    const uint8_t *src; int pitch;
    if (headless) { src = (const uint8_t *)shadow; pitch = SW * 4; }
    else { if (!fb[fb_cur].map) return; src = fb[fb_cur].map; pitch = (int)fb[fb_cur].pitch; }
    if (!src) return;
    Shot *s = calloc(1, sizeof *s); if (!s) return;
    s->w = SW; s->h = SH; s->rgb = malloc((size_t)SW * SH * 3);
    if (!s->rgb) { free(s); return; }
    for (int y = 0; y < SH; y++) {
        const uint32_t *row = (const uint32_t *)(src + (size_t)y * pitch);
        unsigned char *o = s->rgb + (size_t)y * SW * 3;
        for (int x = 0; x < SW; x++) { uint32_t v = row[x]; o[3 * x] = v >> 16; o[3 * x + 1] = v >> 8; o[3 * x + 2] = v; }
    }
    const char *h = getenv("HOME"); if (!h) h = "/tmp";
    char dir[500]; snprintf(dir, sizeof dir, "%s/Pictures", h); mkdir(dir, 0755);
    snprintf(dir, sizeof dir, "%s/Pictures/Screenshots", h); mkdir(dir, 0755);
    time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
    char stamp[40]; strftime(stamp, sizeof stamp, "%Y-%m-%d %H.%M.%S", &tmv);
    snprintf(s->path, sizeof s->path, "%s/okOS %s.png", dir, stamp);
    for (int i = 2; access(s->path, F_OK) == 0 && i < 100; i++) snprintf(s->path, sizeof s->path, "%s/okOS %s (%d).png", dir, stamp, i);
    shot_flash = mono();
    pthread_t th;
    if (pthread_create(&th, 0, shot_thread, s) == 0) pthread_detach(th); else { free(s->rgb); free(s); }
}
/* a white flash, then a little camera in the corner for a moment */
static void shot_feedback(uint8_t *base, int pitch) {
    double age = mono() - shot_flash;
    if (age < 0 || age > 1.6) return;
    int s = SH >= 700 ? 3 : 2;
    if (age < 0.18) {
        int b = 4 * s;
        for (int y = 0; y < SH; y++) {
            uint32_t *row = (uint32_t *)(base + (size_t)y * pitch);
            if (y < b || y >= SH - b) for (int x = 0; x < SW; x++) row[x] = 0xffffff;
            else { for (int x = 0; x < b; x++) row[x] = row[SW - 1 - x] = 0xffffff; }
        }
    }
    static const char *CAM[8] = { "...oooo.....", "ooowwwwooooo", "owwwwwwwwwwo", "owwwoooowwwo", "owwowwwwowwo", "owwowwwwowwo", "owwwoooowwwo", "oooooooooooo" };
    uint32_t ink = shot_ok ? 0x1a1a2e : 0xff4d5e;
    int x0 = SW - (12 + 24) * s, y0 = 2 * s;
    for (int j = -1; j <= 8; j++) for (int i = -1; i <= 12; i++) {
        uint32_t c;
        if (j < 0 || j > 7 || i < 0 || i > 11) c = 0x7dffa0;                     /* green rim */
        else c = CAM[j][i] == 'o' ? ink : CAM[j][i] == 'w' ? 0xfff4e0 : 0x7dffa0;
        for (int yy = 0; yy < s; yy++) {
            int py = y0 + (j + 1) * s + yy; if (py >= SH) continue;
            uint32_t *row = (uint32_t *)(base + (size_t)py * pitch);
            for (int xx = 0; xx < s; xx++) { int px = x0 + (i + 1) * s + xx; if (px >= 0 && px < SW) row[px] = c; }
        }
    }
}

/* ======================= running in the background (okOS task switching) ======================= */
/* An app launched by okos-home (OKOS_TASK_LABEL set) can step aside with the Windows key or Ctrl+Esc:
   it lets go of the screen and keys but keeps running (and playing sound), and okos-home takes over.
   Running apps are listed in /tmp/okos-tasks-<uid>/<pid> ("label\nicon\nstate\npip\n"), which every
   okOS screen reads for the icons in its header. A background app can also share a small picture
   (picture in picture): /dev/shm/okos-pip-<pid>, which every foreground app draws in its corner. */
static int pip_on = 0;
static volatile sig_atomic_t want_fg = 0;
static char task_path[160];
static double bg_last_flip;
static void task_dir(char *d, size_t cap) { snprintf(d, cap, "/tmp/okos-tasks-%d", (int)getuid()); }
static void task_write(void) {
    if (!task_path[0]) return;
    char tmp[200]; snprintf(tmp, sizeof tmp, "%s.tmp", task_path);
    FILE *f = fopen(tmp, "w"); if (!f) return;
    const char *l = getenv("OKOS_TASK_LABEL"), *i = getenv("OKOS_TASK_ICON");
    fprintf(f, "%s\n%s\n%s\n%d\n", l ? l : "App", i && *i ? i : "app-default", bg ? "bg" : "fg", bg && pip_on);
    fclose(f); rename(tmp, task_path);
}
static void pip_unlink(void) { char n[64]; snprintf(n, sizeof n, "/okos-pip-%d", (int)getpid()); shm_unlink(n); }
static void task_unregister(void) { if (task_path[0]) { unlink(task_path); task_path[0] = 0; } pip_unlink(); }
static void on_usr2(int s) { (void)s; want_fg = 1; }
static void task_register(void) {
    if (task_path[0] || !getenv("OKOS_TASK_LABEL")) return;
    char d[64]; task_dir(d, sizeof d); mkdir(d, 0700);
    snprintf(task_path, sizeof task_path, "%s/%d", d, (int)getpid());
    task_write();
    atexit(task_unregister);
    signal(SIGUSR2, on_usr2);
}
static int can_minimize(void) {
    const char *hp = getenv("OKOS_HOME_PID");
    return task_path[0] && hp && atoi(hp) == (int)getppid();
}
static void go_background(void) {
    if (bg) return;
    handoff = 1;
    if (!headless) kms_close();
    tty_restore();
    handoff = 0;
    for (int i = 0; i < ndev; i++) close(dev[i].fd);
    ndev = 0; rep_key = 0; mod_shift = mod_ctrl = mod_alt = 0; eq_r = eq_w = 0;
    if (!bgbuf) bgbuf = calloc((size_t)SW * SH, 4);
    surf.pixels = bgbuf; surf.pitch = SW * 4;
    bg = 1; task_write();
    fprintf(stderr, "plat: stepping aside (running in the background)\n");
    kill(getppid(), SIGUSR1);
}
static void go_foreground(void) {
    want_fg = 0;
    tty_setup();
    if (!headless) { if (kms_open() < 0) fprintf(stderr, "plat: could not take the screen back\n"); scan_inputs(); }
    bg = 0; task_write(); eq_r = eq_w = 0;
    surf.pixels = headless ? (void *)shadow : fb[fb_cur ^ 1].map; surf.pitch = headless ? SW * 4 : (int)fb[0].pitch;
    fprintf(stderr, "plat: back on screen\n");
}
void plat_pip(int on) { if (pip_on != !!on) { pip_on = !!on; task_write(); if (!on) pip_unlink(); } }
int plat_background(void) { return bg; }
void plat_go_home(void) { if (can_minimize()) minimize_req = 1; }
int plat_pads(void) { int n = 0; for (int i = 0; i < ndev; i++) n += dev[i].pad; return n; }

/* the small picture a background app shares: header (magic, w, h, seq) + pixels */
#define PIP_MAGIC 0x6f6b7069u
static void pip_write(void) {
    static int fd = -1; static uint32_t *map; static size_t mapsz; static uint32_t seq;
    int pw = SW / 4, ph = SH / 4;
    size_t sz = 16 + (size_t)pw * ph * 4;
    if (fd < 0) {
        char n[64]; snprintf(n, sizeof n, "/okos-pip-%d", (int)getpid());
        fd = shm_open(n, O_CREAT | O_RDWR, 0600); if (fd < 0) return;
        if (ftruncate(fd, (off_t)sz)) {}
        map = mmap(0, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (map == MAP_FAILED) { map = 0; return; }
        mapsz = sz;
    }
    if (!map || mapsz != sz) return;
    uint32_t *o = map + 4;
    for (int y = 0; y < ph; y++) {
        const uint32_t *r0 = bgbuf + (size_t)(y * 4 + 1) * SW, *r1 = bgbuf + (size_t)(y * 4 + 2) * SW;
        for (int x = 0; x < pw; x++) {   /* average of 4 pixels from the middle of each 4x4 block */
            uint32_t a = r0[x * 4 + 1], b = r0[x * 4 + 2], c2 = r1[x * 4 + 1], d = r1[x * 4 + 2];
            uint32_t rr = ((a >> 16 & 255) + (b >> 16 & 255) + (c2 >> 16 & 255) + (d >> 16 & 255)) >> 2;
            uint32_t gg = ((a >> 8 & 255) + (b >> 8 & 255) + (c2 >> 8 & 255) + (d >> 8 & 255)) >> 2;
            uint32_t bb = ((a & 255) + (b & 255) + (c2 & 255) + (d & 255)) >> 2;
            o[(size_t)y * pw + x] = rr << 16 | gg << 8 | bb;
        }
    }
    map[1] = (uint32_t)pw; map[2] = (uint32_t)ph; map[3] = ++seq; map[0] = PIP_MAGIC;
}

/* the other running apps, for the header icons and the picture in picture (cached for half a second) */
typedef struct { int pid, bg, pip; char label[64], icon[48]; } Task;
static Task tasks_c[8]; static int ntasks_c; static double tasks_at = -10;
static void tasks_scan(void) {
    double t = mono(); if (t - tasks_at < 0.5) return; tasks_at = t;
    ntasks_c = 0;
    char d[64]; task_dir(d, sizeof d);
    DIR *dir = opendir(d); if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)) && ntasks_c < 8) {
        int pid = atoi(e->d_name); if (pid <= 0 || strchr(e->d_name, '.')) continue;
        char p[200]; snprintf(p, sizeof p, "%s/%s", d, e->d_name);
        if (kill(pid, 0) != 0 && errno == ESRCH) { unlink(p); continue; }
        FILE *f = fopen(p, "r"); if (!f) continue;
        Task *k = &tasks_c[ntasks_c]; memset(k, 0, sizeof *k); k->pid = pid;
        char st[16] = "", pp[8] = "0";
        if (fgets(k->label, sizeof k->label, f) && fgets(k->icon, sizeof k->icon, f) && fgets(st, sizeof st, f)) {
            if (!fgets(pp, sizeof pp, f)) pp[0] = '0';
            k->label[strcspn(k->label, "\n")] = 0; k->icon[strcspn(k->icon, "\n")] = 0;
            k->bg = !strncmp(st, "bg", 2); k->pip = atoi(pp);
            ntasks_c++;
        }
        fclose(f);
    }
    closedir(dir);
    for (int i = 1; i < ntasks_c; i++) for (int j = i; j > 0 && tasks_c[j].pid < tasks_c[j - 1].pid; j--) { Task tmp = tasks_c[j]; tasks_c[j] = tasks_c[j - 1]; tasks_c[j - 1] = tmp; }   /* oldest first: Win+1 is the first */
}
/* ======================= SD cards and USB sticks, for the header ======================= */
/* plugged-in removable drives, numbered after the running apps (Win+number opens them in okos-home).
   Found with lsblk, but only when /sys/class/block changes (checked every 2 s). */
static PlatDrive drv[4]; static int ndrv; static double drv_at = -10; static unsigned drv_sig;
static double drv_new_until[4];
/* ejected but still plugged in: hidden (in every app) until it's taken out. Kept in /tmp/okos-tasks-<uid>/ejected */
static char drv_ejected[4][64]; static int ndrv_ejected;
static void ejected_io(int save) {
    char p[96]; snprintf(p, sizeof p, "/tmp/okos-tasks-%d", (int)getuid()); if (save) mkdir(p, 0700);
    snprintf(p, sizeof p, "/tmp/okos-tasks-%d/ejected", (int)getuid());
    FILE *f = fopen(p, save ? "w" : "r");
    if (!save) { ndrv_ejected = 0; if (!f) return; while (ndrv_ejected < 4 && fgets(drv_ejected[ndrv_ejected], 64, f)) { drv_ejected[ndrv_ejected][strcspn(drv_ejected[ndrv_ejected], "\n")] = 0; if (drv_ejected[ndrv_ejected][0]) ndrv_ejected++; } fclose(f); return; }
    if (f) { for (int i = 0; i < ndrv_ejected; i++) if (drv_ejected[i][0]) fprintf(f, "%s\n", drv_ejected[i]); fclose(f); }
}
static void drv_prune_ejected(const char *lsblk_out) {
    ejected_io(0);
    int o = 0, was = ndrv_ejected;
    for (int i = 0; i < ndrv_ejected; i++) {
        char pat[80]; snprintf(pat, sizeof pat, "NAME=\"%s\"", drv_ejected[i]);
        if (drv_ejected[i][0] && strstr(lsblk_out, pat)) memmove(drv_ejected[o++], drv_ejected[i], 64);
    }
    ndrv_ejected = o;
    if (o != was) ejected_io(1);
}
static unsigned block_sig(void) {
    unsigned h = 5381;
    { char p[96]; struct stat st; snprintf(p, sizeof p, "/tmp/okos-tasks-%d/ejected", (int)getuid()); if (stat(p, &st) == 0) h = h * 33 + (unsigned)st.st_mtime + (unsigned)st.st_size; }
    DIR *d = opendir("/sys/class/block"); if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        for (const char *q = e->d_name; *q; q++) h = h * 33 + (unsigned char)*q;
        char p[300], v[32] = ""; snprintf(p, sizeof p, "/sys/class/block/%s/size", e->d_name);   /* a card going into a reader changes the size */
        FILE *f = fopen(p, "r"); if (f) { if (fgets(v, sizeof v, f)) {} fclose(f); }
        for (const char *q = v; *q; q++) h = h * 33 + (unsigned char)*q;
    }
    closedir(d); return h;
}
static void lsblk_v(const char *line, const char *key, char *out, size_t cap) {
    char pat[32]; snprintf(pat, sizeof pat, "%s=\"", key);
    const char *p = strstr(line, pat); out[0] = 0; if (!p) return;
    p += strlen(pat); size_t o = 0;
    while (*p && *p != '"' && o + 1 < cap) {
        if (p[0] == '\\' && p[1] == 'x' && isxdigit((unsigned char)p[2]) && isxdigit((unsigned char)p[3])) { char hx[3] = { p[2], p[3], 0 }; out[o++] = (char)strtol(hx, 0, 16); p += 4; }
        else out[o++] = *p++;
    }
    out[o] = 0;
}
static void drives_refresh(int force) {
    double t = mono();
    if (!force && t - drv_at < 2) return;
    drv_at = t;
    unsigned sg = block_sig();
    if (!force && sg == drv_sig) return;
    int first = drv_sig == 0; drv_sig = sg;
    PlatDrive old[4]; int nold = ndrv; memcpy(old, drv, sizeof old);
    ndrv = 0;
    FILE *f = popen("lsblk -Ppno NAME,PKNAME,TYPE,RM,HOTPLUG,TRAN,FSTYPE,LABEL,MOUNTPOINT,SIZE 2>/dev/null", "r");
    if (!f) return;
    static char out[16384]; size_t n = fread(out, 1, sizeof out - 1, f); out[n] = 0; pclose(f);
    drv_prune_ejected(out);
    char rem[16][64], kind[16][12], parent[64][64]; int nrem = 0, npar = 0;
    char *line, *sp = 0; static char tmp[16384]; memcpy(tmp, out, n + 1);
    for (line = strtok_r(tmp, "\n", &sp); line; line = strtok_r(0, "\n", &sp)) {
        char name[64], pk[64], type[16], rm[4], hp[4], tr[16];
        lsblk_v(line, "NAME", name, sizeof name); lsblk_v(line, "PKNAME", pk, sizeof pk); lsblk_v(line, "TYPE", type, sizeof type);
        lsblk_v(line, "RM", rm, sizeof rm); lsblk_v(line, "HOTPLUG", hp, sizeof hp); lsblk_v(line, "TRAN", tr, sizeof tr);
        int mmc = !strcmp(tr, "mmc") || !strncmp(name, "/dev/mmcblk", 11);
        if (!strcmp(type, "disk") && (!strcmp(rm, "1") || !strcmp(hp, "1") || !strcmp(tr, "usb") || mmc) && nrem < 16) {
            snprintf(rem[nrem], 64, "%s", name);
            /* a card in a USB card reader reports as removable media on a USB disk; a stick as hotplug */
            snprintf(kind[nrem], 12, "%s", mmc || (!strcmp(rm, "1") && strcmp(hp, "1")) ? "sd" : "usb"); nrem++;
        }
        if (!strcmp(type, "part") && pk[0] && npar < 64) snprintf(parent[npar++], 64, "%s", pk);
    }
    sp = 0;
    for (line = strtok_r(out, "\n", &sp); line && ndrv < 4; line = strtok_r(0, "\n", &sp)) {
        char name[64], pk[64], type[16], fs[24], lab[80], mp[300], sz[16];
        lsblk_v(line, "NAME", name, sizeof name); lsblk_v(line, "PKNAME", pk, sizeof pk); lsblk_v(line, "TYPE", type, sizeof type);
        lsblk_v(line, "FSTYPE", fs, sizeof fs); lsblk_v(line, "LABEL", lab, sizeof lab); lsblk_v(line, "MOUNTPOINT", mp, sizeof mp); lsblk_v(line, "SIZE", sz, sizeof sz);
        if (!fs[0] || !strcmp(fs, "swap") || !strcmp(fs, "iso9660") || !strcmp(fs, "squashfs") || !strcmp(fs, "crypto_LUKS")) continue;
        const char *disk = !strcmp(type, "part") ? pk : !strcmp(type, "disk") ? name : 0;
        if (!disk) continue;
        int r = -1; for (int i = 0; i < nrem; i++) if (!strcmp(rem[i], disk)) r = i;
        if (r < 0) continue;
        if (!strcmp(type, "disk")) { int has = 0; for (int i = 0; i < npar; i++) if (!strcmp(parent[i], name)) has = 1; if (has) continue; }
        if (!strcmp(mp, "/") || !strncmp(mp, "/cdrom", 6) || !strncmp(mp, "/boot", 5) || !strncmp(mp, "/run/live", 9)) continue;
        int ej = 0; for (int i = 0; i < ndrv_ejected; i++) if (!strcmp(drv_ejected[i], name)) ej = 1;
        if (ej) { if (mp[0]) { for (int i = 0; i < ndrv_ejected; i++) if (!strcmp(drv_ejected[i], name)) drv_ejected[i][0] = 0; ejected_io(1); } else continue; }
        PlatDrive *d = &drv[ndrv]; memset(d, 0, sizeof *d);
        snprintf(d->dev, sizeof d->dev, "%s", name); snprintf(d->label, sizeof d->label, "%s", lab);
        snprintf(d->mnt, sizeof d->mnt, "%s", mp); snprintf(d->fstype, sizeof d->fstype, "%s", fs); snprintf(d->size, sizeof d->size, "%s", sz);
        d->sd = !strcmp(kind[r], "sd");
        int seen = 0; for (int i = 0; i < nold; i++) if (!strcmp(old[i].dev, name)) seen = 1;
        drv_new_until[ndrv] = (!seen && !first) ? t + 6 : (seen ? drv_new_until[ndrv] : 0);
        ndrv++;
    }
}
int plat_drives(PlatDrive *out, int max) { drives_refresh(1); int n = ndrv < max ? ndrv : max; memcpy(out, drv, sizeof(PlatDrive) * (size_t)n); return n; }
int plat_drive_mount(PlatDrive *d) {
    if (d->mnt[0]) return 0;
    const char *user = getenv("USER"); if (!user || !*user) user = "okos";
    char nm[80]; size_t o = 0;
    const char *src = d->label[0] ? d->label : strrchr(d->dev, '/') ? strrchr(d->dev, '/') + 1 : d->dev;
    for (const char *q = src; *q && o + 1 < sizeof nm; q++) nm[o++] = isalnum((unsigned char)*q) || *q == '-' || *q == '_' ? *q : '_';
    nm[o] = 0;
    char dir[300]; snprintf(dir, sizeof dir, "/media/%s/%s", user, nm);
    char opts[100] = "";
    if (!strcmp(d->fstype, "vfat") || !strcmp(d->fstype, "exfat") || !strcmp(d->fstype, "ntfs") || !strcmp(d->fstype, "ntfs3"))
        snprintf(opts, sizeof opts, "-o uid=%d,gid=%d,umask=022%s", (int)getuid(), (int)getgid(), !strcmp(d->fstype, "vfat") ? ",utf8" : "");
    char cmd[900];
    snprintf(cmd, sizeof cmd, "sudo -n mkdir -p '%s' && sudo -n mount %s %s'%s' '%s' >/dev/null 2>&1", dir, opts, !strcmp(d->fstype, "ntfs") ? "-t ntfs3 " : "", d->dev, dir);
    if (system(cmd) != 0) return -1;
    snprintf(d->mnt, sizeof d->mnt, "%s", dir);
    drv_at = -10; drv_sig = 0xFFFFFFFFu;
    return 0;
}
int plat_drive_eject(PlatDrive *d) {
    char cmd[900];
    if (d->mnt[0]) {
        snprintf(cmd, sizeof cmd, "sync; sudo -n umount '%s' >/dev/null 2>&1 && sudo -n rmdir '%s' 2>/dev/null; findmnt -rn '%s' >/dev/null 2>&1 && exit 1; exit 0", d->mnt, d->mnt, d->mnt);
        if (system(cmd) != 0) return -1;
    }
    ejected_io(0);
    if (ndrv_ejected < 4) snprintf(drv_ejected[ndrv_ejected++], 64, "%s", d->dev);
    ejected_io(1);
    drv_at = -10; drv_sig = 0xFFFFFFFFu;
    return 0;
}
static int plat_task_icons(const char **icons, int max, int *cur) {
    tasks_scan(); drives_refresh(0);
    int n = 0; *cur = -1;
    for (int i = 0; i < ntasks_c && n < max; i++) { if (tasks_c[i].pid == (int)getpid()) *cur = n; icons[n++] = tasks_c[i].icon; }
    double t = mono();
    for (int i = 0; i < ndrv && n < max; i++) {
        int blink = t < drv_new_until[i] && ((long)(t * 3) & 1);   /* a new card blinks for a few seconds */
        if (blink) *cur = n;
        icons[n++] = drv[i].sd ? "drive-sd" : "drive-usb";
    }
    return n;
}
int plat_take_switch(void) { int p = switch_pid; switch_pid = -1; return p; }
static char switch_drive[64];
const char *plat_take_switch_drive(void) { static char d[64]; snprintf(d, sizeof d, "%s", switch_drive); switch_drive[0] = 0; return d; }
/* Win+number / Win+Tab: in an app, step aside and ask okos-home to bring that app forward;
   in okos-home itself, hand it the pid (K_SWITCH) */
static void do_switch(int req) {
    tasks_at = -10; tasks_scan();
    int self = -1; for (int i = 0; i < ntasks_c; i++) if (tasks_c[i].pid == (int)getpid()) self = i;
    int target;   /* index into tasks_c, or -1 for the home screen */
    if (req > ntasks_c && req <= ntasks_c + ndrv) {   /* a drive's number: okos-home shows what to do with it */
        PlatDrive *d = &drv[req - ntasks_c - 1];
        if (task_path[0]) {
            if (!can_minimize()) return;
            char dd[64], p[96]; task_dir(dd, sizeof dd); snprintf(p, sizeof p, "%s/switch", dd);
            FILE *f = fopen(p, "w"); if (f) { fprintf(f, "drive %s\n", d->dev); fclose(f); }
            minimize_req = 1;
        } else if (getenv("OKOS_IS_HOME")) { snprintf(switch_drive, sizeof switch_drive, "%s", d->dev); switch_pid = -3; push_press(K_SWITCH); }
        return;
    }
    if (req > 0) { if (req > ntasks_c) return; target = req - 1; }
    else target = self + 1 < ntasks_c ? self + 1 : -1;   /* the next one; after the last comes home */
    if (target >= 0 && target == self) return;
    int pid = target >= 0 ? tasks_c[target].pid : 0;
    if (task_path[0]) {
        if (!can_minimize()) return;
        char d[64], p[96]; task_dir(d, sizeof d); snprintf(p, sizeof p, "%s/switch", d);
        FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", pid); fclose(f); }
        minimize_req = 1;
    } else if (getenv("OKOS_IS_HOME") && pid > 0) { switch_pid = pid; push_press(K_SWITCH); }
}
/* draws the background app's small picture in the bottom-right corner */
static void pip_composite(uint8_t *base, int pitch) {
    tasks_scan();
    int pid = 0; for (int i = 0; i < ntasks_c; i++) if (tasks_c[i].bg && tasks_c[i].pip && tasks_c[i].pid != (int)getpid()) { pid = tasks_c[i].pid; break; }
    static int mpid = 0, fd = -1; static uint32_t *map; static size_t mapsz;
    if (pid != mpid) {
        if (map) munmap(map, mapsz);
        if (fd >= 0) close(fd);
        map = 0; fd = -1; mpid = pid;
        if (pid) {
            char n[64]; snprintf(n, sizeof n, "/okos-pip-%d", pid);
            fd = shm_open(n, O_RDONLY, 0);
            struct stat st;
            if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 16) { mapsz = (size_t)st.st_size; map = mmap(0, mapsz, PROT_READ, MAP_SHARED, fd, 0); if (map == MAP_FAILED) map = 0; }
            if (!map) mpid = 0;   /* not shared yet: try again next time */
        }
    }
    if (!map || map[0] != PIP_MAGIC) return;
    int pw = (int)map[1], ph = (int)map[2];
    if (pw <= 0 || ph <= 0 || 16 + (size_t)pw * ph * 4 > mapsz || pw > SW / 2 || ph > SH / 2) return;
    int s = SH >= 700 ? 3 : 2;
    int x0 = SW - pw - 12 * s, y0 = SH - ph - 34 * s;
    const uint32_t *src = map + 4;
    for (int y = -3; y < ph + 3; y++) {
        int py = y0 + y; if (py < 0 || py >= SH) continue;
        uint32_t *row = (uint32_t *)(base + (size_t)py * pitch);
        if (y < 0 || y >= ph) { for (int x = -3; x < pw + 3; x++) { int px = x0 + x; if (px >= 0 && px < SW) row[px] = (y == -3 || y == ph + 2) ? 0x1a1a2e : 0xfff4e0; } continue; }
        row[x0 - 3] = row[x0 + pw + 2] = 0x1a1a2e; row[x0 - 2] = row[x0 - 1] = row[x0 + pw] = row[x0 + pw + 1] = 0xfff4e0;
        memcpy(row + x0, src + (size_t)y * pw, (size_t)pw * 4);
    }
}
/* ======================= battery ======================= */
/* percent of the first battery (-1 = none); *discharging is set. Cached for 10 s.
   OKOS_FAKE_BAT="8,Discharging" pretends, for testing. */
int plat_battery(int *discharging) {
    static double at = -100; static int pct = -1, dis = 0;
    double t = mono();
    if (t - at >= 10) {
        at = t; pct = -1; dis = 0;
        const char *fake = getenv("OKOS_FAKE_BAT");
        if (fake) { pct = atoi(fake); const char *c = strchr(fake, ','); dis = !c || !strncmp(c + 1, "Dis", 3); }
        else {
            DIR *d = opendir("/sys/class/power_supply");
            if (d) {
                struct dirent *e;
                while ((e = readdir(d))) {
                    if (strncmp(e->d_name, "BAT", 3)) continue;
                    char p[300], v[32] = "", s[32] = "";
                    snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
                    FILE *f = fopen(p, "r"); if (f) { if (!fgets(v, sizeof v, f)) v[0] = 0; fclose(f); }
                    snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name);
                    f = fopen(p, "r"); if (f) { if (!fgets(s, sizeof s, f)) s[0] = 0; fclose(f); }
                    if (v[0]) { pct = atoi(v); dis = !strncmp(s, "Discharging", 11); }
                    break;
                }
                closedir(d);
            }
        }
    }
    if (discharging) *discharging = dis;
    return pct;
}
/* a small blinking battery in the top-right corner of every okOS screen when it's nearly flat */
static void battery_badge(uint8_t *base, int pitch) {
    int dis = 0, pct = plat_battery(&dis);
    if (pct < 0 || pct > 10 || !dis || getenv("OKOS_NO_BAT_BADGE")) return;
    int s = SH >= 700 ? 3 : 2, bw = 16, bh = 8;
    int x0 = SW - (bw + 3) * s, y0 = 2 * s;
    int on = ((long)(mono() * 2)) & 1;
    static const uint32_t INK = 0x1a1a2e, BODY = 0xfff4e0, RED = 0xff4d5e;
    for (int j = -1; j <= bh; j++) for (int i = -1; i <= bw + 1; i++) {
        uint32_t c;
        int edge = j == -1 || j == bh || i == -1 || i == bw + 1;
        if (i == bw + 1 && (j < 2 || j > bh - 3)) continue;           /* the nub is shorter */
        if (edge) c = INK;
        else if (i == bw) c = (j >= 2 && j <= bh - 3) ? BODY : INK;  /* nub */
        else if (j == 0 || j == bh - 1 || i == 0 || i == bw - 1) c = BODY;
        else if (i <= 3 && on) c = RED;
        else c = INK;
        for (int yy = 0; yy < s; yy++) {
            int py = y0 + j * s + yy; if (py < 0 || py >= SH) continue;
            uint32_t *row = (uint32_t *)(base + (size_t)py * pitch);
            for (int xx = 0; xx < s; xx++) { int px = x0 + i * s + xx; if (px >= 0 && px < SW) row[px] = c; }
        }
    }
}
int SDL_Flip(SDL_Surface *s) {
    (void)s;
    ui_hits_commit();
    if (bg) {   /* nobody sees this frame; share a small copy if asked, and keep to about 60 a second */
        if (pip_on && bgbuf) pip_write();
        double t = mono(), wait = 1.0 / 60 - (t - bg_last_flip);
        if (wait > 0) usleep((useconds_t)(wait * 1e6));
        bg_last_flip = mono();
        if (want_fg) go_foreground();
        return 0;
    }
    if (headless) { pip_composite((uint8_t *)shadow, SW * 4); battery_badge((uint8_t *)shadow, SW * 4); shot_feedback((uint8_t *)shadow, SW * 4); }
    else if (fb[fb_cur ^ 1].map) { pip_composite(fb[fb_cur ^ 1].map, (int)fb[fb_cur ^ 1].pitch); battery_badge(fb[fb_cur ^ 1].map, (int)fb[fb_cur ^ 1].pitch); shot_feedback(fb[fb_cur ^ 1].map, (int)fb[fb_cur ^ 1].pitch); pointer_draw(fb[fb_cur ^ 1].map, (int)fb[fb_cur ^ 1].pitch); }
    if (headless) {
        const char *shot = getenv("ATV_SHOT");
        if (shot) {
            char tmp[300]; snprintf(tmp, sizeof tmp, "%s.tmp", shot);
            FILE *f = fopen(tmp, "wb");
            if (f) {
                fprintf(f, "P6\n%d %d\n255\n", SW, SH);
                unsigned char *row = malloc((size_t)SW * 3);
                for (int y = 0; y < SH; y++) { for (int x = 0; x < SW; x++) { uint32_t v = shadow[y * SW + x]; row[x * 3] = v >> 16; row[x * 3 + 1] = v >> 8; row[x * 3 + 2] = v; } fwrite(row, 1, (size_t)SW * 3, f); }
                free(row); fclose(f); rename(tmp, shot);
            }
        }
        return 0;
    }
    int next = fb_cur ^ 1;
    if (use_flip && drmModePageFlip(drm_fd, crtc_id, fb[next].fb, DRM_MODE_PAGE_FLIP_EVENT, 0) == 0) flip_pending = 1;
    else { use_flip = 0; drmModeSetCrtc(drm_fd, crtc_id, fb[next].fb, 0, 0, &conn_id, 1, &mode); }
    fb_cur = next;
    return 0;
}
int SDL_PollEvent(SDL_Event *e) {
    if (bg) {
        if (want_quit) { memset(e, 0, sizeof *e); e->type = SDL_QUIT; return 1; }
        if (!want_fg) return 0;
        go_foreground();
    }
    if (eq_r == eq_w) { if (headless) headless_keys(); else read_inputs(); }
    if (switch_req) { int r = switch_req; switch_req = 0; do_switch(r); }
    if (minimize_req) { minimize_req = 0; go_background(); return 0; }
    if (eq_r == eq_w) return 0;
    *e = evq[eq_r]; eq_r = (eq_r + 1) % EQ;
    return 1;
}
int SDL_EnableKeyRepeat(int delay, int interval) { rep_delay = delay; rep_int = interval; if (!delay) rep_key = 0; return 0; }
int SDL_ShowCursor(int on) { (void)on; return 0; }

/* ======================= sound: ALSA ======================= */
static struct { snd_pcm_t *pcm; pthread_t th; pthread_mutex_t mu; int run, paused, frames, fake; SDL_AudioSpec spec; } AU = { .mu = PTHREAD_MUTEX_INITIALIZER };
static void *audio_thread(void *a) {
    (void)a;
    int bytes = AU.frames * 4;
    uint8_t *buf = malloc((size_t)bytes);
    while (AU.run) {
        if (AU.paused) { memset(buf, 0, (size_t)bytes); }
        else { pthread_mutex_lock(&AU.mu); AU.spec.callback(AU.spec.userdata, buf, bytes); pthread_mutex_unlock(&AU.mu); }
        if (AU.fake) { usleep((useconds_t)((long long)AU.frames * 1000000 / AU.spec.freq)); continue; }
        int off = 0;
        while (off < AU.frames && AU.run) {
            snd_pcm_sframes_t r = snd_pcm_writei(AU.pcm, buf + off * 4, (snd_pcm_uframes_t)(AU.frames - off));
            if (r < 0) { if (snd_pcm_recover(AU.pcm, (int)r, 1) < 0) { usleep(10000); break; } continue; }
            off += (int)r;
        }
    }
    free(buf);
    return 0;
}
int SDL_OpenAudio(SDL_AudioSpec *want, SDL_AudioSpec *got) {
    if (AU.pcm) return -1;
    const char *devname = getenv("ATV_AUDIO"); if (!devname) devname = "default";
    if (!strcmp(devname, "fake")) {   /* testing without a sound card: a silent device that plays in real time */
        AU.spec = *want; AU.spec.freq = want->freq > 0 ? want->freq : 44100; AU.spec.channels = 2;
        AU.frames = want->samples ? want->samples : 1024; AU.spec.samples = (Uint16)AU.frames; AU.spec.size = (Uint32)AU.frames * 4;
        if (got) *got = AU.spec;
        AU.fake = 1; AU.paused = 1; AU.run = 1; AU.pcm = (snd_pcm_t *)1;
        if (pthread_create(&AU.th, 0, audio_thread, 0)) { AU.pcm = 0; return -1; }
        return 0;
    }
    if (snd_pcm_open(&AU.pcm, devname, SND_PCM_STREAM_PLAYBACK, 0) < 0) { AU.pcm = 0; fprintf(stderr, "plat: no sound device\n"); return -1; }
    int rate = want->freq > 0 ? want->freq : 44100;
    if (snd_pcm_set_params(AU.pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, (unsigned)rate, 1, 60000) < 0) {
        snd_pcm_close(AU.pcm); AU.pcm = 0; return -1;
    }
    AU.spec = *want; AU.spec.freq = rate; AU.spec.channels = 2;
    AU.frames = want->samples ? want->samples : 1024;
    AU.spec.samples = (Uint16)AU.frames; AU.spec.size = (Uint32)AU.frames * 4;
    if (got) *got = AU.spec;
    AU.paused = 1; AU.run = 1;
    if (pthread_create(&AU.th, 0, audio_thread, 0)) { snd_pcm_close(AU.pcm); AU.pcm = 0; return -1; }
    return 0;
}
void SDL_PauseAudio(int p) { AU.paused = p; }
void SDL_CloseAudio(void) {
    if (!AU.pcm) return;
    AU.run = 0; pthread_join(AU.th, 0);
    if (!AU.fake) { snd_pcm_drop(AU.pcm); snd_pcm_close(AU.pcm); }
    AU.pcm = 0; AU.fake = 0;
}
void SDL_LockAudio(void) { pthread_mutex_lock(&AU.mu); }
void SDL_UnlockAudio(void) { pthread_mutex_unlock(&AU.mu); }

/* ======================= handing the screen to another program (the home shell) ======================= */
void plat_suspend(void) {
    SDL_CloseAudio();
    handoff = 1;
    if (!headless) kms_close();
    tty_restore();
    handoff = 0;
    for (int i = 0; i < ndev; i++) close(dev[i].fd);
    ndev = 0; rep_key = 0; mod_shift = mod_ctrl = mod_alt = 0;
}
int plat_resume(void) {
    tty_setup();
    eq_r = eq_w = 0;
    if (!headless) { if (kms_open() < 0) return -1; scan_inputs(); }
    return 0;
}
/* the screen size, once SDL_SetVideoMode ran */
void plat_size(int *w, int *h) { *w = SW; *h = SH; }

/* 1 = the display we opened went away (e.g. the firmware framebuffer was replaced by the real GPU driver) */
int plat_display_gone(void) { return !headless && drm_fd >= 0 && access(drm_path, F_OK) != 0; }

/* The app menu (MENU at an app's top level, the same in every okOS app): Keep it running and go home,
   Quit, or Back. Draws over what's on screen; present() is the app's own. 0 = back, 1 = home, 2 = quit. */
int ui_app_menu(const char *app, void (*present)(void)) {
    int home_ok = getenv("OKOS_HOME_PID") != 0;   /* launched from the okOS home screen: it can wait there */
    char quit[80]; snprintf(quit, sizeof quit, "Quit %s", app);
    const char *items[3]; int act[3], n = 0;
    if (home_ok) { items[n] = "Home screen (keep it running)"; act[n++] = 1; }
    items[n] = quit; act[n++] = 2;
    items[n] = "Back"; act[n++] = 0;
    int tw, th; uint32_t *T = ui_target(&tw, &th); size_t sz = (size_t)tw * th * 4;
    uint32_t *saved = malloc(sz); if (saved) memcpy(saved, T, sz);
    int sel = 0;
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    for (;;) {
        if (saved) memcpy(T, saved, sz);
        { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); ui_menu(app, items, n, sel, ts.tv_sec + ts.tv_nsec / 1e9); }
        present();
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { free(saved); return 2; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: sel = (sel + n - 1) % n; break;
            case K_DOWN: sel = (sel + 1) % n; break;
            case K_A: case K_START: { int r = act[sel]; if (saved) memcpy(T, saved, sz); free(saved); return r; }
            case K_B: case K_MENU: if (saved) memcpy(T, saved, sz); free(saved); return 0;
            }
        }
        { struct timespec ts = { 0, 30000000 }; nanosleep(&ts, 0); }
    }
}
