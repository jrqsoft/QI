# QI v0.3 (`qi_vault`) — Relatório de Estresse em 1.000.000 de Lições

> **Repositório:** `https://github.com/jrqsoft/QI`
> **Commit / Release auditados:** `355afd4` (`v0.3.0-android-arm64`, Apache-2.0)
> **Data:** 2026-12-29
> **Compilador:** `cc -std=c11 -O3 -fomit-frame-pointer -Wall -Wextra -Werror -pthread`
> **Ambiente da medição:** Linux x86_64 (4 CPUs, CPU pura, zero GPU, armazenamento local). *Nota: a medição de `p50`/`p99` em UFS no Poco ARM64 permanece pendente de execução direta no aparelho físico.*

> [!IMPORTANT]
> **Veredito executivo:** A arquitetura $O(1)$ de 16 bytes do `qi_vault` segurou **1.000.000 de lições reais** em **11,54 s** de ingestão, com **0 colisões de `seq_op64`**, **`p99 = 5,72 µs` (HIT)** / **`1,08 µs` (MISS)** e **100% de integridade `QIAU` 16 B sob *cache thrashing***. O estresse também cumpriu seu papel ao expor **2 rachaduras reais** para correção cirúrgica na **`v0.3.1`**: (1) `22,5%` de falhas de `open` (`-EINVAL`/`-EIO`) sob concorrência de `vault-commit` por uso de `O_TRUNC` direto; (2) resgate de contexto zerado em frases curtas compostas 100% por *stopwords*.

---

## 1. Carga, Fator de Carga e Probes do `qi_master.idx` (16 B / slot)

Inserção real de **1.000.000 de lições** via `qi_vault_stage()` + `qi_vault_commit()` (lotes de 10.000 com `fsync`), gerando `215,13 MiB` no segmento contíguo `20261229140813.tdbl` e `32,00 MiB` no `qi_master.idx`.

| Lições (`N`) | Tempo Acumulado | Capacidade (`slots`) | Tamanho `qi_master.idx` | Fator de Carga | Colisões de Bucket (`displaced`) | Probes HIT (méd / máx) | Probes MISS (méd / máx) |
|---:|---:|---:|---:|---:|---:|---:|---:|
| **100.000** | `0,76 s` | `262.144` (`2^18`) | `4,00 MiB` | `38,15%` | `19.022` (`19,02%`) | `1,308` / `20` | `1,807` / `29` |
| **250.000** | `2,10 s` | `524.288` (`2^19`) | `8,00 MiB` | `47,68%` | `59.374` (`23,75%`) | `1,451` / `29` | `2,324` / `37` |
| **500.000** | `4,69 s` | `1.048.576` (`2^20`) | `16,00 MiB` | `47,68%` | `119.257` (`23,85%`) | `1,455` / `33` | `2,323` / `36` |
| **1.000.000** | **`11,54 s`** | **`2.097.152` (`2^21`)** | **`32,00 MiB`** | **`47,68%`** | **`238.753` (`23,88%`)** | **`1,457` / `33`** | **`2,327` / `49`** |

### Observações técnicas do índice
- **Por que `32,00 MiB` e não `16 MiB` em 1M:** Em `v_ht_upsert()`, a tabela dobra sempre que `(ht_count + 1) * 2 >= ht_cap` (teto estrito de **50% de carga**). Ao ultrapassar `524.288` registros, a tabela salta de `2^20` (`16 MiB`) para `2^21` (`32 MiB`), cravando o fator de carga em **`47,68%`** em 1M e segurando a média em **`1,457` probes** (cabe dentro de uma única cache line de 64 B na imensa maioria das buscas).
- **Throughput sustentado de ingestão:** ~`86.655` lições/segundo incluindo `qi_prompt_analyze`, escrita em `staging.tdbl` + `pwrite` em `staging.state`, cópia para o segmento principal, `fsync`, atualização da hash e gravação do `qi_master.idx`.

---

## 2. Latência (`p50` / `p95` / `p99` / `max`) e RAM Real (`VmRSS` / `VmHWM`)

Amostra de `5.000` consultas de HIT espalhadas pseudoaleatoriamente por todo o cofre + `5.000` consultas de MISS em cada marco:

