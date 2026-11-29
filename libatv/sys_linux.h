/* sys_linux.h - what sys.h is on the Miyoo, for a normal x86/ARM Linux (the ATV OS).
   Real libc and FFmpeg headers; the small SDL 1.2 subset ArchiveTV uses is provided by plat_linux.c
   (KMS dumb buffers for the screen, evdev for keys and touch, ALSA for sound). FFmpeg 2.4-era calls are
   mapped onto FFmpeg 6 by ffcompat.c, so atv.c itself stays the same on both devices. */
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <ctype.h>
#include <poll.h>
#include <pthread.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <linux/fb.h>

#define ATV_LINUX 1
#define WMAX 1920
#define HMAX 1200

/* ---------------- SDL 1.2 subset (implemented in plat_linux.c) ---------------- */
typedef uint8_t Uint8; typedef uint16_t Uint16; typedef uint32_t Uint32; typedef int16_t Sint16;
typedef struct SDL_PixelFormat {
    void *palette;
    Uint8 BitsPerPixel, BytesPerPixel, Rloss, Gloss, Bloss, Aloss, Rshift, Gshift, Bshift, Ashift;
    Uint32 Rmask, Gmask, Bmask, Amask, colorkey; Uint8 alpha;
} SDL_PixelFormat;
typedef struct SDL_Surface {
    Uint32 flags; SDL_PixelFormat *format; int w, h; int pitch; void *pixels;
} SDL_Surface;
typedef union SDL_Event {
    Uint8 type;
    struct { Uint8 type, which, state; struct { Uint8 scancode; int sym; int mod; Uint16 unicode; } keysym; } key;
    struct { Uint8 type, which, button, state; int x, y; } mouse;   /* pointer mode: real screen pixels; button 1 left, 2 middle, 3 right, 4/5 wheel */
    char pad[64];
} SDL_Event;
typedef struct SDL_AudioSpec {
    int freq; Uint16 format; Uint8 channels; Uint8 silence; Uint16 samples; Uint16 padding; Uint32 size;
    void (*callback)(void *, Uint8 *, int); void *userdata;
} SDL_AudioSpec;
#define SDL_INIT_AUDIO 0x10
#define SDL_INIT_VIDEO 0x20
#define SDL_SWSURFACE 0
#define SDL_HWSURFACE 0x00000001
#define SDL_DOUBLEBUF 0x40000000
#define SDL_KEYDOWN 2
#define SDL_KEYUP 3
#define SDL_MOUSEMOTION 4
#define SDL_MOUSEBUTTONDOWN 5
#define SDL_MOUSEBUTTONUP 6
#define SDL_QUIT 12
#define AUDIO_S16SYS 0x8010
int SDL_Init(Uint32);
int SDL_InitSubSystem(Uint32);
void SDL_Quit(void);
SDL_Surface *SDL_SetVideoMode(int, int, int, Uint32);
int SDL_Flip(SDL_Surface *);
int SDL_LockSurface(SDL_Surface *);
void SDL_UnlockSurface(SDL_Surface *);
int SDL_PollEvent(SDL_Event *);
int SDL_EnableKeyRepeat(int, int);
int SDL_ShowCursor(int);
int SDL_OpenAudio(SDL_AudioSpec *, SDL_AudioSpec *);
void SDL_PauseAudio(int);
void SDL_CloseAudio(void);
void SDL_LockAudio(void);
void SDL_UnlockAudio(void);

