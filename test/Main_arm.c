#define _POSIX_C_SOURCE 200809L

/* ARM 平台：只链接 librkaudio_nnhowling2.so（2ms+16ms+多线程封装在库内）。
   外部接口与旧 NNHowling 一致：rkaudio_howling_init / rkaudio_howling_short。 */
#include "rkaudio_howling_interface.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double elapsed_ms(const struct timespec *b, const struct timespec *e) {
    return (e->tv_sec - b->tv_sec) * 1000.0
         + (e->tv_nsec - b->tv_nsec) / 1000000.0;
}

int main(int argc, char **argv) {
    int channels = 1, ref_chan = 0, ref_pos = 1;
    char *license_path = NULL;
    int src_chan, frame_in, frame_out;
    int16_t *in = NULL, *out = NULL;
    void *st = NULL;
    RKHowlingParam *param = NULL;
    FILE *fp_in = NULL, *fp_out = NULL;
    struct timespec t0, t1;
    uint64_t calls = 0;
    double max_call_ms = 0.0;

    if (argc < 4 || argc > 8) {
        fprintf(stderr, "usage: %s INPUT.pcm OUTPUT.pcm CONFIG.json "
                        "[channels=1] [ref_chan=0] [ref_pos=1] [license_path]\n", argv[0]);
        return 2;
    }
    if (argc >= 5) channels = atoi(argv[4]);
    if (argc >= 6) ref_chan = atoi(argv[5]);
    if (argc >= 7) ref_pos = atoi(argv[6]);
    if (argc >= 8) license_path = argv[7];
    if (channels < 1 || ref_chan < 0 || ref_chan >= channels ||
        (ref_pos != 0 && ref_pos != 1)) {
        fprintf(stderr, "invalid channel config\n");
        return 2;
    }
    src_chan = channels - ref_chan;
    frame_in = RKAUDIO_NNHOWLING_2MS_SAMPLES * channels;
    frame_out = RKAUDIO_NNHOWLING_2MS_SAMPLES * src_chan;

    /* 与旧 NNHowling 一致：calloc param + uri + ref_pos + ref_chan，init 内部起线程 */
    param = (RKHowlingParam *)calloc(1, sizeof(RKHowlingParam));
    if (!param) return 3;
    param->uri = argv[3];
    param->ref_pos = (float)ref_pos;
    /* 设置授权文件路径；为 NULL 时使用库内默认路径 */
    if (license_path) {
        rkaudio_howling_param_license_path_set(param, license_path);
    }
    st = rkaudio_howling_init(48000, 16, src_chan, ref_chan, param);
    if (!st) { fprintf(stderr, "init failed\n"); return 3; }

    in = (int16_t *)malloc((size_t)frame_in * sizeof(int16_t));
    out = (int16_t *)malloc((size_t)frame_out * sizeof(int16_t));
    fp_in = fopen(argv[1], "rb");
    fp_out = fopen(argv[2], "wb");
    if (!in || !out || !fp_in || !fp_out) { perror("open"); return 4; }

    clock_gettime(CLOCK_MONOTONIC, &t0);
    while (fread(in, sizeof(int16_t), (size_t)frame_in, fp_in)
           == (size_t)frame_in) {
        struct timespec b, e;
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (rkaudio_howling_short(st, in, out, frame_in) <= 0) {
            fprintf(stderr, "short failed\n");
            return 5;
        }
        clock_gettime(CLOCK_MONOTONIC, &e);
        {
            double dt = (e.tv_sec - b.tv_sec) * 1000.0 +
                        (e.tv_nsec - b.tv_nsec) / 1000000.0;
            if (dt > max_call_ms) max_call_ms = dt;
        }
        fwrite(out, sizeof(int16_t), (size_t)frame_out, fp_out);
        ++calls;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    printf("2ms_calls=%llu src_chan=%d audio_ms=%.1f total_ms=%.3f "
           "max_call_ms=%.3f\n",
           (unsigned long long)calls, src_chan, calls * 2.0,
           elapsed_ms(&t0, &t1), max_call_ms);

    rkaudio_howling_destory(st);
    rkaudio_howling_param_destory(param);
    free(in); free(out);
    fclose(fp_in); fclose(fp_out);
    return 0;
}
