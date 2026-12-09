# rk-nnhowling

NNHowling2（低时延神经网络啸叫抑制）测试 Demo（离线文件 + 实时全双工 ALSA）、Linux / Android 交叉编译脚本、ES8388 声卡混音配置与测试音频，已在 RK3562 (aarch64 Linux) 平台完成交叉编译与实机验证。

> **注意**：`arm64/` 下的预编译库（`librkaudio_*.so`）、头文件及模型文件不包含在本仓库中，请向瑞芯微（Rockchip）申请获取后放置于项目根目录的 `arm64/` 下。

## 架构与库说明

NNHowling2 将神经网络推理与实时音频处理拆分为双节拍（固定采样率 **48 kHz，16-bit 有符号小端交织 PCM**）：

- **2 ms 短帧（96 samples）**：执行 STFT、应用最新 192-bin 频域抑制 mask、iSTFT/WOLA 重建，保证低时延实时输出。
- **16 ms 长帧（768 samples）**：每累计 8 个短帧构成 1536 点（32 ms）分析窗，运行 Sequnet/GRU 网络更新 192-bin mask，供后续短帧生效。

SDK 提供两种集成方式：

| 集成方式 | 依赖库 | 对应 Demo | 说明 |
|---|---|---|---|
| **ARM 统一封装（推荐）** | `librkaudio_nnhowling.so` + `librkaudio_common.so` | `test/Main_arm.c` (`nnhowling2_demo_arm`)<br>`test/Main_alsa.c` (`nnhowling2_demo_alsa`) | 库内部管理每通道 16 ms 异步推理线程，外部仅需每 2 ms 调用 `rkaudio_howling_short()` |
| **DSP / 分离接口** | `librkaudio_nnhowling16ms.so` + `librkaudio_nnhowling2ms.so` + `librkaudio_common.so` | `test/Main.c` (`nnhowling2_demo`) | 调用方自行调度 2 ms 短帧与 16 ms 长帧推理，并通过 `rkaudio_howling_submit_mask()` 提交 mask |

## 目录结构

```text
.
├── arm64/                          # 需自行向瑞芯微申请并放置（已被 .gitignore 忽略）
│   ├── config_howling.json
│   ├── include/
│   ├── lib/
│   └── model/
└── test/                           # 测试 Demo、编译脚本、Mixer 脚本与测试 PCM
    ├── CMakeLists.txt
    ├── Main_arm.c                  # ARM 统一封装离线 Demo（推荐）
    ├── Main.c                      # 16ms + 2ms 分离接口离线 Demo
    ├── Main_alsa.c                 # 实时全双工 ALSA Demo（2mic+2ref 闭环验证）
    ├── build_linux.sh              # Linux aarch64 交叉编译脚本
    ├── build_android.sh            # Android NDK 编译脚本（arm64-v8a / armeabi-v7a）
    ├── mixer_rk3562_es8388.sh      # RK3562 + ES8388 声卡 2mic+2ref 混音配置脚本
    ├── config_howling.json         # 默认配置（nn_mask + limit）
    ├── config_howling_hpf.json     # 实时板载麦配置（开启 120 Hz HPF + nn_mask + limit）
    └── manbuzhe_*.pcm              # 48 kHz 16-bit 测试音频及参考输出
```

## 模型与配置说明

在配置文件中通过 `howling_configs.nn_mask` 启用神经网络啸叫抑制：

```json
"nn_mask": {
    "status": "enable",
    "model_path": "model/sequnet_freq_howling_100m_f32.bin"
}
```

- `status` 必须为 `enable`，相对路径 `model_path` 按配置文件所在目录解析，部署时将配置文件与 `model/` 目录放在一起即可。
- `config_howling.json` 默认开启 `nn_mask` + `limit`（纯神经网络基准配置）。
- `config_howling_hpf.json` 额外开启 `hpf`（`fc: 120 Hz`），用于滤除板载模拟麦 200 Hz 以下的低频工频/轰鸣干扰，实机闭环测试推荐优先使用。

