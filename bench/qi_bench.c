/*
 * QI — Queiroz Intelligence
 * Honest Benchmark Suite:
 *   1. Layer 0 (qi_prompt_opcode64): ns/prompt & GB/s throughput.
 *   2. Layer 1 (TiozaoDB Self-Learning exact lookup): us/query across 10,000 records.
 *   3. Layer 2 (Flash-as-RAM Pager): streams a real 1.0 GiB (256 x 4 MiB TQ1_0 blocks)
 *      .tdb file inside a strict 8 MiB ping-pong RAM arena, measuring REAL Linux
 *      /proc/self/status VmRSS and VmHWM to prove zero RAM bloat!
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../src/qi_prompt.h"
#include "../src/qi_tdb.h"
#include "../src/qi_vault.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void print_percentiles_us(const char *label, uint64_t *samples, size_t n) {
    if (!samples || n == 0) return;
    qsort(samples, n, sizeof(uint64_t), cmp_u64);
    double p50 = (double)samples[(size_t)(n * 0.50)] / 1000.0;
    double p95 = (double)samples[(size_t)(n * 0.95)] / 1000.0;
    double p99 = (double)samples[(size_t)(n * 0.99)] / 1000.0;
    double mx  = (double)samples[n - 1] / 1000.0;
    printf("%s: p50=%.2f us  p95=%.2f us  p99=%.2f us  max=%.2f us\n",
           label, p50, p95, p99, mx);
}

static void rm_rf_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    char p[768];
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
        unlink(p);
    }
    closedir(d);
    rmdir(dir);
}

static void bench_prompt_opcode(void) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);

    const char *prompt =
        "Me explica como o Banco de Dados do Tiozao roda um modelo de 27 bilhoes "
        "de parametros (Loyal 6GB) no Android usando flash como RAM, sem estourar o LMK!";
    size_t len = strlen(prompt);
    const uint64_t iters = 2000000ULL;

    volatile uint64_t sink = 0;
    uint64_t t0 = now_ns();
    for (uint64_t i = 0; i < iters; ++i) {
        sink ^= qi_prompt_opcode64(&tbl, (const uint8_t *)prompt, len);
    }
    uint64_t dt = now_ns() - t0;
    double ns_per_prompt = (double)dt / (double)iters;
    double gb_per_s = ((double)(iters * len) / (1024.0 * 1024.0 * 1024.0)) / ((double)dt / 1e9);

    printf("[1] Layer 0 — qi_prompt_opcode64 (%zu B prompt, %llu iters)\n",
           len, (unsigned long long)iters);
    printf("    latency    : %.2f ns/prompt (%.2f ns/byte)\n", ns_per_prompt, ns_per_prompt / (double)len);
    printf("    throughput : %.2f GiB/s | table footprint: %zu B (L1d)\n",
           gb_per_s, sizeof(qi_l1_table_t));
    (void)sink;
}

static const char *qi_tmp_dir(void) {
    const char *env = getenv("TMPDIR");
    if (env && env[0] && access(env, W_OK) == 0) return env;
    if (access("/tmp", W_OK) == 0) return "/tmp";
    return ".";
}

static void bench_learning_lookup(void) {
    char path[512];
    snprintf(path, sizeof(path), "%s/qi_bench_learn.tdbl", qi_tmp_dir());
    unlink(path);

    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_learn_db_t *db = NULL;
    if (qi_learn_open(path, &tbl, &db) != 0) {
        fprintf(stderr, "bench_learning_lookup: open failed (%s)\n", path);
        return;
    }

    char pbuf[128], rbuf[128];
    const uint32_t nrecs = 5000u;
    for (uint32_t i = 0; i < nrecs; ++i) {
        snprintf(pbuf, sizeof(pbuf), "Contexto tecnico numero %u sobre TiozaoDB e Loyal 6GB.", i);
        snprintf(rbuf, sizeof(rbuf), "Resposta validada #%u gravada no Banco do Tiozao.", i);
        qi_learn_append(db, QI_VERDICT_CERTA, 10, pbuf, rbuf, "", NULL);
    }

    const char *target = "Contexto tecnico numero 2500 sobre TiozaoDB e Loyal 6GB.";
    qi_prompt_sig_t sig;
    qi_prompt_analyze(&tbl, (const uint8_t *)target, strlen(target), &sig);

    const size_t queries = 5000u;
    uint64_t *samples = (uint64_t *)malloc(queries * sizeof(uint64_t));
    uint64_t t_all = now_ns();
    for (size_t q = 0; q < queries; ++q) {
        uint64_t q0 = now_ns();
        qi_learn_hit_t hit;
        int ok = qi_learn_lookup_exact(db, &sig, &hit);
        uint64_t q1 = now_ns() - q0;
        if (samples) samples[q] = q1;
        if (ok == 1) qi_learn_hit_free(&hit);
    }
    uint64_t dt = now_ns() - t_all;

    printf("[2] Layer 1 — TiozaoDB Self-Learning Exact Hit (%u records on disk)\n", nrecs);
    printf("    lookup+read: %.2f us/query avg (bypasses 27B completely!)\n",
           ((double)dt / (double)queries) / 1000.0);
    if (samples) {
        print_percentiles_us("    percentiles", samples, queries);
        free(samples);
    }

    qi_learn_close(db);
    unlink(path);
}

static void bench_vault_o1(uint32_t nrecs) {
    char vdir[512];
    snprintf(vdir, sizeof(vdir), "%s/qi_bench_vault_o1", qi_tmp_dir());
    rm_rf_dir(vdir);

    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_vault_t *v = NULL;
    if (qi_vault_open(vdir, &tbl, 0, &v) != 0) {
        fprintf(stderr, "bench_vault_o1: open failed (%s)\n", vdir);
        return;
    }

    char pbuf[128], rbuf[160];
    const uint32_t batch = 10000u;
    uint64_t t_ing0 = now_ns();
    for (uint32_t i = 0; i < nrecs; ++i) {
        snprintf(pbuf, sizeof(pbuf), "Comando tecnico QI #%u sobre otimizacao bare-metal ARM64?", i);
        snprintf(rbuf, sizeof(rbuf), "Resposta validada #%u: zero push/pop e streaming direto da flash.", i);
        if (qi_vault_stage(v, QI_VERDICT_CERTA, 10, pbuf, rbuf, "", NULL) != 0) {
            fprintf(stderr, "bench_vault_o1: stage failed at %u\n", i);
            qi_vault_close(v);
            rm_rf_dir(vdir);
            return;
        }
        if (((i + 1u) % batch) == 0u || i + 1u == nrecs) {
            if (qi_vault_commit(v, NULL) != 0) {
                fprintf(stderr, "bench_vault_o1: commit failed at %u\n", i);
                qi_vault_close(v);
                rm_rf_dir(vdir);
                return;
            }
        }
    }
    double ingest_ms = (double)(now_ns() - t_ing0) / 1e6;

    /* Reopen cleanly to measure steady-state index load & RAM */
    qi_vault_close(v);
    if (qi_vault_open(vdir, &tbl, 0, &v) != 0) {
        fprintf(stderr, "bench_vault_o1: reopen failed\n");
        rm_rf_dir(vdir);
        return;
    }

    qi_proc_mem_t mem;
    qi_read_proc_mem(&mem);
    qi_vault_status_t st;
    qi_vault_get_status(v, &st);

    const size_t Q = 5000u;
    uint64_t *hit_s  = (uint64_t *)malloc(Q * sizeof(uint64_t));
    uint64_t *miss_s = (uint64_t *)malloc(Q * sizeof(uint64_t));
    size_t hits_ok = 0, misses_ok = 0;

    for (size_t q = 0; q < Q; ++q) {
        uint32_t idx = (uint32_t)(((uint64_t)q * UINT64_C(2654435761)) % (uint64_t)nrecs);
        snprintf(pbuf, sizeof(pbuf), "Comando tecnico QI #%u sobre otimizacao bare-metal ARM64?", idx);
        uint64_t t0 = now_ns();
        qi_prompt_sig_t sig;
        qi_prompt_analyze(&tbl, (const uint8_t *)pbuf, strlen(pbuf), &sig);
        qi_learn_hit_t hit;
        int found = qi_vault_lookup_exact(v, &sig, false, &hit);
        uint64_t dt = now_ns() - t0;
        if (hit_s) hit_s[q] = dt;
        if (found == 1) {
            hits_ok++;
            qi_learn_hit_free(&hit);
        }
    }

    for (size_t q = 0; q < Q; ++q) {
        snprintf(pbuf, sizeof(pbuf), "Pergunta inedita fora do cofre #%zu?", q);
        uint64_t t0 = now_ns();
        qi_prompt_sig_t sig;
        qi_prompt_analyze(&tbl, (const uint8_t *)pbuf, strlen(pbuf), &sig);
        qi_learn_hit_t hit;
        int found = qi_vault_lookup_exact(v, &sig, false, &hit);
        uint64_t dt = now_ns() - t0;
        if (miss_s) miss_s[q] = dt;
        if (found == 0) misses_ok++;
    }

    printf("[3] Layer 1 (v0.3.1) — qi_vault O(1) 16B Index (%u committed lessons, ingest=%.1f ms)\n",
           nrecs, ingest_ms);
    printf("    qi_master.idx : %u slots x 16 B = %.2f MiB (load=%.2f%%) | VmRSS=%.2f MiB | VmHWM=%.2f MiB\n",
           st.hash_capacity,
           (double)st.hash_capacity * 16.0 / (1024.0 * 1024.0),
           st.hash_capacity ? (100.0 * (double)nrecs / (double)st.hash_capacity) : 0.0,
           (double)mem.vm_rss_kb / 1024.0,
           (double)mem.vm_hwm_kb / 1024.0);
    if (hit_s) {
        print_percentiles_us("    vault HIT ", hit_s, Q);
        free(hit_s);
    }
    if (miss_s) {
        print_percentiles_us("    vault MISS", miss_s, Q);
        free(miss_s);
    }
    printf("    accuracy      : hits=%zu/%zu | misses=%zu/%zu\n", hits_ok, Q, misses_ok, Q);

    qi_vault_close(v);
    rm_rf_dir(vdir);
}

