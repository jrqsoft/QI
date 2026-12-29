<p align="center">
  <img src="assets/qi-banner-flash.jpg" alt="QI — O QI é medido pelo tamanho do Flash" width="260" />
  <img src="assets/gazeta-do-tiozao-qi.jpg" alt="Gazeta do Tiozão — Queiroz Intelligence (QI)" width="260" />
  <img src="assets/qi-poster-diploma.jpg" alt="QI — Sem nuvem. Sem servidor. Só Flash e Cérebro." width="260" />
</p>

<h1 align="center">QI — Queiroz Intelligence (v0.3)</h1>

<p align="center">
  <strong>O QI aqui é medido pelo tamanho do Flash. Sem nuvem. Sem servidor.</strong><br/>
  <em>Flash-as-RAM · 64-bit Prompt Opcodes (0 push/pop) · Transactional Flash Vault (O(1) 16B Index + Undo/Redo + &lt;4 GiB ESP32/FAT32 Rollover) · Android ARM64 Loyal 6GB</em>
</p>

---

## The 3-Layer Architecture

```text
User Prompt
   │
   ▼  [Layer 0: qi_prompt_opcode64 — 2.75 KB L1d table, ~111–155 ns/prompt, 0 push/pop]
   │  ADD + XOR positional weights (A != a, UTF-8 accents, . , ; : ! ? - / all distinct)
   │  Outputs: exact seq_op64 + bag_op64 + stopword-filtered & case-folded word_ops[]
   │
   ▼  [Layer 1: Transactional Flash Vault (`qi_vault`, v0.3) — 3.85 us O(1) hit @ 50,000 lessons]
   │  • Quarantine Staging Cache (`staging.tdbl` + `staging.state`): stage / undo / redo / discard / commit
   │  • Contiguous < 4 GiB Rollover (`YYYYMMDDHHMMSS.tdbl`, 3.9375 GiB cap -> native uint32_t for ESP32 & FAT32)
   │  • 16-Byte O(1) Hash Index (`qi_master.idx`, 4 slots per 64 B cache line -> 2.85 MiB RSS @ 50k lessons!)
   │  • CERTA hit: zero-copy dispatch to audio hook (`qi_audio_hook`) in microseconds — 27B never wakes up!
   │
   ▼  [Layer 2: TiozaoDB Flash-as-RAM Weight Pager (.tdb) + Loyal 6GB (TQ1_0)]
   │  • 64-bit sparse key space (2^64 addressable blocks, 64-byte cache-line descriptors)
   │  • 4KB-aligned sequential forward-pass layout on flash
   │  • O_DIRECT + 2-slot ping-pong double buffering + adaptive 1/8 RAM ceiling & anti-LMK guard
   │  • Native tdb_learn tool calling: the AI stages newly distilled contexts for human commit
```

## Measured Numbers (2026-12-29, honest C11 bench — `qi_bare_metal.h` active)

### Real Android ARM64 Silicon (Poco, 8-core, 11.3 GiB RAM, UFS + `O_DIRECT`, `v0.3.2-android-arm64`)

| Layer | Workload (measured on phone via Termux — **9/9 tests PASS**) | Measured Result |
|---|---|---|
| **CPU Pinning & 1/8 RAM** | 8 cores online (`qi_bare_metal.h` top-down) | `CPU 0..1` OS-reserved · **Compute `CPU 7`** · **Flash-I/O `CPU 6`** · ceiling `1,414 MiB` (`LMK halvings=0`) |
| **Layer 0** (`qi_prompt_opcode64`) | 151 B prompt, 2M iters, 2.75 KB L1d (`0 stp/ldp/bl`) | **`138.36 ns/prompt`** (`0.92 ns/byte`, **`1.02 GiB/s`**) |
| **Layer 1** (`TiozaoDB .tdbl`, 5k) | Exact `CERTA` hit across 5,000 records on UFS | **`p50 4.08 µs` · `p95 4.31 µs` · `p99 4.54 µs`** (`4.32 µs` avg) |
| **Layer 1** (`qi_vault` **1,000,000 lessons!**) | `2,097,152 × 16 B` (`32.00 MiB`, `47.68%` load), ingested in `18.84 s` | **HIT `p50 4.69 µs` / `p99 7.31 µs`** · **MISS `p50 1.62 µs` / `p99 2.08 µs`** (`5k/5k`) · **`36.37 MiB` `VmRSS`** (`56.58 MiB` `VmHWM`) |
| **Layer 2** (`TiozaoDB .tdb` Flash-as-RAM) | **1.00 GiB** (`5.09B TQ1_0` params), **`O_DIRECT: YES`**, 8 MiB ping-pong | **`2.06 GiB/s`** (`0.485 s`) / **`12.47 MiB` `VmRSS`** (**82.1× less RAM**), `256/256` prefetch hits |

