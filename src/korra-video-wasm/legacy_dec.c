/* Minimal LGPL FFmpeg libavcodec wrapper compiled to standalone WASM
 * for decoding legacy browser-unsupported video codecs (MPEG-4 Part 2 / XviD / DivX,
 * MPEG-1/2, H.263, MJPEG) directly inside the user's browser with 0% WD CPU. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>
#include <libavutil/pixfmt.h>

typedef struct {
    AVCodecContext *ctx;
    AVPacket       *pkt;
    AVFrame        *frm;
    int             has_frame;
    int             last_pts_ms;
} ld_state_t;

static ld_state_t g_ld;

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define LD_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define LD_EXPORT
#endif

LD_EXPORT void *ld_alloc(uint32_t size) {
    if (!size || size > 64u * 1024u * 1024u) return NULL;
    return malloc(size);
}

LD_EXPORT void ld_free(void *ptr) {
    free(ptr);
}

LD_EXPORT void ld_close(void) {
    if (g_ld.frm) { av_frame_free(&g_ld.frm); g_ld.frm = NULL; }
    if (g_ld.pkt) { av_packet_free(&g_ld.pkt); g_ld.pkt = NULL; }
    if (g_ld.ctx) { avcodec_free_context(&g_ld.ctx); g_ld.ctx = NULL; }
    g_ld.has_frame = 0;
    g_ld.last_pts_ms = 0;
}

static enum AVCodecID ld_map_codec(int codec_id) {
    switch (codec_id) {
        case 1: return AV_CODEC_ID_MPEG4;
        case 2: return AV_CODEC_ID_MPEG2VIDEO;
        case 3: return AV_CODEC_ID_MPEG1VIDEO;
#ifdef CONFIG_H263_DECODER
        case 4: return AV_CODEC_ID_H263;
#endif
#ifdef CONFIG_MJPEG_DECODER
        case 5: return AV_CODEC_ID_MJPEG;
#endif
#ifdef CONFIG_VC1_DECODER
        case 6: return AV_CODEC_ID_VC1;
#endif
#ifdef CONFIG_WMV3_DECODER
        case 7: return AV_CODEC_ID_WMV3;
#endif
        default: return AV_CODEC_ID_NONE;
    }
}

LD_EXPORT int ld_open(int codec_id, int width, int height, const uint8_t *extra, int extra_len) {
    ld_close();
    enum AVCodecID id = ld_map_codec(codec_id);
    if (id == AV_CODEC_ID_NONE) return -1;
    const AVCodec *codec = avcodec_find_decoder(id);
    if (!codec) return -2;

    g_ld.ctx = avcodec_alloc_context3(codec);
    if (!g_ld.ctx) return -3;
    g_ld.ctx->width = width > 0 ? width : 0;
    g_ld.ctx->height = height > 0 ? height : 0;
    g_ld.ctx->thread_count = 1;
    g_ld.ctx->err_recognition = 0;
    g_ld.ctx->skip_loop_filter = AVDISCARD_NONE;

    if (extra && extra_len > 0 && extra_len < 1024 * 1024) {
        uint8_t *eb = av_mallocz((size_t)extra_len + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!eb) { ld_close(); return -4; }
        memcpy(eb, extra, (size_t)extra_len);
        g_ld.ctx->extradata = eb;
        g_ld.ctx->extradata_size = extra_len;
    }

    if (avcodec_open2(g_ld.ctx, codec, NULL) < 0) {
        ld_close();
        return -5;
    }
    g_ld.pkt = av_packet_alloc();
    g_ld.frm = av_frame_alloc();
    if (!g_ld.pkt || !g_ld.frm) {
        ld_close();
        return -6;
    }
    return 0;
}

/* Returns: 1 if a decoded frame is ready (read via ld_plane_* / ld_pts_ms),
 *          0 if more packets are needed, <0 on error. */
