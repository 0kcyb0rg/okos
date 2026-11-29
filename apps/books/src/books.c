/* Books for okOS - an ebook reader in the okOS look.
   Library: the .epub, .txt and .html books in ~/Books (any folders inside) and the .epub files in ~/Downloads,
   most recently read first, with how far you got. A opens, X deletes (to the trash).
   Reader: pages side by side on a wide screen, in a real book font (Liberation Serif, or Sans, or the okOS pixel font).
     Right / Down / R1 / A / Space: next page     Left / Up / L1: back     Home / End (L2 / R2): chapter back / on
     X: chapters     Y: full page (no header)     SELECT: theme     MENU: text size, font, one or two pages...
     B: back to the library. Tapping the left third of the page goes back, the rest goes on.
   It remembers where you are in every book (~/.local/share/okos/books.txt).
   Usage: books <app_dir> [file]   (a file opens straight in the reader; Files uses this) */
#include "sys_linux.h"
#include "ui.h"
#include <zlib.h>
#include <signal.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], home_dir[512], state_path[700], conf_path[700];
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
static int16_t *sfx_d[SFX_N]; static int sfx_n[SFX_N], audio_ok = 0, quiet_turns = 0;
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
static unsigned utf8_next(const unsigned char **pp, const unsigned char *end) {
    const unsigned char *p = *pp; unsigned c = *p++;
    if (c >= 0x80) {
        int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
        if (k < 0) c = 0xFFFD;
        else {
            unsigned v = c & (k == 3 ? 7 : k == 2 ? 15 : 31); int ok = 1;
            for (int i = 0; i < k; i++) { if (p >= end || (*p & 0xC0) != 0x80) { ok = 0; break; } v = (v << 6) | (*p++ & 63); }
            c = ok ? v : c;   /* not UTF-8: take the byte as Latin-1 */
        }
    }
    *pp = p; return c;
}
/* the okOS UI font is Latin-1 (titles in lists and headers) */
static void to_l1(char *d, size_t cap, const char *s) {
    const unsigned char *p = (const unsigned char *)s, *end = p + strlen(s); size_t o = 0;
    while (p < end && o + 1 < cap) {
        unsigned c = utf8_next(&p, end);
        if (c == 0x2018 || c == 0x2019) c = '\''; else if (c == 0x201C || c == 0x201D) c = '"'; else if (c == 0x2013 || c == 0x2014) c = '-';
        else if (c == 0x2026) c = '.'; else if (c > 255) c = '?'; else if (c < 32) c = ' ';
        d[o++] = (char)c;
    }
    d[o] = 0;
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
static int menu_pick(const char *title, const char *const *items, int n, int sel) {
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
static char *read_file(const char *path, size_t *len, size_t max) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0 || (size_t)n > max) { fclose(f); return 0; }
    char *d = malloc((size_t)n + 1); if (!d) { fclose(f); return 0; }
    size_t got = fread(d, 1, (size_t)n, f); fclose(f); d[got] = 0; if (len) *len = got; return d;
}
static const char *ext_of(const char *p) { const char *d = strrchr(p, '.'), *s = strrchr(p, '/'); return d && (!s || d > s) ? d + 1 : ""; }

/* ---------------- zip (EPUB files are zips) ---------------- */
typedef struct { char *name; uint32_t off, csize, usize; int method; } ZEnt;
typedef struct { FILE *f; ZEnt *e; int n; } Zip;
static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void zip_close(Zip *z) { if (z->f) fclose(z->f); for (int i = 0; i < z->n; i++) free(z->e[i].name); free(z->e); memset(z, 0, sizeof *z); }
static int zip_open(Zip *z, const char *path) {
    memset(z, 0, sizeof *z);
    z->f = fopen(path, "rb"); if (!z->f) return -1;
    fseek(z->f, 0, SEEK_END); long sz = ftell(z->f);
    long tail = sz < 66000 ? sz : 66000;
    unsigned char *b = malloc((size_t)tail); fseek(z->f, sz - tail, SEEK_SET);
    if (!b || fread(b, 1, (size_t)tail, z->f) != (size_t)tail) { free(b); zip_close(z); return -1; }
    long eo = -1; for (long i = tail - 22; i >= 0; i--) if (rd32(b + i) == 0x06054b50) { eo = i; break; }
    if (eo < 0) { free(b); zip_close(z); return -1; }
    uint32_t cn = rd16(b + eo + 10), csz = rd32(b + eo + 12), cof = rd32(b + eo + 16); free(b);
    if (csz > 16u << 20 || cof > (uint32_t)sz) { zip_close(z); return -1; }
    unsigned char *cd = malloc(csz); fseek(z->f, cof, SEEK_SET);
    if (!cd || fread(cd, 1, csz, z->f) != csz) { free(cd); zip_close(z); return -1; }
    z->e = calloc(cn ? cn : 1, sizeof(ZEnt));
    for (uint32_t i = 0, p = 0; i < cn && p + 46 <= csz && rd32(cd + p) == 0x02014b50; i++) {
        uint32_t nl = rd16(cd + p + 28), xl = rd16(cd + p + 30), cl = rd16(cd + p + 32);
        if (p + 46 + nl > csz) break;
        ZEnt *e = &z->e[z->n++];
        e->method = rd16(cd + p + 10); e->csize = rd32(cd + p + 20); e->usize = rd32(cd + p + 24); e->off = rd32(cd + p + 42);
        e->name = malloc(nl + 1); memcpy(e->name, cd + p + 46, nl); e->name[nl] = 0;
        p += 46 + nl + xl + cl;
    }
    free(cd);
    return 0;
}
static char *zip_read(Zip *z, const char *name, size_t *len) {
    ZEnt *e = 0;
    for (int i = 0; i < z->n; i++) if (!strcmp(z->e[i].name, name)) { e = &z->e[i]; break; }
    if (!e) for (int i = 0; i < z->n; i++) if (!strcasecmp(z->e[i].name, name)) { e = &z->e[i]; break; }
    if (!e || e->usize > 64u << 20 || e->csize > 64u << 20) return 0;
    unsigned char h[30]; fseek(z->f, e->off, SEEK_SET);
    if (fread(h, 1, 30, z->f) != 30 || rd32(h) != 0x04034b50) return 0;
    fseek(z->f, (long)e->off + 30 + rd16(h + 26) + rd16(h + 28), SEEK_SET);
    unsigned char *c = malloc(e->csize + 1); char *u = malloc(e->usize + 1);
    if (!c || !u || fread(c, 1, e->csize, z->f) != e->csize) { free(c); free(u); return 0; }
    size_t got = 0;
    if (e->method == 0) { memcpy(u, c, e->csize < e->usize ? e->csize : e->usize); got = e->csize < e->usize ? e->csize : e->usize; }
    else if (e->method == 8) {
        z_stream s; memset(&s, 0, sizeof s);
        if (inflateInit2(&s, -MAX_WBITS) != Z_OK) { free(c); free(u); return 0; }
        s.next_in = c; s.avail_in = e->csize; s.next_out = (unsigned char *)u; s.avail_out = e->usize;
        int r = inflate(&s, Z_FINISH); got = s.total_out; inflateEnd(&s);
        if (r != Z_STREAM_END && got == 0) { free(c); free(u); return 0; }
    } else { free(c); free(u); return 0; }
    free(c); u[got] = 0; if (len) *len = got;
    return u;
}