## 编译

### 1. Linux aarch64（RK3562 等平台）

```bash
cd test

# 仅编译离线 Demo（nnhowling2_demo_arm / nnhowling2_demo）
TOOLCHAIN_BIN=/path/to/aarch64-toolchain/bin ./build_linux.sh

# 同时编译实时 ALSA Demo（nnhowling2_demo_alsa，需提供含 alsa/asoundlib.h 与 libasound.so 的 sysroot）
TOOLCHAIN_BIN=/path/to/aarch64-toolchain/bin \
ALSA_SYSROOT=/path/to/aarch64-sysroot \
./build_linux.sh
```

可选环境变量：
- `CC_BIN`：直接指定交叉编译器完整路径（优先于 `TOOLCHAIN_BIN`）
- `TARGET_CPU`：`-mcpu` 目标核（默认 `cortex-a53`）
- `SDK_DIR`：预编译库目录（默认 `../arm64`）
- `ALSA_SYSROOT`：包含 `usr/include/alsa/asoundlib.h` 与 `usr/lib/libasound.so` 的 sysroot 目录

编译产物及部署文件会输出到 `test/install/linux_aarch64/`（已配置 `$ORIGIN:$ORIGIN/lib` RPATH，板端直接运行无需设置 `LD_LIBRARY_PATH`）。

### 2. Android NDK

```bash
cd test
ANDROID_NDK=/path/to/android-ndk ./build_android.sh arm64-v8a
# 或 32 位：
ANDROID_NDK=/path/to/android-ndk ./build_android.sh armeabi-v7a
```

可选环境变量：`ANDROID_PLATFORM`（默认 `android-25`）、`SDK_DIR`（需指向对应的 Android 版 `librkaudio_*.so` 目录）。

## 板端运行指南（RK3562）

### 1. 离线 PCM 回归测试

测试 PCM 均为 **48 kHz、16-bit 有符号小端交织裸 PCM（`S16_LE`）**，时长 61.76 s：
- `manbuzhe_1mic_6ref.pcm`：7 通道输入（1 mic + 6 ref），对应 1 通道输出 `manbuzhe_1mic_6ref_out.pcm`
- `manbuzhe_2mic_6ref.pcm`：8 通道输入（2 mic + 6 ref），对应 2 通道输出 `manbuzhe_2mic_6ref_out.pcm`

```bash
adb push test/install/linux_aarch64/. /userdata/nnhowling2_test/
adb push test/manbuzhe_1mic_6ref.pcm /userdata/nnhowling2_test/

# 1mic + 6ref（总通道=7，参考通道=6，mic 在前 ref_pos=1）
adb shell "cd /userdata/nnhowling2_test && ./nnhowling2_demo_arm manbuzhe_1mic_6ref.pcm out_arm.pcm config_howling.json 7 6 1"

# 2mic + 6ref（总通道=8，参考通道=6，mic 在前 ref_pos=1）
adb shell "cd /userdata/nnhowling2_test && ./nnhowling2_demo_arm manbuzhe_2mic_6ref.pcm out_2mic_arm.pcm config_howling.json 8 6 1"

# 使用 NNHowling2（AI 啸叫抑制）需要授权，未授权无法运行；可通过第 7 个参数指定授权文件路径（不传默认读取 /data/key.lic）
adb shell "cd /userdata/nnhowling2_test && ./nnhowling2_demo_arm manbuzhe_1mic_6ref.pcm out_arm.pcm config_howling.json 7 6 1 /userdata/nnhowling2_test/key_howling.lic"
```

### 2. 实时全双工 ALSA 2mic+2ref 闭环验证

