#!/usr/bin/env bash
set -euo pipefail

# Android NDK cross-compilation script for NNHowling2 demos.
#
# Usage:
#   ANDROID_NDK=/path/to/android-ndk ./build_android.sh [arm64-v8a|armeabi-v7a] [clean]
#
# Optional environment variables:
#   ANDROID_NDK       Path to Android NDK root (or ANDROID_NDK_HOME)
#   ANDROID_PLATFORM  Android API level (default: android-25)
#   SDK_DIR           Path to prebuilt Android SDK dir (default: ../arm64 or ../arm32)
#   BUILD_JOBS        Parallel build jobs (default: nproc)

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ABI="${1:-arm64-v8a}"
ACTION="${2:-}"

if [ "${ABI}" = "clean" ]; then
    rm -rf "${SCRIPT_DIR}/build_android_"* "${SCRIPT_DIR}/install/android_"*
    echo "Cleaned Android build and install directories."
    exit 0
fi

case "${ABI}" in
    arm64-v8a|arm64)
        ANDROID_ABI="arm64-v8a"
        DEFAULT_SDK_DIR="${SCRIPT_DIR}/../arm64"
        ;;
    armeabi-v7a|arm32)
        ANDROID_ABI="armeabi-v7a"
        DEFAULT_SDK_DIR="${SCRIPT_DIR}/../arm32"
        ;;
    *)
        echo "Usage: ANDROID_NDK=/path/to/ndk $0 [arm64-v8a|armeabi-v7a] [clean]" >&2
        exit 1
        ;;
esac

BUILD_DIR="${SCRIPT_DIR}/build_android_${ANDROID_ABI}"
INSTALL_DIR="${SCRIPT_DIR}/install/android_${ANDROID_ABI}"

if [ "${ACTION}" = "clean" ]; then
    rm -rf "${BUILD_DIR}" "${INSTALL_DIR}"
    echo "Cleaned ${BUILD_DIR} and ${INSTALL_DIR}"
    exit 0
fi

ANDROID_NDK="${ANDROID_NDK:-${ANDROID_NDK_HOME:-}}"
if [ -z "${ANDROID_NDK}" ] || [ ! -f "${ANDROID_NDK}/build/cmake/android.toolchain.cmake" ]; then
    echo "Error: ANDROID_NDK (or ANDROID_NDK_HOME) is not set or invalid." >&2
    echo "Example: ANDROID_NDK=/path/to/android-ndk-r25c $0 ${ANDROID_ABI}" >&2
    exit 1
fi

SDK_DIR="${SDK_DIR:-${DEFAULT_SDK_DIR}}"
if [ ! -d "${SDK_DIR}/lib" ] || [ ! -d "${SDK_DIR}/include" ]; then
    echo "Error: missing SDK headers/libraries under ${SDK_DIR}" >&2
    echo "Note: ensure Android-compatible librkaudio_*.so exist in ${SDK_DIR}/lib." >&2
    exit 1
fi

ANDROID_PLATFORM="${ANDROID_PLATFORM:-android-25}"
BUILD_JOBS="${BUILD_JOBS:-$(nproc)}"

echo "============================================"
echo "Building NNHowling2 test for Android (${ANDROID_ABI})"
echo "Android NDK: ${ANDROID_NDK}"
echo "Platform:    ${ANDROID_PLATFORM}"
echo "SDK dir:     ${SDK_DIR}"
echo "Build dir:   ${BUILD_DIR}"
echo "Install dir: ${INSTALL_DIR}"
echo "============================================"

cmake -S "${SCRIPT_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK}/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="${ANDROID_ABI}" \
    -DANDROID_PLATFORM="${ANDROID_PLATFORM}" \
    -DANDROID_ARM_NEON=TRUE \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS="-O3 -fPIC" \
    -DRKAUDIO_INSTALL_DIR="${SDK_DIR}"

cmake --build "${BUILD_DIR}" -j"${BUILD_JOBS}"

mkdir -p "${INSTALL_DIR}/lib" "${INSTALL_DIR}/model"
install -m 755 "${BUILD_DIR}/nnhowling2_demo_arm" "${INSTALL_DIR}/"
install -m 755 "${BUILD_DIR}/nnhowling2_demo" "${INSTALL_DIR}/"
install -m 755 "${SDK_DIR}/lib"/librkaudio_*.so "${INSTALL_DIR}/lib/"
if [ -f "${SDK_DIR}/config_howling.json" ]; then
    install -m 644 "${SDK_DIR}/config_howling.json" "${INSTALL_DIR}/"
fi
if [ -d "${SDK_DIR}/model" ]; then
    install -m 644 "${SDK_DIR}/model"/* "${INSTALL_DIR}/model/"
fi

echo ""
echo "Build completed: ${INSTALL_DIR}"
echo "Run on device with: LD_LIBRARY_PATH=./lib ./nnhowling2_demo_arm ..."
