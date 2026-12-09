#define _POSIX_C_SOURCE 200809L

/* 平铺 include：需要哪个头就 include 哪个，不靠传递包含。
   RKAUDIO_NNHOWLING_2MS_SAMPLES 由 interface.h 提供，无需 2ms 角色头。 */
#include "rkaudio_howling_interface.h"
#include "rkaudio_nnhowling16ms.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* 每通道：16ms 网络 + 16ms 长块凑帧（Main 侧数据流）。
   长帧接口是 16ms 节拍：Main 每 2ms 把本源通道帧累积进 block，满 768
   跑一次网络，结果就绪立即提交——实时流，无任何模拟延迟。 */
typedef struct ChannelState {
    int16_t block[RKAUDIO_NNHOWLING_16MS_SAMPLES];
    int phase;                 /* 0..7，已累积 2ms 帧数 */
    int in_channel;            /* 本通道对应的输入交织通道号 */
    rkaudio_nnhowling16ms_t *network;
} ChannelState;

/* 2ms 结构体：单个多通道 interface 实例（内部做源/参考抽取，2ms 节拍）。 */
typedef struct ShortState {
    void *stream;
    void *stream_param;
} ShortState;

typedef struct Pipeline {
    ChannelState *channels;   /* [source_channels] */
    ShortState   short2;
    int          channel_count;
} Pipeline;

static void usage(const char *program) {
    fprintf(stderr,
            "usage: %s INPUT.pcm OUTPUT.pcm CONFIG.json [channels=1] "
            "[ref_chan=0] [ref_pos=1] [license_path]\n"
            "  fixed format: 48000 Hz, signed 16-bit little-endian, interleaved\n"
            "  CONFIG.json: howling_configs (nn_mask.model_path, etc.)\n"
            "  channels:  total input channels\n"
            "  ref_chan:  reference channel count (source = channels - ref_chan)\n"
            "  ref_pos:   layout, 1=mic-first/ref-last, 0=ref-first/mic-last\n"
            "  license_path: optional auth license file path (NULL=default)\n",
            program);
}

static double elapsed_ms(const struct timespec *begin,
                         const struct timespec *end) {
    return (end->tv_sec - begin->tv_sec) * 1000.0
         + (end->tv_nsec - begin->tv_nsec) / 1000000.0;
}

static void destroy_pipeline(Pipeline *pipe) {
    int i;
    if (!pipe) return;
    if (pipe->channels) {
        for (i = 0; i < pipe->channel_count; ++i) {
            if (pipe->channels[i].network)
                rkaudio_nnhowling16ms_destroy(pipe->channels[i].network);
        }
        free(pipe->channels);
        pipe->channels = NULL;
    }
    if (pipe->short2.stream)
        rkaudio_howling_destory(pipe->short2.stream);
    if (pipe->short2.stream_param)
        rkaudio_howling_param_destory(pipe->short2.stream_param);
}

