/* Radio for okOS - internet radio in the ArchiveTV look (libatv/ui.c).
   Tabs: (star) Favorites | Stations (stations.m3u) | Browse (radio-browser.info, a free community directory).
   The player keeps the Miyoo Radio's design (a decoder thread filling a ring buffer the sound callback
   drains), now on FFmpeg 6 with https and HLS built in, so no relay program is needed.
   Usage: radio <app_dir> <data_dir> */
#include "sys_linux.h"
#include "ui.h"

static int W, H;
static SDL_Surface *scr;
static uint32_t *back;
static char appdir[512], datadir[512];
static int g_theme = 1, g_quit = 0;

static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void present(void) {
    SDL_LockSurface(scr);
    for (int y = 0; y < H; y++) memcpy((uint8_t *)scr->pixels + (size_t)y * scr->pitch, back + (size_t)y * W, (size_t)W * 4);
    SDL_UnlockSurface(scr);
    SDL_Flip(scr);
}

/* ======================= stations ======================= */
typedef struct { char name[96], url[512], info[24]; } St;
typedef struct { St *v; int n, cap; } List;
static List L_fav, L_all, L_res;
static void list_add(List *l, const char *name, const char *url, const char *info) {
    if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 64; l->v = realloc(l->v, sizeof(St) * (size_t)l->cap); }
    St *s = &l->v[l->n++];
    snprintf(s->name, sizeof s->name, "%s", name); snprintf(s->url, sizeof s->url, "%s", url); snprintf(s->info, sizeof s->info, "%s", info ? info : "");
}
/* UTF-8 -> Latin-1 (the m5x7 font), in place */
static void l1(char *s) {
    unsigned char *p = (unsigned char *)s, *o = p;
    while (*p) {
        unsigned c = *p++;
        if (c >= 0x80) {
            int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            c &= n == 3 ? 7 : n == 2 ? 15 : 31;
            for (int i = 0; i < n && (*p & 0xC0) == 0x80; i++) c = (c << 6) | (*p++ & 63);
            if (!n) c = '?';
        }
        if (c == 0x2018 || c == 0x2019) c = '\''; else if (c == 0x201C || c == 0x201D) c = '"'; else if (c == 0x2013 || c == 0x2014) c = '-';
        if (c < 32) c = ' ';
        *o++ = (unsigned char)(c < 256 ? c : '?');
    }
    *o = 0;
}
static void load_m3u(List *l, const char *path) {
    FILE *f = fopen(path, "r"); if (!f) return;
    char line[1200], pend[128] = "";
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB) s += 3;
        s[strcspn(s, "\r\n")] = 0;
        while (*s == ' ' || *s == '\t') s++;
        size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
        if (!*s) continue;
        if (!strncmp(s, "#EXTINF:", 8)) {
            char *q = strrchr(s, '"'), *c = strchr(q ? q : s, ',');
            if (c) { c++; while (*c == ' ') c++; snprintf(pend, sizeof pend, "%s", c); l1(pend); } else pend[0] = 0;
            continue;
        }
        if (s[0] == '#') continue;
        list_add(l, pend[0] ? pend : s, s, 0);
        pend[0] = 0;
    }
    fclose(f);
}
static void save_favs(void) {
    char p[700]; snprintf(p, sizeof p, "%s/favorites.m3u", datadir);
    FILE *f = fopen(p, "w"); if (!f) return;
    fprintf(f, "#EXTM3U\n");
    for (int i = 0; i < L_fav.n; i++) fprintf(f, "#EXTINF:-1,%s\n%s\n", L_fav.v[i].name, L_fav.v[i].url);
    fclose(f);
}
static int fav_index(const char *url) { for (int i = 0; i < L_fav.n; i++) if (!strcmp(L_fav.v[i].url, url)) return i; return -1; }
static int toggle_fav(const St *s) {   /* returns 1 if it is a favorite now */
    int i = fav_index(s->url);
    if (i >= 0) { memmove(&L_fav.v[i], &L_fav.v[i + 1], sizeof(St) * (size_t)(L_fav.n - i - 1)); L_fav.n--; save_favs(); return 0; }
    list_add(&L_fav, s->name, s->url, s->info); save_favs(); return 1;
}

/* ======================= sounds (menu clicks, same files as ArchiveTV) ======================= */
enum { SFX_MOVE, SFX_SELECT, SFX_BACK, SFX_TAB, SFX_TYPE, SFX_TOGGLE, SFX_ERROR, SFX_DONE, SFX_N };
static const char *SFXN[SFX_N] = { "move", "select", "back", "tab", "type", "toggle", "error", "done" };
static int16_t *sfx_d[SFX_N]; static int sfx_n[SFX_N];
static struct { const int16_t *d; int n, p; } voice[3];
static void sfx_load(void) {
    for (int i = 0; i < SFX_N; i++) {
        char p[700]; snprintf(p, sizeof p, "%s/sfx/%s.raw", appdir, SFXN[i]);
        FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        sfx_d[i] = malloc((size_t)n);
        if (sfx_d[i] && fread(sfx_d[i], 1, (size_t)n, f) == (size_t)n) sfx_n[i] = (int)(n / 2);
        fclose(f);
    }
}

