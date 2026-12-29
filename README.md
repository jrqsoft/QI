<p align="center">
  <img src="assets/qi-banner-flash.jpg" alt="QI — O QI é medido pelo tamanho do Flash" width="340" />
  <img src="assets/qi-poster-diploma.jpg" alt="QI — Sem nuvem. Sem servidor. Só Flash e Cérebro." width="340" />
</p>

<h1 align="center">QI — Queiroz Intelligence</h1>

<p align="center">
  <strong>O QI aqui é medido pelo tamanho do Flash. Sem nuvem. Sem servidor.</strong><br/>
  <em>Flash-as-RAM · 64-bit Prompt Opcodes (0 push/pop) · Continuous Self-Learning in TiozaoDB · Android ARM64 Loyal 6GB (27B Ternary)</em>
</p>

---

## The 3-Layer Architecture

```text
User Prompt
   │
   ▼  [Layer 0: qi_prompt_opcode64 — 2.75 KB L1d table, ~179 ns/prompt]
   │  ADD + XOR positional weights (A != a, UTF-8 accents, . , ; : ! ? - / all distinct)
   │  Outputs: seq_op64 (exact order) + bag_op64 (order-free) + word_ops[]
   │
   ▼  [Layer 1: TiozaoDB Self-Learning Store (.tdbl) — ~1.64 us exact hit]
   │  • CERTA hit (seq_op64): answers instantly in microseconds — 27B never wakes up!
   │  • Miss: retrieves top-K validated contexts (CERTA/CONTEXTO) + negative antipatterns (ERRADA)
   │
   ▼  [Layer 2: TiozaoDB Flash-as-RAM Weight Pager (.tdb) + Loyal 6GB (TQ1_0)]
   │  • 64-bit sparse key space (2^64 addressable blocks, 64-byte cache-line descriptors)
   │  • 4KB-aligned sequential forward-pass layout on flash
   │  • O_DIRECT + 2-slot ping-pong double buffering -> flat, deterministic RAM ceiling
   │  • Native tdb_learn tool calling: the AI writes newly distilled contexts back to .tdbl
```

## Measured Numbers (2026-12-29, honest C11 bench — `qi_bare_metal.h` active)

### Real Android ARM64 Silicon (Poco, 8-core, UFS + `O_DIRECT`)

| Layer | Workload (measured on phone via Termux) | Measured Result |
|---|---|---|
| **CPU Pinning** | 8 cores online (`qi_bare_metal.h` top-down) | `CPU 0..1` OS-reserved · **Compute `CPU 7`** · **Flash-I/O `CPU 6`** |
| **Layer 0** (`qi_prompt_opcode64`) | 151 B prompt, 2M iters, 2.75 KB L1d (`0 stp/ldp/bl`) | **155.22 ns/prompt** (1.03 ns/byte, **0.91 GiB/s**) |
| **Layer 1** (`TiozaoDB .tdbl`) | Exact `CERTA` hit across 5,000 records on UFS | **4.25 µs/query** (bypasses 27B completely) |
| **Layer 2** (`TiozaoDB .tdb` Flash-as-RAM) | **1.00 GiB** (`5.09B TQ1_0` params), **`O_DIRECT: YES`**, 8 MiB ping-pong | **13.91 MiB peak `VmHWM`** (**73.6× less RAM**), **2.04 GiB/s** (`0.490 s`), `256/256` prefetch hits |

### Linux x86_64 Reference (4-core VM, `O_DIRECT: YES`)

| Layer | Workload | Measured Result |
|---|---|---|
| **Layer 0** (`qi_prompt_opcode64`) | 151 B prompt, 2M iters, 2.75 KB L1d (`0 push/pop/call`) | **111.48 ns/prompt** (0.74 ns/byte, **1.26 GiB/s**) |
| **Layer 1** (`TiozaoDB .tdbl`) | Exact `CERTA` hit across 5,000 records on disk | **1.48 µs/query** (bypasses 27B model) |
| **Layer 2** (`TiozaoDB .tdb` Flash-as-RAM) | **1.00 GiB** (`5.09B TQ1_0` params), `O_DIRECT` + ping-pong | **8.88 MiB peak `VmHWM`** (**115.3× less RAM**), **1.18 GiB/s**, `256/256` prefetch hits |

See [BENCHMARK.md](BENCHMARK.md) for the full verification report (including real Poco screenshot `assets/poco-arm64-bench.jpg`), [VERDICT-ANTIGRAVITY.md](VERDICT-ANTIGRAVITY.md) for the independent 50,000-lesson stress test & honest v0.3 limits, and physical limits.

---

## Quick Start

```bash
# Build everything (C11, zero external dependencies, -Wall -Wextra -Werror)
make all

# Run full test suite (opcode collision checks, TQ1_0 dot-product, GGUF->TDB, tamper EILSEQ, learning DB)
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

The official pinned `llama.cpp` commit (`1f1e6cb26a478c772d8d1c1d456f62ecd1a3be6c`), `explicit-post` Hadamard patch, and **QI v0.2.1 Flash-as-RAM + Adaptive 1/8 RAM Policy (`qi-flash-stream.patch`)** are bundled under `runtime/loyal-6gb/`:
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
./run_qi_android.sh test                         # Run all 6 C11 suites on Android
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

---

## Repository Layout

- `src/bare_metal_regs.h` — Lumina ARM64 AAPCS64 register & inline discipline (`BM_ALWAYS_INLINE`, `BM_HOT`, `BM_RESTRICT`, `BM_ALIGN64`, `BM_PREFETCH_R/W`)
- `src/bare_metal_luts.h` — Dual C11/C++17 precomputed L1/L2 LUTs (16 KB RoPE `TrigLut`, 128 KB × 2 FP16 `SiLU`/`Sigmoid` LUTs, 1.25 KB `TQ1_0` trit LUT — zero `libm` calls in hot loops)
- `src/qi_bare_metal.h` — Top-down OS-safe CPU pinning (keeps CPU 0/1 free for OS/IRQ/UI) + `bare_metal_regs.h` bindings
- `src/qi_prompt.h`, `src/qi_prompt.c` — Layer 0 L1d-resident `qi_prompt_opcode64` (`ADD + XOR`, `0` push/pop/call, full punctuation & UTF-8 weights)
- `src/qi_tdb.h`, `src/qi_tdb.c` — TiozaoDB Weight Pager (`.tdb`, `O_DIRECT` + ping-pong), native `TQ1_0` leaf microkernel (`0` calls), and Self-Learning Store (`.tdbl`)
- `src/qi_cli.c` — Unified `qi` CLI (`opcode`, `info`, `stream-bench`, `learn`, `query`, `dpo-export`)
- `tools/gguf2tdb.c` — Zero-dependency C11 GGUF v2/v3 → `.tdb` streaming converter
- `tools/qi_agent.py` — Stdlib-only interactive self-learning bridge for `Loyal 6GB` (`tdb_learn` tool calling)
- `runtime/loyal-6gb/` — Pinned `llama.cpp` commit + `llama-cpp-explicit-post.patch`
- `scripts/build_loyal_android.sh` — Turnkey Termux ARM64 / Android NDK / Linux build script
- `tests/qi_test.c`, `bench/qi_bench.c` — Automated tests and honest RAM/throughput benchmarks

## License

Apache License 2.0 (aligned with `LoyalAI/loyal-6gb` / Qwen 3.8 base model; see [LICENSE](LICENSE)).