/* ATV OS extras */
void plat_suspend(void);          /* give the screen, keys and sound to a child program */
int plat_resume(void);            /* ...and take them back */
int plat_battery(int *discharging);  /* first battery's percent, -1 if none */
void plat_screenshot(void);          /* PrtSc / F12: saves ~/Pictures/Screenshots/okOS <time>.png */
void plat_pip(int on);               /* 1 = when this app steps into the background, share a small picture (video) */
int plat_background(void);
int plat_take_switch(void);          /* okos-home: the pid that K_SWITCH asked for (-1 = none) */           /* 1 = running in the background (nobody sees the frames) */
int plat_display_gone(void);      /* the screen we opened disappeared (driver hand-over at boot) */
/* SD cards and USB sticks (also shown, numbered, in every header; Win+number opens them in okos-home) */
typedef struct { char dev[64], label[80], mnt[300], fstype[24], size[16]; int sd; } PlatDrive;
int plat_drives(PlatDrive *out, int max);
int plat_drive_mount(PlatDrive *d);      /* opens it under /media/$USER (0 = ok) */
int plat_drive_eject(PlatDrive *d);      /* closes it so it can be taken out (0 = ok) */
const char *plat_take_switch_drive(void);   /* okos-home: after K_SWITCH with plat_take_switch() == -3, which drive */
void plat_go_home(void);
void plat_pointer_mode(int on);   /* 1: the touchscreen, touchpad and mice send SDL_MOUSE* events (with a pointer drawn) instead of taps */            /* step into the background, as the Windows key does (if home launched us) */
int plat_pads(void);                 /* gamepads plugged in */
void plat_text_mode(int on);      /* 1 = a real keyboard types letters (K_TEXT | char) instead of pressing buttons;
                                    2 = a text editor: Enter, Backspace (8), Delete (127) and Tab come as K_TEXT too, Esc = B, Ctrl+S = START
                                    3 = a terminal: letters as K_TEXT, every other key as K_TERMKEY (Ctrl+Q no longer quits)
                                    4 = a game: arrows, Z X A S face buttons, Q W E R shoulders, Enter START, Right Shift/Backspace SELECT, Esc MENU */
#define K_TEXT 0x10000
#define K_SWITCH 0x40000   /* okos-home only: Win+number/Win+Tab picked a running app; plat_take_switch() says which */
#define K_TERMKEY 0x20000      /* text mode 3 (a terminal): K_TERMKEY | KM_* modifiers | Linux key code, for keys that aren't plain letters */
#define KM_SHIFT 0x1000
#define KM_CTRL 0x2000
#define KM_ALT 0x4000

/* the Miyoo's buttons, same codes as sys.h; plat_linux.c maps keyboard keys and taps onto them */
#define K_UP 273
#define K_DOWN 274
#define K_RIGHT 275
#define K_LEFT 276
#define K_A 32
#define K_B 306
#define K_X 304
#define K_Y 308
#define K_L1 101
#define K_R1 116
#define K_L2 9
#define K_R2 8
#define K_START 13
#define K_SELECT 305
#define K_MENU 27

/* ---------------- FFmpeg (6.x headers) + 2.4-era names ---------------- */
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

void *atvff_st_codec(void *st);
int atvff_decode(void *cc, AVFrame *fr, int *got, const AVPacket *pkt);
int atvff_close(void *cc);
void atvff_flush(void *cc);
int64_t atvff_cc_layout(void *cc);
int64_t atvff_default_layout(int ch);
void *atvff_swr_alloc(void *s, int64_t out_lay, int out_fmt, int out_rate, int64_t in_lay, int in_fmt, int in_rate, int lo, void *lc);

#define FLD(p, off, T) (*(T *)((char *)(p) + (off)))
#define FC_NB_STREAMS(fc) (((AVFormatContext *)(fc))->nb_streams)
#define FC_STREAMS(fc)    ((void **)((AVFormatContext *)(fc))->streams)
#define FC_PB(fc)         (((AVFormatContext *)(fc))->pb)
#define FC_DURATION(fc)   (((AVFormatContext *)(fc))->duration)
#define FC_FLAGS(fc)      (((AVFormatContext *)(fc))->flags)
#define AVIO_BUFFER(pb)   (((AVIOContext *)(pb))->buffer)
#define ST_CODEC(st)      atvff_st_codec(st)
#define ST_TIMEBASE(st)   (((AVStream *)(st))->time_base)
#define CC_SAMPLE_RATE(c) (((AVCodecContext *)(c))->sample_rate)
#define CC_CHANNELS(c)    (((AVCodecContext *)(c))->ch_layout.nb_channels)
#define CC_CH_LAYOUT(c)   atvff_cc_layout(c)
#define FR_SAMPLE_RATE(f) ((f)->sample_rate)

#define av_register_all() ((void)0)
#define avcodec_decode_audio4 atvff_decode
#define avcodec_decode_video2 atvff_decode
#define av_free_packet av_packet_unref
#define av_dup_packet(p) 0
#define av_frame_get_best_effort_timestamp(f) ((f)->best_effort_timestamp)
#define av_get_default_channel_layout atvff_default_layout
#define avcodec_close atvff_close
#define avcodec_flush_buffers atvff_flush
#define swr_alloc_set_opts atvff_swr_alloc