/* ======================= player ======================= */
#define RING_SZ (1 << 20)           /* ~6 s of 44.1 kHz stereo */
#define START_FILL 90000            /* ~0.5 s before sound starts */
enum { ST_IDLE, ST_CONN, ST_PLAY, ST_END, ST_FAIL };
static struct {
    pthread_t th; int th_ok;
    pthread_mutex_t mx; pthread_cond_t cv;
    volatile int stop, state, eof, buffering;
    unsigned char *ring; size_t rd, wr, fill;
    char url[600], err[96], title[160], codec[32];
    int rate, kbps;
    double dur;                    /* seconds, files only */
    float level[16];               /* for the bars */
} P = { .mx = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static int audio_open_ = 0, audio_rate = 44100;

static void audio_cb(void *ud, Uint8 *out, int len) {
    (void)ud;
    pthread_mutex_lock(&P.mx);
    memset(out, 0, (size_t)len);
    if (P.ring && P.state != ST_IDLE) {
        if (P.buffering && (P.fill >= START_FILL || P.eof)) P.buffering = 0;
        if (!P.buffering && P.fill > 0) {
            size_t n = P.fill < (size_t)len ? P.fill : (size_t)len, done = 0;
            while (done < n) { size_t c = RING_SZ - P.rd; if (c > n - done) c = n - done; memcpy(out + done, P.ring + P.rd, c); P.rd = (P.rd + c) % RING_SZ; done += c; }
            P.fill -= n;
            pthread_cond_signal(&P.cv);
            /* 16 slices of loudness for the bars */
            int16_t *s = (int16_t *)out; int ns = (int)(n / 4), per = ns / 16 > 0 ? ns / 16 : 1;
            for (int b = 0; b < 16; b++) {
                long acc = 0; int c = 0;
                for (int i = b * per; i < (b + 1) * per && i < ns; i++) { acc += abs(s[2 * i]) + abs(s[2 * i + 1]); c += 2; }
                float v = c ? (float)acc / c / 9000.0f : 0; if (v > 1) v = 1;
                P.level[b] = v;
            }
        } else if (P.fill == 0 && !P.eof && P.state == ST_PLAY) P.buffering = 1;
    }
    for (int v = 0; v < 3; v++) {   /* menu sounds mixed on top */
        int16_t *o = (int16_t *)out;
        for (int i = 0; i < len / 4 && voice[v].p < voice[v].n; i++) {
            int a = voice[v].d[voice[v].p++] * 140 >> 8;
            int l = o[2 * i] + a, r = o[2 * i + 1] + a;
            o[2 * i] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            o[2 * i + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
    }
    pthread_mutex_unlock(&P.mx);
}
static void audio_up(void) {
    if (audio_open_) return;
    SDL_AudioSpec want, got; memset(&want, 0, sizeof want);
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = audio_cb;
    if (SDL_OpenAudio(&want, &got) == 0) { audio_open_ = 1; audio_rate = got.freq > 0 ? got.freq : 44100; SDL_PauseAudio(0); }
}
static int g_sounds = 1;
static void sfx(int id) {
    if (!g_sounds || !sfx_d[id] || !audio_open_) return;
    SDL_LockAudio();
    int v = 0; for (int i = 0; i < 3; i++) if (voice[i].p >= voice[i].n) { v = i; break; }
    voice[v].d = sfx_d[id]; voice[v].n = sfx_n[id]; voice[v].p = 0;
    SDL_UnlockAudio();
}

static int ring_push(const unsigned char *d, size_t n) {
    while (n && !P.stop) {
        pthread_mutex_lock(&P.mx);
        size_t space = RING_SZ - P.fill;
        if (!space) {
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 100000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&P.cv, &P.mx, &ts);
            pthread_mutex_unlock(&P.mx);
            continue;
        }
        size_t k = n < space ? n : space, done = 0;
        while (done < k) { size_t c = RING_SZ - P.wr; if (c > k - done) c = k - done; memcpy(P.ring + P.wr, d + done, c); P.wr = (P.wr + c) % RING_SZ; done += c; }
        P.fill += k;
        pthread_mutex_unlock(&P.mx);
        d += k; n -= k;
    }
    return P.stop ? -1 : 0;
}
static int irq_cb(void *o) { (void)o; return P.stop; }
static void fail(const char *m) { snprintf(P.err, sizeof P.err, "%s", m); P.state = ST_FAIL; }
/* "StreamTitle='Artist - Song';" -> "Artist - Song" */
static void icy_title(AVFormatContext *fc) {
    uint8_t *m = 0;
    if (av_opt_get(fc, "icy_metadata_packet", AV_OPT_SEARCH_CHILDREN, &m) < 0 || !m) return;
    char *p = strstr((char *)m, "StreamTitle='");
    if (p) {
        p += 13; char *e = strstr(p, "';"); if (!e) e = p + strlen(p);
        char t[160]; size_t n = (size_t)(e - p); if (n >= sizeof t) n = sizeof t - 1;
        memcpy(t, p, n); t[n] = 0; l1(t);
        pthread_mutex_lock(&P.mx); snprintf(P.title, sizeof P.title, "%s", t); pthread_mutex_unlock(&P.mx);
    }
    av_free(m);
}
static void *dec_thread(void *arg) {
    (void)arg;
    AVFormatContext *fc = avformat_alloc_context();
    AVCodecContext *cc = 0; SwrContext *swr = 0; AVFrame *fr = 0; AVPacket *pkt = 0;
    uint8_t *obuf = 0; int ocap = 0;
    if (!fc) { fail("Out of memory"); return 0; }
    fc->interrupt_callback.callback = irq_cb;
    AVDictionary *o = 0;
    av_dict_set(&o, "user_agent", "okOS-Radio/0.2", 0);
    av_dict_set(&o, "rw_timeout", "15000000", 0);
    av_dict_set(&o, "reconnect", "1", 0);
    av_dict_set(&o, "icy", "1", 0);
    av_dict_set(&o, "probesize", "65536", 0);
    av_dict_set(&o, "analyzeduration", "2000000", 0);
    const char *ca = "/etc/ssl/certs/ca-certificates.crt";
    if (access(ca, R_OK) == 0) av_dict_set(&o, "ca_file", ca, 0);
    av_dict_set(&o, "tls_verify", getenv("VERIFY") && getenv("VERIFY")[0] == '0' ? "0" : "1", 0);
    int r = avformat_open_input(&fc, P.url, 0, &o);
    av_dict_free(&o);
    if (r < 0) { char eb[96]; av_strerror(r, eb, sizeof eb); fprintf(stderr, "open %s: %s\n", P.url, eb); if (!P.stop) fail("Could not connect"); goto out; }
    if (avformat_find_stream_info(fc, 0) < 0) { fail("Unrecognized stream"); goto out; }
    const AVCodec *codec = 0;
    int si = av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (si < 0 || !codec) { fail("No audio in this stream"); goto out; }
    cc = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(cc, fc->streams[si]->codecpar);
    cc->pkt_timebase = fc->streams[si]->time_base;
    if (avcodec_open2(cc, codec, 0) < 0) { fail("Unsupported audio format"); goto out; }
    snprintf(P.codec, sizeof P.codec, "%s", codec->name);
    for (char *c = P.codec; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
    P.kbps = (int)((fc->bit_rate ? fc->bit_rate : cc->bit_rate) / 1000);
    fprintf(stderr, "playing %s: %s %d Hz %d ch %d kbps\n", P.url, codec->name, cc->sample_rate, cc->ch_layout.nb_channels, P.kbps);
    icy_title(fc);
    if (fc->duration > 0 && strncmp(P.url, "http", 4)) P.dur = fc->duration / (double)AV_TIME_BASE;
    {   /* a file's own tags: "Artist - Title" */
        AVDictionary *md = fc->metadata && av_dict_count(fc->metadata) ? fc->metadata : fc->streams[si]->metadata;
        AVDictionaryEntry *ti = av_dict_get(md, "title", 0, 0), *ar = av_dict_get(md, "artist", 0, 0);
        if (ti && ti->value[0]) {
            char tt[160]; snprintf(tt, sizeof tt, "%s%s%s", ar && ar->value[0] ? ar->value : "", ar && ar->value[0] ? " - " : "", ti->value); l1(tt);
            pthread_mutex_lock(&P.mx); snprintf(P.title, sizeof P.title, "%s", tt); pthread_mutex_unlock(&P.mx);
        }
    }
    fr = av_frame_alloc(); pkt = av_packet_alloc();
    int lrate = 0, lfmt = -1; AVChannelLayout llay = { 0 };
    double last_meta = now_s();
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    while (!P.stop) {
        if (av_read_frame(fc, pkt) < 0) break;
        if (pkt->stream_index == si && avcodec_send_packet(cc, pkt) >= 0) {
            while (!P.stop && avcodec_receive_frame(cc, fr) >= 0) {
                int inrate = fr->sample_rate ? fr->sample_rate : cc->sample_rate;
                if (!swr || inrate != lrate || fr->format != lfmt || av_channel_layout_compare(&fr->ch_layout, &llay)) {
                    swr_free(&swr);
                    if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, audio_rate, &fr->ch_layout, fr->format, inrate, 0, 0) < 0 || swr_init(swr) < 0) { fail("Audio conversion error"); goto done; }
                    lrate = inrate; lfmt = fr->format; av_channel_layout_uninit(&llay); av_channel_layout_copy(&llay, &fr->ch_layout);
                }
                int need = (int)av_rescale_rnd(swr_get_delay(swr, inrate) + fr->nb_samples, audio_rate, inrate, AV_ROUND_UP) + 256;
                if (need > ocap) { free(obuf); obuf = malloc((size_t)need * 4); ocap = need; if (!obuf) { fail("Out of memory"); goto done; } }
                int ns = swr_convert(swr, &obuf, ocap, (const uint8_t **)fr->extended_data, fr->nb_samples);
                if (ns > 0) { if (ring_push(obuf, (size_t)ns * 4) < 0) break; if (P.state == ST_CONN) P.state = ST_PLAY; }
            }
        }
        av_packet_unref(pkt);
        if (now_s() - last_meta > 2) { icy_title(fc); last_meta = now_s(); }
    }
done:
    if (!P.stop && P.state != ST_FAIL) {
        P.eof = 1;
        while (!P.stop) { pthread_mutex_lock(&P.mx); size_t f = P.fill; pthread_mutex_unlock(&P.mx); if (!f) break; usleep(100000); }
        if (P.state == ST_CONN) fail("Could not connect"); else P.state = ST_END;
    }
    av_channel_layout_uninit(&llay);
out:
    free(obuf); swr_free(&swr); av_frame_free(&fr); av_packet_free(&pkt);
    avcodec_free_context(&cc); avformat_close_input(&fc);
    if (P.state == ST_CONN && !P.stop) fail("Could not connect");
    return 0;
}
static void player_start(const char *url) {
    if (!P.ring) P.ring = malloc(RING_SZ);
    pthread_mutex_lock(&P.mx);
    P.rd = P.wr = P.fill = 0; P.eof = 0; P.stop = 0; P.buffering = 1;
    P.err[0] = P.title[0] = P.codec[0] = 0; P.kbps = 0; P.dur = 0; memset(P.level, 0, sizeof P.level);
    P.state = ST_CONN;
    pthread_mutex_unlock(&P.mx);
    snprintf(P.url, sizeof P.url, "%s", url);
    P.th_ok = pthread_create(&P.th, 0, dec_thread, 0) == 0;
    if (!P.th_ok) fail("Could not start");
}
static void player_stop(void) {
    P.stop = 1; pthread_cond_broadcast(&P.cv);
    if (P.th_ok) { pthread_join(P.th, 0); P.th_ok = 0; }
    pthread_mutex_lock(&P.mx); P.state = ST_IDLE; P.fill = 0; pthread_mutex_unlock(&P.mx);
}

/* ======================= status: clock + battery ======================= */
static void status_text(char *d, size_t cap) {
    time_t tt = time(0); struct tm tmv; localtime_r(&tt, &tmv);
    char bat[16] = "";
    DIR *dir = opendir("/sys/class/power_supply");
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir))) {
            if (strncmp(e->d_name, "BAT", 3)) continue;
            char p[300], v[16] = "", s[32] = "";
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
static void theme_save(void) {
    const char *tf = getenv("ATV_THEME_FILE"); if (!tf) return;
    FILE *f = fopen(tf, "w"); if (f) { fprintf(f, "%d\n", g_theme); fclose(f); }
}

/* ======================= now playing ======================= */
/* pl != 0: a playlist of files (from the Files app); it moves on by itself, L/R or LEFT/RIGHT skip */
static void now_playing_pl(const St *s, List *pl, int idx) {
    if (pl) s = &pl->v[idx];
    else { char last[700]; snprintf(last, sizeof last, "%s/last.txt", datadir);
        FILE *lf = fopen(last, "w"); if (lf) { fprintf(lf, "%s\n%s\n", s->name, s->url); fclose(lf); } }
    player_start(s->url);
    double t0 = now_s(), tend = 0;
    int black = 0, ended = 0;
    float shown[16] = { 0 };
    SDL_EnableKeyRepeat(0, 0);
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    for (;;) {
        int stop = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { stop = 1; g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (black) { if (k == K_X || k == K_A || k == K_B) { black = 0; if (system("atv-brightness restore >/dev/null 2>&1")) {} } continue; }
            if (k == K_B || k == K_MENU) { sfx(SFX_BACK); stop = 1; }
            else if (pl && (k == K_L1 || k == K_R1 || k == K_LEFT || k == K_RIGHT)) {
                int d = k == K_L1 || k == K_LEFT ? -1 : 1;
                if (d < 0 && P.state == ST_PLAY && now_s() - t0 > 4) d = 0;   /* back to the start of this song first */
                int ni = idx + d; if (ni < 0 || ni >= pl->n) { sfx(SFX_ERROR); continue; }
                idx = ni; s = &pl->v[idx]; sfx(SFX_MOVE);
                player_stop(); player_start(s->url); t0 = now_s(); ended = 0;
            }
            else if (pl && k == K_Y) {}
            else if (k == K_Y) { int on = toggle_fav(s); sfx(on ? SFX_DONE : SFX_TOGGLE); }
            else if (k == K_X) { black = 1; if (system("atv-brightness off >/dev/null 2>&1")) {} }
            else if (k == K_SELECT) { g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); theme_save(); sfx(SFX_TOGGLE); }
            else if ((k == K_A || k == K_START) && P.state >= ST_END) { sfx(SFX_SELECT); player_stop(); player_start(s->url); t0 = now_s(); ended = 0; }
        }
        if (stop) break;
        double t = now_s();
        int st = P.state;
        if (pl && st == ST_END && idx + 1 < pl->n) {   /* next song */
            idx++; s = &pl->v[idx]; player_stop(); player_start(s->url); t0 = now_s(); continue;
        }
        if (!ended && st >= ST_END) { ended = 1; tend = t; sfx(SFX_ERROR); if (black) { black = 0; if (system("atv-brightness restore >/dev/null 2>&1")) {} } }
        if (black) { usleep(100000); continue; }
        int playing = st == ST_PLAY && !P.buffering;
        int mood = pl && st == ST_END ? MOOD_HAPPY : st == ST_FAIL || st == ST_END ? MOOD_SAD : st == ST_CONN || P.buffering ? MOOD_STATIC : MOOD_TALK;
        char right[40]; status_text(right, sizeof right);
        ui_bg(t);
        ui_header(pl ? "Music" : "Radio", right, t, playing ? MOOD_HAPPY : MOOD_STATIC);
        int x = 4, y = 38, w = UW - 8, h = UH - 38 - 30;
        ui_win(x, y, w, h);
        /* left: the TV */
        int mx = x + 16, my = y + (h - 92) / 2;
        ui_mascot(mx, my, 3, mood, t);
        /* right: station, song, time, bars */
        int tx = x + 100, tw = (w - 112) / 8;
        int fav = !pl && fav_index(s->url) >= 0;
        char name[100]; snprintf(name, sizeof name, "%s%s", fav ? "* " : "", s->name);
        ui_text_color(tx, y + 14, name, ui_color("text"), tw);
        char song[200];
        pthread_mutex_lock(&P.mx); snprintf(song, sizeof song, "%s", P.title); pthread_mutex_unlock(&P.mx);
        const char *line2 = st == ST_CONN ? (pl ? "Loading..." : "Tuning in...") : st == ST_FAIL ? P.err : st == ST_END ? (pl ? "That's the end of the list." : "The stream ended.") : P.buffering ? "Buffering..." : song[0] ? song : pl ? "Playing" : "On air";
        ui_text_color(tx, y + 30, line2, st >= ST_END ? ui_color("warn") : ui_color("accent"), tw);
        long el = (long)((ended ? tend : t) - t0);
        char info[64];
        if (P.codec[0] && P.kbps > 0) snprintf(info, sizeof info, "%02ld:%02ld   %s %dk", el / 60, el % 60, P.codec, P.kbps);
        else if (P.codec[0]) snprintf(info, sizeof info, "%02ld:%02ld   %s", el / 60, el % 60, P.codec);
        else snprintf(info, sizeof info, "%02ld:%02ld", el / 60, el % 60);
        if (pl) {
            long du = (long)P.dur;
            if (du > 0) snprintf(info, sizeof info, "%02ld:%02ld / %02ld:%02ld   %d of %d", el / 60, el % 60, du / 60, du % 60, idx + 1, pl->n);
            else snprintf(info, sizeof info, "%02ld:%02ld   %d of %d", el / 60, el % 60, idx + 1, pl->n);
        }
        ui_text(tx, y + 46, info, 1);
        /* bars, in the theme's rainbow */
        int bx = tx, by = y + h - 14, bw = (w - 112 - 4) / 16, bh = h - 80;
        for (int i = 0; i < 16; i++) {
            float target = playing ? P.level[i] : 0;
            shown[i] = target > shown[i] ? target : shown[i] * 0.82f;
            int hh = (int)(shown[i] * bh); if (hh < 1) hh = 1;
            char cn[5] = "bar0"; cn[3] = (char)('0' + i % 7);
            ui_rect(bx + i * bw, by - hh, bw - 2, hh, ui_color(cn));
        }
        ui_footer_badge("");
        if (pl) ui_footer(ended ? "A:Again  B:Back  L/R:Skip" : "B:Stop  L/R:Skip  X:Screen off  SELECT:Theme");
        else ui_footer(ended ? "A:Retry  B:Back  Y:Favorite" : "B:Stop  Y:Favorite  X:Screen off  SELECT:Theme");
        present();
        usleep(1000000 / 25);
    }
    player_stop();
    if (black && system("atv-brightness restore >/dev/null 2>&1")) {}
}
static void now_playing(const St *s) { now_playing_pl(s, 0, 0); }