```bash
# 1. 推送混音脚本与 HPF 配置
adb push test/mixer_rk3562_es8388.sh test/config_howling_hpf.json /userdata/nnhowling2_test/

# 2. 配置 ES8388 声卡通路（4ch 采集 = 2mic + 2 SDO0 硬件回采，2ch 喇叭输出）
adb shell "sh /userdata/nnhowling2_test/mixer_rk3562_es8388.sh"

# 3. 启动实时闭环 NNHowling2（2mic+2ref -> 2ch 播放，period=192 / 4ms）
adb shell "cd /userdata/nnhowling2_test && ./nnhowling2_demo_alsa -c hw:0,0 -p hw:0,0 -f config_howling_hpf.json -C 4 -R 2 -O 2 -P 1 --period 192 --periods 4"

# 可选：--bypass 旁路直通 A/B 对比（不经 NNHowling2，注意先降低音量避免起振）
adb shell "SPK_VOL=15 sh /userdata/nnhowling2_test/mixer_rk3562_es8388.sh"
adb shell "cd /userdata/nnhowling2_test && ./nnhowling2_demo_alsa -c hw:0,0 -p hw:0,0 -C 4 -R 2 -O 2 -P 1 --bypass --period 192 --periods 4"
```

`nnhowling2_demo_alsa` 常用选项：
- `-C <ch>` / `-R <ref>` / `-O <play_ch>`：采集总通道（默认 4）、参考通道（默认 2）、播放通道（默认 2；当 `src_chan=1` 时自动复制为 2ch 播放）
- `-P <0|1>`：`1` = mic 在前 ref 在后（默认），`0` = ref 在前 mic 在后
- `--period <n>` / `--periods <n>`：ALSA 周期帧数（96 的倍数，推荐 192）与缓冲周期数（默认 4）
- `--license <path>`：可选，指定授权文件路径（通过 `rkaudio_howling_param_license_path_set()` 传入；不传则默认读取 `/data/key.lic`）
- `--gain <dB>`：软件输出增益；`--dump-in` / `--dump-out`：可选同时录制原始 4ch 输入和输出 PCM

### 3. 授权说明

使用 NNHowling2（AI 啸叫抑制）需要向瑞芯微申请设备授权，**没有授权无法启用 AI 啸叫抑制**（初始化会返回失败）：
- **自定义授权路径**：在调用 `rkaudio_howling_init()` 之前调用 `rkaudio_howling_param_license_path_set(param, license_path)`（`test/Main.c`、`test/Main_arm.c`、`test/Main_alsa.c` 均已提供调用示例）。
- **默认路径**：未指定时默认读取板端 `/data/key.lic`。

---

## RK3562 实机验证记录与日志

测试平台：RK3562（4 核 Cortex-A53，aarch64 Linux 6.1 Buildroot，ES8388 Codec，`hw:0,0`）。

### 1. 离线性能与数值一致性验证（61.76 s，48 kHz）

| 测试用例 | 程序 | 总耗时 | 实时率 (RTF) | 最大 2 ms 回调耗时 | 16 ms 推理均耗 | 输出大小 | 与参考 PCM 相关系数 |
|---|---|---:|---:|---:|---:|---:|---:|
| `1mic + 6ref` (7ch) | `nnhowling2_demo_arm` | 7384.7 ms | 0.120 | 1.921 ms | —（异步线程） | 5,928,960 B | 0.9786（vs 同步参考） |
| `1mic + 6ref` (7ch) | `nnhowling2_demo` | 8124.1 ms | 0.132 | 2.121 ms | 1.785 ms/ch | 5,928,960 B | **1.0000**（最大差 ±1 LSB） |
| `2mic + 6ref` (8ch) | `nnhowling2_demo_arm` | 7851.4 ms | 0.127 | 1.730 ms | —（多核并行） | 11,857,920 B | **0.999998** |
| `2mic + 6ref` (8ch) | `nnhowling2_demo` | 16429.0 ms | 0.266 | 4.131 ms | 1.834 ms/ch | 11,857,920 B | 0.9786（vs 异步参考） |

