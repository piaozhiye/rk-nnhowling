#!/usr/bin/env bash
set -euo pipefail

# Linux aarch64 cross-compilation script for NNHowling2 demos.
#
# Usage:
#   TOOLCHAIN_BIN=/path/to/aarch64-toolchain/bin ./build_linux.sh [clean]
#   # or specify compiler directly:
#   CC_BIN=/path/to/aarch64-none-linux-gnu-gcc ./build_linux.sh
#
# Optional environment variables:
#   TOOLCHAIN_BIN  Directory containing aarch64 cross-compiler binaries
#   CC_BIN         Full path to C cross-compiler
#   TARGET_CPU     Target CPU for -mcpu (default: cortex-a53, e.g. RK3562)
#   SDK_DIR        Path to prebuilt arm64 SDK dir (default: ../arm64)
#   ALSA_SYSROOT   Optional aarch64 sysroot containing ALSA headers & libasound.so
#                  (enables building nnhowling2_demo_alsa)
#   BUILD_JOBS     Parallel build jobs (default: nproc)

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
SDK_DIR="${SDK_DIR:-$(cd "${SCRIPT_DIR}/../arm64" && pwd)}"
TARGET_CPU="${TARGET_CPU:-cortex-a53}"
BUILD_DIR="${SCRIPT_DIR}/build_linux_aarch64"
INSTALL_DIR="${SCRIPT_DIR}/install/linux_aarch64"
BUILD_JOBS="${BUILD_JOBS:-$(nproc)}"

if [ "${1:-}" = "clean" ]; then
    rm -rf "${BUILD_DIR}" "${INSTALL_DIR}"
    echo "Cleaned ${BUILD_DIR} and ${INSTALL_DIR}"
    exit 0
fi

resolve_compiler() {
    if [ -n "${CC_BIN:-}" ]; then
        echo "${CC_BIN}"
        return 0
    fi
    if [ -n "${TOOLCHAIN_BIN:-}" ]; then
        for candidate in aarch64-none-linux-gnu-gcc aarch64-linux-gnu-gcc aarch64-buildroot-linux-gnu-gcc; do
            if [ -x "${TOOLCHAIN_BIN}/${candidate}" ]; then
                echo "${TOOLCHAIN_BIN}/${candidate}"
                return 0
            fi
        done
    fi
    for candidate in aarch64-none-linux-gnu-gcc aarch64-linux-gnu-gcc; do
        if command -v "${candidate}" >/dev/null 2>&1; then
            command -v "${candidate}"
            return 0
        fi
    done
    return 1
}

CC_BIN=$(resolve_compiler) || {
    echo "Error: aarch64 cross-compiler not found." >&2
    echo "Set TOOLCHAIN_BIN=/path/to/toolchain/bin or CC_BIN=/path/to/aarch64-*-gcc and retry." >&2
    exit 1
}

if [ ! -x "${CC_BIN}" ]; then
    echo "Error: compiler is not executable: ${CC_BIN}" >&2
    exit 1
fi

if [ ! -d "${SDK_DIR}/lib" ] || [ ! -d "${SDK_DIR}/include" ]; then
    echo "Error: missing SDK headers/libraries under ${SDK_DIR}" >&2
    exit 1
fi

echo "============================================"
echo "Building NNHowling2 test for Linux aarch64"
echo "Compiler:    ${CC_BIN}"
echo "Target CPU:  ${TARGET_CPU}"
echo "SDK dir:     ${SDK_DIR}"
echo "Build dir:   ${BUILD_DIR}"
echo "Install dir: ${INSTALL_DIR}"
echo "============================================"

CMAKE_EXTRA_ARGS=()
if [ -n "${ALSA_SYSROOT:-}" ]; then
    CMAKE_EXTRA_ARGS+=(-DALSA_SYSROOT="${ALSA_SYSROOT}")
fi

cmake -S "${SCRIPT_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_SYSTEM_NAME=Linux \
    -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER="${CC_BIN}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS="-O3 -march=armv8-a+crc -mcpu=${TARGET_CPU} -funwind-tables -fPIC" \
    -DRKAUDIO_INSTALL_DIR="${SDK_DIR}" \
    "${CMAKE_EXTRA_ARGS[@]}"

cmake --build "${BUILD_DIR}" -j"${BUILD_JOBS}"

mkdir -p "${INSTALL_DIR}/lib" "${INSTALL_DIR}/model"
install -m 755 "${BUILD_DIR}/nnhowling2_demo_arm" "${INSTALL_DIR}/"
install -m 755 "${BUILD_DIR}/nnhowling2_demo" "${INSTALL_DIR}/"
if [ -f "${BUILD_DIR}/nnhowling2_demo_alsa" ]; then
    install -m 755 "${BUILD_DIR}/nnhowling2_demo_alsa" "${INSTALL_DIR}/"
fi
install -m 755 "${SDK_DIR}/lib"/librkaudio_*.so "${INSTALL_DIR}/lib/"
install -m 644 "${SDK_DIR}/config_howling.json" "${INSTALL_DIR}/"
install -m 644 "${SDK_DIR}/model"/* "${INSTALL_DIR}/model/"

echo ""
echo "Build completed: ${INSTALL_DIR}"
echo "  Binaries: nnhowling2_demo_arm (recommended), nnhowling2_demo"
if [ -f "${INSTALL_DIR}/nnhowling2_demo_alsa" ]; then
    echo "            nnhowling2_demo_alsa (real-time ALSA 2mic+2ref)"
fi