/* ======================= Browse: radio-browser.info ======================= */
static const char *MIRRORS[] = { "https://de1.api.radio-browser.info", "https://de2.api.radio-browser.info", "https://nl1.api.radio-browser.info", "https://at1.api.radio-browser.info" };
typedef struct { char path[600]; char *out; size_t n; int code, done; pthread_t th; } Fetch;
static void *fetch_main(void *a) {
    Fetch *f = (Fetch *)a;
    f->code = -1;
    for (unsigned m = 0; m < sizeof MIRRORS / sizeof MIRRORS[0] && f->code != 0; m++) {
        char url[800]; snprintf(url, sizeof url, "%s%s", MIRRORS[m], f->path);
        int pfd[2]; if (pipe(pfd)) break;
        pid_t pid = fork();
        if (pid == 0) {
            dup2(pfd[1], 1); close(pfd[0]); close(pfd[1]);
            execlp("curl", "curl", "-sSfL", "--max-time", "20", "-A", "okOS-Radio/0.2", url, (char *)0);
            _exit(127);
        }
        close(pfd[1]);
        f->n = 0;
        size_t cap = 1 << 16; free(f->out); f->out = malloc(cap);
        for (;;) {
            if (f->n + 4096 + 1 > cap) { cap *= 2; f->out = realloc(f->out, cap); }
            ssize_t r = read(pfd[0], f->out + f->n, 4096);
            if (r <= 0) break;
            f->n += (size_t)r;
        }
        f->out[f->n] = 0;
        close(pfd[0]);
        int st = 0; waitpid(pid, &st, 0);
        f->code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        fprintf(stderr, "fetch %s -> %d (%zu bytes)\n", url, f->code, f->n);
    }
    f->done = 1;
    return 0;
}
/* reads "key":"value" or "key":number from one JSON object (from p to end) */
static void jget(const char *p, const char *end, const char *key, char *out, size_t cap) {
    out[0] = 0;
    char k[40]; snprintf(k, sizeof k, "\"%s\":", key);
    size_t kl = strlen(k);
    for (const char *q = p; q + kl < end; q++) {
        if (memcmp(q, k, kl)) continue;
        q += kl; while (*q == ' ') q++;
        size_t n = 0;
        if (*q == '"') {
            q++;
            while (q < end && *q != '"' && n + 4 < cap) {
                if (*q == '\\' && q + 1 < end) {
                    q++;
                    if (*q == 'u' && q + 4 < end) {
                        unsigned cp = (unsigned)strtol((char[]){ q[1], q[2], q[3], q[4], 0 }, 0, 16); q += 5;
                        if (cp < 0x80) out[n++] = (char)cp;
                        else if (cp < 0x800) { out[n++] = (char)(0xC0 | cp >> 6); out[n++] = (char)(0x80 | (cp & 63)); }
                        else { out[n++] = (char)(0xE0 | cp >> 12); out[n++] = (char)(0x80 | (cp >> 6 & 63)); out[n++] = (char)(0x80 | (cp & 63)); }
                        continue;
                    }
                    out[n++] = *q == 'n' ? ' ' : *q == 't' ? ' ' : *q; q++; continue;
                }
                out[n++] = *q++;
            }
        } else while (q < end && *q != ',' && *q != '}' && n + 1 < cap) out[n++] = *q++;
        out[n] = 0;
        return;
    }
}
static int parse_stations(const char *js, List *l) {
    l->n = 0;
    const char *p = js;
    while ((p = strchr(p, '{'))) {
        int depth = 0; const char *e = p;
        for (; *e; e++) { if (*e == '{') depth++; else if (*e == '}' && --depth == 0) break; else if (*e == '"') { for (e++; *e && *e != '"'; e++) if (*e == '\\' && e[1]) e++; } }
        if (!*e) break;
        char name[200], url[600], codec[16], br[16], cc[8];
        jget(p, e, "name", name, sizeof name);
        jget(p, e, "url_resolved", url, sizeof url);
        if (!url[0]) jget(p, e, "url", url, sizeof url);
        jget(p, e, "codec", codec, sizeof codec);
        jget(p, e, "bitrate", br, sizeof br);
        jget(p, e, "countrycode", cc, sizeof cc);
        l1(name);
        char *nm = name; while (*nm == ' ') nm++;
        if (nm[0] && url[0]) {
            char info[24]; int b = atoi(br);
            if (b > 0) snprintf(info, sizeof info, "%s %dk", cc, b); else snprintf(info, sizeof info, "%s", cc);
            list_add(l, nm, url, info);
        }
        p = e + 1;
    }
    return l->n;
}
static void urlenc(char *d, size_t cap, const char *s) {
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && n + 4 < cap; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-_.~", *p)) d[n++] = (char)*p;
        else n += (size_t)snprintf(d + n, cap - n, "%%%02X", *p);
    }
    d[n] = 0;
}
typedef struct { const char *label, *path; } Cat;
#define SEARCH_FMT "/json/stations/search?hidebroken=true&order=clickcount&reverse=true&limit=80&%s"
static const Cat CATS[] = {
    { "Search stations...", 0 },
    { "Most popular", "/json/stations/topclick/80?hidebroken=true" },
    { "Most loved", "/json/stations/topvote/80?hidebroken=true" },
    { "Lofi", "tag=lofi" }, { "Chillout", "tag=chillout" }, { "Jazz", "tag=jazz" }, { "Synthwave", "tag=synthwave" },
    { "80s", "tag=80s" }, { "90s", "tag=90s" }, { "Anime", "tag=anime" }, { "Video game music", "tag=video%20game%20music" },
    { "City pop", "tag=city%20pop" }, { "Classical", "tag=classical" }, { "Ambient", "tag=ambient" }, { "Electronic", "tag=electronic" },
    { "News", "tag=news" }, { "USA", "countrycode=US" }, { "Japan", "countrycode=JP" }, { "UK", "countrycode=GB" },
    { "Spain", "countrycode=ES" }, { "France", "countrycode=FR" }, { "Brazil", "countrycode=BR" },
};
#define NCATS ((int)(sizeof CATS / sizeof CATS[0]))

