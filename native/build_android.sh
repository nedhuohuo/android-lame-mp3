#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
JNI_LIBS_DIR="${REPO_ROOT}/lame-mp3/src/main/jniLibs"
BUILD_ROOT="${SCRIPT_DIR}/build/android"

SDK_DIR="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-${HOME}/Library/Android/sdk}}"

# Prefer ANDROID_NDK_HOME; otherwise select NDK r27+ under Android SDK.
if [[ -n "${ANDROID_NDK_HOME:-}" ]]; then
    NDK_DIR="${ANDROID_NDK_HOME}"
elif [[ -d "${SDK_DIR}/ndk/27.0.12077973" ]]; then
    NDK_DIR="${SDK_DIR}/ndk/27.0.12077973"
else
    NDK_DIR="$(find "${SDK_DIR}/ndk" -maxdepth 1 -mindepth 1 -type d 2>/dev/null | sort -V | tail -n 1 || true)"
fi
if [[ -z "${NDK_DIR}" || ! -d "${NDK_DIR}" ]]; then
    echo "ERROR: Android NDK r27+ not found. Set ANDROID_NDK_HOME or ANDROID_HOME." >&2
    exit 1
fi

if [[ -n "${CMAKE_BIN:-}" ]]; then
    :
elif [[ -x "${SDK_DIR}/cmake/3.22.1/bin/cmake" ]]; then
    CMAKE_BIN="${SDK_DIR}/cmake/3.22.1/bin/cmake"
else
    CMAKE_BIN="$(command -v cmake || true)"
fi
if [[ -z "${CMAKE_BIN}" || ! -x "${CMAKE_BIN}" ]]; then
    echo "ERROR: cmake not found. Install Android SDK CMake or set CMAKE_BIN." >&2
    exit 1
fi

if [[ -n "${NINJA_BIN:-}" ]]; then
    :
elif [[ -x "$(dirname "${CMAKE_BIN}")/ninja" ]]; then
    NINJA_BIN="$(dirname "${CMAKE_BIN}")/ninja"
else
    NINJA_BIN="$(command -v ninja || true)"
fi
if [[ -z "${NINJA_BIN}" || ! -x "${NINJA_BIN}" ]]; then
    echo "ERROR: ninja not found. Install Android SDK CMake/Ninja or set NINJA_BIN." >&2
    exit 1
fi

TOOLCHAIN_BIN="$(find "${NDK_DIR}/toolchains/llvm/prebuilt" -maxdepth 2 -mindepth 2 -type d -name bin 2>/dev/null | head -n 1 || true)"
if [[ -z "${TOOLCHAIN_BIN}" || ! -d "${TOOLCHAIN_BIN}" ]]; then
    echo "ERROR: NDK LLVM toolchain bin directory not found under ${NDK_DIR}." >&2
    exit 1
fi

LLVM_STRIP="${TOOLCHAIN_BIN}/llvm-strip"
LLVM_READELF="${TOOLCHAIN_BIN}/llvm-readelf"
LLVM_NM="${TOOLCHAIN_BIN}/llvm-nm"
for tool in "${LLVM_STRIP}" "${LLVM_READELF}" "${LLVM_NM}"; do
    if [[ ! -x "${tool}" ]]; then
        echo "ERROR: Required NDK tool missing or not executable: ${tool}" >&2
        exit 1
    fi
done

ABIS=("arm64-v8a" "armeabi-v7a")
ANDROID_PLATFORM="${ANDROID_PLATFORM:-android-21}"

for ABI in "${ABIS[@]}"; do
    echo "=== Building liblame_mp3.so for ${ABI} (${ANDROID_PLATFORM}) ==="
    ABI_BUILD_DIR="${BUILD_ROOT}/${ABI}"
    rm -rf "${ABI_BUILD_DIR}"

    "${CMAKE_BIN}" \
        -S "${SCRIPT_DIR}" \
        -B "${ABI_BUILD_DIR}" \
        -G Ninja \
        -DCMAKE_MAKE_PROGRAM="${NINJA_BIN}" \
        -DCMAKE_TOOLCHAIN_FILE="${NDK_DIR}/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="${ABI}" \
        -DANDROID_PLATFORM="${ANDROID_PLATFORM}" \
        -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
        -DCMAKE_BUILD_TYPE=Release

    "${CMAKE_BIN}" --build "${ABI_BUILD_DIR}" --target lame_mp3

    OUT_DIR="${JNI_LIBS_DIR}/${ABI}"
    mkdir -p "${OUT_DIR}"
    OUT_SO="${OUT_DIR}/liblame_mp3.so"
    cp "${ABI_BUILD_DIR}/liblame_mp3.so" "${OUT_SO}"
    "${LLVM_STRIP}" --strip-unneeded "${OUT_SO}"

    echo "--- Artifact: ${OUT_SO} ($(wc -c < "${OUT_SO}" | tr -d ' ') bytes) ---"
    echo "--- ELF LOAD alignment ---"
    "${LLVM_READELF}" -lW "${OUT_SO}" | grep "LOAD"
    echo "--- Dynamic dependencies (NEEDED) ---"
    "${LLVM_READELF}" -dW "${OUT_SO}" | grep "NEEDED"
    echo "--- Exported dynamic symbols ---"
    "${LLVM_NM}" -D --defined-only "${OUT_SO}"
done

echo "=== Done ==="