### Side-by-Side at 1,000,000 Committed Lessons (`qi_bench 1000000`, `v0.3.2` — Pure CPU)

| Hardware | Ingest 1M | `qi_master.idx` (`47.68%` load) | HIT (`p50` / `p95` / `p99`) | MISS (`p50` / `p95` / `p99`) | `VmRSS` / `VmHWM` | Concurrency (`rename` atomic) |
|---|---:|---|---:|---:|---:|---|
| **Linux x86_64** (4 CPUs VM) | `12.19 s` | `32.00 MiB` (`2,097,152` slots) | **`3.09` / `3.74` / `5.18 µs`** | **`0.80` / `1.01` / `1.17 µs`** | `41.36` / `57.33 MiB` | `12,452/12,452` OK (`0` err) |
| **Poco Android ARM64** (8 CPUs + UFS, 11% bat. + 20 apps) | **`18.84 s`** | `32.00 MiB` (`2,097,152` slots) | **`4.69` / `5.92` / `7.31 µs`** | **`1.62` / `1.85` / `2.08 µs`** | **`36.37` / `56.58 MiB`** | **`1,831/1,831` OK (`0` err)** |

<p align="center">
  <img src="assets/poco-arm64-tests-v032.jpg" alt="Real Poco Android ARM64: 9/9 ALL TESTS PASSED (1,831 atomic concurrent opens, 0 errors) + 138.85 ns/prompt" width="320" />
  <img src="assets/poco-arm64-1m-bench.jpg" alt="Real Poco Android ARM64: 1,000,000 lessons in 18.84s (HIT p99=7.31 us, MISS p99=2.08 us, 36.37 MiB RSS) + 1 GiB O_DIRECT" width="320" />
</p>

### Linux x86_64 Reference (4-core VM, `O_DIRECT: YES`)

| Layer | Workload | Measured Result |
|---|---|---|
| **Layer 0** (`qi_prompt_opcode64`) | 151 B prompt, 2M iters, 2.75 KB L1d (`0 push/pop/call`) | **111.48–131.81 ns/prompt** (**1.07–1.26 GiB/s**) |
| **Layer 1** (`TiozaoDB .tdbl` / `qi_vault`) | Exact `CERTA` hit (`5k` / `50k` / `1,000,000` recs $O(1)$) | **1.40 µs** (5k) · **3.85 µs** (50k) · **`p50 2.80 µs` / `p99 5.72 µs`** (1M) |
| **Layer 2** (`TiozaoDB .tdb` Flash-as-RAM) | **1.00 GiB** (`5.09B TQ1_0` params), `O_DIRECT` + ping-pong | **8.88–8.90 MiB peak `VmHWM`** (**115× less RAM**), **0.93–1.18 GiB/s**, `256/256` prefetch hits |

See [BENCHMARK.md](BENCHMARK.md) for the full verification report (including real Poco screenshot `assets/poco-arm64-bench.jpg`), [VERDICT-ANTIGRAVITY.md](VERDICT-ANTIGRAVITY.md) for the 50k audit, and [STRESS-1M-v0.3.md](STRESS-1M-v0.3.md) for the complete **1,000,000-lesson stress test, concurrency race proof & v0.3.1 fixes**.

---

## Quick Start

```bash
# Build everything (C11, zero external dependencies, -Wall -Wextra -Werror)
make all

# Run full test suite (9 C11 suites: opcode collisions, TQ1_0, LUTs, 1/8 RAM, QIAU, GGUF->TDB, learning, vault rollover & atomic concurrency)
make test

# Run honest benchmark suite (measures real /proc/self/status VmRSS & VmHWM)
make bench
```

### Convert any GGUF (including `LoyalAI/loyal-6gb`) to TiozaoDB (`.tdb`)

