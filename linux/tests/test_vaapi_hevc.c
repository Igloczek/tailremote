/*
 * Optional hardware regression test for Intel iHD and other VA-API encoders.
 * From linux/ on a machine with a writable HEVC render node:
 *   cc -O2 -Iinclude tests/test_vaapi_hevc.c src/encoder/tr_encoder_vaapi.c \
 *      src/encoder/tr_vaapi_*.c -ldl -lm -pthread -o /tmp/test_vaapi_hevc
 *   /tmp/test_vaapi_hevc > /tmp/test.hevc
 *   ffprobe -v error -count_frames -show_entries stream=width,height,nb_read_frames /tmp/test.hevc
 * Expect 10 frames at 1920x1200. The height is not a multiple of 32 or 64.
 */
#include "tr_encoder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void *tr_vaapi_create(const tr_encoder_cfg_t *, tr_packet_cb, void *);
extern int tr_vaapi_encode(void *, const tr_frame_t *, bool);
extern void tr_vaapi_destroy(void *);

static void write_packet(const tr_encoded_pkt_t *pkt, void *userdata) {
    unsigned *count = userdata;
    if (pkt->size && fwrite(pkt->data, 1, pkt->size, stdout) == pkt->size) {
        (*count)++;
    }
}

int main(void) {
    const tr_encoder_cfg_t cfg = {
        .codec = TR_CODEC_HEVC, .width = 1920, .height = 1200,
        .fps = 60, .bitrate_bps = 8000000,
    };
    unsigned count = 0;
    void *enc = tr_vaapi_create(&cfg, write_packet, &count);
    if (!enc) {
        fprintf(stderr, "HEVC VA-API encoder unavailable\n");
        return 77;
    }

    static uint8_t pixels[1200][1920 * 4];
    tr_frame_t frame = {
        .width = cfg.width, .height = cfg.height, .stride = sizeof(pixels[0]),
        .drm_format = 0x34325258U, /* DRM_FORMAT_XRGB8888 */
        .shm_data = &pixels[0][0], .shm_size = sizeof(pixels),
    };
    for (unsigned i = 0; i < 10; ++i) {
        memset(pixels[i * 100], 0xff, sizeof(pixels[0]));
        frame.pts_us = (int64_t)i * 1000000 / cfg.fps;
        if (tr_vaapi_encode(enc, &frame, i % 5 == 0) != 0) break;
    }
    tr_vaapi_destroy(enc);
    return count == 10 && fflush(stdout) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