| Lições (`N`) | HIT `p50` | HIT `p95` | HIT `p99` | HIT `max` | MISS `p50` | MISS `p95` | MISS `p99` | MISS `max` | `VmRSS` (bruto* / vault est.) | `VmHWM` (pico bruto*) |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **100.000** | `2,48 µs` | `4,06 µs` | `6,37 µs` | `64,10 µs` | `0,65 µs` | `0,84 µs` | `0,98 µs` | `26,66 µs` | `5,57 MiB` / `~4,8 MiB` | `7,77 MiB` |
| **250.000** | `2,64 µs` | `4,30 µs` | `5,54 µs` | `74,66 µs` | `0,73 µs` | `0,94 µs` | `1,10 µs` | `28,87 µs` | `11,86 MiB` / `~9,9 MiB` | `19,76 MiB` |
| **500.000** | `2,85 µs` | `4,58 µs` | `7,40 µs` | `50,39 µs` | `0,75 µs` | `0,97 µs` | `1,11 µs` | `30,74 µs` | `22,76 MiB` / `~18,8 MiB` | `38,72 MiB` |
| **1.000.000** | **`2,80 µs`** | **`4,40 µs`** | **`5,72 µs`** | `90,18 µs` | **`0,71 µs`** | **`0,93 µs`** | **`1,08 µs`** | `39,38 µs` | **`40,71 MiB` / `~32,7 MiB`** | `76,38 MiB` |

*\*Transparência sobre memória:*
- O processo de benchmark aloca um vetor próprio `all_ops[1.000.000]` (`8,00 MiB` em RAM) para auditar colisões de `seq_op64` ao final da execução. Subtraindo esses `8,00 MiB`, o **`VmRSS` líquido do `qi_vault` em 1M é `~32,7 MiB`** (`32,00 MiB` do `qi_master.idx` + `~0,7 MiB` de código/stack/buffers).
- **Pico de `VmHWM` no *rehash*:** Durante `v_ht_grow()` (`16 MiB → 32 MiB`), a tabela antiga e a nova coexistem na memória antes do `free(old)`, gerando pico transitório de `48 MiB` de índice (`+16 MiB` acima do regime estacionário). Em aparelhos de RAM restrita ou futuros bancos > 4M, vale documentar esse teto ou evoluir para `mmap` / *rehash* em disco.

---

## 3. Concorrência (`stage`/`undo`/`redo`/`commit` × `query`) e Rollover `< 4 GiB`

### 3.1 Corrida Multiprocesso — **RACHADURA REAL #1**

> [!WARNING]
> **Defeito comprovado na v0.3.0:** Sob concorrência real entre escritor (`stage`/`undo`/`redo`/`commit`) e leitor (`open` + `vault-query`), **22,5% das aberturas concorrentes falharam com `-EINVAL` ou `-EIO`**.

| Métrica da Corrida Multiprocesso | Resultado Medido |
|---|---:|
| Aberturas bem-sucedidas (`open_ok`) | `5.417` |
| Leituras corretas (`query_ok`) | `5.417` |
| Leituras rasgadas / payload incorreto (`query_torn_mismatch`) | **`0`** |
| Falhas de abertura `-EINVAL` (`open_EINVAL`) | **`1.366`** |
| Falhas de abertura `-EIO` (`open_EIO`) | **`205`** |
| Falhas de checksum `-EILSEQ` (`open_EILSEQ`) | `0` |

- **Diagnóstico exato:** `v_save_index()` (`src/qi_vault.c`) e `v_save_manifest()` abrem o arquivo de destino com `O_WRONLY | O_CREAT | O_TRUNC`. Durante a janela entre o truncamento e o término da gravação do `qi_master.idx` / `qi_manifest.bin`, qualquer leitor paralelo enxerga 0 bytes ou um arquivo incompleto. O cabeçalho e o FNV-1a impediram qualquer corrupção silenciosa (`query_torn_mismatch = 0`), mas a chamada `qi_vault_open()` falha.
- **Correção planejada (`v0.3.1`):** Persistência atômica via `write(<arquivo>.tmp) → fsync() → rename(<arquivo>.tmp, <arquivo>)` (+ lock `flock()` opcional em escrita/staging) para garantir **zero `-EINVAL` e zero `-EIO`** para leitores simultâneos.

### 3.2 Rollover `< 4 GiB` (`uint32_t` nativo ESP32 / FAT32)
- **Teto padrão:** `0xFC000000` (`3,9375 GiB`).
- **Teste de borda aritmética:** `near_end = cap - 128`, `rec_sz = 256` → dispara rollover (`1`), overflow de `uint32_t` (`0`).
- **Teste real multi-segmento:** `1.840` registros gravados com teto reduzido (`64 KiB`) geraram **`4` segmentos numéricos sequenciais** (`YYYYMMDDHHMMSS.tdbl`), todos legíveis em $O(1)$ via `(segment_id, offset32)`.

---

