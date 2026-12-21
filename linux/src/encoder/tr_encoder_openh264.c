/*
 * Software H.264 fallback encoder (Cisco OpenH264, BSD-2-Clause).
 *
 * Used when neither NVENC nor VA-API can open an encoder, for example in a VM
 * with only an emulated VGA adapter. Like the hardware backends, the library
 * is loaded at run time with dlopen, so the host binary has no link-time
 * dependency on it: the header is only needed at build time, and the soname
 * the header belongs to is passed in by CMake (TR_OPENH264_SONAME).
 *
 * Settings aim at low latency for screen content: SCREEN_CONTENT_REAL_TIME,
 * Constrained Baseline (CAVLC, one reference frame, no B frames), bitrate
 * rate control with frame skipping, slice threads, and IDR only on request.
 * Frames come in as XRGB8888 / ARGB8888 shared memory and are converted to
 * BT.709 limited-range I420 here (the VUI says so, so browsers show the right
 * colors).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_encoder.h"

#include <wels/codec_api.h>
#include <wels/codec_ver.h>

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef TR_OPENH264_SONAME
#define TR_OPENH264_SONAME "libopenh264.so"
#endif

#define TR_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define TR_DRM_FORMAT_XRGB8888 TR_FOURCC('X', 'R', '2', '4')
#define TR_DRM_FORMAT_ARGB8888 TR_FOURCC('A', 'R', '2', '4')

typedef int (*pfn_create_t)(ISVCEncoder **);
typedef void (*pfn_destroy_t)(ISVCEncoder *);
typedef OpenH264Version (*pfn_version_t)(void);

typedef struct {
    void *handle;
    pfn_create_t create;
    pfn_destroy_t destroy;
    pfn_version_t version;
} oh264_lib_t;

static pthread_once_t g_lib_once = PTHREAD_ONCE_INIT;
static oh264_lib_t g_lib;
static bool g_lib_ok;

static void lib_load_once(void) {
    if (getenv("TAILREMOTE_NO_SOFTWARE_ENCODER")) return;
    const char *names[] = {TR_OPENH264_SONAME, NULL};
    for (int i = 0; names[i]; i++) {
        g_lib.handle = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
        if (g_lib.handle) break;
    }
    if (!g_lib.handle) return;
    g_lib.create = (pfn_create_t)dlsym(g_lib.handle, "WelsCreateSVCEncoder");
    g_lib.destroy = (pfn_destroy_t)dlsym(g_lib.handle, "WelsDestroySVCEncoder");
    g_lib.version = (pfn_version_t)dlsym(g_lib.handle, "WelsGetCodecVersion");
    if (!g_lib.create || !g_lib.destroy || !g_lib.version) {
        dlclose(g_lib.handle);
        memset(&g_lib, 0, sizeof(g_lib));
        return;
    }
    /* SEncParamExt changes between releases: only trust the series we were built against. */
    OpenH264Version v = g_lib.version();
    if (v.uMajor != OPENH264_MAJOR || v.uMinor != OPENH264_MINOR) {
        fprintf(stderr, "[openh264] library %u.%u does not match build headers %d.%d; disabled\n",
                v.uMajor, v.uMinor, OPENH264_MAJOR, OPENH264_MINOR);
        dlclose(g_lib.handle);
        memset(&g_lib, 0, sizeof(g_lib));
        return;
    }
    g_lib_ok = true;
}

static bool lib_load(void) {
    pthread_once(&g_lib_once, lib_load_once);
    return g_lib_ok;
}

typedef struct {
    ISVCEncoder *enc;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t bitrate_bps;
    uint8_t *i420;
    size_t i420_size;
    uint8_t *out;
    size_t out_cap;
    tr_packet_cb on_pkt;
    void *userdata;
    bool need_idr;
    int64_t last_pts_us;
    int64_t min_interval_us;
} oh264_ctx_t;