/* a list screen of stations (results); returns when B is pressed */
static void station_list(const char *title, List *l);

static int keyboard(const char *title, char *text, size_t cap) {
    static const int SPX[4] = { 0, 2, 6, 8 };
    int kx = 0, ky = 0, caps = 0, result = -1;
    plat_text_mode(1); SDL_EnableKeyRepeat(300, 80);
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    while (result < 0) {
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { result = 0; break; }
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
        ui_kb_hint = "a station name, a city...";
        ui_keyboard(title, text, kx, ky, now_s(), "SEARCH", caps); present();
        usleep(30000);
    }
    SDL_EnableKeyRepeat(0, 0); plat_text_mode(0);
    return result;
}
static void browse_open(int c) {
    char path[600], q[200] = "", enc[400];
    if (!CATS[c].path) {
        if (!keyboard("Search stations", q, 60) || !q[0]) return;
        urlenc(enc, sizeof enc, q);
        char p2[460]; snprintf(p2, sizeof p2, "name=%s", enc);
        snprintf(path, sizeof path, SEARCH_FMT, p2);
    } else if (CATS[c].path[0] == '/') snprintf(path, sizeof path, "%s", CATS[c].path);
    else snprintf(path, sizeof path, SEARCH_FMT, CATS[c].path);
    static Fetch f; memset(&f, 0, sizeof f);
    snprintf(f.path, sizeof f.path, "%s", path);
    if (pthread_create(&f.th, 0, fetch_main, &f)) return;
    SDL_Event e;
    while (!f.done) {
        ui_message(q[0] ? q : CATS[c].label, "Tuning in...", "radio-browser.info", MOOD_STATIC, "B:Cancel", now_s()); present();
        usleep(60000);
        while (SDL_PollEvent(&e)) {}
    }
    pthread_join(f.th, 0);
    int n = f.code == 0 && f.out ? parse_stations(f.out, &L_res) : 0;
    free(f.out); f.out = 0;
    if (!n) {
        sfx(SFX_ERROR);
        double t1 = now_s() + 60;
        while (now_s() < t1) {
            ui_message(q[0] ? q : CATS[c].label, f.code == 0 ? "No stations found." : "Couldn't reach the station directory.", f.code == 0 ? 0 : "Is the Wi-Fi on?", MOOD_SAD, "A:OK", now_s()); present();
            int done = 0; while (SDL_PollEvent(&e)) if (e.type == SDL_KEYDOWN) done = 1;
            if (done) break;
            usleep(40000);
        }
        return;
    }
    sfx(SFX_DONE);
    char title[80]; snprintf(title, sizeof title, "%s", q[0] ? q : CATS[c].label);
    station_list(title, &L_res);
}