/* ---------------- tiny XML/HTML bits ---------------- */
static uint32_t hash_s(const char *s, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u; return h; }
/* the tag at p ('<'): its name (lower case, no namespace), whether it's </end> or <self/>, and where its attributes are */
typedef struct { char name[24]; int end, self; const char *attrs, *after; } Tag;
static const char *skip_special(const char *p) {   /* comments, <!DOCTYPE>, <?xml?>, CDATA */
    if (!strncmp(p, "<!--", 4)) { const char *q = strstr(p + 4, "-->"); return q ? q + 3 : p + strlen(p); }
    if (!strncmp(p, "<![CDATA[", 9)) return p;   /* handled by the caller as text */
    if (p[1] == '!' || p[1] == '?') { const char *q = strchr(p, '>'); return q ? q + 1 : p + strlen(p); }
    return 0;
}
static int tag_parse(const char *p, Tag *t) {
    memset(t, 0, sizeof *t);
    const char *q = p + 1; if (*q == '/') { t->end = 1; q++; }
    const char *ns = q; while (*q && !isspace((unsigned char)*q) && *q != '>' && *q != '/') q++;
    const char *colon = memchr(ns, ':', (size_t)(q - ns)); if (colon) ns = colon + 1;
    size_t n = (size_t)(q - ns); if (n >= sizeof t->name) n = sizeof t->name - 1;
    for (size_t i = 0; i < n; i++) t->name[i] = (char)tolower((unsigned char)ns[i]);
    t->attrs = q;
    char quote = 0;
    while (*q && (quote || *q != '>')) { if (quote) { if (*q == quote) quote = 0; } else if (*q == '"' || *q == '\'') quote = *q; q++; }
    if (q > p && q[-1] == '/') t->self = 1;
    t->after = *q ? q + 1 : q;
    return t->name[0] != 0;
}
static int attr(const Tag *t, const char *name, char *out, size_t cap) {
    const char *q = t->attrs, *end = t->after; size_t nl = strlen(name); out[0] = 0;
    while (q && q < end) {
        while (q < end && (isspace((unsigned char)*q))) q++;
        const char *ks = q; while (q < end && *q != '=' && !isspace((unsigned char)*q) && *q != '>' && *q != '/') q++;
        const char *ke = q; const char *k2 = memchr(ks, ':', (size_t)(ke - ks));
        while (q < end && isspace((unsigned char)*q)) q++;
        if (q >= end || *q != '=') { if (q == ks) q++; continue; }
        q++; while (q < end && isspace((unsigned char)*q)) q++;
        char quote = (*q == '"' || *q == '\'') ? *q++ : 0;
        const char *vs = q; while (q < end && (quote ? *q != quote : !isspace((unsigned char)*q) && *q != '>')) q++;
        size_t vn = (size_t)(q - vs); if (quote && q < end) q++;
        int match = ((size_t)(ke - ks) == nl && !strncasecmp(ks, name, nl)) || (k2 && (size_t)(ke - k2 - 1) == nl && !strncasecmp(k2 + 1, name, nl) && !strchr(name, ':'));
        if (match) { if (vn >= cap) vn = cap - 1; memcpy(out, vs, vn); out[vn] = 0; return 1; }
    }
    return 0;
}
static const struct { const char *n; unsigned c; } ENT[] = {
    {"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",0xA0},{"shy",0xAD},{"mdash",0x2014},{"ndash",0x2013},
    {"hellip",0x2026},{"lsquo",0x2018},{"rsquo",0x2019},{"ldquo",0x201C},{"rdquo",0x201D},{"sbquo",0x201A},{"bdquo",0x201E},
    {"laquo",0xAB},{"raquo",0xBB},{"copy",0xA9},{"reg",0xAE},{"trade",0x2122},{"deg",0xB0},{"middot",0xB7},{"bull",0x2022},
    {"eacute",0xE9},{"egrave",0xE8},{"ecirc",0xEA},{"euml",0xEB},{"aacute",0xE1},{"agrave",0xE0},{"acirc",0xE2},{"auml",0xE4},
    {"oacute",0xF3},{"ograve",0xF2},{"ocirc",0xF4},{"ouml",0xF6},{"uacute",0xFA},{"ugrave",0xF9},{"ucirc",0xFB},{"uuml",0xFC},
    {"iacute",0xED},{"igrave",0xEC},{"icirc",0xEE},{"iuml",0xEF},{"ccedil",0xE7},{"ntilde",0xF1},{"szlig",0xDF},{"aelig",0xE6},
    {"oelig",0x153},{"Eacute",0xC9},{"Agrave",0xC0},{"Ccedil",0xC7},{"thinsp",0x2009},{"ensp",0x2002},{"emsp",0x2003},{"zwnj",0x200C},
    {"times",0xD7},{"divide",0xF7},{"frac12",0xBD},{"frac14",0xBC},{"frac34",0xBE},{"sect",0xA7},{"para",0xB6},{"dagger",0x2020},
    {"pound",0xA3},{"euro",0x20AC},{"cent",0xA2},{"yen",0xA5},{"iexcl",0xA1},{"iquest",0xBF},{"prime",0x2032},{"Prime",0x2033},
};
/* p at '&': the character, and how many bytes it took (0 = not an entity) */
static unsigned entity(const char *p, int *used) {
    *used = 0;
    const char *semi = memchr(p, ';', 12); if (!semi) return 0;
    size_t n = (size_t)(semi - p - 1);
    if (p[1] == '#') {
        unsigned c = p[2] == 'x' || p[2] == 'X' ? (unsigned)strtoul(p + 3, 0, 16) : (unsigned)strtoul(p + 2, 0, 10);
        *used = (int)(semi - p + 1); return c ? c : 0xFFFD;
    }
    for (unsigned i = 0; i < sizeof ENT / sizeof ENT[0]; i++) if (strlen(ENT[i].n) == n && !strncmp(p + 1, ENT[i].n, n)) { *used = (int)(semi - p + 1); return ENT[i].c; }
    return 0;
}
/* plain text of s (tags dropped, entities and spaces tidied), as UTF-8 */
static void plain_text(char *d, size_t cap, const char *s, const char *end) {
    size_t o = 0; int sp = 1;
    while (s < end && *s && o + 5 < cap) {
        if (*s == '<') { const char *q = strchr(s, '>'); s = q ? q + 1 : end; continue; }
        unsigned c; int used = 0;
        if (*s == '&' && (c = entity(s, &used)) && used) s += used;
        else if ((unsigned char)*s >= 0x80) { const unsigned char *p = (const unsigned char *)s; c = utf8_next(&p, (const unsigned char *)end); s = (const char *)p; }
        else c = (unsigned char)*s++;
        if (c == '\n' || c == '\r' || c == '\t' || c == 0xA0) c = ' ';
        if (c == ' ') { if (sp) continue; sp = 1; } else sp = 0;
        if (c < 0x80) d[o++] = (char)c;
        else if (c < 0x800) { d[o++] = (char)(0xC0 | c >> 6); d[o++] = (char)(0x80 | (c & 63)); }
        else { d[o++] = (char)(0xE0 | c >> 12); d[o++] = (char)(0x80 | (c >> 6 & 63)); d[o++] = (char)(0x80 | (c & 63)); }
    }
    while (o && d[o - 1] == ' ') o--;
    d[o] = 0;
}
static void url_decode(char *s) {
    char *o = s;
    for (char *p = s; *p; p++) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) { char h[3] = { p[1], p[2], 0 }; *o++ = (char)strtol(h, 0, 16); p += 2; }
        else *o++ = *p;
    }
    *o = 0;
}
/* base_dir ("OEBPS/") + href ("../Text/ch1.xhtml#x") -> "Text/ch1.xhtml", fragment -> frag */
static void join_href(char *out, size_t cap, const char *base_dir, const char *href, char *frag, size_t fcap) {
    char h[600]; snprintf(h, sizeof h, "%s", href);
    char *hash = strchr(h, '#'); if (frag) { frag[0] = 0; if (hash) snprintf(frag, fcap, "%s", hash + 1); }
    if (hash) *hash = 0;
    url_decode(h);
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s%s", h[0] == '/' ? "" : base_dir, h[0] == '/' ? h + 1 : h);
    char *parts[64]; int np = 0;
    for (char *tok = strtok(tmp, "/"); tok && np < 64; tok = strtok(0, "/")) {
        if (!strcmp(tok, ".")) continue;
        if (!strcmp(tok, "..")) { if (np) np--; continue; }
        parts[np++] = tok;
    }
    size_t o = 0; out[0] = 0;
    for (int i = 0; i < np; i++) o += (size_t)snprintf(out + o, o < cap ? cap - o : 0, "%s%s", i ? "/" : "", parts[i]);
}