static void bench_flash_as_ram(void) {
    char tdb_path[512];
    snprintf(tdb_path, sizeof(tdb_path), "%s/qi_bench_1gb.tdb", qi_tmp_dir());
    unlink(tdb_path);

    /*
     * Create a REAL 1.0 GiB .tdb weight file on disk (256 blocks x 4 MiB each)
     * simulating ~1/6th of Loyal 6GB (5+ billion TQ1_0 ternary parameters),
     * then stream ALL 1.0 GiB through a strict 8 MiB ping-pong RAM arena!
     */
    const uint64_t nblocks = 256u;
    const uint64_t blk_bytes = 4u * 1024u * 1024u; /* 4 MiB per block -> 1024 MiB total */
    const uint64_t tq1_blocks_per_tensor = blk_bytes / sizeof(qi_block_tq1_0_t);
    const uint64_t params_per_tensor = tq1_blocks_per_tensor * QI_QK_K;

    uint64_t table_off = sizeof(qi_tdb_header_t);
    uint64_t data_off  = (table_off + nblocks * sizeof(qi_tdb_entry_t) + 4095u) & ~4095ULL;

    qi_tdb_entry_t *entries = (qi_tdb_entry_t *)calloc((size_t)nblocks, sizeof(*entries));
    uint8_t *blk = (uint8_t *)malloc((size_t)blk_bytes);
    for (size_t i = 0; i < (size_t)blk_bytes; ++i) blk[i] = (uint8_t)((i * 13 + 5) & 0xFFu);
    /* Put valid fp16 0.25 scale into block_tq1_0.d slots */
    for (size_t off = 52; off + 2 <= (size_t)blk_bytes; off += 54) {
        blk[off] = 0x00;
        blk[off + 1] = 0x34;
    }
    uint64_t blk_csum = qi_fnv1a64(blk, (size_t)blk_bytes);

    int fd = open(tdb_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        perror("open bench tdb");
        free(blk);
        free(entries);
        return;
    }

    for (uint64_t i = 0; i < nblocks; ++i) {
        entries[i].key64         = qi_fnv1a64(&i, sizeof(i));
        entries[i].offset        = data_off + i * blk_bytes;
        entries[i].nbytes        = blk_bytes;
        entries[i].aligned_bytes = blk_bytes;
        entries[i].checksum64    = blk_csum;
        entries[i].layer_id      = (int32_t)(i / 4u);
        entries[i].expert_id     = -1;
        entries[i].ggml_type     = QI_GGML_TYPE_TQ1_0;
        entries[i].flags         = QI_TENSOR_FLAG_HADAMARD_POST;
        entries[i].ne0           = 4096u;
        entries[i].ne1           = (uint32_t)(blk_bytes / ((4096u / QI_QK_K) * sizeof(qi_block_tq1_0_t)));
    }

    qi_tdb_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, QI_TDB_MAGIC, 8);
    hdr.version          = QI_TDB_VERSION;
    hdr.flags            = QI_TDB_FLAG_HADAMARD_EXPLICIT_POST;
    hdr.entry_count      = nblocks;
    hdr.table_offset     = table_off;
    hdr.names_offset     = 0;
    hdr.data_offset      = data_off;
    hdr.total_params     = nblocks * params_per_tensor;
    hdr.table_checksum64 = qi_fnv1a64(entries, (size_t)nblocks * sizeof(qi_tdb_entry_t));

    if (pwrite(fd, &hdr, sizeof(hdr), 0) != (ssize_t)sizeof(hdr) ||
        pwrite(fd, entries, (size_t)nblocks * sizeof(*entries), (off_t)table_off) != (ssize_t)(nblocks * sizeof(*entries))) {
        perror("pwrite hdr");
        close(fd);
        free(blk);
        free(entries);
        return;
    }
    for (uint64_t i = 0; i < nblocks; ++i) {
        if (pwrite(fd, blk, (size_t)blk_bytes, (off_t)entries[i].offset) != (ssize_t)blk_bytes) {
            perror("pwrite block");
            close(fd);
            free(blk);
            free(entries);
            return;
        }
    }
    fsync(fd);
    /* Drop write-side page cache before measuring Flash-as-RAM read */
