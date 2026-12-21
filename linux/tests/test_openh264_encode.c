/* Encodes synthetic XRGB frames with the OpenH264 fallback and checks that an
 * IDR with SPS/PPS comes out first. Prints the average encode time.
 * Skipped (exit 77) when the library cannot be loaded. */
#include "tr_encoder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void *tr_openh264_create(const tr_encoder_cfg_t *cfg, tr_packet_cb on_pkt, void *userdata);
extern int tr_openh264_encode(void *ctx, const tr_frame_t *frame, bool force_idr);
extern void tr_openh264_destroy(void *ctx);
extern bool tr_openh264_probe(bool *has_h264, bool *has_hevc);

typedef struct { int pkts; int keys; size_t bytes; double ms; bool first_has_sps; } stats_t;

static void on_pkt(const tr_encoded_pkt_t *p, void *ud) {
    stats_t *s = (stats_t *)ud;
    if (s->pkts == 0) {
        for (size_t i = 0; i + 4 < p->size; i++) {
            if (p->data[i] == 0 && p->data[i + 1] == 0 && p->data[i + 2] == 1 && (p->data[i + 3] & 0x1f) == 7) {
                s->first_has_sps = true;
                break;
            }
        }
    }
    s->pkts++;
    s->keys += p->is_keyframe;
    s->bytes += p->size;
    s->ms += p->encode_ms;
}

int main(int argc, char **argv) {
    uint32_t w = argc > 2 ? (uint32_t)atoi(argv[1]) : 1280, h = argc > 2 ? (uint32_t)atoi(argv[2]) : 720;
    int frames = argc > 3 ? atoi(argv[3]) : 30;
    if (!tr_openh264_probe(NULL, NULL)) {
        printf("openh264 not available; skipped\n");
        return 77;
    }
    tr_encoder_cfg_t cfg = {.codec = TR_CODEC_H264, .width = w, .height = h, .fps = 60, .bitrate_bps = 8000000};
    stats_t st = {0};
    void *enc = tr_openh264_create(&cfg, on_pkt, &st);
    if (!enc) { fprintf(stderr, "create failed\n"); return 1; }
    uint8_t *buf = malloc((size_t)w * h * 4);
    for (int f = 0; f < frames; f++) {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                uint8_t *p = buf + ((size_t)y * w + x) * 4;
                p[0] = (uint8_t)(x + f * 4); p[1] = (uint8_t)(y * 2); p[2] = (uint8_t)((x ^ y) + f); p[3] = 255;
            }
        tr_frame_t fr = {.width = w, .height = h, .stride = w * 4, .drm_format = 0x34325258u,
                         .dmabuf_fd = -1, .shm_data = buf, .shm_size = (size_t)w * h * 4,
                         .pts_us = (int64_t)(f + 1) * 33334};
        if (tr_openh264_encode(enc, &fr, false) != 0) { fprintf(stderr, "encode failed\n"); return 1; }
    }
    tr_openh264_destroy(enc);
    free(buf);
    printf("%ux%u: %d packets, %d key, %zu bytes, %.2f ms/frame avg\n",
           w, h, st.pkts, st.keys, st.bytes, st.pkts ? st.ms / st.pkts : 0.0);
    if (st.pkts == 0 || st.keys < 1 || !st.first_has_sps) { fprintf(stderr, "bad output\n"); return 1; }
    return 0;
}