/* ---------------- the book in memory ---------------- */
/* All the text is one array of characters (with italic/bold bits), cut into paragraphs. A place in the book is an index into it. */
#define CPM 0x1FFFFF
#define ST_I (1u << 24)
#define ST_B (1u << 25)
enum { P_BODY, P_H1, P_H2, P_PRE, P_QUOTE, P_LI, P_HR, P_CENTER };
#define PF_NEWPAGE 1
typedef struct { int start; uint8_t kind, flags; } Para;
typedef struct { char label[160]; int spine; uint32_t frag; int off, depth; } TocE;
typedef struct { int spine; uint32_t id; int off; } Anchor;
static uint32_t *tx; static int ntx, captx;
static Para *pa; static int npa, cappa;
static TocE *toc; static int ntoc, captoc;
static Anchor *anc; static int nanc, capanc;
static int *spine_off; static int nspine;
static char book_title[200], book_author[160];
/* the paragraph builder */
static int b_open, b_space, b_pending_flags, b_ital, b_bold, b_pre, b_h1, b_h2, b_quote, b_li, b_center, b_skip;
static void tx_push(uint32_t c) { if (ntx == captx) { captx = captx ? captx * 2 : 65536; tx = realloc(tx, sizeof *tx * (size_t)captx); } tx[ntx++] = c; }
static void para_push(int kind) {
    if (npa == cappa) { cappa = cappa ? cappa * 2 : 1024; pa = realloc(pa, sizeof *pa * (size_t)cappa); }
    pa[npa].start = ntx; pa[npa].kind = (uint8_t)kind; pa[npa].flags = (uint8_t)b_pending_flags; b_pending_flags = 0; npa++;
}
static int cur_kind(void) { return b_pre ? P_PRE : b_h1 ? P_H1 : b_h2 ? P_H2 : b_li ? P_LI : b_quote ? P_QUOTE : b_center ? P_CENTER : P_BODY; }
static void end_para(void) {
    if (!b_open) return;
    while (ntx > pa[npa - 1].start && ((tx[ntx - 1] & CPM) == ' ' || (tx[ntx - 1] & CPM) == '\n')) ntx--;
    if (ntx == pa[npa - 1].start) { b_pending_flags |= pa[npa - 1].flags; npa--; }
    b_open = 0; b_space = 0;
}
static void emit(unsigned c) {
    if (b_skip) return;
    if (c == 0xFEFF || c == 0x200B || c == 0x200C || c == 0x200D) return;
    if (!b_pre && (c == ' ' || c == '\t' || c == '\n' || c == '\r')) { if (!b_open || b_space) return; c = ' '; }
    if (b_pre && c == '\r') return;
    if (!b_open) { para_push(cur_kind()); b_open = 1; }
    if (b_pre && c == '\t') { for (int i = 0; i < 4; i++) tx_push(' '); return; }
    tx_push(c | (b_ital ? ST_I : 0) | (b_bold ? ST_B : 0));
    b_space = c == ' ' || c == '\n';
}
static void line_break(void) { if (b_open) { tx_push('\n'); b_space = 1; } }
static void anchor_add(int spine, const char *id) {
    if (nanc == capanc) { capanc = capanc ? capanc * 2 : 256; anc = realloc(anc, sizeof *anc * (size_t)capanc); }
    anc[nanc].spine = spine; anc[nanc].id = hash_s(id, strlen(id)); anc[nanc].off = ntx; nanc++;
}
static int is_block(const char *n) {
    static const char *B[] = { "p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "li", "ul", "ol", "dl", "dt", "dd", "blockquote", "pre", "section", "article",
        "header", "footer", "table", "tr", "figure", "figcaption", "aside", "nav", "body", "hr", "center", "address", "main", "tbody", "thead", "caption", 0 };
    for (int i = 0; B[i]; i++) if (!strcmp(n, B[i])) return 1;
    return 0;
}
static void html_parse(const char *s, size_t n, int spine) {
    const char *end = s + n;
    b_ital = b_bold = b_pre = b_h1 = b_h2 = b_quote = b_li = b_center = 0;
    b_skip = 0; int in_body = strstr(s, "<body") || strstr(s, "<BODY") ? 0 : 1;
    while (s < end && *s) {
        if (*s == '<') {
            if (!strncmp(s, "<![CDATA[", 9)) { const char *q = strstr(s + 9, "]]>"); const char *qe = q ? q : end;
                for (const unsigned char *p = (const unsigned char *)s + 9; p < (const unsigned char *)qe; ) emit(utf8_next(&p, (const unsigned char *)qe));
                s = q ? q + 3 : end; continue; }
            const char *sp = skip_special(s); if (sp) { s = sp; continue; }
            Tag t; if (!tag_parse(s, &t)) { emit('<'); s++; continue; }
            s = t.after;
            const char *nm = t.name;
            if (!strcmp(nm, "body")) { in_body = !t.end; continue; }
            if (!strcmp(nm, "head") || !strcmp(nm, "script") || !strcmp(nm, "style") || !strcmp(nm, "title")) {
                if (t.self) continue;
                if (t.end) { if (b_skip) b_skip--; } else b_skip++;
                continue;
            }
            if (!in_body) continue;
            if (is_block(nm)) end_para();
            int d = t.end ? -1 : t.self ? 0 : 1;
            if (!strcmp(nm, "h1") || !strcmp(nm, "h2")) b_h1 += d;
            else if (nm[0] == 'h' && nm[1] >= '3' && nm[1] <= '6' && !nm[2]) b_h2 += d;
            else if (!strcmp(nm, "blockquote")) b_quote += d;
            else if (!strcmp(nm, "li")) b_li += d;
            else if (!strcmp(nm, "pre")) b_pre += d;
            else if (!strcmp(nm, "center")) b_center += d;
            else if (!strcmp(nm, "i") || !strcmp(nm, "em") || !strcmp(nm, "cite") || !strcmp(nm, "var") || !strcmp(nm, "dfn")) b_ital += d;
            else if (!strcmp(nm, "b") || !strcmp(nm, "strong")) b_bold += d;
            else if (!strcmp(nm, "br")) line_break();
            else if (!strcmp(nm, "hr") && !t.end) { end_para(); para_push(P_HR); }
            else if ((!strcmp(nm, "td") || !strcmp(nm, "th")) && !t.end) emit(' ');
            if (b_h1 < 0) b_h1 = 0; if (b_h2 < 0) b_h2 = 0; if (b_quote < 0) b_quote = 0; if (b_li < 0) b_li = 0; if (b_pre < 0) b_pre = 0;
            if (b_center < 0) b_center = 0; if (b_ital < 0) b_ital = 0; if (b_bold < 0) b_bold = 0;
            if (!t.end) { char id[200]; if (attr(&t, "id", id, sizeof id) && id[0]) anchor_add(spine, id); }
            continue;
        }
        if (!in_body) { s++; continue; }
        if (*s == '&') { int used; unsigned c = entity(s, &used); if (used) { emit(c); s += used; continue; } }
        const unsigned char *p = (const unsigned char *)s; emit(utf8_next(&p, (const unsigned char *)end)); s = (const char *)p;
    }
    end_para();
}
/* plain text: blank lines make paragraphs; the single line breaks inside a paragraph (as in Project Gutenberg files) are joined */
static void text_parse(const char *s, size_t n) {
    const unsigned char *p = (const unsigned char *)s, *end = p + n;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) p += 3;
    int blank = 0, shortline = 0, col = 0;
    while (p < end) {
        unsigned c = utf8_next(&p, end);
        if (c == '\r') continue;
        if (c == '\n') {
            if (col == 0) { if (!blank) end_para(); blank = 1; }
            else { if (shortline || col < 40) line_break(); else emit(' '); }
            shortline = col > 0 && col < 40; col = 0;
            continue;
        }
        if (col == 0) { blank = 0; if (c == ' ' || c == '\t') { /* indented line: keep it a new line */ if (b_open) line_break(); } }
        col++;
        emit(c);
    }
    end_para();
}
static void book_free(void) {
    ntx = npa = ntoc = nanc = 0; free(spine_off); spine_off = 0; nspine = 0;
    book_title[0] = book_author[0] = 0; b_open = 0; b_pending_flags = 0;
}
static void toc_add(const char *label, int spine, const char *frag, int depth) {
    if (ntoc == captoc) { captoc = captoc ? captoc * 2 : 64; toc = realloc(toc, sizeof *toc * (size_t)captoc); }
    TocE *e = &toc[ntoc++]; snprintf(e->label, sizeof e->label, "%s", label); e->spine = spine; e->depth = depth;
    e->frag = frag && frag[0] ? hash_s(frag, strlen(frag)) : 0; e->off = -1;
}
/* the title and author out of an OPF, and the OPF's path in the zip */
static char *epub_opf(Zip *z, char *opf_path, size_t cap) {
    char *c = zip_read(z, "META-INF/container.xml", 0); if (!c) return 0;
    opf_path[0] = 0;
    for (const char *p = c; (p = strchr(p, '<')); p++) { Tag t; if (tag_parse(p, &t) && !t.end && !strcmp(t.name, "rootfile")) { attr(&t, "full-path", opf_path, cap); break; } }
    free(c);
    if (!opf_path[0]) return 0;
    return zip_read(z, opf_path, 0);
}
static void opf_meta(const char *opf, char *title, size_t tcap, char *author, size_t acap) {
    title[0] = author[0] = 0;
    for (const char *p = opf; (p = strchr(p, '<')); p++) {
        Tag t; if (!tag_parse(p, &t) || t.end) continue;
        char *dst = !strcmp(t.name, "title") && !title[0] ? title : !strcmp(t.name, "creator") && !author[0] ? author : 0; size_t cap = dst == title ? tcap : acap;
        if (!dst) { if (!strcmp(t.name, "manifest")) break; continue; }
        const char *e = strchr(t.after, '<'); if (!e) break;
        plain_text(dst, cap, t.after, e);
    }
}
typedef struct { char id[120], href[400], type[80], props[80]; } MItem;
static int load_epub(const char *path, char *err, size_t ecap) {
    Zip z; if (zip_open(&z, path)) { snprintf(err, ecap, "It isn't a readable EPUB (zip) file."); return -1; }
    char opf_path[600]; char *opf = epub_opf(&z, opf_path, sizeof opf_path);
    if (!opf) { zip_close(&z); snprintf(err, ecap, "The EPUB has no book list (OPF) inside."); return -1; }
    char base[600]; snprintf(base, sizeof base, "%s", opf_path); { char *sl = strrchr(base, '/'); if (sl) sl[1] = 0; else base[0] = 0; }
    opf_meta(opf, book_title, sizeof book_title, book_author, sizeof book_author);
    /* the manifest and the spine */
    MItem *mi = 0; int nmi = 0, capmi = 0; char **spine = 0; int capsp = 0; char ncx_id[120] = "";
    for (const char *p = opf; (p = strchr(p, '<')); p++) {
        Tag t; if (!tag_parse(p, &t) || t.end) continue;
        if (!strcmp(t.name, "item")) {
            if (nmi == capmi) { capmi = capmi ? capmi * 2 : 64; mi = realloc(mi, sizeof *mi * (size_t)capmi); }
            MItem *m = &mi[nmi++]; char href[400];
            attr(&t, "id", m->id, sizeof m->id); attr(&t, "href", href, sizeof href); attr(&t, "media-type", m->type, sizeof m->type); attr(&t, "properties", m->props, sizeof m->props);
            join_href(m->href, sizeof m->href, base, href, 0, 0);
        } else if (!strcmp(t.name, "spine")) attr(&t, "toc", ncx_id, sizeof ncx_id);
        else if (!strcmp(t.name, "itemref")) {
            char idref[120], lin[16]; attr(&t, "idref", idref, sizeof idref);
            if (attr(&t, "linear", lin, sizeof lin) && !strcmp(lin, "no")) continue;
            for (int i = 0; i < nmi; i++) if (!strcmp(mi[i].id, idref)) {
                if (nspine == capsp) { capsp = capsp ? capsp * 2 : 64; spine = realloc(spine, sizeof *spine * (size_t)capsp); }
                spine[nspine++] = mi[i].href; break;
            }
        }
    }
    spine_off = calloc((size_t)nspine + 1, sizeof(int));
    for (int i = 0; i < nspine; i++) {
        size_t n; char *h = zip_read(&z, spine[i], &n);
        end_para(); b_pending_flags |= PF_NEWPAGE; spine_off[i] = ntx;
        if (h) { html_parse(h, n, i); free(h); }
    }
    spine_off[nspine] = ntx;
    /* the contents: EPUB 3's nav document, or EPUB 2's NCX */
    const MItem *nav = 0, *ncx = 0;
    for (int i = 0; i < nmi; i++) { if (strstr(mi[i].props, "nav")) nav = &mi[i]; if ((ncx_id[0] && !strcmp(mi[i].id, ncx_id)) || strstr(mi[i].type, "x-dtbncx")) ncx = &mi[i]; }
    for (int pass = 0; pass < 2 && !ntoc; pass++) {
        const MItem *src = pass == 0 ? nav : ncx; if (!src) continue;
        char *d = zip_read(&z, src->href, 0); if (!d) continue;
        char tbase[600]; snprintf(tbase, sizeof tbase, "%s", src->href); { char *sl = strrchr(tbase, '/'); if (sl) sl[1] = 0; else tbase[0] = 0; }
        int depth = 0, in_toc = pass == 1;
        char label[400] = "";
        for (const char *p = d; (p = strchr(p, '<')); p++) {
            const char *sp = skip_special(p); if (sp && sp != p) { p = sp - 1; continue; }
            Tag t; if (!tag_parse(p, &t)) continue;
            if (pass == 0) {
                if (!strcmp(t.name, "nav")) {
                    if (t.end) { if (in_toc) break; continue; }
                    char ty[80] = ""; attr(&t, "type", ty, sizeof ty);
                    if (strstr(ty, "toc") || !strstr(d, "toc\"")) in_toc = 1;
                    continue;
                }
                if (!in_toc) continue;
                if (!strcmp(t.name, "ol")) depth += t.end ? -1 : 1;
                else if (!strcmp(t.name, "a") && !t.end) {
                    char href[600], file[600], frag[200]; attr(&t, "href", href, sizeof href);
                    const char *e = strstr(t.after, "</"); while (e && strncasecmp(e, "</a", 3)) e = strstr(e + 2, "</");
                    if (!e) break;
                    plain_text(label, sizeof label, t.after, e);
                    join_href(file, sizeof file, tbase, href, frag, sizeof frag);
                    for (int i = 0; i < nspine; i++) if (!strcmp(spine[i], file)) { if (label[0]) toc_add(label, i, frag, depth > 0 ? depth - 1 : 0); break; }
                }
            } else {
                if (!strcmp(t.name, "navpoint")) { depth += t.end ? -1 : t.self ? 0 : 1; continue; }
                if (!strcmp(t.name, "text") && !t.end) { const char *e = strchr(t.after, '<'); if (e) plain_text(label, sizeof label, t.after, e); }
                else if (!strcmp(t.name, "content") && !t.end) {
                    char href[600], file[600], frag[200]; attr(&t, "src", href, sizeof href);
                    join_href(file, sizeof file, tbase, href, frag, sizeof frag);
                    for (int i = 0; i < nspine; i++) if (!strcmp(spine[i], file)) { if (label[0]) toc_add(label, i, frag, depth > 0 ? depth - 1 : 0); break; }
                    label[0] = 0;
                }
            }
        }
        free(d);
    }
    free(spine); free(mi); free(opf); zip_close(&z);
    for (int i = 0; i < ntoc; i++) {
        toc[i].off = spine_off[toc[i].spine];
        if (toc[i].frag) for (int a = 0; a < nanc; a++) if (anc[a].spine == toc[i].spine && anc[a].id == toc[i].frag) { toc[i].off = anc[a].off; break; }
    }
    if (!ntx) { snprintf(err, ecap, "There's no text in this book."); return -1; }
    return 0;
}
static void name_title(const char *path, char *d, size_t cap) {
    const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
    snprintf(d, cap, "%s", b); char *dot = strrchr(d, '.'); if (dot && dot != d) *dot = 0;
    for (char *q = d; *q; q++) if (*q == '_') *q = ' ';
}
/* Project Gutenberg text files say "Title:" and "Author:" near the top */
static void txt_meta(const char *s, size_t n, char *title, size_t tcap, char *author, size_t acap) {
    size_t lim = n < 8000 ? n : 8000;
    for (size_t i = 0; i < lim; ) {
        size_t e = i; while (e < lim && s[e] != '\n') e++;
        if (!title[0] && !strncmp(s + i, "Title: ", 7)) { size_t l = e - i - 7; if (l && s[e - 1] == '\r') l--; if (l >= tcap) l = tcap - 1; memcpy(title, s + i + 7, l); title[l] = 0; }
        if (!author[0] && !strncmp(s + i, "Author: ", 8)) { size_t l = e - i - 8; if (l && s[e - 1] == '\r') l--; if (l >= acap) l = acap - 1; memcpy(author, s + i + 8, l); author[l] = 0; }
        i = e + 1;
    }
}
static int load_book(const char *path, char *err, size_t ecap) {
    book_free();
    const char *x = ext_of(path);
    if (!strcasecmp(x, "epub")) return load_epub(path, err, ecap);
    size_t n; char *d = read_file(path, &n, 48u << 20);
    if (!d) { snprintf(err, ecap, "Couldn't read it."); return -1; }
    nspine = 1; spine_off = calloc(2, sizeof(int));
    if (!strcasecmp(x, "html") || !strcasecmp(x, "htm") || !strcasecmp(x, "xhtml")) {
        const char *t0 = strstr(d, "<title"); if (t0) { const char *a = strchr(t0, '>'), *e = a ? strstr(a, "</") : 0; if (e) plain_text(book_title, sizeof book_title, a + 1, e); }
        html_parse(d, n, 0);
    } else {
        txt_meta(d, n, book_title, sizeof book_title, book_author, sizeof book_author);
        /* Project Gutenberg's licence header and footer aren't the book */
        char *body = d; size_t bn = n;
        char *st = strstr(d, "*** START OF"); if (st && st - d < 20000) { char *nl = strchr(st, '\n'); if (nl) { body = nl + 1; bn = n - (size_t)(body - d); } }
        char *en = strstr(body, "*** END OF"); if (en) bn = (size_t)(en - body);
        text_parse(body, bn);
        /* "CHAPTER I." on a line of its own is a heading */
        for (int i = 0; i < npa; i++) {
            int s0 = pa[i].start, e0 = i + 1 < npa ? pa[i + 1].start : ntx, nl = 0; if (e0 - s0 > 70 || e0 == s0) continue;
            for (int k = s0; k < e0; k++) if ((tx[k] & CPM) == '\n') nl = 1;
            if (nl) continue;
            char w[12]; int o = 0; for (int k = s0; k < e0 && o < 11; k++) w[o++] = (char)(tx[k] & 0x7F); w[o] = 0;
            if (!strncmp(w, "CHAPTER", 7) || !strncmp(w, "Chapter ", 8) || !strncmp(w, "BOOK ", 5) || !strncmp(w, "PART ", 5) || !strncmp(w, "Part ", 5) || !strncmp(w, "Book ", 5)
                || !strncmp(w, "PROLOGUE", 8) || !strncmp(w, "EPILOGUE", 8) || !strncmp(w, "Prologue", 8) || !strncmp(w, "Epilogue", 8)) { pa[i].kind = P_H2; if (i) pa[i].flags |= PF_NEWPAGE; }
        }
    }
    spine_off[1] = ntx;
    free(d);
    /* chapters for books without a contents list: their headings */
    int has_h1 = 0; for (int i = 0; i < npa; i++) if (pa[i].kind == P_H1) has_h1 = 1;
    for (int i = 0; i < npa; i++) if (pa[i].kind == P_H1 || pa[i].kind == P_H2) {
        char l[160]; int s = pa[i].start, e = i + 1 < npa ? pa[i + 1].start : ntx, o = 0;
        for (int k = s; k < e && o < 150; k++) { unsigned c = tx[k] & CPM; if (c == '\n') c = ' '; if (c < 0x80) l[o++] = (char)c; else if (c < 0x800) { l[o++] = (char)(0xC0 | c >> 6); l[o++] = (char)(0x80 | (c & 63)); } else { l[o++] = (char)(0xE0 | c >> 12); l[o++] = (char)(0x80 | (c >> 6 & 63)); l[o++] = (char)(0x80 | (c & 63)); } }
        l[o] = 0; toc_add(l, 0, 0, has_h1 && pa[i].kind == P_H2); toc[ntoc - 1].off = s;
    }
    if (!book_title[0]) name_title(path, book_title, sizeof book_title);
    if (!ntx) { snprintf(err, ecap, "There's no text in this file."); return -1; }
    return 0;
}