/* ======================= lists ======================= */
static void rows_of(const List *l, URow *rows, int top, int n, char (*side)[40]) {
    for (int i = 0; i < n; i++) {
        const St *s = &l->v[top + i];
        int fav = fav_index(s->url) >= 0;
        snprintf(side[i], 40, "%s%s", s->info, fav && l != &L_fav ? "  *" : "");
        rows[i].main = s->name; rows[i].side = side[i]; rows[i].tone = fav && l != &L_fav ? 1 : 0;
    }
}
static int move_sel(int k, int *sel, int n) {
    if (!n) return 0;
    switch (k) {
    case K_UP: *sel = (*sel + n - 1) % n; return 1;
    case K_DOWN: *sel = (*sel + 1) % n; return 1;
    case K_LEFT: *sel = *sel - UVIS < 0 ? 0 : *sel - UVIS; return 1;
    case K_RIGHT: *sel = *sel + UVIS >= n ? n - 1 : *sel + UVIS; return 1;
    }
    return 0;
}
static void station_list(const char *title, List *l) {
    int sel = 0, top = 0; double sel_t = now_s();
    URow rows[40] = { 0 }; char side[40][40];
    SDL_EnableKeyRepeat(300, 70);
    for (;;) {
        double t = now_s();
        if (sel < top) top = sel;
        if (sel >= top + UVIS) top = sel - UVIS + 1;
        int vis = l->n - top < UVIS ? l->n - top : UVIS;
        rows_of(l, rows, top, vis, side);
        char cnt[24]; snprintf(cnt, sizeof cnt, "%d/%d", l->n ? sel + 1 : 0, l->n);
        ui_bg(t); ui_header(title, cnt, t, MOOD_HAPPY);
        ui_list(rows, l->n, sel, top, (int)((t - sel_t) * 1000), t, "Nothing here.");
        ui_footer_badge(""); ui_footer("A:Play  Y:Favorite  B:Back");
        present();
        SDL_Event e; int back_ = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; back_ = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (move_sel(k, &sel, l->n)) { sfx(SFX_MOVE); sel_t = t; }
            else if (k == K_B || k == K_MENU) { sfx(SFX_BACK); back_ = 1; }
            else if ((k == K_A || k == K_START) && l->n) { sfx(SFX_SELECT); St s = l->v[sel]; now_playing(&s); SDL_EnableKeyRepeat(300, 70); if (g_quit) back_ = 1; }
            else if (k == K_Y && l->n) { sfx(toggle_fav(&l->v[sel]) ? SFX_DONE : SFX_TOGGLE); }
            else if (k == K_SELECT) { g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); theme_save(); sfx(SFX_TOGGLE); }
        }
        if (back_) return;
        usleep(1000000 / 20);
    }
}

