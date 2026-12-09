#define _POSIX_C_SOURCE 200809L

/*
 * Real-time ALSA full-duplex demo for NNHowling2 (default: 2mic + 2ref @ 48kHz).
 *
 * Pipeline (per 2 ms / 96 samples):
 *   ALSA capture (4ch: 2mic + 2ref) -> librkaudio_nnhowling.so -> ALSA playback (2ch)
 *
 * Supports:
 *   - Real-time closed-loop howling suppression test
 *   - --bypass mode for A/B comparison without NNHowling2
 *   - Optional raw input & processed output PCM dump
 *   - Live per-second latency, RMS, and XRUN monitoring
 */

#include "rkaudio_howling_interface.h"

#include <alloca.h>
#include <alsa/asoundlib.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SAMPLE_RATE 48000
#define FRAME_2MS   RKAUDIO_NNHOWLING_2MS_SAMPLES /* 96 samples = 2 ms @ 48 kHz */

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static double elapsed_ms(const struct timespec *b, const struct timespec *e) {
    return (e->tv_sec - b->tv_sec) * 1000.0 +
           (e->tv_nsec - b->tv_nsec) / 1000000.0;
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "Options:\n"
            "  -c <dev>         ALSA capture device   (default: hw:0,0)\n"
            "  -p <dev|none>    ALSA playback device  (default: hw:0,0; 'none' disables playback)\n"
            "  -f <json>        Config JSON path      (default: config_howling.json)\n"
            "  -C <ch>          Total capture channels (default: 4)\n"
            "  -R <ref>         Reference channels     (default: 2; src = C - R)\n"
            "  -O <play_ch>     ALSA playback channels (default: 2; duplicates 1ch->2ch)\n"
            "  -P <0|1>         ref_pos: 1=mic-first/ref-last, 0=ref-first/mic-last (default: 1)\n"
            "  -d <sec>         Run duration in seconds, 0=until Ctrl-C (default: 0)\n"
            "  --period <n>     ALSA period frames, multiple of 96 (default: 96 = 2ms)\n"
            "  --periods <n>    ALSA buffer period count (default: 4)\n"
            "  --gain <dB>      Output software gain in dB (default: 0.0)\n"
            "  --bypass         Bypass NNHowling2 (copy mic channels directly for A/B test)\n"
            "  --license <path> Optional auth license file path (default: /data/key.lic)\n"
            "  --dump-in <pcm>  Dump raw capture PCM (C ch, 48kHz, S16_LE)\n"
            "  --dump-out <pcm> Dump processed output PCM (src ch, 48kHz, S16_LE)\n"
            "  -h, --help       Show this help\n",
            prog);
}