/* ---------------- fonts ---------------- */
enum { F_SERIF, F_SANS, F_PIXEL, F_NFAM };
static const char *FAMNAME[F_NFAM] = { "Book", "Clean", "Pixel" };
#define NFACES 13   /* 0-3 serif (regular, bold, italic, bold italic), 4-7 sans, 8 pixel, 9 mono, 10 DejaVu Sans, 11 DejaVu Serif, 12 mono bold */
static const char *FACEFILE[NFACES] = {
    "liberation/LiberationSerif-Regular.ttf", "liberation/LiberationSerif-Bold.ttf", "liberation/LiberationSerif-Italic.ttf", "liberation/LiberationSerif-BoldItalic.ttf",
    "liberation/LiberationSans-Regular.ttf", "liberation/LiberationSans-Bold.ttf", "liberation/LiberationSans-Italic.ttf", "liberation/LiberationSans-BoldItalic.ttf",
    "/usr/share/fonts/okos/m5x7-term.ttf", "liberation/LiberationMono-Regular.ttf", "dejavu/DejaVuSans.ttf", "dejavu/DejaVuSerif.ttf", "liberation/LiberationMono-Bold.ttf" };
static stbtt_fontinfo face[NFACES]; static int face_ok[NFACES];
static void fonts_load(void) {
    for (int i = 0; i < NFACES; i++) {
        char p[300];
        if (FACEFILE[i][0] == '/') snprintf(p, sizeof p, "%s", FACEFILE[i]); else snprintf(p, sizeof p, "/usr/share/fonts/truetype/%s", FACEFILE[i]);
        size_t n; char *d = read_file(p, &n, 32u << 20);
        if (d && stbtt_InitFont(&face[i], (unsigned char *)d, stbtt_GetFontOffsetForIndex((unsigned char *)d, 0))) face_ok[i] = 1;
        else free(d);
    }
}
typedef struct { uint64_t key; int adv64; short x0, y0, w, h; uint8_t *a; uint8_t used, drawn, fface; int gi; } Glyph;
#define GCAP 16384
static Glyph *gc; static int gc_n;
static void gc_clear(void) { if (!gc) gc = calloc(GCAP, sizeof(Glyph)); for (int i = 0; i < GCAP; i++) { free(gc[i].a); } memset(gc, 0, GCAP * sizeof(Glyph)); gc_n = 0; }
static float face_scale(int f, int px) { return f == 8 ? stbtt_ScaleForMappingEmToPixels(&face[f], (float)px) : stbtt_ScaleForPixelHeight(&face[f], (float)px * 1.15f); }
static Glyph *glyph(int f, int px, unsigned cp) {
    uint64_t key = (uint64_t)f << 40 | (uint64_t)px << 24 | cp;
    if (gc_n > GCAP * 3 / 4) gc_clear();
    unsigned h = (unsigned)((key * 0x9E3779B97F4A7C15ull) >> 50) & (GCAP - 1);
    while (gc[h].used) { if (gc[h].key == key) return &gc[h]; h = (h + 1) & (GCAP - 1); }
    Glyph *g = &gc[h]; g->used = 1; g->key = key; gc_n++;
    unsigned c = cp == 0xA0 ? ' ' : cp;
    int ff = f, gi = face_ok[f] ? stbtt_FindGlyphIndex(&face[f], (int)c) : 0;
    static const int FB[] = { 10, 11, 4, 0 };
    for (int i = 0; !gi && i < 4; i++) if (face_ok[FB[i]]) { gi = stbtt_FindGlyphIndex(&face[FB[i]], (int)c); if (gi) ff = FB[i]; }
    if (!gi) {   /* nothing has it: typographic stand-ins, then '?' */
        unsigned alt = c == 0x2018 || c == 0x2019 || c == 0x2032 ? '\'' : c == 0x201C || c == 0x201D || c == 0x2033 ? '"' : c == 0x2013 || c == 0x2014 ? '-' : c == 0x2026 ? '.' : '?';
        ff = face_ok[f] ? f : 10; gi = face_ok[ff] ? stbtt_FindGlyphIndex(&face[ff], (int)alt) : 0;
    }
    g->fface = (uint8_t)ff; g->gi = gi;
    if (!face_ok[ff]) { g->adv64 = px * 32; return g; }
    float s = face_scale(ff, px);
    int adv, lsb; stbtt_GetGlyphHMetrics(&face[ff], gi, &adv, &lsb);
    g->adv64 = (int)(adv * s * 64 + 0.5f);
    if (ff == 8) {   /* the pixel font is a monospaced terminal font: space it by its letters' real widths */
        int x0, y0, x1, y1, k = px / 13 > 0 ? px / 13 : 1;   /* m5x7: a font pixel is 100 of its 1300 units */
        if (c == ' ' || !stbtt_GetGlyphBox(&face[ff], gi, &x0, &y0, &x1, &y1)) g->adv64 = 3 * k * 64;
        else g->adv64 = ((x1 - x0 + 50) / 100 + 1) * k * 64;
    }
    if (c == 0xAD) g->adv64 = 0;
    return g;
}
static void glyph_bitmap(Glyph *g, int px) {
    if (g->drawn) return;
    g->drawn = 1; int ff = g->fface; if (!face_ok[ff] || !g->gi) return;
    float s = face_scale(ff, px);
    int x0, y0, x1, y1; stbtt_GetGlyphBitmapBox(&face[ff], g->gi, s, s, &x0, &y0, &x1, &y1);
    g->x0 = (short)(ff == 8 ? 0 : x0); g->y0 = (short)y0; g->w = (short)(x1 - x0); g->h = (short)(y1 - y0);
    if (g->w > 0 && g->h > 0 && g->w < 400 && g->h < 400) {
        g->a = calloc((size_t)g->w * g->h, 1);
        stbtt_MakeGlyphBitmap(&face[ff], g->a, g->w, g->h, g->w, s, s, g->gi);
        if (ff == 8) for (int i = 0; i < g->w * g->h; i++) g->a[i] = g->a[i] >= 96 ? 255 : 0;   /* the pixel font stays crisp */
    }
}

