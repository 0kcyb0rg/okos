/* ffcompat.c - the FFmpeg 2.4 calls ArchiveTV was written against, on top of FFmpeg 6.
   decode_video2/decode_audio4 become send_packet/receive_frame; stream->codec becomes a codec context
   made from codecpar (one per stream, freed by avcodec_close). */
#include <string.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

#define MAXCC 16
static struct { AVStream *st; AVCodecContext *cc; int flushing; } T[MAXCC];

void *atvff_st_codec(void *stv) {
    AVStream *st = (AVStream *)stv;
    for (int i = 0; i < MAXCC; i++) if (T[i].st == st && T[i].cc) return T[i].cc;
    for (int i = 0; i < MAXCC; i++) if (!T[i].cc) {
        AVCodecContext *cc = avcodec_alloc_context3(NULL);
        if (!cc) return NULL;
        if (avcodec_parameters_to_context(cc, st->codecpar) < 0) { avcodec_free_context(&cc); return NULL; }
        cc->pkt_timebase = st->time_base;
        T[i].st = st; T[i].cc = cc; T[i].flushing = 0;
        return cc;
    }
    return NULL;
}
static int slot(void *cc) { for (int i = 0; i < MAXCC; i++) if (T[i].cc == cc) return i; return -1; }

int atvff_close(void *cc) {
    int i = slot(cc);
    if (i < 0) return 0;
    avcodec_free_context(&T[i].cc);
    T[i].st = NULL; T[i].flushing = 0;
    return 0;
}
void atvff_flush(void *cc) {
    int i = slot(cc);
    if (i >= 0) T[i].flushing = 0;
    avcodec_flush_buffers((AVCodecContext *)cc);
}

/* Old semantics: the packet is always used up (returns its size), *got = a frame came out.
   The video path frees each packet right after one call, so a packet must never be left unsent:
   if the decoder is full, take a frame out first and then send. At end of stream (empty packet),
   each call hands out one of the frames still inside the decoder. */
int atvff_decode(void *ccv, AVFrame *fr, int *got, const AVPacket *pkt) {
    AVCodecContext *cc = (AVCodecContext *)ccv;
    int i = slot(cc), r;
    *got = 0;
    if (!pkt || !pkt->data || pkt->size <= 0) {
        if (i >= 0 && !T[i].flushing) { T[i].flushing = 1; avcodec_send_packet(cc, NULL); }
        if (avcodec_receive_frame(cc, fr) >= 0) *got = 1;
        return 0;
    }
    r = avcodec_send_packet(cc, pkt);
    if (r == AVERROR(EAGAIN)) {
        if (avcodec_receive_frame(cc, fr) >= 0) *got = 1;
        r = avcodec_send_packet(cc, pkt);
        return r < 0 && r != AVERROR(EAGAIN) ? r : pkt->size;
    }
    if (r < 0) return r;
    if (avcodec_receive_frame(cc, fr) >= 0) *got = 1;
    return pkt->size;
}

int64_t atvff_cc_layout(void *ccv) {
    AVCodecContext *cc = (AVCodecContext *)ccv;
    if (cc->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) return (int64_t)cc->ch_layout.u.mask;
    return 0;
}
int64_t atvff_default_layout(int ch) {
    AVChannelLayout l; av_channel_layout_default(&l, ch > 0 ? ch : 2);
    int64_t m = l.order == AV_CHANNEL_ORDER_NATIVE ? (int64_t)l.u.mask : AV_CH_LAYOUT_STEREO;
    av_channel_layout_uninit(&l);
    return m;
}
void *atvff_swr_alloc(void *s, int64_t out_lay, int out_fmt, int out_rate, int64_t in_lay, int in_fmt, int in_rate, int lo, void *lc) {
    (void)s; (void)lo; (void)lc;
    AVChannelLayout ol, il;
    if (av_channel_layout_from_mask(&ol, (uint64_t)out_lay) < 0) av_channel_layout_default(&ol, 2);
    if (av_channel_layout_from_mask(&il, (uint64_t)in_lay) < 0) av_channel_layout_default(&il, 2);
    SwrContext *sw = NULL;
    if (swr_alloc_set_opts2(&sw, &ol, out_fmt, out_rate, &il, in_fmt, in_rate, 0, NULL) < 0) sw = NULL;
    av_channel_layout_uninit(&ol); av_channel_layout_uninit(&il);
    return sw;
}
