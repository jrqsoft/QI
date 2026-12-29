# QI — Honest Benchmark & Verification Report

> **Date:** 2026-12-29
> **Compiler:** `cc -std=c11 -O3 -Wall -Wextra -Werror -pthread`
> **Zero external libraries** (pure C11 + POSIX `pread`, `O_DIRECT`, `pthreads`).

---

## 1. Automated Verification (`make test`)

All 4 verification suites passed with zero compiler warnings:

1. **`test_prompt_opcode64`**:
   - Struct size verified: `sizeof(qi_l1_table_t) == 2816 B` (~2.75 KB, L1d-resident).
   - 12/12 adversarial pairs produced distinct `seq_op64` values (`Amor/Roma`, `amor/roma`, `Amor/amor`, `ovo/v`, `esse/""`, `Voce vai./?/!`, `Nao, espere!/Nao espere!`, `cafe/café`, `a mor/amor`, and swapped-word full prompts `Enviar 100 de Joao para Maria` vs `...Maria para Joao`).
   - Verified `bag_op64` matches reordered words while `seq_op64` distinguishes exact order.
2. **`test_tq1_0_microkernel`**:
   - Verified exact 54-byte `qi_block_tq1_0_t` packing (256 trits per block, matching `LoyalAI/loyal-6gb`).
   - Verified `qi_dot_tq1_0_f32` == float reference (`1.64000 == 1.64000`).
3. **`test_gguf_to_tdb_and_pager`**:
   - Converted a synthetic GGUF v3 file carrying `prism.hadamard.sign_mode = "explicit-post"` and out-of-order `TQ1_0` tensors into `.tdb`.
   - Verified forward-pass sorting (`token_embd -> blk.0 -> blk.1 -> output`), 4 KB alignment, `O_DIRECT` ping-pong streaming, FNV-1a tensor checksums, and **1-bit descriptor tamper rejection (`-EILSEQ`)**.
4. **`test_self_learning_db`**:
   - Verified persistence across close/reopen, instant `CERTA` exact hit, `ERRADA` override + antipattern retrieval, partial word-overlap `CONTEXTO` recall, and DPO JSONL (`chosen`/`rejected`) export.

---

## 2. Measured Performance — Real Android ARM64 Silicon (Poco, 2026-12-29)

Measured directly on real **Android ARM64 hardware (Poco, 8-core, UFS flash, Termux, release `v0.1.1-android-arm64`)**:

- **Tests (`./run_qi_android.sh test`):** **5/5 `ALL TESTS PASSED`** (including `TrigLut max_err=8.34e-07`, `TQ1_0` dot-product, `GGUF->TDB` + tamper `-EILSEQ`, and `.tdbl` self-learning + DPO export).
- **Top-down OS-safe pinning:** `CPUs online: 8` → `CPU 0..1` reserved for Android OS/IRQ/UI · **Compute pinned to `CPU 7`** · **Flash-I/O pinned to `CPU 6`**.

| Benchmark (Poco Android ARM64) | Measured Metric | Details |
|---|---|---|
| **Layer 0: `qi_prompt_opcode64`** | **155.22 ns / prompt** | 151 B prompt, 2M iters, **1.03 ns/byte**, **0.91 GiB/s**, 2,816 B L1d, **`0 stp / 0 ldp / 0 bl`** |
| **Layer 1: TiozaoDB `.tdbl` exact hit** | **4.25 µs / query** | 5,000 records on UFS — answers without waking the 27B model |
| **Layer 2: TiozaoDB `.tdb` Flash-as-RAM** | **13.91 MiB peak `VmHWM`** | Streamed **1,024.00 MiB** (`5.09B TQ1_0` params) via **`O_DIRECT: YES`** through fixed **8.00 MiB** ping-pong arena in **0.490 s** (**2.04 GiB/s**, `256/256` prefetch hits, **73.6× less RAM**) |