/* ---------------- settings ---------------- */
static int st_fam = F_SERIF, st_size = 0, st_two = 1, st_full = 0, st_justify = 0;
static const int SIZES[] = { 16, 18, 20, 22, 24, 26, 28, 31, 34, 38, 42, 48 };
#define NSIZES ((int)(sizeof SIZES / sizeof SIZES[0]))
static const int PIXSIZES[] = { 26, 39, 52 };
static int size_px(void) {
    if (st_fam == F_PIXEL) { int i = st_size * 3 / NSIZES; return PIXSIZES[i < 0 ? 0 : i > 2 ? 2 : i]; }
    return SIZES[st_size < 0 ? 0 : st_size >= NSIZES ? NSIZES - 1 : st_size];
}
static void conf_load(void) {
    st_size = H >= 700 ? 5 : 3; st_two = W >= 1000;
    FILE *f = fopen(conf_path, "r"); if (!f) return;
    char k[64]; int v;
    while (fscanf(f, " %63[^=]=%d", k, &v) == 2) {
        if (!strcmp(k, "font")) st_fam = v; else if (!strcmp(k, "size")) st_size = v; else if (!strcmp(k, "two")) st_two = v;
        else if (!strcmp(k, "full")) st_full = v; else if (!strcmp(k, "justify")) st_justify = v; else if (!strcmp(k, "quiet")) quiet_turns = v;
    }
    fclose(f);
    if (st_fam < 0 || st_fam >= F_NFAM) st_fam = F_SERIF;
    if (st_size < 0) st_size = 0; if (st_size >= NSIZES) st_size = NSIZES - 1;
}
static void conf_save(void) {
    FILE *f = fopen(conf_path, "w"); if (!f) return;
    fprintf(f, "font=%d\nsize=%d\ntwo=%d\nfull=%d\njustify=%d\nquiet=%d\n", st_fam, st_size, st_two, st_full, st_justify, quiet_turns); fclose(f);
}

/* ---------------- where you are in each book ---------------- */
typedef struct { char path[800]; int pos, total; long opened; } Mark;
static Mark *marks; static int nmarks;
static void marks_load(void) {
    nmarks = 0; FILE *f = fopen(state_path, "r"); if (!f) return;
    char line[1000];
    while (fgets(line, sizeof line, f)) {
        Mark m; char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        int pos, total; long op; char *p = line; int used = 0;
        if (sscanf(p, "%d\t%d\t%ld\t%n", &pos, &total, &op, &used) != 3 || !used) continue;
        snprintf(m.path, sizeof m.path, "%s", p + used); m.pos = pos; m.total = total; m.opened = op;
        marks = realloc(marks, sizeof *marks * (size_t)(nmarks + 1)); marks[nmarks++] = m;
    }
    fclose(f);
}
static void marks_save(void) {
    char tmp[800]; snprintf(tmp, sizeof tmp, "%s.tmp", state_path);
    FILE *f = fopen(tmp, "w"); if (!f) return;
    for (int i = 0; i < nmarks; i++) if (access(marks[i].path, F_OK) == 0) fprintf(f, "%d\t%d\t%ld\t%s\n", marks[i].pos, marks[i].total, marks[i].opened, marks[i].path);
    if (fclose(f) == 0) rename(tmp, state_path);
}
static Mark *mark_of(const char *path, int make) {
    for (int i = 0; i < nmarks; i++) if (!strcmp(marks[i].path, path)) return &marks[i];
    if (!make) return 0;
    marks = realloc(marks, sizeof *marks * (size_t)(nmarks + 1)); Mark *m = &marks[nmarks++];
    memset(m, 0, sizeof *m); snprintf(m->path, sizeof m->path, "%s", path); return m;
}