static void home(void) {
    static const char *TABS[3] = { "\2", "Stations", "Browse" };
    int tab = L_fav.n ? 0 : 2, sel[3] = { 0 }, top[3] = { 0 };
    double sel_t = now_s();
    URow rows[40] = { 0 }; char side[40][40];
    SDL_EnableKeyRepeat(300, 70);
    while (!g_quit) {
        double t = now_s();
        int n = tab == 0 ? L_fav.n : tab == 1 ? L_all.n : NCATS;
        int *s = &sel[tab], *tp = &top[tab];
        if (*s >= n) *s = n ? n - 1 : 0;
        if (*s < *tp) *tp = *s;
        if (*s >= *tp + UVIS) *tp = *s - UVIS + 1;
        int vis = n - *tp < UVIS ? n - *tp : UVIS; if (vis < 0) vis = 0;
        const char *hints;
        if (tab == 2) {
            for (int i = 0; i < vis; i++) { rows[i].main = CATS[*tp + i].label; rows[i].side = ""; rows[i].tone = *tp + i == 0 ? 4 : 0; }
            hints = "A:Open  L/R:Tab  B:Quit";
        } else {
            rows_of(tab == 0 ? &L_fav : &L_all, rows, *tp, vis, side);
            hints = tab == 0 ? "A:Play  Y:Remove  L/R:Tab  B:Quit" : "A:Play  Y:Favorite  L/R:Tab  B:Quit";
        }
        char st[40]; status_text(st, sizeof st);
        ui_bg(t);
        ui_header_tabs(TABS, 3, tab, st, t);
        ui_list(rows, n, *s, *tp, (int)((t - sel_t) * 1000), t, tab == 0 ? "No favorites yet.\nPress Y on a station." : "No stations.");
        ui_footer_badge(""); ui_footer(hints);
        present();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g_quit = 1; break; }
            if (e.type != SDL_KEYDOWN) continue;
            int k = e.key.keysym.sym;
            if (move_sel(k, s, n)) { sfx(SFX_MOVE); sel_t = t; continue; }
            switch (k) {
            case K_L1: tab = (tab + 2) % 3; sfx(SFX_TAB); sel_t = t; break;
            case K_R1: tab = (tab + 1) % 3; sfx(SFX_TAB); sel_t = t; break;
            case K_B: sfx(SFX_BACK); g_quit = 1; break;
            case K_MENU: { int r = ui_app_menu("Radio", present); if (r == 1) plat_go_home(); else if (r == 2) { sfx(SFX_BACK); g_quit = 1; } break; }
            case K_SELECT: g_theme = (g_theme + 1) % ui_theme_count(); ui_set_theme(g_theme); theme_save(); sfx(SFX_TOGGLE); break;
            case K_Y: if (tab < 2 && n) { List *l = tab == 0 ? &L_fav : &L_all; St c = l->v[*s]; sfx(toggle_fav(&c) ? SFX_DONE : SFX_TOGGLE); } break;
            case K_A: case K_START:
                if (!n) break;
                sfx(SFX_SELECT);
                if (tab == 2) browse_open(*s);
                else { St c = (tab == 0 ? &L_fav : &L_all)->v[*s]; now_playing(&c); }
                SDL_EnableKeyRepeat(300, 70);
                break;
            }
        }
        usleep(1000000 / 20);
    }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: radio <app_dir> <data_dir>\n"); return 2; }
    snprintf(appdir, sizeof appdir, "%s", argv[1]);
    snprintf(datadir, sizeof datadir, "%s", argv[2]);
    signal(SIGPIPE, SIG_IGN);
    avformat_network_init();
    av_log_set_level(AV_LOG_ERROR);
    { const char *tf = getenv("ATV_THEME_FILE"); FILE *f = tf ? fopen(tf, "r") : 0; if (f) { if (fscanf(f, "%d", &g_theme) != 1) g_theme = 1; fclose(f); } }
    char p[700];
    snprintf(p, sizeof p, "%s/favorites.m3u", datadir); load_m3u(&L_fav, p);
    snprintf(p, sizeof p, "%s/stations.m3u", datadir);
    if (access(p, R_OK) != 0) snprintf(p, sizeof p, "%s/stations.m3u", appdir);
    load_m3u(&L_all, p);
    fprintf(stderr, "radio: %d favorites, %d stations\n", L_fav.n, L_all.n);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) return 1;
    scr = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!scr) return 1;
    W = scr->w; H = scr->h; back = calloc((size_t)W * H, 4);
    ui_mascot_style = 1;
    ui_init(back, W, H); ui_set_theme(g_theme);
    sfx_load(); audio_up();
    if (argc >= 5 && !strcmp(argv[3], "--play")) {   /* radio <app> <data> --play <list.m3u> [index]: the music player */
        static List pl; load_m3u(&pl, argv[4]);
        int idx = argc > 5 ? atoi(argv[5]) : 0; if (idx < 0 || idx >= pl.n) idx = 0;
        if (pl.n) now_playing_pl(0, &pl, idx);
    } else home();
    if (audio_open_) SDL_CloseAudio();
    SDL_Quit();
    return 0;
}