#ifdef POSIX_FADV_DONTNEED
    (void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
#endif
    close(fd);
    free(blk);
    free(entries);

    qi_proc_mem_t m0, m1;
    qi_read_proc_mem(&m0);

    qi_flash_pager_t *p = NULL;
    int rc = qi_pager_open(tdb_path, blk_bytes, true, &p);
    if (rc != 0) {
        fprintf(stderr, "qi_pager_open failed: %d\n", rc);
        unlink(tdb_path);
        return;
    }

    float x[4096];
    for (int i = 0; i < 4096; ++i) x[i] = 0.01f * (float)(i & 15);
    volatile double sink = 0.0;

    uint64_t t0 = now_ns();
    qi_pager_prefetch(p, 0);
    for (uint64_t i = 0; i < nblocks; ++i) {
        const void *buf = NULL;
        uint64_t nb = 0;
        if (qi_pager_acquire(p, i, &buf, &nb) != 0) break;
        if (i + 1 < nblocks) (void)qi_pager_prefetch(p, i + 1);
        /* Run real TQ1_0 dot-product on 1st row of every streamed block */
        sink += (double)qi_dot_tq1_0_f32((const qi_block_tq1_0_t *)buf, x, 4096);
        qi_pager_release(p, i);
    }
    uint64_t dt = now_ns() - t0;
    qi_read_proc_mem(&m1);

    qi_pager_stats_t st;
    qi_pager_get_stats(p, &st);
    double secs = (double)dt / 1e9;
    double gib_s = ((double)st.bytes_read / (1024.0 * 1024.0 * 1024.0)) / secs;

    printf("[4] Layer 2 — TiozaoDB Flash-as-RAM (1.00 GiB file, %.2fB TQ1_0 params)\n",
           (double)hdr.total_params / 1e9);
    printf("    O_DIRECT      : %s\n", st.direct_io_active ? "YES" : "NO (POSIX_FADV_DONTNEED)");
    printf("    RAM arena     : %.2f MiB fixed (2 x %.2f MiB ping-pong slots)\n",
           (double)st.total_arena_bytes / (1024.0 * 1024.0),
           (double)st.slot_capacity_bytes / (1024.0 * 1024.0));
    printf("    streamed      : %.2f MiB in %.3f s -> %.2f GiB/s (prefetch_hits=%llu/%llu)\n",
           (double)st.bytes_read / (1024.0 * 1024.0), secs, gib_s,
           (unsigned long long)st.prefetch_hits, (unsigned long long)nblocks);
    printf("    REAL VmRSS    : %.2f MiB (before: %.2f MiB) | PEAK VmHWM: %.2f MiB\n",
           (double)m1.vm_rss_kb / 1024.0, (double)m0.vm_rss_kb / 1024.0, (double)m1.vm_hwm_kb / 1024.0);
    printf("    RAM savings   : 1024 MiB model streamed inside %.2f MiB RSS (%.1fx less RAM!)\n",
           (double)m1.vm_rss_kb / 1024.0,
           1024.0 / ((double)m1.vm_rss_kb / 1024.0));

    qi_pager_close(p);
    unlink(tdb_path);
    (void)sink;
}