/* ---------------- layout: lines and pages ---------------- */
typedef struct { int s, e, y, w, indent, h, base; uint8_t kind, last, px, first, rtl; } Line;
typedef struct { int l0, nl; } Page;
static Line *ln; static int nln, capln;
static Page *pg; static int npg, cappg;
static int lay_fs, lay_colw, lay_colh;
static int kind_px(int kind, int fs) { if (st_fam == F_PIXEL && kind != P_PRE) return kind == P_H1 ? fs + 13 : fs; return kind == P_H1 ? fs * 3 / 2 : kind == P_H2 ? fs * 6 / 5 : kind == P_PRE ? fs * 7 / 8 : fs; }
static int face_for(uint32_t c, int kind) {
    if (kind == P_PRE) return (c & ST_B) ? 12 : 9;
    if (st_fam == F_PIXEL) return 8;
    int b = (c & ST_B) || kind == P_H1 || kind == P_H2, i = (c & ST_I) != 0;
    return (st_fam == F_SANS ? 4 : 0) + b + 2 * i;
}
static int is_rtl(unsigned c) { return (c >= 0x590 && c <= 0x8FF) || (c >= 0xFB1D && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFF); }
static int is_ltr(unsigned c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c >= 0xC0 && c < 0x590); }
static int para_end(int k) { return k + 1 < npa ? pa[k + 1].start : ntx; }
static void line_add(Line l) { if (nln == capln) { capln = capln ? capln * 2 : 4096; ln = realloc(ln, sizeof *ln * (size_t)capln); } ln[nln++] = l; }
static void page_add(int l0) { if (npg == cappg) { cappg = cappg ? cappg * 2 : 512; pg = realloc(pg, sizeof *pg * (size_t)cappg); } pg[npg].l0 = l0; pg[npg].nl = 0; npg++; }
static void layout(int colw, int colh) {
    int fs = size_px();
    lay_fs = fs; lay_colw = colw; lay_colh = colh; nln = 0; npg = 0;
    page_add(0); int y = 0;
    for (int k = 0; k < npa; k++) {
        int kind = pa[k].kind, px = kind_px(kind, fs), lh = px * (kind == P_PRE ? 120 : st_fam == F_PIXEL ? 118 : 140) / 100;
        int ascent = px; if (face_ok[0]) { int a, d, g; stbtt_GetFontVMetrics(&face[st_fam == F_SANS ? 4 : 0], &a, &d, &g); ascent = (int)(a * face_scale(st_fam == F_SANS ? 4 : 0, px) + 0.5f); }
        if (st_fam == F_PIXEL) ascent = px * 8 / 13;
        int gap = k == 0 ? 0 : kind == P_H1 ? fs * 3 / 2 : kind == P_H2 ? fs : kind == P_LI ? fs / 4 : kind == P_PRE && pa[k - 1].kind == P_PRE ? 0 : fs / 2;
        if ((pa[k].flags & PF_NEWPAGE) && pg[npg - 1].nl) { page_add(nln); y = 0; }
        if (kind == P_HR) {
            if (y && y + gap + lh > colh) { page_add(nln); y = 0; }
            if (y) y += gap;
            Line l = { pa[k].start, pa[k].start, y, 0, 0, lh, ascent, P_HR, 1, (uint8_t)px, 1, 0 }; line_add(l); pg[npg - 1].nl++; y += lh; continue;
        }
        int ind = kind == P_LI ? fs * 3 / 2 : kind == P_QUOTE ? fs * 3 / 2 : 0, width = colw - ind - (kind == P_QUOTE ? fs : 0);
        int s = pa[k].start, e = para_end(k), first = 1, rtl = 0;
        { int r = 0, l = 0; for (int i = s; i < e && i < s + 400; i++) { unsigned c = tx[i] & CPM; if (is_rtl(c)) r++; else if (is_ltr(c)) l++; } rtl = r > l; }
        /* keep a heading with what follows it */
        if ((kind == P_H1 || kind == P_H2) && y && y + gap + lh + 2 * fs * 14 / 10 > colh) { page_add(nln); y = 0; }
        while (s < e || first) {
            int i = s, brk = -1, bnext = -1, x64 = 0, wbrk = 0, lim = width * 64;
            while (i < e) {
                unsigned c = tx[i] & CPM;
                if (c == '\n') break;
                int a = glyph(face_for(tx[i], kind), px, c)->adv64;
                if (x64 + a > lim && i > s) break;
                if (c == ' ') { brk = i; bnext = i + 1; wbrk = x64; }
                else if ((c == '-' || c == 0x2014 || c == 0x2013 || c == 0xAD) && i > s && i + 1 < e && (tx[i - 1] & CPM) != ' ' && (tx[i + 1] & CPM) != ' ') {
                    brk = i + 1; bnext = i + 1; wbrk = x64 + (c == 0xAD ? glyph(face_for(tx[i], kind), px, '-')->adv64 : a);   /* after a dash */
                }
                x64 += a; i++;
            }
            int le, next, last = 0, lw;
            if (i < e && (tx[i] & CPM) != '\n') {   /* too long: back to the last space or dash */
                if (brk > s) { le = brk; next = bnext; lw = wbrk; } else { le = i; next = i; lw = x64; }
            } else { le = i; next = i < e ? i + 1 : e; last = 1; lw = x64; }
            if (y && y + (first ? gap : 0) + lh > colh) { page_add(nln); y = 0; }
            else if (first && y) y += gap;
            Line l = { s, le, y, lw / 64, ind, lh, ascent, (uint8_t)kind, (uint8_t)last, (uint8_t)px, (uint8_t)first, (uint8_t)rtl };
            line_add(l); pg[npg - 1].nl++; y += lh;
            first = 0; s = next;
            if (s >= e) break;
        }
    }
    if (npg > 1 && pg[npg - 1].nl == 0) npg--;
}
static int page_of(int off) {
    int lo = 0, hi = npg - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (pg[m].nl && ln[pg[m].l0].s <= off) lo = m; else hi = m - 1; }
    return lo;
}
static int page_off(int p) { return p >= 0 && p < npg && pg[p].nl ? ln[pg[p].l0].s : 0; }

/* ---------------- drawing ---------------- */
static inline uint32_t mixc(uint32_t bg, uint32_t fg, int a) {
    int r = ((int)(bg >> 16 & 255) * (255 - a) + (int)(fg >> 16 & 255) * a) / 255;
    int g = ((int)(bg >> 8 & 255) * (255 - a) + (int)(fg >> 8 & 255) * a) / 255;
    int b = ((int)(bg & 255) * (255 - a) + (int)(fg & 255) * a) / 255;
    return (uint32_t)(r << 16 | g << 8 | b);
}
static void draw_glyph(Glyph *g, int px, int x, int y, uint32_t ink) {
    glyph_bitmap(g, px);
    if (!g->a) return;
    for (int j = 0; j < g->h; j++) {
        int yy = y + g->y0 + j; if (yy < 0 || yy >= H) continue;
        uint32_t *row = back + (size_t)yy * W; const uint8_t *a = g->a + (size_t)j * g->w;
        for (int i = 0; i < g->w; i++) { int xx = x + g->x0 + i; if (a[i] && xx >= 0 && xx < W) row[xx] = a[i] == 255 ? ink : mixc(row[xx], ink, a[i]); }
    }
}
static int text_w(const char *s, int f, int px) { int w = 0; const unsigned char *p = (const unsigned char *)s, *e = p + strlen(s); while (p < e) w += glyph(f, px, utf8_next(&p, e))->adv64; return w / 64; }
static void draw_str(const char *s, int f, int px, int x, int y, uint32_t ink) {
    int x64 = x * 64; const unsigned char *p = (const unsigned char *)s, *e = p + strlen(s);
    while (p < e) { Glyph *g = glyph(f, px, utf8_next(&p, e)); draw_glyph(g, px, x64 / 64, y, ink); x64 += g->adv64; }
}
static void draw_page(int p, int x0, int y0, uint32_t ink, uint32_t dim) {
    if (p < 0 || p >= npg) return;
    for (int li = pg[p].l0; li < pg[p].l0 + pg[p].nl; li++) {
        Line *l = &ln[li]; int px = l->px, base = y0 + l->y + l->base;
        if (l->kind == P_HR) { int f = st_fam == F_PIXEL ? 8 : 0, w = text_w("*     *     *", f, px); draw_str("*     *     *", f, px, x0 + (lay_colw - w) / 2, base, dim); continue; }
        int x64 = (x0 + l->indent) * 64, avail = lay_colw - l->indent - (l->kind == P_QUOTE ? lay_fs : 0);
        if (l->kind == P_H1 || l->kind == P_CENTER) x64 += (avail - l->w) / 2 * 64;
        if (l->kind == P_LI && l->first) draw_str("\xE2\x80\xA2", face_for(0, P_BODY), px, x0 + l->indent - lay_fs, base, dim);   /* a list item's bullet */
        int spaces = 0, extra64 = 0;
        if (st_justify && !l->last && (l->kind == P_BODY || l->kind == P_QUOTE || l->kind == P_LI)) {
            for (int i = l->s; i < l->e; i++) if ((tx[i] & CPM) == ' ') spaces++;
            int gapw = avail - l->w;
            if (spaces && gapw > 0 && gapw < avail / 4) extra64 = gapw * 64 / spaces;
        }
        uint32_t lc = ink;
        if (l->rtl) {   /* right to left (Hebrew): right-aligned, the line reversed with its runs of Latin letters and digits kept as they are */
            int n = l->e - l->s; if (n <= 0) continue;
            int *v = malloc(sizeof(int) * (size_t)n); for (int i = 0; i < n; i++) v[i] = l->e - 1 - i;
            for (int i = 0; i < n; ) {
                if (!is_ltr(tx[v[i]] & CPM)) { i++; continue; }
                int j = i; while (j + 1 < n && (is_ltr(tx[v[j + 1]] & CPM) || ((tx[v[j + 1]] & CPM) != ' ' && !is_rtl(tx[v[j + 1]] & CPM) && j + 2 < n && is_ltr(tx[v[j + 2]] & CPM)))) j++;
                for (int a = i, b = j; a < b; a++, b--) { int tmp = v[a]; v[a] = v[b]; v[b] = tmp; }
                i = j + 1;
            }
            int rx64 = (x0 + l->indent + avail - l->w) * 64;
            if (l->kind == P_H1 || l->kind == P_CENTER) rx64 = (x0 + l->indent + (avail - l->w) / 2) * 64;
            for (int i = 0; i < n; i++) {
                unsigned c = tx[v[i]] & CPM;
                if (c == '(') c = ')'; else if (c == ')') c = '('; else if (c == '[') c = ']'; else if (c == ']') c = '[';
                Glyph *g = glyph(face_for(tx[v[i]], l->kind), px, c);
                if (c != ' ' && c != 0xA0 && c != 0xAD) draw_glyph(g, px, (rx64 + 32) / 64, base, lc);
                rx64 += g->adv64;
            }
            free(v); continue;
        }
        for (int i = l->s; i < l->e; i++) {
            unsigned c = tx[i] & CPM;
            Glyph *g = glyph(face_for(tx[i], l->kind), px, c);
            if (c == 0xAD && i == l->e - 1) draw_glyph(glyph(face_for(tx[i], l->kind), px, '-'), px, (x64 + 32) / 64, base, lc);
            else if (c != ' ' && c != 0xA0 && c != 0xAD) draw_glyph(g, px, (x64 + 32) / 64, base, lc);
            x64 += g->adv64; if (c == ' ') x64 += extra64;
        }
    }
}