```bash
./build/gguf2tdb loyal-6gb.gguf loyal-6gb.tdb
./build/qi info loyal-6gb.tdb
./build/qi stream-bench loyal-6gb.tdb
```

### Build or Run on Android ARM64 (Termux / `adb shell` — Zero External `.so`)

The official pinned `llama.cpp` commit (`1f1e6cb26a478c772d8d1c1d456f62ecd1a3be6c`), `explicit-post` Hadamard patch, and **QI Flash-as-RAM + Adaptive 1/8 RAM Policy (`qi-flash-stream.patch`)** are bundled under `runtime/loyal-6gb/`:
- **`QI_FLASH_STREAM=1`:** disables startup `MAP_POPULATE` (zero upfront boot allocation), prefetches the next weight tensor (`MADV_WILLNEED`) during compute, and immediately evicts interior pages of tensors beyond the budget (`MADV_DONTNEED` + `POSIX_FADV_DONTNEED`).
- **`QI_CACHE_BUDGET_MB=auto` (Adaptive 1/8 RAM Ceiling + Anti-LMK Guard):** computes `clamp(MemTotal / 8, 32 MiB, 1536 MiB)` (**4 GB → 512 MiB**, **6 GB → 768 MiB**, **8 GB → 1 GiB**, **12 GB → 1.5 GiB**) as an **on-demand ceiling** (not upfront boot allocation). If Android `MemAvailable` drops under pressure (`MemAvailable < 2 × budget`), the ceiling **halves progressively down to 32 MiB** instead of letting LMK kill the process. Set `QI_CACHE_BUDGET_MB=0` for extreme zero-cache streaming.
- **`QI_PIN_TOPDOWN=1`:** pins `ggml` worker threads top-down from `ncpu - 1` (Android Prime/Performance cores) while leaving `CPU 0..1` free for OS/IRQ/UI.

```bash
# On Android Termux (native ARM64) or Linux host:
./scripts/build_loyal_android.sh

# Or cross-compile self-contained Android ARM64 (API 30, dotprod+fp16) with Android NDK:
ANDROID_NDK=/path/to/android-ndk ./scripts/build_loyal_android.sh
```

Using the Android ARM64 runner (`android/run_qi_android.sh`) directly on the phone (Termux or `/data/local/tmp/qi`):

```sh
./run_qi_android.sh policy                       # Inspect live 1/8 RAM ceiling & anti-LMK status
./run_qi_android.sh test                         # Run all 9 C11 suites on Android
./run_qi_android.sh bench                        # Measure real VmRSS/VmHWM on UFS flash
./run_qi_android.sh convert loyal-6gb.gguf loyal-6gb.tdb
./run_qi_android.sh serve loyal-6gb.gguf 4096 4  # Launch Loyal 6GB with QI_FLASH_STREAM=1 + 1/8 adaptive cap
```

### Run the Interactive Self-Learning QI Agent + Real-Time Audio Hook

```bash
# Text-only:
python3 tools/qi_agent.py --db qi_memory.tdbl --server http://127.0.0.1:8080

# Plugged straight into the Tiozao real-time audio generator (16-byte binary header ["QIAU"][len][seq_op64] + UTF-8):
python3 tools/qi_agent.py --db qi_memory.tdbl --server http://127.0.0.1:8080 --audio-fifo /tmp/tiozao_audio.fifo

# Or via C11/NDK zero-copy callback (`src/qi_audio_hook.h`):
#   qi_audio_register_cb(my_audio_cb, ctx);  // receives direct `text_ptr`, `text_len`, `seq_op64`
```

- Streams `Loyal 6GB` tokens live to the screen and fires the audio hook immediately on every sentence boundary (`. ! ? \n`) — or in **~4 µs** on a `TiozaoDB` `CERTA` cache hit!
- Mark answers **`CERTA`** (instant microsecond recall next time) or **`ERRADA`** + correction (stored as negative antipattern + exportable to DPO JSONL via `./build/qi dpo-export qi_memory.tdbl dpo.jsonl`).
- The AI can call `tdb_learn` directly to save newly synthesized contexts into `.tdbl`.

### Transactional Flash Vault (v0.3 — Quarantine Cache + `< 4 GiB` ESP32/FAT32 Rollover + O(1) Index)