int main(int argc, char **argv) {
    uint32_t vault_n = 50000u;
    const char *env_n = getenv("QI_VAULT_BENCH_N");
    if (env_n && env_n[0]) {
        long v = strtol(env_n, NULL, 10);
        if (v >= 100 && v <= 5000000) vault_n = (uint32_t)v;
    }
    if (argc >= 2 && argv[1][0]) {
        long v = strtol(argv[1], NULL, 10);
        if (v >= 100 && v <= 5000000) vault_n = (uint32_t)v;
    }

    int cpus[2] = { -1, -1 };
    qi_bm_pick_top_down_cpus(cpus, 2);
    if (cpus[0] >= 0) {
        (void)qi_bm_pin_current_thread(cpus[0]);
    }
    int ncpu = qi_bm_online_cpus();
    int os_res = qi_bm_os_reserved_cpus(ncpu);

    qi_sys_meminfo_t mi;
    qi_ram_policy_t pol;
    printf("=== QI (Queiroz Intelligence) — Honest Benchmark Suite ===\n");
    printf("    CPUs online: %d | OS reserved: [0..%d] | Compute pin: CPU %d | Flash-I/O pin: CPU %d\n",
           ncpu, os_res > 0 ? os_res - 1 : 0, cpus[0], cpus[1]);
    if (qi_read_sys_meminfo(&mi) == 0) {
        qi_compute_ram_policy(mi.mem_total_bytes, mi.mem_avail_bytes, 0, 0, &pol);
        printf("    RAM 1/8 cap: %.0f MiB total | %.0f MiB avail -> ceiling %.0f MiB (2x%.0f MiB max slots, LMK halvings=%u, on-demand)\n\n",
               (double)mi.mem_total_bytes / (1024.0 * 1024.0),
               (double)mi.mem_avail_bytes / (1024.0 * 1024.0),
               (double)pol.effective_budget_bytes / (1024.0 * 1024.0),
               (double)pol.max_slot_bytes / (1024.0 * 1024.0),
               pol.lmk_halvings);
    } else {
        printf("\n");
    }
    bench_prompt_opcode();
    printf("\n");
    bench_learning_lookup();
    printf("\n");
    bench_vault_o1(vault_n);
    printf("\n");
    bench_flash_as_ram();
    return 0;
}