/* ---------------- the reader ---------------- */
static char cur_path[800];
static int chapter_at(int off) { int c = -1; for (int i = 0; i < ntoc; i++) if (toc[i].off <= off && (c < 0 || toc[i].off >= toc[c].off)) c = i; return c; }
static void chapters(int *page) {
    if (!ntoc) { sfx(SFX_ERROR); ask(book_title[0] ? "Chapters" : "Chapters", "This book has no list of chapters.", "L2/R2 (Home/End) still skip between its parts.", MOOD_SAD, "A:OK"); return; }
    int sel = chapter_at(page_off(*page)); if (sel < 0) sel = 0;
    int top = 0; double sel_t = now_s();
    char (*lab)[200] = malloc(sizeof *lab * (size_t)ntoc), (*side)[16] = malloc(sizeof *side * (size_t)ntoc);
    for (int i = 0; i < ntoc; i++) {
        char l1[200]; to_l1(l1, sizeof l1, toc[i].label);
        int d = toc[i].depth > 3 ? 3 : toc[i].depth;
        snprintf(lab[i], sizeof lab[i], "%.*s%s", d * 2, "        ", l1);
        snprintf(side[i], sizeof side[i], "%d", page_of(toc[i].off) + 1);
    }
    URow rows[64];
    flush_keys();
    for (;;) {
        double t = now_s();
        if (sel < top) top = sel; if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        for (int i = 0; i < UVIS && top + i < ntoc; i++) { rows[i].main = lab[top + i]; rows[i].side = side[top + i]; rows[i].icon = "file-text"; if (toc[top + i].depth) rows[i].tone = 3; }
        char title[200]; to_l1(title, sizeof title, book_title);
        char st[40]; status_text(st, sizeof st);
        ui_bg(t); ui_header(title, st, t, MOOD_HAPPY);
        ui_list(rows, ntoc, sel, top, (int)((t - sel_t) * 1000), t, 0);
        char badge[32]; snprintf(badge, sizeof badge, "%d chapters", ntoc); ui_footer_badge(badge);
        ui_footer("A:Go there  B:Back");
        present();
        SDL_Event e; int done = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; done = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: sel = (sel + ntoc - 1) % ntoc; sfx(SFX_MOVE); sel_t = t; break;
            case K_DOWN: sel = (sel + 1) % ntoc; sfx(SFX_MOVE); sel_t = t; break;
            case K_LEFT: case K_L1: sel = sel - UVIS < 0 ? 0 : sel - UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_RIGHT: case K_R1: sel = sel + UVIS >= ntoc ? ntoc - 1 : sel + UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_A: case K_START: sfx(SFX_SELECT); *page = page_of(toc[sel].off); done = 1; break;
            case K_B: case K_MENU: case K_X: sfx(SFX_BACK); done = 1; break;
            }
        }
        if (done) break;
        usleep(1000000 / 20);
    }
    free(lab); free(side); ui_footer_badge("");
}
/* the text area for the current settings, in real pixels */
static void geometry(int *x, int *y, int *w, int *h, int *colw, int *gut) {
    int VSx = UI_VS;
    int fs = size_px();
    if (st_full) { *x = fs * 2; *y = fs * 3 / 2; *w = W - 4 * fs; *h = H - fs * 3 - fs; }
    else { int wx = 4, wy = 38, ww = UW - 8, wh = UH - 38 - 30; *x = (wx * VSx) + fs * 3 / 2; *y = wy * VSx + fs; *w = ww * VSx - 3 * fs; *h = wh * VSx - 2 * fs; }
    *gut = fs * 3;
    int two = st_two && *w >= 40 * fs;
    *colw = two ? (*w - *gut) / 2 : *w;
    if (!two && *colw > 36 * fs) { int c = 36 * fs; *x += (*colw - c) / 2; *colw = c; }   /* one page: a comfortable line length */
    if (!two) *gut = -1;
}
static int read_book(const char *path) {
    snprintf(cur_path, sizeof cur_path, "%s", path);
    char nm[200]; name_title(path, nm, sizeof nm); char l1[200]; to_l1(l1, sizeof l1, nm);
    ui_bg(now_s()); ui_message("Books", "Opening...", l1, MOOD_TALK, "", now_s()); present();
    char err[200] = "";
    double t0 = now_s();
    if (load_book(path, err, sizeof err)) { sfx(SFX_ERROR); ask("Books", "Couldn't open this book.", err, MOOD_SAD, "A:OK"); return -1; }
    int x, y, w, h, colw, gut; geometry(&x, &y, &w, &h, &colw, &gut);
    gc_clear(); layout(colw, h);
    if (getenv("OKOS_BOOKS_DEBUG")) fprintf(stderr, "books: %s: %d chars, %d paragraphs, %d chapters, %d pages, loaded+laid out in %.0f ms\n", path, ntx, npa, ntoc, npg, (now_s() - t0) * 1000);
    Mark *m = mark_of(path, 1);
    int page = m->total == ntx ? page_of(m->pos) : m->total > 0 ? page_of((int)((double)m->pos * ntx / m->total)) : 0;
    m->opened = (long)time(0); m->total = ntx; marks_save();
    double last_save = now_s(); int dirty = 0, two = gut >= 0;
    SDL_EnableKeyRepeat(350, 120); flush_keys();
    int result = 0;
    for (int done = 0; !done && !g_quit; ) {
        double t = now_s();
        geometry(&x, &y, &w, &h, &colw, &gut); two = gut >= 0;
        if (colw != lay_colw || h != lay_colh || size_px() != lay_fs) { int off = page_off(page); layout(colw, h); page = page_of(off); }
        if (page >= npg) page = npg - 1; if (page < 0) page = 0;
        int step = two ? 2 : 1;
        uint32_t ink = ui_color("text"), dim = ui_color("dim"), paper = ui_color("panel");
        char title[200]; to_l1(title, sizeof title, book_title);
        { int q = 0, L = (int)strlen(title); for (int k2 = 0; k2 < L; k2++) q += title[k2] == '?'; if (L && q * 3 > L) { char nm2[200]; name_title(path, nm2, sizeof nm2); to_l1(title, sizeof title, nm2); } }
        if (st_full) {
            for (size_t i = 0; i < (size_t)W * H; i++) back[i] = paper;
        } else {
            char st[40]; status_text(st, sizeof st);
            ui_bg(t); ui_header(title, st, t, MOOD_HAPPY);
            ui_win(4, 38, UW - 8, UH - 38 - 30);
        }
        draw_page(page, x, y, ink, dim);
        if (two) { draw_page(page + 1, x + colw + gut, y, ink, dim); for (int j = y; j < y + h; j += 3) { int cx = x + colw + gut / 2; if (cx >= 0 && cx < W && j < H) back[(size_t)j * W + cx] = mixc(paper, dim, 120); } }
        /* how far through: a thin line under the text, and page numbers */
        int fs = size_px(), uf = st_fam == F_PIXEL ? 8 : 4, ups = fs * 2 / 3 < 14 ? 14 : fs * 2 / 3;
        if (st_fam == F_PIXEL) ups = 16;
        char pn[64];
        if (st_full) {
            int last = page + step - 1 < npg ? page + step : npg;
            if (two && last > page + 1) snprintf(pn, sizeof pn, "%d-%d / %d", page + 1, last, npg); else snprintf(pn, sizeof pn, "%d / %d", page + 1, npg);
            int pw = text_w(pn, uf, ups); draw_str(pn, uf, ups, (W - pw) / 2, H - fs / 2 - 4, dim);
        } else {
            int bx = 4 * UI_VS + 10, bw = (UW - 8) * UI_VS - 20, by = (38 + UH - 38 - 30) * UI_VS - 8;
            int fill = npg > 1 ? (int)((long)bw * (page + step < npg ? page + step : npg) / npg) : bw;
            for (int i = 0; i < bw; i++) { uint32_t c = i < fill ? ui_color("accent") : mixc(paper, dim, 70); back[(size_t)by * W + bx + i] = c; back[(size_t)(by + 1) * W + bx + i] = c; }
            int last = page + step - 1 < npg ? page + step : npg;
            if (two && last > page + 1) snprintf(pn, sizeof pn, "p%d-%d/%d", page + 1, last, npg); else snprintf(pn, sizeof pn, "p%d/%d", page + 1, npg);
            ui_footer_badge(pn);
            ui_footer("A:Next  X:Chapters  Y:Full  B:Back");
        }
        /* touch: the left third goes back, the rest goes on */
        { int hy = st_full ? 0 : 38, hh = st_full ? UH : UH - 38 - 30; ui_hit(0, hy, UW / 3, hh, UK_LEFT, 1, 0, 0, 0); ui_hit(UW / 3, hy, UW - UW / 3, hh, UK_RIGHT, 1, 0, 0, 0); }
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym, was = page;
            switch (k) {
            case K_RIGHT: case K_DOWN: case K_R1: case K_A: case (K_TEXT | ' '):
                if (page + step < npg) page += step; else if (k == K_A || k == K_RIGHT) { sfx(SFX_DONE); }
                break;
            case K_LEFT: case K_UP: case K_L1: page = page - step < 0 ? 0 : page - step; break;
            case K_R2: { int off = page_off(page), best = -1; for (int i = 0; i < ntoc; i++) if (page_of(toc[i].off) > page && (best < 0 || toc[i].off < toc[best].off)) best = i;
                if (best >= 0) page = page_of(toc[best].off); else for (int s = 0; s < nspine; s++) if (spine_off[s] > off) { int p2 = page_of(spine_off[s]); if (p2 > page) { page = p2; break; } }
                break; }
            case K_L2: { int best = -1; for (int i = 0; i < ntoc; i++) { int p2 = page_of(toc[i].off); if (p2 < page && (best < 0 || p2 > page_of(toc[best].off))) best = i; }
                if (best >= 0) page = page_of(toc[best].off); else { int p2 = 0; for (int s = 0; s < nspine; s++) { int q = page_of(spine_off[s]); if (q < page && q > p2) p2 = q; } page = p2; }
                break; }
            case K_X: sfx(SFX_SELECT); chapters(&page); break;
            case K_Y: st_full = !st_full; conf_save(); sfx(SFX_TOGGLE); break;
            case K_SELECT: next_theme(); break;
            case K_B: sfx(SFX_BACK); done = 1; break;
            case K_MENU: case K_START: {
                char fi[40], pi[40], ji[40], si[40];
                snprintf(fi, sizeof fi, "Font: %s", FAMNAME[st_fam]);
                snprintf(pi, sizeof pi, "Pages: %s", st_two ? "two side by side" : "one");
                snprintf(ji, sizeof ji, "Even right edges: %s", st_justify ? "on" : "off");
                snprintf(si, sizeof si, "Page-turn sound: %s", quiet_turns ? "off" : "on");
                const char *items[] = { "Chapters", "Bigger text", "Smaller text", fi, pi, ji, si, "Change theme", "Back to the library", "Home screen", "Quit Books" };
                int c = menu_pick("Reading", items, 11, 0);
                if (c == 0) chapters(&page);
                else if (c == 1) { if (st_size + 1 < NSIZES) { st_size += st_fam == F_PIXEL ? 4 : 1; if (st_size >= NSIZES) st_size = NSIZES - 1; } else sfx(SFX_ERROR); }
                else if (c == 2) { if (st_size > 0) { st_size -= st_fam == F_PIXEL ? 4 : 1; if (st_size < 0) st_size = 0; } else sfx(SFX_ERROR); }
                else if (c == 3) { st_fam = (st_fam + 1) % F_NFAM; lay_fs = -1; }
                else if (c == 4) st_two = !st_two;
                else if (c == 5) st_justify = !st_justify;
                else if (c == 6) quiet_turns = !quiet_turns;
                else if (c == 7) next_theme();
                else if (c == 8) done = 1;
                else if (c == 9) plat_go_home();
                else if (c == 10) { done = 1; result = 1; }
                if (c >= 1 && c <= 6) { conf_save(); int off = page_off(page); geometry(&x, &y, &w, &h, &colw, &gut); layout(colw, h); page = page_of(off); }
                flush_keys(); break; }
            }
            if (page != was) { if (!quiet_turns) sfx(SFX_MOVE); dirty = 1; }
        }
        if (dirty && now_s() - last_save > 3) { m = mark_of(path, 1); m->pos = page_off(page); m->total = ntx; m->opened = (long)time(0); marks_save(); dirty = 0; last_save = now_s(); }
        usleep(1000000 / 30);
    }
    m = mark_of(path, 1); m->pos = page + (gut >= 0 ? 1 : 0) >= npg - 1 ? ntx : page_off(page); m->total = ntx; m->opened = (long)time(0); marks_save();
    ui_footer_badge(""); SDL_EnableKeyRepeat(300, 70);
    return result;
}