int main(int argc, char **argv) {
    int channels;
    int source_channels;
    int ref_chan;
    int ref_pos;
    char *license_path = NULL;
    Pipeline pipe;
    FILE *input = NULL;
    FILE *output = NULL;
    int16_t *interleaved_input = NULL;
    int16_t *src_output = NULL;
    size_t input_values;
    size_t src_values;
    uint64_t short_calls = 0;
    uint64_t network_calls = 0;
    double network_ms = 0.0;
    double max_call_ms = 0.0;
    struct timespec total_start;
    struct timespec total_end;
    int status = 0;
    int i;

    memset(&pipe, 0, sizeof(pipe));

    if (argc < 4 || argc > 8) {
        usage(argv[0]);
        return 2;
    }
    channels = argc >= 5 ? atoi(argv[4]) : 1;
    ref_chan = argc >= 6 ? atoi(argv[5]) : 0;
    ref_pos = argc >= 7 ? atoi(argv[6]) : 1;
    license_path = argc >= 8 ? argv[7] : NULL;
    if (channels < 1 || channels > 16 || ref_chan < 0 ||
        ref_chan >= channels || (ref_pos != 0 && ref_pos != 1)) {
        usage(argv[0]);
        return 2;
    }
    /* 源通道数 = 输入总通道数 - 参考通道数。 */
    source_channels = channels - ref_chan;
    if (source_channels < 1) {
        fprintf(stderr, "at least one non-reference channel is required\n");
        return 2;
    }

    input = fopen(argv[1], "rb");
    output = fopen(argv[2], "wb");
    if (!input || !output) {
        perror("open pcm");
        status = 3;
        goto cleanup;
    }

    input_values = RKAUDIO_NNHOWLING_2MS_SAMPLES * (size_t)channels;
    src_values = RKAUDIO_NNHOWLING_2MS_SAMPLES * (size_t)source_channels;
    interleaved_input = (int16_t *)malloc(input_values * sizeof(int16_t));
    src_output = (int16_t *)malloc(src_values * sizeof(int16_t));
    if (!interleaved_input || !src_output) {
        fprintf(stderr, "memory allocation failed\n");
        status = 4;
        goto cleanup;
    }

    /* 2ms 短流：单个多通道 interface 实例。JSON 配置：直接 calloc 空 param，
       只设 uri 和宏值，其余字段全部由库从 CONFIG.json 解析填充。 */
    {
        RKHowlingParam *param =
            (RKHowlingParam *)calloc(1, sizeof(RKHowlingParam));
        if (!param) {
            fprintf(stderr, "memory allocation failed\n");
            status = 4;
            goto cleanup;
        }
        param->uri = argv[3];
        param->ref_pos = (float)ref_pos;
        param->ref_chan = ref_chan;
        /* 设置授权文件路径；为 NULL 时使用库内默认路径 */
        if (license_path) {
            rkaudio_howling_param_license_path_set(param, license_path);
        }
        pipe.short2.stream_param = param;
    }
    pipe.short2.stream = rkaudio_howling_init(
        48000, 16, source_channels, ref_chan, pipe.short2.stream_param);
    if (!pipe.short2.stream) {
        fprintf(stderr, "failed to initialize NNHowling2 short stream\n");
        status = 4;
        goto cleanup;
    }

    /* 每通道：独立 16ms 网络（GRU 状态独立）。 */
    pipe.channel_count = source_channels;
    pipe.channels = (ChannelState *)calloc((size_t)source_channels,
                                           sizeof(*pipe.channels));
    if (!pipe.channels) {
        fprintf(stderr, "memory allocation failed\n");
        status = 4;
        goto cleanup;
    }
    for (i = 0; i < source_channels; ++i) {
        pipe.channels[i].network = rkaudio_nnhowling16ms_create_config(argv[3]);
        if (!pipe.channels[i].network) {
            fprintf(stderr, "failed to create 16ms network for channel %d\n",
                    i);
            status = 4;
            goto cleanup;
        }
        /* 本源通道对应的输入交织通道号（ref_pos=1：ref 在后 → i；
           ref_pos=0：ref 在前 → i + ref_chan）。 */
        pipe.channels[i].in_channel =
            i + (ref_pos == 1 ? 0 : ref_chan);
    }

    clock_gettime(CLOCK_MONOTONIC, &total_start);
    while (fread(interleaved_input, sizeof(int16_t), input_values, input)
           == input_values) {
        int s;

        /* 2ms 实时侧：库内部完成源/参考抽取，Main 只喂原始交织输入。 */
        {
            struct timespec cb, ce;
            clock_gettime(CLOCK_MONOTONIC, &cb);
            if (rkaudio_howling_short(
                    pipe.short2.stream, interleaved_input, src_output,
                    (int)input_values) <= 0) {
                fprintf(stderr, "2ms processing failed\n");
                status = 5;
                goto cleanup;
            }
        if (fwrite(src_output, sizeof(int16_t), src_values, output)
            != src_values) {
            perror("write pcm");
            status = 6;
            goto cleanup;
        }
        ++short_calls;

        /* 每通道：Main 凑帧——每 2ms 把本源通道帧累积进 768 长块，满 16ms
           跑一次网络，结果就绪立即提交（下一个 2ms 块生效）。实时流，无模拟。 */
        for (s = 0; s < source_channels; ++s) {
            ChannelState *cs = &pipe.channels[s];
            float mask[RKAUDIO_NNHOWLING_MASK_BINS];
            struct timespec begin;
            struct timespec end;
            for (i = 0; i < RKAUDIO_NNHOWLING_2MS_SAMPLES; ++i)
                cs->block[cs->phase * RKAUDIO_NNHOWLING_2MS_SAMPLES + i] =
                    interleaved_input[i * channels + cs->in_channel];
            if (++cs->phase != RKAUDIO_NNHOWLING_16MS_SAMPLES /
                               RKAUDIO_NNHOWLING_2MS_SAMPLES)
                continue;
            cs->phase = 0;
            clock_gettime(CLOCK_MONOTONIC, &begin);
            if (rkaudio_nnhowling16ms_process_s16(
                    cs->network, cs->block, mask) != 0) {
                fprintf(stderr, "16ms network processing failed\n");
                status = 7;
                goto cleanup;
            }
            clock_gettime(CLOCK_MONOTONIC, &end);
            network_ms += elapsed_ms(&begin, &end);
            ++network_calls;
            if (rkaudio_howling_submit_mask(
                    pipe.short2.stream, s, mask) != 0) {
                fprintf(stderr, "mask submit failed\n");
                status = 8;
                goto cleanup;
            }
        }
        clock_gettime(CLOCK_MONOTONIC, &ce);
        {
            double dt = (ce.tv_sec - cb.tv_sec) * 1000.0 +
                        (ce.tv_nsec - cb.tv_nsec) / 1000000.0;
            if (dt > max_call_ms) max_call_ms = dt;
        }
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &total_end);

    printf("2ms_calls=%llu 16ms_calls=%llu audio_ms=%.1f total_ms=%.3f max_call_ms=%.3f",
           (unsigned long long)short_calls,
           (unsigned long long)network_calls,
           short_calls * 2.0,
           elapsed_ms(&total_start, &total_end), max_call_ms);
    if (network_calls != 0) {
        printf(" network_ms/call/channel=%.4f",
               network_ms / network_calls);
    }
    printf("\n");

cleanup:
    destroy_pipeline(&pipe);
    free(interleaved_input);
    free(src_output);
    if (input) fclose(input);
    if (output) fclose(output);
    return status;
}