LD_EXPORT int ld_decode(const uint8_t *data, int len, double pts_ms) {
    if (!g_ld.ctx || !g_ld.pkt || !g_ld.frm) return -1;
    g_ld.has_frame = 0;
    av_packet_unref(g_ld.pkt);
    if (data && len > 0) {
        if (av_new_packet(g_ld.pkt, len) < 0) return -2;
        memcpy(g_ld.pkt->data, data, (size_t)len);
        g_ld.pkt->pts = (int64_t)pts_ms;
        g_ld.pkt->dts = (int64_t)pts_ms;
        if (avcodec_send_packet(g_ld.ctx, g_ld.pkt) < 0) {
            /* Ignore transient corrupt frame errors and still try receiving */
        }
        av_packet_unref(g_ld.pkt);
    }
    int r = avcodec_receive_frame(g_ld.ctx, g_ld.frm);
    if (r == 0) {
        g_ld.has_frame = 1;
        int64_t p = g_ld.frm->best_effort_timestamp;
        if (p == AV_NOPTS_VALUE) p = g_ld.frm->pts;
        if (p != AV_NOPTS_VALUE) g_ld.last_pts_ms = (int)p;
        return 1;
    }
    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return 0;
    return -3;
}

LD_EXPORT int ld_receive_next(void) {
    if (!g_ld.ctx || !g_ld.frm) return -1;
    g_ld.has_frame = 0;
    int r = avcodec_receive_frame(g_ld.ctx, g_ld.frm);
    if (r == 0) {
        g_ld.has_frame = 1;
        int64_t p = g_ld.frm->best_effort_timestamp;
        if (p == AV_NOPTS_VALUE) p = g_ld.frm->pts;
        if (p != AV_NOPTS_VALUE) g_ld.last_pts_ms = (int)p;
        return 1;
    }
    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return 0;
    return -2;
}

LD_EXPORT int ld_drain(void) {
    if (!g_ld.ctx || !g_ld.frm) return -1;
    (void)avcodec_send_packet(g_ld.ctx, NULL);
    return ld_receive_next();
}

LD_EXPORT void ld_flush(void) {
    if (g_ld.ctx) avcodec_flush_buffers(g_ld.ctx);
    g_ld.has_frame = 0;
}

LD_EXPORT int ld_width(void)    { return g_ld.has_frame ? g_ld.frm->width : 0; }
LD_EXPORT int ld_height(void)   { return g_ld.has_frame ? g_ld.frm->height : 0; }
LD_EXPORT int ld_pts_ms(void)   { return g_ld.last_pts_ms; }
LD_EXPORT int ld_stride_y(void) { return g_ld.has_frame ? g_ld.frm->linesize[0] : 0; }
LD_EXPORT int ld_stride_u(void) { return g_ld.has_frame ? g_ld.frm->linesize[1] : 0; }
LD_EXPORT int ld_stride_v(void) { return g_ld.has_frame ? g_ld.frm->linesize[2] : 0; }
LD_EXPORT const uint8_t *ld_plane_y(void) { return g_ld.has_frame ? g_ld.frm->data[0] : NULL; }
LD_EXPORT const uint8_t *ld_plane_u(void) { return g_ld.has_frame ? g_ld.frm->data[1] : NULL; }
LD_EXPORT const uint8_t *ld_plane_v(void) { return g_ld.has_frame ? g_ld.frm->data[2] : NULL; }

LD_EXPORT int ld_pix_fmt(void) {
    if (!g_ld.has_frame) return -1;
    switch (g_ld.frm->format) {
        case AV_PIX_FMT_YUV420P:
        case AV_PIX_FMT_YUVJ420P:
            return 0;
        case AV_PIX_FMT_YUV422P:
        case AV_PIX_FMT_YUVJ422P:
            return 1;
        case AV_PIX_FMT_YUV444P:
        case AV_PIX_FMT_YUVJ444P:
            return 2;
        default:
            return -1;
    }
}