static int open_alsa_pcm(snd_pcm_t **handle_out,
                         const char *dev,
                         snd_pcm_stream_t stream,
                         unsigned int channels,
                         snd_pcm_uframes_t *period_frames,
                         unsigned int *periods) {
    snd_pcm_t *pcm = NULL;
    snd_pcm_hw_params_t *hw = NULL;
    snd_pcm_sw_params_t *sw = NULL;
    unsigned int rate = SAMPLE_RATE;
    snd_pcm_uframes_t buf_frames;
    int err;

    err = snd_pcm_open(&pcm, dev, stream, 0);
    if (err < 0) {
        fprintf(stderr, "ALSA open %s (%s) failed: %s\n",
                dev, stream == SND_PCM_STREAM_CAPTURE ? "capture" : "playback",
                snd_strerror(err));
        return err;
    }

    snd_pcm_hw_params_alloca(&hw);
    if ((err = snd_pcm_hw_params_any(pcm, hw)) < 0 ||
        (err = snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (err = snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE)) < 0 ||
        (err = snd_pcm_hw_params_set_channels(pcm, hw, channels)) < 0 ||
        (err = snd_pcm_hw_params_set_rate_near(pcm, hw, &rate, 0)) < 0) {
        fprintf(stderr, "ALSA hw_params basic setup failed on %s: %s\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        return err;
    }

    if (rate != SAMPLE_RATE) {
        fprintf(stderr, "ALSA sample rate mismatch on %s: got %u, expected %u\n",
                dev, rate, SAMPLE_RATE);
        snd_pcm_close(pcm);
        return -EINVAL;
    }

    if ((err = snd_pcm_hw_params_set_period_size_near(pcm, hw, period_frames, 0)) < 0) {
        fprintf(stderr, "ALSA set_period_size_near failed on %s: %s\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        return err;
    }

    if ((err = snd_pcm_hw_params_set_periods_near(pcm, hw, periods, 0)) < 0) {
        fprintf(stderr, "ALSA set_periods_near failed on %s: %s\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        return err;
    }

    if ((err = snd_pcm_hw_params(pcm, hw)) < 0) {
        fprintf(stderr, "ALSA hw_params apply failed on %s: %s\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        return err;
    }

    snd_pcm_hw_params_get_buffer_size(hw, &buf_frames);

    snd_pcm_sw_params_alloca(&sw);
    if (snd_pcm_sw_params_current(pcm, sw) == 0) {
        if (stream == SND_PCM_STREAM_PLAYBACK) {
            snd_pcm_sw_params_set_start_threshold(pcm, sw, (*period_frames) * 2);
            snd_pcm_sw_params_set_avail_min(pcm, sw, *period_frames);
        } else {
            snd_pcm_sw_params_set_avail_min(pcm, sw, *period_frames);
        }
        snd_pcm_sw_params(pcm, sw);
    }

    if ((err = snd_pcm_prepare(pcm)) < 0) {
        fprintf(stderr, "ALSA prepare failed on %s: %s\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        return err;
    }

    printf("ALSA %-8s dev=%s rate=%u ch=%u period=%lu periods=%u buffer=%lu (%.1f ms)\n",
           stream == SND_PCM_STREAM_CAPTURE ? "capture" : "playback",
           dev, rate, channels,
           (unsigned long)*period_frames, *periods,
           (unsigned long)buf_frames, (double)buf_frames * 1000.0 / SAMPLE_RATE);

    *handle_out = pcm;
    return 0;
}

static void apply_gain_s16(int16_t *buf, size_t n, float linear_gain) {
    size_t i;
    if (linear_gain == 1.0f) return;
    for (i = 0; i < n; ++i) {
        float v = buf[i] * linear_gain;
        if (v > 32767.0f) v = 32767.0f;
        else if (v < -32768.0f) v = -32768.0f;
        buf[i] = (int16_t)lrintf(v);
    }
}

static void extract_mic_bypass(const int16_t *in, int16_t *out,
                               int frames, int total_ch, int src_ch, int ref_pos) {
    int f, c;
    int mic_offset = (ref_pos == 1) ? 0 : (total_ch - src_ch);
    for (f = 0; f < frames; ++f) {
        for (c = 0; c < src_ch; ++c) {
            out[f * src_ch + c] = in[f * total_ch + mic_offset + c];
        }
    }
}

static void pack_playback_s16(const int16_t *src, int16_t *dst,
                              snd_pcm_uframes_t frames, int src_ch, int play_ch) {
    snd_pcm_uframes_t f;
    int c;
    if (src_ch == play_ch) {
        memcpy(dst, src, (size_t)frames * (size_t)play_ch * sizeof(int16_t));
        return;
    }
    for (f = 0; f < frames; ++f) {
        for (c = 0; c < play_ch; ++c) {
            int sc = (c < src_ch) ? c : 0; /* duplicate ch0 when src_ch=1 -> play_ch=2 */
            dst[f * play_ch + c] = src[f * src_ch + sc];
        }
    }
}

int main(int argc, char **argv) {
    const char *cap_dev = "hw:0,0";
    const char *play_dev = "hw:0,0";
    const char *cfg_path = "config_howling.json";
    const char *license_path = NULL;
    const char *dump_in_path = NULL;
    const char *dump_out_path = NULL;
    int channels = 4;
    int ref_chan = 2;
    int play_chan = 2;
    int ref_pos = 1;
    int duration_sec = 0;
    int bypass = 0;
    double gain_db = 0.0;
    snd_pcm_uframes_t req_period = FRAME_2MS;
    unsigned int req_periods = 4;

    int i;
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            cap_dev = argv[++i];
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            play_dev = argv[++i];
        } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            cfg_path = argv[++i];
        } else if (strcmp(argv[i], "-C") == 0 && i + 1 < argc) {
            channels = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-R") == 0 && i + 1 < argc) {
            ref_chan = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-O") == 0 && i + 1 < argc) {
            play_chan = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc) {
            ref_pos = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            duration_sec = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--period") == 0 && i + 1 < argc) {
            req_period = (snd_pcm_uframes_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--periods") == 0 && i + 1 < argc) {
            req_periods = (unsigned int)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--gain") == 0 && i + 1 < argc) {
            gain_db = atof(argv[++i]);
        } else if (strcmp(argv[i], "--bypass") == 0) {
            bypass = 1;
        } else if (strcmp(argv[i], "--license") == 0 && i + 1 < argc) {
            license_path = argv[++i];
        } else if (strcmp(argv[i], "--dump-in") == 0 && i + 1 < argc) {
            dump_in_path = argv[++i];
        } else if (strcmp(argv[i], "--dump-out") == 0 && i + 1 < argc) {
            dump_out_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if (channels < 1 || ref_chan < 0 || ref_chan >= channels ||
        (ref_pos != 0 && ref_pos != 1)) {
        fprintf(stderr, "Invalid channel config: C=%d R=%d P=%d\n",
                channels, ref_chan, ref_pos);
        return 2;
    }
    if (req_period == 0 || (req_period % FRAME_2MS) != 0) {
        fprintf(stderr, "--period must be a positive multiple of %d (2ms)\n", FRAME_2MS);
        return 2;
    }

    int src_chan = channels - ref_chan;
    int use_playback = (play_dev && strcmp(play_dev, "none") != 0);
    float linear_gain = (float)pow(10.0, gain_db / 20.0);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    void *howling_st = NULL;
    RKHowlingParam *howling_param = NULL;
    if (!bypass) {
        howling_param = (RKHowlingParam *)calloc(1, sizeof(RKHowlingParam));
        if (!howling_param) {
            fprintf(stderr, "calloc RKHowlingParam failed\n");
            return 3;
        }
        howling_param->uri = (char *)cfg_path;
        howling_param->ref_pos = (float)ref_pos;
        if (license_path) {
            rkaudio_howling_param_license_path_set(howling_param, (char *)license_path);
        }
        howling_st = rkaudio_howling_init(SAMPLE_RATE, 16, src_chan, ref_chan, howling_param);
        if (!howling_st) {
            fprintf(stderr, "rkaudio_howling_init failed (config=%s)\n", cfg_path);
            free(howling_param);
            return 3;
        }
    }

    snd_pcm_t *cap_pcm = NULL;
    snd_pcm_t *play_pcm = NULL;
    snd_pcm_uframes_t cap_period = req_period;
    unsigned int cap_periods = req_periods;
    if (open_alsa_pcm(&cap_pcm, cap_dev, SND_PCM_STREAM_CAPTURE,
                      (unsigned int)channels, &cap_period, &cap_periods) < 0) {
        goto cleanup;
    }
    if ((cap_period % FRAME_2MS) != 0) {
        fprintf(stderr, "Negotiated capture period %lu is not a multiple of %d\n",
                (unsigned long)cap_period, FRAME_2MS);
        goto cleanup;
    }

    snd_pcm_uframes_t play_period = cap_period;
    unsigned int play_periods = req_periods;
    if (use_playback) {
        if (open_alsa_pcm(&play_pcm, play_dev, SND_PCM_STREAM_PLAYBACK,
                          (unsigned int)play_chan, &play_period, &play_periods) < 0) {
            goto cleanup;
        }
    }

    FILE *fp_in = dump_in_path ? fopen(dump_in_path, "wb") : NULL;
    FILE *fp_out = dump_out_path ? fopen(dump_out_path, "wb") : NULL;
    if ((dump_in_path && !fp_in) || (dump_out_path && !fp_out)) {
        perror("fopen dump");
        goto cleanup;
    }

    size_t cap_samples = (size_t)cap_period * (size_t)channels;
    size_t out_samples = (size_t)cap_period * (size_t)src_chan;
    size_t play_samples = (size_t)cap_period * (size_t)play_chan;
    int16_t *cap_buf = (int16_t *)calloc(cap_samples, sizeof(int16_t));
    int16_t *out_buf = (int16_t *)calloc(out_samples, sizeof(int16_t));
    int16_t *play_buf = (int16_t *)calloc(play_samples, sizeof(int16_t));
    if (!cap_buf || !out_buf || !play_buf) {
        fprintf(stderr, "malloc audio buffers failed\n");
        free(cap_buf);
        free(out_buf);
        free(play_buf);
        if (fp_in) fclose(fp_in);
        if (fp_out) fclose(fp_out);
        goto cleanup;
    }

    /* Pre-fill playback ring buffer with silence to prevent initial underrun */
    if (use_playback) {
        unsigned int p;
        for (p = 0; p < 2; ++p) {
            snd_pcm_writei(play_pcm, play_buf, cap_period);
        }
    }

    printf("Running real-time NNHowling2 ALSA demo: mode=%s src=%d ref=%d play_ch=%d ref_pos=%d "
           "gain=%.1fdB duration=%ds (Ctrl-C to stop)\n",
           bypass ? "BYPASS" : "NNHOWLING2", src_chan, ref_chan, play_chan, ref_pos,
           gain_db, duration_sec);
    fflush(stdout);

    uint64_t total_frames = 0;
    uint64_t total_2ms_calls = 0;
    uint64_t cap_xruns = 0;
    uint64_t play_xruns = 0;
    double sum_proc_ms = 0.0;
    double max_proc_ms = 0.0;

    uint64_t sec_calls = 0;
    double sec_proc_ms = 0.0;
    double sec_max_ms = 0.0;
    double sec_in_sq = 0.0;
    double sec_out_sq = 0.0;
    uint64_t sec_samples = 0;
    int sec_idx = 0;

    uint64_t target_frames = (duration_sec > 0) ? (uint64_t)duration_sec * SAMPLE_RATE : 0;
    int sub_frames = (int)(cap_period / FRAME_2MS);
    int frame_in_vals = FRAME_2MS * channels;
    int mic_offset = (ref_pos == 1) ? 0 : (channels - src_chan);

    while (!g_stop) {
        if (target_frames > 0 && total_frames >= target_frames) {
            break;
        }

        snd_pcm_sframes_t r = snd_pcm_readi(cap_pcm, cap_buf, cap_period);
        if (r == -EPIPE) {
            ++cap_xruns;
            snd_pcm_prepare(cap_pcm);
            continue;
        } else if (r == -EINTR) {
            continue;
        } else if (r < 0) {
            fprintf(stderr, "ALSA capture error: %s\n", snd_strerror((int)r));
            snd_pcm_prepare(cap_pcm);
            continue;
        } else if ((snd_pcm_uframes_t)r < cap_period) {
            continue;
        }

        if (fp_in) {
            fwrite(cap_buf, sizeof(int16_t), cap_samples, fp_in);
        }

        int s;
        for (s = 0; s < sub_frames; ++s) {
            int16_t *in_ptr = cap_buf + (size_t)s * FRAME_2MS * channels;
            int16_t *out_ptr = out_buf + (size_t)s * FRAME_2MS * src_chan;
            struct timespec t0, t1;

            clock_gettime(CLOCK_MONOTONIC, &t0);
            if (bypass) {
                extract_mic_bypass(in_ptr, out_ptr, FRAME_2MS, channels, src_chan, ref_pos);
            } else {
                if (rkaudio_howling_short(howling_st, in_ptr, out_ptr, frame_in_vals) <= 0) {
                    fprintf(stderr, "rkaudio_howling_short failed\n");
                    g_stop = 1;
                    break;
                }
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);

            double dt = elapsed_ms(&t0, &t1);
            sum_proc_ms += dt;
            if (dt > max_proc_ms) max_proc_ms = dt;
            sec_proc_ms += dt;
            if (dt > sec_max_ms) sec_max_ms = dt;
            ++total_2ms_calls;
            ++sec_calls;
        }

        apply_gain_s16(out_buf, out_samples, linear_gain);

        if (fp_out) {
            fwrite(out_buf, sizeof(int16_t), out_samples, fp_out);
        }

        /* Accumulate mic0 and out0 RMS for live monitoring */
        {
            snd_pcm_uframes_t f;
            for (f = 0; f < cap_period; ++f) {
                double iv = (double)cap_buf[f * channels + mic_offset];
                double ov = (double)out_buf[f * src_chan];
                sec_in_sq += iv * iv;
                sec_out_sq += ov * ov;
            }
            sec_samples += cap_period;
        }

        if (use_playback) {
            pack_playback_s16(out_buf, play_buf, cap_period, src_chan, play_chan);
            snd_pcm_sframes_t w = snd_pcm_writei(play_pcm, play_buf, cap_period);
            if (w == -EPIPE) {
                ++play_xruns;
                snd_pcm_prepare(play_pcm);
                /* Re-prime silence after underrun */
                memset(play_buf, 0, play_samples * sizeof(int16_t));
                snd_pcm_writei(play_pcm, play_buf, cap_period);
            } else if (w < 0 && w != -EINTR) {
                fprintf(stderr, "ALSA playback error: %s\n", snd_strerror((int)w));
                snd_pcm_prepare(play_pcm);
            }
        }

        total_frames += cap_period;

        if (sec_samples >= SAMPLE_RATE) {
            ++sec_idx;
            double in_rms = sqrt(sec_in_sq / (double)sec_samples);
            double out_rms = sqrt(sec_out_sq / (double)sec_samples);
            printf("[%3ds] 2ms_calls=%llu avg_proc=%.3fms max_proc=%.3fms "
                   "mic0_rms=%.1f out0_rms=%.1f cap_xrun=%llu play_xrun=%llu\n",
                   sec_idx,
                   (unsigned long long)sec_calls,
                   sec_calls ? (sec_proc_ms / (double)sec_calls) : 0.0,
                   sec_max_ms,
                   in_rms, out_rms,
                   (unsigned long long)cap_xruns,
                   (unsigned long long)play_xruns);
            fflush(stdout);
            sec_calls = 0;
            sec_proc_ms = 0.0;
            sec_max_ms = 0.0;
            sec_in_sq = 0.0;
            sec_out_sq = 0.0;
            sec_samples = 0;
        }
    }

    printf("\nSummary: audio=%.2fs 2ms_calls=%llu avg_proc=%.3fms max_proc=%.3fms "
           "cap_xruns=%llu play_xruns=%llu\n",
           (double)total_frames / SAMPLE_RATE,
           (unsigned long long)total_2ms_calls,
           total_2ms_calls ? (sum_proc_ms / (double)total_2ms_calls) : 0.0,
           max_proc_ms,
           (unsigned long long)cap_xruns,
           (unsigned long long)play_xruns);

    free(cap_buf);
    free(out_buf);
    free(play_buf);
    if (fp_in) fclose(fp_in);
    if (fp_out) fclose(fp_out);

cleanup:
    if (play_pcm) snd_pcm_close(play_pcm);
    if (cap_pcm) snd_pcm_close(cap_pcm);
    if (howling_st) rkaudio_howling_destory(howling_st);
    if (howling_param) rkaudio_howling_param_destory(howling_param);
    return 0;
}