```bash
# 1. Stage new lessons into quarantine cache (main vault is NEVER contaminated!)
./build/qi vault-stage ./my_vault CERTA "Qual o teto de arquivo no ESP32?" "4 GiB (offset uint32_t nativo)."
./build/qi vault-stage ./my_vault CERTA "Alucinacao temporaria" "Texto errado para testar undo."

# 2. Time-travel inside staging cache (aprender / desaprender / voltar / avancar)
./build/qi vault-undo ./my_vault      # Desfaz a alucinacao
./build/qi vault-status ./my_vault    # Verifica cursor=1/2, segmentos e indice O(1)

# 3. Human-approved COMMIT -> appends contiguously into YYYYMMDDHHMMSS.tdbl (< 4 GiB) + updates 16-byte qi_master.idx
./build/qi vault-commit ./my_vault

# 4. Instant O(1) lookup (3.85 us @ 50,000 lessons, 2.85 MiB VmRSS) + zero-copy audio hook
./build/qi vault-query ./my_vault "Qual o teto de arquivo no ESP32?"
```

### Spawn Isolated CPU-Only "Pet QI" Instances with Docker

```bash
docker build -t qi:v0.3 .
docker run --rm qi:v0.3 qi_test
docker run --rm -v "$PWD/pet_vault:/vault" qi:v0.3 qi vault-status /vault
```

---

## Repository Layout

- `src/bare_metal_regs.h` — Lumina ARM64 AAPCS64 register & inline discipline (`BM_ALWAYS_INLINE`, `BM_HOT`, `BM_RESTRICT`, `BM_ALIGN64`, `BM_PREFETCH_R/W`)
- `src/bare_metal_luts.h` — Dual C11/C++17 precomputed L1/L2 LUTs (16 KB RoPE `TrigLut`, 128 KB × 2 FP16 `SiLU`/`Sigmoid` LUTs, 1.25 KB `TQ1_0` trit LUT — zero `libm` calls in hot loops)
- `src/qi_bare_metal.h` — Top-down OS-safe CPU pinning (keeps CPU 0/1 free for OS/IRQ/UI) + `bare_metal_regs.h` bindings
- `src/qi_prompt.h`, `src/qi_prompt.c` — Layer 0 L1d-resident `qi_prompt_opcode64` (`ADD + XOR`, `0` push/pop/call on x86_64, `0` stp/ldp/bl on ARM64, full punctuation & UTF-8 weights + v0.3 stopword/case-fold context `word_ops[]`)
- `src/qi_vault.h`, `src/qi_vault.c` — v0.3 Transactional Flash Vault (quarantine staging with undo/redo/discard/commit, `< 4 GiB` contiguous numeric rollover for ESP32/FAT32, 16-byte $O(1)$ hash index)
- `src/qi_audio_hook.h`, `src/qi_audio_hook.c` — Zero-copy C11 audio callback + 16-byte `QIAU` binary FIFO wire header + 1-cycle IEEE-754 half-table sign-bit helper
- `src/qi_tdb.h`, `src/qi_tdb.c` — TiozaoDB Weight Pager (`.tdb`, `O_DIRECT` + ping-pong + 1/8 adaptive RAM ceiling & anti-LMK guard), native `TQ1_0` leaf microkernel (`0` calls), and Self-Learning Store (`.tdbl`)
- `src/qi_cli.c` — Unified `qi` CLI (`policy`, `opcode`, `info`, `stream-bench`, `vault-*`, `learn`, `query`, `dpo-export`)
- `Dockerfile` — Lean multi-stage container for spawning isolated pure-CPU QI instances
- `tools/gguf2tdb.c` — Zero-dependency C11 GGUF v2/v3 → `.tdb` streaming converter
- `tools/qi_agent.py` — Stdlib-only interactive self-learning bridge for `Loyal 6GB` (`tdb_learn` tool calling + non-blocking audio hook)
- `runtime/loyal-6gb/` — Pinned `llama.cpp` commit + `llama-cpp-explicit-post.patch` + `qi-flash-stream.patch`
- `scripts/build_loyal_android.sh` — Turnkey Termux ARM64 / Android NDK / Linux build script
- `tests/qi_test.c`, `bench/qi_bench.c` — Automated tests (8 suites) and honest RAM/throughput benchmarks

## License

Apache License 2.0 (aligned with `LoyalAI/loyal-6gb` / Qwen 3.8 base model; see [LICENSE](LICENSE)).
