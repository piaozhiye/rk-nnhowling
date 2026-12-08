cmake_minimum_required(VERSION 3.16)
project(nnhowling2_demo LANGUAGES C)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 自动识别目标架构并定位默认 SDK 目录（包含 include/ 与 lib/）
if (ANDROID)
    if (ANDROID_ABI STREQUAL "arm64-v8a")
        set(PLATFORM arm64)
    elseif (ANDROID_ABI MATCHES "^armeabi")
        set(PLATFORM arm32)
    else()
        set(PLATFORM "${ANDROID_ABI}")
    endif()
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$" OR CMAKE_C_COMPILER MATCHES "aarch64")
    set(PLATFORM arm64)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" OR CMAKE_C_COMPILER MATCHES "arm-")
    set(PLATFORM arm32)
else()
    set(PLATFORM x86_64)
endif()

if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../${PLATFORM}/lib")
    set(_DEFAULT_RKAUDIO_INSTALL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../${PLATFORM}")
else()
    set(_DEFAULT_RKAUDIO_INSTALL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../arm64")
endif()

set(RKAUDIO_INSTALL_DIR "${_DEFAULT_RKAUDIO_INSTALL_DIR}" CACHE PATH
    "Library install prefix containing include/ and lib/")

include_directories("${RKAUDIO_INSTALL_DIR}/include")
link_directories("${RKAUDIO_INSTALL_DIR}/lib")

if (ANDROID)
    set(PLATFORM_EXTRA_LIBS m ${CMAKE_DL_LIBS})
else()
    set(PLATFORM_EXTRA_LIBS stdc++ m pthread ${CMAKE_DL_LIBS})
endif()

# 分离接口测试程序（Main.c：16ms + 2ms）
add_executable(nnhowling2_demo "${CMAKE_CURRENT_SOURCE_DIR}/Main.c")
target_link_libraries(nnhowling2_demo
    rkaudio_nnhowling16ms rkaudio_nnhowling2ms rkaudio_common ${PLATFORM_EXTRA_LIBS})

# ARM 统一封装测试程序（Main_arm.c：库内封装 2ms + 16ms + 异步线程，推荐在 ARM 平台使用）
add_executable(nnhowling2_demo_arm "${CMAKE_CURRENT_SOURCE_DIR}/Main_arm.c")
target_link_libraries(nnhowling2_demo_arm
    rkaudio_nnhowling rkaudio_common ${PLATFORM_EXTRA_LIBS})

if (NOT ANDROID)
    set_target_properties(nnhowling2_demo nnhowling2_demo_arm PROPERTIES
        BUILD_RPATH "\$ORIGIN;\$ORIGIN/lib"
        INSTALL_RPATH "\$ORIGIN;\$ORIGIN/lib")

    # 可选：若提供 ALSA 头文件和 libasound.so，则编译实时全双工 ALSA 测试程序
    set(ALSA_SYSROOT "" CACHE PATH "Optional sysroot containing usr/include/alsa and usr/lib/libasound.so")
    set(_ALSA_INC_HINTS "")
    set(_ALSA_LIB_HINTS "")
    if (ALSA_SYSROOT)
        list(APPEND _ALSA_INC_HINTS "${ALSA_SYSROOT}/usr/include" "${ALSA_SYSROOT}/include")
        list(APPEND _ALSA_LIB_HINTS "${ALSA_SYSROOT}/usr/lib" "${ALSA_SYSROOT}/lib")
    endif()
    find_path(ALSA_INCLUDE_DIR NAMES alsa/asoundlib.h HINTS ${_ALSA_INC_HINTS} NO_DEFAULT_PATH)
    find_library(ALSA_LIBRARY NAMES asound HINTS ${_ALSA_LIB_HINTS} NO_DEFAULT_PATH)
    if (NOT ALSA_INCLUDE_DIR)
        find_path(ALSA_INCLUDE_DIR NAMES alsa/asoundlib.h)
    endif()
    if (NOT ALSA_LIBRARY)
        find_library(ALSA_LIBRARY NAMES asound)
    endif()

    if (ALSA_INCLUDE_DIR AND ALSA_LIBRARY)
        message(STATUS "ALSA found: ${ALSA_LIBRARY} (building nnhowling2_demo_alsa)")
        add_executable(nnhowling2_demo_alsa "${CMAKE_CURRENT_SOURCE_DIR}/Main_alsa.c")
        target_include_directories(nnhowling2_demo_alsa PRIVATE "${ALSA_INCLUDE_DIR}")
        target_link_libraries(nnhowling2_demo_alsa
            rkaudio_nnhowling rkaudio_common "${ALSA_LIBRARY}" ${PLATFORM_EXTRA_LIBS})
        set_target_properties(nnhowling2_demo_alsa PROPERTIES
            BUILD_RPATH "\$ORIGIN;\$ORIGIN/lib"
            INSTALL_RPATH "\$ORIGIN;\$ORIGIN/lib")
    else()
        message(STATUS "ALSA not found; skipping nnhowling2_demo_alsa (pass -DALSA_SYSROOT=... to enable)")
    endif()
endif()