## 4. Regressão de Edge Cases (Stopwords PT/EN + Caixa + DPO) — **RACHADURA REAL #2**

| Caso de Teste | `word_ops` | Hit Exato (`seq_op64`) | Contextos (`ctx_hits`) | `top_score` | Status |
|---|---:|---:|---:|---:|---|
| Typo 1 letra (`push → psh`) | `4` | `0` | `1` | `300` (`CERTA`) | **PASS** |
| Troca de pontuação (`? → !`) | `4` | `0` | `1` | `400` (`CERTA`) | **PASS** |
| Troca de caixa (`ARM64 → arm64`) | `4` | `0` | `1` | `400` (`CERTA`) | **PASS** |
| Entrada `ERRADA` (antipadrão) | `6` | `0` | `1` | `10.650` (`ERRADA`) | **PASS** |
| Exportação DPO JSONL (`chosen`/`rejected`) | — | — | `pairs = 1` | — | **PASS** |
| Frase só stopwords EXATA (`"O que e isso?"`) | `0` | `1` | `1` | `10.000` (`CERTA`) | **PASS** |
| **Frase só stopwords CONTEXTO (`"O que e isso!"`)** | **`0`** | **`0`** | **`0`** | **`0` (`NONE`)** | **FAIL** |

> [!WARNING]
> **Defeito comprovado na v0.3.0:** Quando **100% das palavras** de uma frase curta estão em `kStopwords[]` (ex.: `"O que e isso!"`), `qi_prompt_analyze()` zera `word_op_count`, mantendo o hit exato (`seq_op64`), mas **matando o resgate de contexto** caso mude uma pontuação.

- **Correção planejada (`v0.3.1`):** Fallback automático em `qi_prompt_analyze()` — se ao final do prompt `out->word_op_count == 0`, repopular `word_ops[]` com as palavras originais em caixa baixa (sem descartar stopwords). Mantém 0 ruído nas frases normais e restaura o recall em frases curtas.

---

## 5. Sanidade de `seq_op64` em 1M e Integridade `QIAU` 16 B sob *Cache Thrashing*

### 5.1 Colisões de `seq_op64`
- **Lote completo de `1.000.000` lições:** **`0` colisões** (`1.000.000` hashes distintos).
- **Lote adversarial de `50.000` variações** (`cafe` / `café` / `Cafe` / `?` / `!` / `,` sobre 10.000 bases): **`0` colisões**.

### 5.2 Despacho Zero-Copy `QIAU` 16 B sob *Cache Thrashing* de Disco
Forçando despejo contínuo da page cache do segmento de `215,13 MiB` via `posix_fadvise(evict_fd, 0, 0, POSIX_FADV_DONTNEED)` a cada 25 consultas ao longo de `500` queries (2 frases por resposta = `1.000` frames):

| Métrica `QIAU` sob Thrashing | Resultado Medido |
|---|---:|
| Callbacks zero-copy disparados | `1.000 / 1.000` |
| Violações de ponteiro fora do buffer original | **`0`** |
| Divergências de `seq_op64` no cabeçalho `QIAU` | **`0`** |
| Frames binários `QIAU` 16 B íntegros / corrompidos | **`1.000` íntegros / `0` corrompidos** |
| Latência HIT fria (disco sob thrashing): `p50` / `p95` / `p99` | **`729,10 µs` / `1,80 ms` / `2,71 ms`** |

---

## 6. Correções Cirúrgicas Aplicadas e Re-Verificadas na **`v0.3.1`**

As duas rachaduras descobertas acima foram corrigidas em `src/qi_vault.c` e `src/qi_prompt.c`, blindadas na suite oficial (`9/9` suites em `tests/qi_test.c`) e re-medidas contra o mesmo harness de corrida e regressão:

| Verificação | `v0.3.0` (antes) | **`v0.3.1` (depois)** | Status |
|---|---|---|---|
| **Corrida multiprocesso (`60` commits × `open`+`query`)** | `5.417` OK · **`1.366` `-EINVAL` + `205` `-EIO`** (`22,5%` erro) | **`11.730 / 11.730` OK · `0` `-EINVAL` · `0` `-EIO` · `0` `-EILSEQ`** | **FIXED** (`v_save_file_atomic`: `.tmp` + `fsync` + `rename`) |
| **Suite oficial (`test_vault_concurrency_atomic`)** | Inexistente | **`15.971 / 15.971` aberturas concorrentes com `0` erros** | **PASS** |
| **Frase 100% stopword CONTEXTO (`"O que e isso!"`)** | `word_ops = 0` · `ctx_hits = 0` (`NONE`) | **`word_ops = 4` · `ctx_hits = 1` (`score = 400`, `CERTA`)** | **FIXED** (fallback em `qi_prompt_analyze`) |
| **Auditoria de registradores (`qi_prompt_opcode64`)** | `0` `push/pop/call` (x86_64) · `0` `stp/ldp/bl` (ARM64) | **`0` `push/pop/call` (x86_64) · `0` `stp/ldp/bl` (ARM64)** | **INTACTO** |