/* ---------------- the library ---------------- */
typedef struct { char path[800], title[200], author[160], side[24]; long opened; int pct; } Book;
static Book *books; static int nbooks, capbooks;
static int book_known(const char *p) { for (int i = 0; i < nbooks; i++) if (!strcmp(books[i].path, p)) return 1; return 0; }
static void add_book(const char *p) {
    if (book_known(p)) return;
    if (nbooks == capbooks) { capbooks = capbooks ? capbooks * 2 : 64; books = realloc(books, sizeof *books * (size_t)capbooks); }
    Book *b = &books[nbooks]; memset(b, 0, sizeof *b); snprintf(b->path, sizeof b->path, "%s", p);
    const char *x = ext_of(p);
    if (!strcasecmp(x, "epub")) { Zip z; if (!zip_open(&z, p)) { char op[600]; char *o = epub_opf(&z, op, sizeof op); if (o) { opf_meta(o, b->title, sizeof b->title, b->author, sizeof b->author); free(o); } zip_close(&z); } }
    else if (!strcasecmp(x, "txt")) { FILE *f = fopen(p, "rb"); if (f) { char buf[8001]; size_t n = fread(buf, 1, 8000, f); buf[n] = 0; fclose(f); txt_meta(buf, n, b->title, sizeof b->title, b->author, sizeof b->author); } }
    if (!b->title[0]) name_title(p, b->title, sizeof b->title);
    nbooks++;
}
static void scan_dir(const char *dir, int depth, int epub_only) {
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st; if (stat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth > 0) scan_dir(p, depth - 1, epub_only); continue; }
        const char *x = ext_of(e->d_name);
        if (!strcasecmp(x, "epub") || (!epub_only && (!strcasecmp(x, "txt") || !strcasecmp(x, "html") || !strcasecmp(x, "htm")))) add_book(p);
    }
    closedir(d);
}
static int book_cmp(const void *a, const void *b) {
    const Book *x = a, *y = b;
    if (x->opened != y->opened) return x->opened < y->opened ? 1 : -1;
    return strcasecmp(x->title, y->title);
}
static void scan(void) {
    nbooks = 0;
    char d[700]; snprintf(d, sizeof d, "%s/Books", home_dir); scan_dir(d, 4, 0);
    snprintf(d, sizeof d, "%s/Downloads", home_dir); scan_dir(d, 1, 1);
    for (int i = 0; i < nbooks; i++) {
        Mark *m = mark_of(books[i].path, 0); Book *b = &books[i];
        if (m) { b->opened = m->opened; b->pct = m->total > 0 ? (int)((long)m->pos * 100 / m->total) : 0; }
        snprintf(b->side, sizeof b->side, "%s", !m ? "New" : b->pct >= 99 ? "Read" : "");
        if (m && b->pct < 99) snprintf(b->side, sizeof b->side, "%d%%", b->pct);
    }
    qsort(books, (size_t)nbooks, sizeof *books, book_cmp);
}
static void library(void) {
    int sel = 0, top = 0; double sel_t = now_s();
    URow rows[64]; char main_l1[64][200];
    SDL_EnableKeyRepeat(300, 70);
    scan();
    while (!g_quit) {
        double t = now_s();
        int n = nbooks;
        if (sel >= n) sel = n - 1; if (sel < 0) sel = 0; if (sel < top) top = sel; if (sel >= top + UVIS) top = sel - UVIS + 1;
        memset(rows, 0, sizeof rows);
        for (int i = 0; i < UVIS && top + i < n; i++) {
            Book *b = &books[top + i]; char m[400];
            if (b->author[0]) snprintf(m, sizeof m, "%s - %s", b->title, b->author); else snprintf(m, sizeof m, "%s", b->title);
            to_l1(main_l1[i], sizeof main_l1[i], m);
            { int q = 0, L = (int)strlen(main_l1[i]); for (int k = 0; k < L; k++) q += main_l1[i][k] == '?'; if (L && q * 3 > L) { char nm[200]; name_title(b->path, nm, sizeof nm); to_l1(main_l1[i], sizeof main_l1[i], nm); } }
            rows[i].main = main_l1[i]; rows[i].side = b->side; rows[i].icon = "file-book";
            if (!strcmp(b->side, "Read")) rows[i].tone = 3; else if (!strcmp(b->side, "New")) rows[i].tone = 1;
        }
        char st[40]; status_text(st, sizeof st);
        char badge[32]; snprintf(badge, sizeof badge, "%d book%s", nbooks, nbooks == 1 ? "" : "s");
        ui_bg(t);
        ui_header("Books", st, t, MOOD_HAPPY);
        ui_list(rows, n, sel, top, (int)((t - sel_t) * 1000), t, "No books yet: put .epub or .txt files in Books (in your home folder)");
        ui_footer_badge(badge);
        ui_footer(n ? "A:Read  X:Delete  B:Quit  SELECT:Theme" : "B:Quit  SELECT:Theme");
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            switch (e.key.keysym.sym) {
            case K_UP: if (n) { sel = (sel + n - 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_DOWN: if (n) { sel = (sel + 1) % n; sfx(SFX_MOVE); sel_t = t; } break;
            case K_LEFT: case K_L1: sel = sel - UVIS < 0 ? 0 : sel - UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_RIGHT: case K_R1: sel = sel + UVIS >= n ? n - 1 : sel + UVIS; sfx(SFX_MOVE); sel_t = t; break;
            case K_SELECT: next_theme(); break;
            case K_B: sfx(SFX_BACK); g_quit = 1; break;
            case K_MENU: { int r = ui_app_menu("Books", present); if (r == 1) plat_go_home(); else if (r == 2) { sfx(SFX_BACK); g_quit = 1; } break; }
            case K_X:
                if (n) { char l1[200]; to_l1(l1, sizeof l1, books[sel].title);
                    if (ask("Delete this book?", l1, "It goes to the trash.", MOOD_SAD, "A:Delete  B:Keep it")) { if (trash(books[sel].path) == 0) sfx(SFX_DONE); else sfx(SFX_ERROR); scan(); } }
                break;
            case K_A: case K_START:
                if (!n) break;
                sfx(SFX_SELECT);
                { char p[800]; snprintf(p, sizeof p, "%s", books[sel].path);
                  if (read_book(p) == 1) g_quit = 1;
                  scan(); for (int i = 0; i < nbooks; i++) if (!strcmp(books[i].path, p)) sel = i; }
                sel_t = now_s(); SDL_EnableKeyRepeat(300, 70);
                break;
            }
        }
        usleep(1000000 / 20);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: books <app_dir> [file]\n"); return 2; }
    snprintf(appdir, sizeof appdir, "%s", argv[1]);
    const char *h = getenv("HOME"); snprintf(home_dir, sizeof home_dir, "%s", h && *h ? h : "/tmp");
    { char d[700]; snprintf(d, sizeof d, "%s/Books", home_dir); mkdir(d, 0755); }
    { char d[700]; snprintf(d, sizeof d, "%s/.local", home_dir); mkdir(d, 0755); snprintf(d, sizeof d, "%s/.local/share", home_dir); mkdir(d, 0755);
      snprintf(d, sizeof d, "%s/.local/share/okos", home_dir); mkdir(d, 0755); snprintf(state_path, sizeof state_path, "%s/books.txt", d);
      snprintf(d, sizeof d, "%s/.config", home_dir); mkdir(d, 0755); snprintf(d, sizeof d, "%s/.config/okos", home_dir); mkdir(d, 0755);
      snprintf(conf_path, sizeof conf_path, "%s/books.conf", d); }
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    fonts_load(); gc_clear(); conf_load(); marks_load();
    sound_up();
    if (argc > 2) {
        char p[800]; if (argv[2][0] == '/') snprintf(p, sizeof p, "%s", argv[2]); else { char cwd[512]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0; snprintf(p, sizeof p, "%s/%s", cwd, argv[2]); }
        if (read_book(p) != 1 && !g_quit) library();
    } else library();
    if (audio_ok) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