static double mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* BT.709 limited range, 8-bit fixed point. */
static inline uint8_t rgb_to_y(int r, int g, int b) {
    return (uint8_t)(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16);
}
static inline uint8_t rgb_to_u(int r, int g, int b) {
    return (uint8_t)(((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128);
}
static inline uint8_t rgb_to_v(int r, int g, int b) {
    return (uint8_t)(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128);
}

/*
 * XRGB/ARGB little endian (bytes B,G,R,X) to I420, with nearest-neighbour
 * scaling when the encode size differs from the captured size. Chroma is the
 * average of the 2x2 block.
 */
static void rgb32_to_i420(const uint8_t *src, uint32_t src_stride, uint32_t src_w, uint32_t src_h,
                          uint8_t *dst, uint32_t w, uint32_t h) {
    uint8_t *yp = dst;
    uint8_t *up = dst + (size_t)w * h;
    uint8_t *vp = up + (size_t)(w / 2) * (h / 2);
    const bool same = (src_w == w && src_h == h);
    uint32_t *xmap = NULL;
    uint32_t xmap_stack[4096];
    if (!same) {
        xmap = w <= 4096 ? xmap_stack : (uint32_t *)malloc(sizeof(uint32_t) * w);
        if (!xmap) return;
        for (uint32_t x = 0; x < w; x++) xmap[x] = (uint32_t)(((uint64_t)x * src_w) / w) * 4u;
    }
    for (uint32_t y = 0; y < h; y += 2) {
        uint32_t sy0 = same ? y : (uint32_t)(((uint64_t)y * src_h) / h);
        uint32_t sy1 = same ? y + 1 : (uint32_t)(((uint64_t)(y + 1) * src_h) / h);
        if (sy1 >= src_h) sy1 = src_h - 1;
        const uint8_t *r0 = src + (size_t)sy0 * src_stride;
        const uint8_t *r1 = src + (size_t)sy1 * src_stride;
        uint8_t *y0 = yp + (size_t)y * w;
        uint8_t *y1 = y0 + w;
        uint8_t *uo = up + (size_t)(y / 2) * (w / 2);
        uint8_t *vo = vp + (size_t)(y / 2) * (w / 2);
        for (uint32_t x = 0; x < w; x += 2) {
            const uint8_t *p00, *p01, *p10, *p11;
            if (same) {
                p00 = r0 + x * 4u; p01 = p00 + 4; p10 = r1 + x * 4u; p11 = p10 + 4;
            } else {
                p00 = r0 + xmap[x]; p01 = r0 + xmap[x + 1]; p10 = r1 + xmap[x]; p11 = r1 + xmap[x + 1];
            }
            y0[x]     = rgb_to_y(p00[2], p00[1], p00[0]);
            y0[x + 1] = rgb_to_y(p01[2], p01[1], p01[0]);
            y1[x]     = rgb_to_y(p10[2], p10[1], p10[0]);
            y1[x + 1] = rgb_to_y(p11[2], p11[1], p11[0]);
            int r = (p00[2] + p01[2] + p10[2] + p11[2] + 2) >> 2;
            int g = (p00[1] + p01[1] + p10[1] + p11[1] + 2) >> 2;
            int b = (p00[0] + p01[0] + p10[0] + p11[0] + 2) >> 2;
            uo[x / 2] = rgb_to_u(r, g, b);
            vo[x / 2] = rgb_to_v(r, g, b);
        }
    }
    if (xmap && xmap != xmap_stack) free(xmap);
}

static int thread_count(uint32_t w, uint32_t h) {
    const char *env = getenv("TAILREMOTE_OPENH264_THREADS");
    long n = env ? strtol(env, NULL, 10) : 0;
    if (n <= 0) {
        n = sysconf(_SC_NPROCESSORS_ONLN);
        if (n > 1) n -= 1; /* leave a core for capture, conversion and the network */
        long by_size = ((long)w * (long)h) / (640L * 360L);
        if (by_size < 1) by_size = 1;
        if (n > by_size) n = by_size;
    }
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    return (int)n;
}

void tr_openh264_destroy(void *ctx);

void *tr_openh264_create(const tr_encoder_cfg_t *cfg, tr_packet_cb on_pkt, void *userdata) {
    if (!cfg || !on_pkt || cfg->codec != TR_CODEC_H264) return NULL;
    if (!lib_load()) return NULL;

    oh264_ctx_t *c = (oh264_ctx_t *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->width = cfg->width & ~1u;
    c->height = cfg->height & ~1u;
    /* Software encoding costs CPU on every frame: cap the rate (default 30 fps,
     * TAILREMOTE_OPENH264_FPS to change). The capture's settle frames still
     * bring the last picture of a burst. */
    const char *fps_env = getenv("TAILREMOTE_OPENH264_FPS");
    long max_fps = fps_env ? strtol(fps_env, NULL, 10) : 30;
    if (max_fps < 5 || max_fps > 60) max_fps = 30;
    c->fps = cfg->fps > 0 ? cfg->fps : 30u;
    if (c->fps > (uint32_t)max_fps) c->fps = (uint32_t)max_fps;
    c->min_interval_us = 1000000LL / c->fps * 9 / 10;
    c->bitrate_bps = cfg->bitrate_bps > 0 ? cfg->bitrate_bps : 6000000u;
    c->on_pkt = on_pkt;
    c->userdata = userdata;
    c->need_idr = true;
    if (c->width < 16 || c->height < 16) {
        free(c);
        return NULL;
    }

    if (g_lib.create(&c->enc) != 0 || !c->enc) {
        free(c);
        return NULL;
    }

    SEncParamExt p;
    memset(&p, 0, sizeof(p));
    (*c->enc)->GetDefaultParams(c->enc, &p);
    int threads = thread_count(c->width, c->height);
    p.iUsageType = SCREEN_CONTENT_REAL_TIME;
    p.iPicWidth = (int)c->width;
    p.iPicHeight = (int)c->height;
    p.iTargetBitrate = (int)c->bitrate_bps;
    p.iMaxBitrate = (int)c->bitrate_bps;
    p.iRCMode = RC_BITRATE_MODE;
    p.fMaxFrameRate = (float)c->fps;
    p.iTemporalLayerNum = 1;
    p.iSpatialLayerNum = 1;
    p.iComplexityMode = LOW_COMPLEXITY;
    p.uiIntraPeriod = 0; /* IDR only when the viewer asks (PLI) or on start */
    p.iNumRefFrame = 1;
    p.eSpsPpsIdStrategy = CONSTANT_ID;
    p.bPrefixNalAddingCtrl = false;
    p.bEnableSSEI = false;
    p.bSimulcastAVC = false;
    p.iPaddingFlag = 0;
    p.iEntropyCodingModeFlag = 0; /* CAVLC: Constrained Baseline */
    p.bEnableFrameSkip = true;
    p.iMaxQp = 42;
    p.iMinQp = 16;
    p.bEnableLongTermReference = false;
    p.iMultipleThreadIdc = (unsigned short)threads;
    p.bUseLoadBalancing = false;
    p.iLoopFilterDisableIdc = 0;
    p.bEnableDenoise = false;
    p.bEnableBackgroundDetection = true;
    p.bEnableAdaptiveQuant = true;
    p.bEnableFrameCroppingFlag = true;
    p.bEnableSceneChangeDetect = true;
    p.bFixRCOverShoot = true;

    SSpatialLayerConfig *l = &p.sSpatialLayers[0];
    l->iVideoWidth = (int)c->width;
    l->iVideoHeight = (int)c->height;
    l->fFrameRate = (float)c->fps;
    l->iSpatialBitrate = (int)c->bitrate_bps;
    l->iMaxSpatialBitrate = (int)c->bitrate_bps;
    l->uiProfileIdc = PRO_BASELINE;
    l->uiLevelIdc = LEVEL_UNKNOWN;
    l->sSliceArgument.uiSliceMode = threads > 1 ? SM_FIXEDSLCNUM_SLICE : SM_SINGLE_SLICE;
    l->sSliceArgument.uiSliceNum = threads > 1 ? (unsigned int)threads : 1u;
    l->bVideoSignalTypePresent = true;
    l->uiVideoFormat = VF_UNDEF;
    l->bFullRange = false;
    l->bColorDescriptionPresent = true;
    l->uiColorPrimaries = CP_BT709;
    l->uiTransferCharacteristics = TRC_BT709;
    l->uiColorMatrix = CM_BT709;

    int log_level = WELS_LOG_ERROR;
    (*c->enc)->SetOption(c->enc, ENCODER_OPTION_TRACE_LEVEL, &log_level);
    if ((*c->enc)->InitializeExt(c->enc, &p) != cmResultSuccess) {
        fprintf(stderr, "[openh264] InitializeExt %ux%u failed\n", c->width, c->height);
        tr_openh264_destroy(c);
        return NULL;
    }
    int fmt = videoFormatI420;
    (*c->enc)->SetOption(c->enc, ENCODER_OPTION_DATAFORMAT, &fmt);

    c->i420_size = (size_t)c->width * c->height * 3u / 2u;
    c->i420 = (uint8_t *)malloc(c->i420_size);
    if (!c->i420) {
        tr_openh264_destroy(c);
        return NULL;
    }
    fprintf(stderr, "[openh264] %ux%u @%u fps, %u kbps, %d thread(s)\n",
            c->width, c->height, c->fps, c->bitrate_bps / 1000u, threads);
    return c;
}

int tr_openh264_encode(void *ctx, const tr_frame_t *frame, bool force_idr) {
    oh264_ctx_t *c = (oh264_ctx_t *)ctx;
    if (!c || !c->enc || !frame) return -1;
    if (frame->is_dmabuf || !frame->shm_data) return -1; /* host falls back to shm capture */
    if (frame->drm_format != TR_DRM_FORMAT_XRGB8888 && frame->drm_format != TR_DRM_FORMAT_ARGB8888)
        return -1;
    uint32_t stride = frame->stride ? frame->stride : frame->width * 4u;
    if (frame->shm_size < (size_t)stride * frame->height) return -1;

    if (!force_idr && !c->need_idr && c->last_pts_us &&
        frame->pts_us - c->last_pts_us < c->min_interval_us) {
        return 0; /* over the frame rate cap: drop */
    }
    c->last_pts_us = frame->pts_us;

    double t0 = mono_ms();
    rgb32_to_i420(frame->shm_data, stride, frame->width, frame->height, c->i420, c->width, c->height);

    if (force_idr || c->need_idr) {
        (*c->enc)->ForceIntraFrame(c->enc, true);
        c->need_idr = false;
    }

    SSourcePicture pic;
    memset(&pic, 0, sizeof(pic));
    pic.iColorFormat = videoFormatI420;
    pic.iPicWidth = (int)c->width;
    pic.iPicHeight = (int)c->height;
    pic.iStride[0] = (int)c->width;
    pic.iStride[1] = pic.iStride[2] = (int)(c->width / 2);
    pic.pData[0] = c->i420;
    pic.pData[1] = c->i420 + (size_t)c->width * c->height;
    pic.pData[2] = pic.pData[1] + (size_t)(c->width / 2) * (c->height / 2);
    pic.uiTimeStamp = (long long)(frame->pts_us / 1000);

    SFrameBSInfo info;
    memset(&info, 0, sizeof(info));
    if ((*c->enc)->EncodeFrame(c->enc, &pic, &info) != cmResultSuccess) return -1;
    if (info.eFrameType == videoFrameTypeSkip || info.eFrameType == videoFrameTypeInvalid) return 0;

    size_t total = 0;
    for (int i = 0; i < info.iLayerNum; i++) {
        const SLayerBSInfo *li = &info.sLayerInfo[i];
        for (int n = 0; n < li->iNalCount; n++) total += (size_t)li->pNalLengthInByte[n];
    }
    if (total == 0) return 0;
    if (total > c->out_cap) {
        uint8_t *nb = (uint8_t *)realloc(c->out, total);
        if (!nb) return -1;
        c->out = nb;
        c->out_cap = total;
    }
    size_t off = 0;
    for (int i = 0; i < info.iLayerNum; i++) {
        const SLayerBSInfo *li = &info.sLayerInfo[i];
        size_t len = 0;
        for (int n = 0; n < li->iNalCount; n++) len += (size_t)li->pNalLengthInByte[n];
        memcpy(c->out + off, li->pBsBuf, len);
        off += len;
    }

    tr_encoded_pkt_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = c->out;
    pkt.size = off;
    pkt.pts_us = frame->pts_us;
    pkt.is_keyframe = info.eFrameType == videoFrameTypeIDR || info.eFrameType == videoFrameTypeI;
    pkt.encode_ms = mono_ms() - t0;
    c->on_pkt(&pkt, c->userdata);
    return 0;
}

int tr_openh264_set_bitrate(void *ctx, uint32_t bitrate_bps) {
    oh264_ctx_t *c = (oh264_ctx_t *)ctx;
    if (!c || !c->enc || bitrate_bps == 0) return -1;
    if (bitrate_bps == c->bitrate_bps) return 0;
    SBitrateInfo max = {SPATIAL_LAYER_ALL, (int)bitrate_bps};
    SBitrateInfo br = {SPATIAL_LAYER_ALL, (int)bitrate_bps};
    /* Raise the ceiling before the target and lower it after, so target <= max always holds. */
    if (bitrate_bps > c->bitrate_bps) {
        (*c->enc)->SetOption(c->enc, ENCODER_OPTION_MAX_BITRATE, &max);
        (*c->enc)->SetOption(c->enc, ENCODER_OPTION_BITRATE, &br);
    } else {
        (*c->enc)->SetOption(c->enc, ENCODER_OPTION_BITRATE, &br);
        (*c->enc)->SetOption(c->enc, ENCODER_OPTION_MAX_BITRATE, &max);
    }
    c->bitrate_bps = bitrate_bps;
    return 0;
}

const char *tr_openh264_backend_name(const void *ctx) {
    (void)ctx;
    return "openh264_h264";
}

void tr_openh264_destroy(void *ctx) {
    oh264_ctx_t *c = (oh264_ctx_t *)ctx;
    if (!c) return;
    if (c->enc) {
        (*c->enc)->Uninitialize(c->enc);
        g_lib.destroy(c->enc);
    }
    free(c->i420);
    free(c->out);
    free(c);
}

bool tr_openh264_supports_hevc(void) {
    return false;
}

bool tr_openh264_probe(bool *has_h264, bool *has_hevc) {
    bool ok = lib_load();
    if (has_h264) *has_h264 = ok;
    if (has_hevc) *has_hevc = false;
    return ok;
}