---

## 7. Comparativo Oficial de Igual para Igual — Linux x86_64 × Poco Android ARM64 (UFS, 1.000.000 de Lições, `v0.3.2-android-arm64`)

Medido diretamente no silício físico do **Poco Android ARM64 (8 cores, `11.312 MiB` RAM, Termux, UFS com `O_DIRECT: YES`)** executando os mesmos binários da release `v0.3.2-android-arm64`:

- **Suite de integridade no celular (`./run_qi_android.sh test`):** **9/9 `ALL TESTS PASSED`**, incluindo **`test_vault_concurrency_atomic` (`1.831` aberturas concorrentes durante 25 commits atômicos: `0 EINVAL`, `0 EIO`, `0` leituras rasgadas)**.
- **Pinning & 1/8 RAM no Poco:** `CPU 0..1` livres para Android · **Compute `CPU 7`** · **Flash-I/O `CPU 6`** · teto adaptativo `1/8` = `1.414 MiB` (`2 × 707 MiB`, `LMK halvings = 0`, sob demanda).

| Métrica (`qi_bench 1000000` idêntico, `v0.3.2`) | Linux x86_64 (4 CPUs VM) | **Poco Android ARM64 (8 CPUs + UFS, 11% bat. + 20 apps)** |
|---|---:|---:|
| **Layer 0: `qi_prompt_opcode64` (151 B, 2M iters)** | `161,30 ns/prompt` (`0,87 GiB/s`, `0 push/pop`) | **`138,36 ns/prompt` (`1,02 GiB/s`, `0 stp/ldp`)** |
| **Layer 1 (`.tdbl`, 5k) `p50` / `p95` / `p99`** | `1,53` / `2,18` / `14,99 µs` | **`4,08` / `4,31` / `4,54 µs`** |
| **Layer 1 (`qi_vault` 50k): ingestão / `VmRSS`** | `440,3 ms` · `5,63 MiB` | **`650,2 ms` · `10,68 MiB`** (`load=38,15%`) |
| **Layer 1 (`qi_vault` 1.000.000): ingestão total** | **`12,19 s`** (`12.186,5 ms`) | **`18,84 s`** (`18.839,2 ms`) |
| **Layer 1 (`qi_vault` 1M): `qi_master.idx` / carga** | `2.097.152` slots (`32,00 MiB`, `47,68%`) | **`2.097.152` slots (`32,00 MiB`, `47,68%`)** |
| **Layer 1 (`qi_vault` 1M): `VmRSS` / `VmHWM` real** | `41,36 MiB` / `57,33 MiB` | **`36,37 MiB` / `56,58 MiB`** *(5 MiB a menos de RAM!)* |
| **Layer 1 (`qi_vault` 1M) HIT `p50` / `p95` / `p99` / `max`** | **`3,09` / `3,74` / `5,18` / `41,35 µs`** (`5k/5k`) | **`4,69` / `5,92` / `7,31` / `152,38 µs`** (`5k/5k`) |
| **Layer 1 (`qi_vault` 1M) MISS `p50` / `p95` / `p99` / `max`** | **`0,80` / `1,01` / `1,17` / `26,61 µs`** (`5k/5k`) | **`1,62` / `1,85` / `2,08` / `38,85 µs`** (`5k/5k`) |
| **Layer 2 (`TiozaoDB .tdb`, 1,00 GiB, `O_DIRECT: YES`)** | `0,88 GiB/s` (`1,142 s`) · `9,70 MiB` RSS | **`1,82 GiB/s`** (`0,551 s`) / **`2,06 GiB/s`** (50k) · **`12,47 MiB` RSS** |

<p align="center">
  <img src="assets/poco-arm64-tests-v032.jpg" alt="Real Poco Android ARM64: 9/9 ALL TESTS PASSED (1,831 atomic concurrent opens, 0 errors)" width="320" />
  <img src="assets/poco-arm64-1m-bench.jpg" alt="Real Poco Android ARM64 1,000,000-lesson qi_vault benchmark (p99=7.31 us HIT, p99=2.08 us MISS, 36.37 MiB VmRSS)" width="320" />
</p>
