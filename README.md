# rk-nnhowling

NNHowling2（低时延神经网络啸叫抑制）测试 Demo、Linux / Android 交叉编译脚本与测试音频，已在 RK3562 (aarch64 Linux) 平台完成交叉编译与实机验证。

> **注意**：`arm64/` 下的预编译库（`librkaudio_*.so`）、头文件及模型文件不包含在本仓库中，请向瑞芯微（Rockchip）申请获取后放置于项目根目录的 `arm64/` 下。

## 架构与库说明

NNHowling2 将神经网络推理与实时音频处理拆分为双节拍（固定采样率 **48 kHz，16-bit 有符号小端交织 PCM**）：

- **2 ms 短帧（96 samples）**：执行 STFT、应用最新 192-bin 频域抑制 mask、iSTFT/WOLA 重建，保证低时延实时输出。
- **16 ms 长帧（768 samples）**：每累计 8 个短帧构成 1536 点（32 ms）分析窗，运行 Sequnet/GRU 网络更新 192-bin mask，供后续短帧生效。

SDK 提供两种集成方式：

| 集成方式 | 依赖库 | 对应 Demo | 说明 |
|---|---|---|---|
| **ARM 统一封装（推荐）** | `librkaudio_nnhowling.so` + `librkaudio_common.so` | `test/Main_arm.c` (`nnhowling2_demo_arm`) | 库内部管理每通道 16 ms 异步推理线程，外部仅需每 2 ms 调用 `rkaudio_howling_short()` |
| **DSP / 分离接口** | `librkaudio_nnhowling16ms.so` + `librkaudio_nnhowling2ms.so` + `librkaudio_common.so` | `test/Main.c` (`nnhowling2_demo`) | 调用方自行调度 2 ms 短帧与 16 ms 长帧推理，并通过 `rkaudio_howling_submit_mask()` 提交 mask |

## 目录结构

```text
.
├── arm64/                      # 需自行向瑞芯微申请并放置（已被 .gitignore 忽略）
│   ├── config_howling.json
│   ├── include/
│   ├── lib/
│   └── model/
└── test/                       # 测试 Demo、编译脚本与测试 PCM
    ├── CMakeLists.txt
    ├── Main_arm.c              # ARM 统一封装 Demo（推荐，库内异步线程）
    ├── Main.c                  # 16ms + 2ms 分离接口 Demo
    ├── build_linux.sh          # Linux aarch64 交叉编译脚本
    ├── build_android.sh        # Android NDK 编译脚本（arm64-v8a / armeabi-v7a）
    ├── config_howling.json     # 算法配置文件
    └── manbuzhe_*.pcm          # 48 kHz 16-bit 测试音频及参考输出
```

## 模型与配置说明

在 `test/config_howling.json` 中通过 `howling_configs.nn_mask` 启用神经网络啸叫抑制：

```json
"nn_mask": {
    "status": "enable",
    "model_path": "model/sequnet_freq_howling_100m_f32.bin"
}
```

- `status` 必须为 `enable`，相对路径 `model_path` 按 `config_howling.json` 所在目录解析，部署时将配置文件与 `model/` 目录放在一起即可。
- 默认配置开启 `nn_mask` + `limit`（纯神经网络基准配置）；实际闭环扩声场景可根据需要叠加 `hpf`、`shift`（移频）、或配合对齐回采开启 `af` + `nlp`。

## 编译

### 1. Linux aarch64（RK3562 等平台）

```bash
cd test
TOOLCHAIN_BIN=/path/to/aarch64-toolchain/bin ./build_linux.sh
```

可选环境变量：
- `CC_BIN`：直接指定交叉编译器完整路径（优先于 `TOOLCHAIN_BIN`）
- `TARGET_CPU`：`-mcpu` 目标核（默认 `cortex-a53`）
- `SDK_DIR`：预编译库目录（默认 `../arm64`）

编译产物及部署文件会输出到 `test/install/linux_aarch64/`（已配置 `$ORIGIN:$ORIGIN/lib` RPATH，板端直接运行无需设置 `LD_LIBRARY_PATH`）。

### 2. Android NDK

```bash
cd test
ANDROID_NDK=/path/to/android-ndk ./build_android.sh arm64-v8a
# 或 32 位：
ANDROID_NDK=/path/to/android-ndk ./build_android.sh armeabi-v7a
```

可选环境变量：`ANDROID_PLATFORM`（默认 `android-25`）、`SDK_DIR`（需指向对应的 Android 版 `librkaudio_*.so` 目录）。

## 板端运行示例（RK3562）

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
```

### RK3562 实测参考性能（48 kHz，61.76 s 音频）

| 用例 | 程序 | 总耗时 | RTF | 最大 2 ms 帧耗时 |
|---|---|---:|---:|---:|
| 1mic + 6ref | `nnhowling2_demo_arm` | 7.38 s | 0.120 | 1.92 ms |
| 2mic + 6ref | `nnhowling2_demo_arm` | 7.85 s | 0.127 | 1.73 ms |
