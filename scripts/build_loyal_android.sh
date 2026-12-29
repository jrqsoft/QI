#!/usr/bin/env bash
# QI — Queiroz Intelligence
# Build & launch script for Loyal 6GB (27B ternary TQ1_0) on Android ARM64
# Supports:
#   1) Termux native ARM64 on Android (Poco / any 4GB+ RAM Android phone)
#   2) Android NDK cross-compile from Linux x86_64 (set ANDROID_NDK=/path/to/ndk)
#   3) Native Linux x86_64 / ARM64 host build

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
RUNTIME_DIR="${ROOT_DIR}/runtime/loyal-6gb"
LLAMA_DIR="${ROOT_DIR}/third_party/llama.cpp"
COMMIT="$(tr -d '[:space:]' < "${RUNTIME_DIR}/llama-cpp-base-commit.txt")"
PATCH="${RUNTIME_DIR}/llama-cpp-explicit-post.patch"

echo "[QI] Base llama.cpp commit : ${COMMIT}"
echo "[QI] Loyal 6GB patch       : ${PATCH}"

# 1. Build QI native tools (qi + gguf2tdb)
if [[ -n "${ANDROID_NDK:-}" ]]; then
    API="${ANDROID_API:-30}"
    CC_BIN="${ANDROID_NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API}-clang"
    echo "[QI] Cross-compiling QI tools for Android ARM64 (API ${API})..."
    make -C "${ROOT_DIR}" clean
    make -C "${ROOT_DIR}" CC="${CC_BIN}" \
        CFLAGS="-std=c11 -D_GNU_SOURCE -O3 -fomit-frame-pointer -Wall -Wextra -Werror -march=armv8.2-a+dotprod+fp16" \
        LDFLAGS="-lm" \
        build/qi build/gguf2tdb
else
    echo "[QI] Building QI tools for host ($(uname -m))..."
    make -C "${ROOT_DIR}" build/qi build/gguf2tdb
fi

# 2. Fetch and patch llama.cpp at the exact Loyal 6GB commit
mkdir -p "${LLAMA_DIR}"
cd "${LLAMA_DIR}"
if [[ ! -d ".git" ]]; then
    echo "[QI] Fetching ggml-org/llama.cpp at ${COMMIT}..."
    git init
    git remote add origin https://github.com/ggml-org/llama.cpp.git
fi
git fetch --depth 1 origin "${COMMIT}"
git checkout --force FETCH_HEAD

QI_FLASH_PATCH="${RUNTIME_DIR}/qi-flash-stream.patch"
if git apply --check "${PATCH}" 2>/dev/null; then
    echo "[QI] Applying Loyal 6GB explicit-post Hadamard patch..."
    git apply "${PATCH}"
else
    echo "[QI] explicit-post patch already applied or checking reverse..."
    git apply --reverse --check "${PATCH}" >/dev/null 2>&1 || {
        echo "[QI] ERROR: explicit-post patch does not cleanly apply on ${COMMIT}" >&2
        exit 1
    }
fi

if [[ -f "${QI_FLASH_PATCH}" ]]; then
    if git apply --check "${QI_FLASH_PATCH}" 2>/dev/null; then
        echo "[QI] Applying QI Flash-as-RAM (zero MAP_POPULATE + per-node evict + top-down pin) patch..."
        git apply "${QI_FLASH_PATCH}"
    else
        git apply --reverse --check "${QI_FLASH_PATCH}" >/dev/null 2>&1 || {
            echo "[QI] ERROR: qi-flash-stream.patch does not cleanly apply" >&2
            exit 1
        }
    fi
fi

# 3. Configure and build llama-server (CPU ARM64 NEON/dotprod or host CPU)
BUILD_LLAMA="${LLAMA_DIR}/build-qi"
CMAKE_ARGS=(
    -B "${BUILD_LLAMA}"
    -DCMAKE_BUILD_TYPE=Release
    -DGGML_CUDA=OFF
    -DLLAMA_BUILD_TESTS=OFF
    -DLLAMA_BUILD_EXAMPLES=OFF
)

if [[ -n "${ANDROID_NDK:-}" ]]; then
    API="${ANDROID_API:-30}"
    echo "[QI] Configuring llama.cpp for Android ARM64 NDK (API ${API}, static self-contained)..."
    CMAKE_ARGS+=(
        -G Ninja
        -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK}/build/cmake/android.toolchain.cmake"
        -DANDROID_ABI=arm64-v8a
        -DANDROID_PLATFORM="android-${API}"
        -DANDROID_STL=c++_static
        -DBUILD_SHARED_LIBS=OFF
        -DGGML_OPENMP=OFF
        -DGGML_LLAMAFILE=OFF
        -DLLAMA_BUILD_TOOLS=ON
        -DLLAMA_OPENSSL=OFF
        -DLLAMA_CURL=OFF
        -DCMAKE_C_FLAGS="-march=armv8.2-a+dotprod+fp16"
        -DCMAKE_CXX_FLAGS="-march=armv8.2-a+dotprod+fp16"
    )
elif [[ "$(uname -o 2>/dev/null || true)" == "Android" ]]; then
    echo "[QI] Detected Termux native Android ARM64!"
    CMAKE_ARGS+=(
        -DGGML_OPENMP=OFF
    )
fi

cmake "${CMAKE_ARGS[@]}"
cmake --build "${BUILD_LLAMA}" -j"$(nproc)" --target llama-server llama-cli

echo ""
echo "[QI] Build complete!"
echo "  QI CLI        : ${ROOT_DIR}/build/qi"
echo "  GGUF->TDB     : ${ROOT_DIR}/build/gguf2tdb"
echo "  llama-server  : ${BUILD_LLAMA}/bin/llama-server"
echo ""
echo "Recommended low-RAM Android launch for Loyal 6GB:"
echo "  ${BUILD_LLAMA}/bin/llama-server \\"
echo "    --model loyal-6gb.gguf \\"
echo "    --alias loyal --ctx-size 4096 --gpu-layers 0 \\"
echo "    --no-mlock --mmap --cache-type-k q8_0 --cache-type-v q8_0 \\"
echo "    --jinja --reasoning-format deepseek \\"
echo "    --temp 1.0 --top-p 0.95 --top-k 20 --min-p 0 --presence-penalty 1.5 \\"
echo "    --host 127.0.0.1 --port 8080"