<p align="center">
  <img src="assets/poco-arm64-bench.jpg" alt="Real Poco Android ARM64 QI benchmark output (2.04 GiB/s O_DIRECT in 13.91 MiB VmHWM)" width="360" />
</p>

---

## 3. Linux x86_64 Reference & Assembly Audit (`make bench` + `objdump -d` / `llvm-objdump -d`)

- **Top-down OS-safe pinning (`src/qi_bare_metal.h`):** 4 CPUs online → `CPU 0..1` reserved for OS/IRQ/UI, **Compute pinned to `CPU 3`**, **Flash-I/O pinned to `CPU 2`**.
- **x86_64 assembly audit (`objdump -d`):** `qi_prompt_opcode64` = **`0` `push` / `0` `pop` / `0` `call`**; `qi_dot_tq1_0_f32` = **`0` `call`**.
- **Android ARM64 (`aarch64-linux-android30`, `-march=armv8.2-a+dotprod+fp16`) assembly audit (`llvm-objdump -d`):**
  - `qi_prompt_opcode64` = **`0` `stp` / `0` `ldp` / `0` `bl` / `0` stack touches** (runs strictly in caller-saved `x8..x17` + `prfm pldl2keep`, matching `bare_metal_regs.h`).
  - `qi_dot_tq1_0_f32` = **`0` `bl`**.
  - All 6 stripped Android ARM64 executables (`qi`, `gguf2tdb`, `qi_test`, `qi_bench`, patched Loyal 6GB `llama-server`, `llama-cli`) depend ONLY on Android system `[libc.so, libm.so, libdl.so]` via `/system/bin/linker64` (zero external `.so`).

| Benchmark (x86_64 VM) | Measured Metric | Details |
|---|---|---|
| **Layer 0: `qi_prompt_opcode64`** | **111.48 ns / prompt** | 151 B prompt, 2M iters, **0.74 ns/byte**, **1.26 GiB/s**, 2,816 B L1d table, **`0` push/pop** |
| **Layer 1: TiozaoDB `.tdbl` exact hit** | **1.48 µs / query** | 5,000 records on disk — answers without waking the 27B model |
| **Layer 2: TiozaoDB `.tdb` Flash-as-RAM** | **8.88 MiB peak `VmHWM`** | Streamed **1,024.00 MiB** (`5.09B TQ1_0` params) via `O_DIRECT` through fixed **8.00 MiB** ping-pong arena in **0.846 s** (**1.18 GiB/s**, `256/256` prefetch hits, **115.3× less RAM**) |

---

## 3. Honest Physical Limits (Android Deployment)

- **Why Flash-as-RAM works on 4 GB / 6 GB phones:** Android's Low Memory Killer (LMK) kills processes whose RSS balloons to 6+ GB. With `O_DIRECT` + a fixed 2-slot arena, weight RAM stays flat regardless of whether the `.tdb` file is 6 GB (`Loyal 6GB`), 20 GB (70B), or 100 GB (MoE).
- **Real speed ceiling for dense 6.16 GB decode (batch = 1):** every generated token reads all 6.16 GB of weights once from flash:
  - **UFS 4.0** (~3.8 GB/s sequential): ~**0.55–0.62 tok/s** ceiling.
  - **UFS 3.1** (~1.8 GB/s sequential): ~**0.25–0.30 tok/s** ceiling.
  - **Prefill (prompt processing):** processes all prompt tokens in a single pass over the weights, so flash read cost amortizes across the entire prompt.
  - **Layer 1 bypass (`CERTA` hits):** repeated/learned queries resolve in **~1.6 µs** with **0 bytes** of model weights read from flash.
  - **Future MoE scaling:** sparse `expert_id` indexing in `qi_tdb_entry_t` allows reading only active experts (~10–15% of total weights per token), breaking the dense flash bandwidth wall while keeping the same fixed RAM ceiling.
- **NAND flash wear:** streaming weights is **100% read-only** (zero program/erase cycles on flash). Only `.tdbl` learning appends write tiny kilobyte records.