1mic+6ref 离线啸叫段能量衰减抽样（输入 ch0 vs 板端 `out_arm.pcm`）：
- `0s ~ 25s`（正常语音段）：`-0.1 ~ -0.8 dB`（人声保留完好）
- `35s ~ 60s`（啸叫段）：`-6.4 ~ -8.2 dB`
- `60s ~ 61.8s`（强啸叫段）：`-25.7 dB`（RMS `2287.1 → 118.9`）

### 2. 实时全双工 ALSA 2mic+2ref 闭环测试日志

#### A. `--bypass` 直通起振点测试（`MIC_PGA=8`, `SPK_VOL=15 → 20`）
在 `SPK_VOL=15` 时直通 `mic0_rms = out0_rms = 116.9`；调至 `SPK_VOL=20` 后立即起振满幅啸叫：

```text
ALSA capture  dev=hw:0,0 rate=48000 ch=4 period=192 periods=4 buffer=768 (16.0 ms)
ALSA playback dev=hw:0,0 rate=48000 ch=2 period=192 periods=4 buffer=768 (16.0 ms)
Running real-time NNHowling2 ALSA demo: mode=BYPASS src=2 ref=2 play_ch=2 ref_pos=1 gain=0.0dB
[ 43s] 2ms_calls=500 avg_proc=0.001ms max_proc=0.002ms mic0_rms=482.5 out0_rms=482.5 cap_xrun=0 play_xrun=0
[ 45s] 2ms_calls=500 avg_proc=0.002ms max_proc=0.002ms mic0_rms=18230.6 out0_rms=18230.6 cap_xrun=0 play_xrun=0
[ 46s] 2ms_calls=500 avg_proc=0.001ms max_proc=0.002ms mic0_rms=28590.5 out0_rms=28590.5 cap_xrun=0 play_xrun=0
```

#### B. 开启 NNHowling2 + 120 Hz HPF 实时闭环（`MIC_PGA=8`, `SPK_VOL=17`）
实测板载麦静默底噪在 200 Hz 以下存在高出底噪中位数 +35 ~ +43.5 dB 的低频干扰，开启 `120 Hz HPF` + `nn_mask` + `limit` 后，静默底噪干净、正常及大声说话均清晰扩声且无啸叫：

```text
ALSA capture  dev=hw:0,0 rate=48000 ch=4 period=192 periods=4 buffer=768 (16.0 ms)
ALSA playback dev=hw:0,0 rate=48000 ch=2 period=192 periods=4 buffer=768 (16.0 ms)
Running real-time NNHowling2 ALSA demo: mode=NNHOWLING2 src=2 ref=2 play_ch=2 ref_pos=1 gain=0.0dB
[ 92s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.110ms mic0_rms=154.6 out0_rms=0.0 cap_xrun=0 play_xrun=1
[ 93s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.095ms mic0_rms=195.7 out0_rms=15.6 cap_xrun=0 play_xrun=1
[ 94s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.110ms mic0_rms=738.1 out0_rms=731.1 cap_xrun=0 play_xrun=1
[ 95s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.094ms mic0_rms=8908.8 out0_rms=5964.9 cap_xrun=0 play_xrun=1
[ 96s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.095ms mic0_rms=1142.4 out0_rms=947.3 cap_xrun=0 play_xrun=1
[ 97s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.095ms mic0_rms=1810.0 out0_rms=1142.7 cap_xrun=0 play_xrun=1
[ 98s] 2ms_calls=500 avg_proc=0.066ms max_proc=0.095ms mic0_rms=161.6 out0_rms=0.7 cap_xrun=0 play_xrun=1
```

关键结论：
- 实时 2 ms 主回调平均耗时 **`0.066 ms`**，峰值 **`0.110 ms`**，采集全程 **`cap_xrun=0`**。
- 安静时底噪压至 `out0_rms=0.0`；正常说话（`738.1 → 731.1`）清晰透传；大声说话（`8908.8 → 5964.9`）平稳限幅、无啸叫起振。
