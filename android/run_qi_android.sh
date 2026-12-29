#!/system/bin/sh
# QI — Queiroz Intelligence (Android ARM64 Runner)
# Works in Termux OR plain `adb shell` under /data/local/tmp/qi

set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="${DIR}:${LD_LIBRARY_PATH:-}"
export TMPDIR="${TMPDIR:-${DIR}}"
cd "${DIR}"

case "${1:-help}" in
  test)
    echo "[QI Android ARM64] Running unit & integrity test suite..."
    "${DIR}/qi_test"
    ;;
  bench)
    echo "[QI Android ARM64] Running honest RAM & Flash-as-RAM benchmark..."
    "${DIR}/qi_bench"
    ;;
  convert)
    if [ -z "${2:-}" ] || [ -z "${3:-}" ]; then
      echo "Usage: $0 convert <loyal-6gb.gguf> <loyal-6gb.tdb>"
      exit 1
    fi
    "${DIR}/gguf2tdb" "$2" "$3"
    ;;
  policy)
    "${DIR}/qi" policy
    ;;
  serve)
    MODEL="${2:-${DIR}/loyal-6gb.gguf}"
    CTX="${3:-4096}"
    THREADS="${4:-4}"
    if [ ! -f "${MODEL}" ]; then
      echo "Model not found: ${MODEL}"
      echo "Download Loyal 6GB from: https://huggingface.co/LoyalAI/loyal-6gb"
      exit 1
    fi
    export QI_FLASH_STREAM="${QI_FLASH_STREAM:-1}"
    export QI_CACHE_BUDGET_MB="${QI_CACHE_BUDGET_MB:-auto}"
    export QI_PIN_TOPDOWN="${QI_PIN_TOPDOWN:-1}"
    echo "[QI Android ARM64] Starting Loyal 6GB (QI_FLASH_STREAM=${QI_FLASH_STREAM}, QI_CACHE_BUDGET_MB=${QI_CACHE_BUDGET_MB}, QI_PIN_TOPDOWN=${QI_PIN_TOPDOWN}, ctx=${CTX}, threads=${THREADS})..."
    exec "${DIR}/llama-server" \
      --model "${MODEL}" \
      --alias loyal \
      --ctx-size "${CTX}" \
      --threads "${THREADS}" \
      --gpu-layers 0 \
      --no-mlock \
      --mmap \
      --cache-type-k q8_0 \
      --cache-type-v q8_0 \
      --jinja \
      --reasoning-format deepseek \
      --temp 1.0 \
      --top-p 0.95 \
      --top-k 20 \
      --min-p 0 \
      --presence-penalty 1.5 \
      --host 127.0.0.1 \
      --port 8080
    ;;
  *)
    echo "QI — Queiroz Intelligence (Android ARM64)"
    echo "Commands:"
    echo "  $0 policy                                 # Show live 1/8 RAM ceiling & anti-LMK status"
    echo "  $0 test                                   # Run all 6 C11 tests on Android"
    echo "  $0 bench                                  # Run real VmRSS/VmHWM Flash-as-RAM bench"
    echo "  $0 convert <model.gguf> <model.tdb>       # Convert GGUF -> 4KB-aligned TiozaoDB"
    echo "  $0 serve <loyal-6gb.gguf> [ctx] [threads] # Start Loyal 6GB (1/8 adaptive RAM + anti-LMK)"
    echo "  ${DIR}/qi opcode \"Voce vai?\"              # Run 0-stp/ldp ARM64 prompt opcode64"
    echo "  ${DIR}/qi learn mem.tdbl CERTA ...        # Record validated knowledge"
    echo "  ${DIR}/qi query mem.tdbl \"...\"            # Instant microsecond lookup"
    ;;
esac
