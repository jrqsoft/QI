/*
 * QI — Queiroz Intelligence CLI
 * Ties Layer 0 (qi_prompt_opcode64), Layer 1 (TiozaoDB Self-Learning Store),
 * and Layer 2 (TiozaoDB Flash-as-RAM Weight Pager + TQ1_0 microkernel).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "qi_audio_hook.h"
#include "qi_prompt.h"
#include "qi_tdb.h"
#include "qi_vault.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static void print_usage(const char *prog) {
    printf("QI — Queiroz Intelligence (Flash-as-RAM + Self-Learning TiozaoDB v0.3)\n\n"
           "Commands:\n"
           "  %s policy\n"
           "  %s opcode <prompt>\n"
           "  %s info <model.tdb>\n"
           "  %s stream-bench <model.tdb> [slot_mb]\n"
           "  %s learn <db.tdbl> <CERTA|ERRADA|CONTEXTO> <prompt> <response> [correction]\n"
           "  %s query <db.tdbl> <prompt>\n"
           "  %s dpo-export <db.tdbl> <out.jsonl>\n\n"
           "Transactional Flash Vault (v0.3 — Quarantine Cache + <4GiB Rollover + O(1) Index):\n"
           "  %s vault-stage   <dir> <CERTA|ERRADA|CONTEXTO> <prompt> <response> [correction]\n"
           "  %s vault-undo    <dir>\n"
           "  %s vault-redo    <dir>\n"
           "  %s vault-discard <dir>\n"
           "  %s vault-commit  <dir>\n"
           "  %s vault-query   <dir> <prompt> [--committed-only]\n"
           "  %s vault-status  <dir>\n",
           prog, prog, prog, prog, prog, prog, prog,
           prog, prog, prog, prog, prog, prog, prog);
}

static int cmd_opcode(const char *prompt) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_prompt_sig_t sig;
    uint64_t t0 = now_ns();
    qi_prompt_analyze(&tbl, (const uint8_t *)prompt, strlen(prompt), &sig);
    uint64_t dt = now_ns() - t0;

    printf("prompt      : \"%s\"\n", prompt);
    printf("seq_op64    : 0x%016llx\n", (unsigned long long)sig.seq_op64);
    printf("bag_op64    : 0x%016llx\n", (unsigned long long)sig.bag_op64);
    printf("tokens      : %u (unique_words=%u, bytes=%u)\n",
           sig.word_count, sig.word_op_count, sig.byte_len);
    printf("latency_ns  : %llu ns\n", (unsigned long long)dt);
    return 0;
}

static int cmd_info(const char *tdb_path) {
    qi_flash_pager_t *p = NULL;
    int rc = qi_pager_open(tdb_path, 0, true, &p);
    if (rc != 0) {
        fprintf(stderr, "error: qi_pager_open('%s') failed (%d)\n", tdb_path, rc);
        return 1;
    }
    const qi_tdb_header_t *h = qi_pager_header(p);
    qi_pager_stats_t st;
    qi_pager_get_stats(p, &st);

    printf("TiozaoDB Weight Store: %s\n", tdb_path);
    printf("  magic         : %s (v%u)\n", h->magic, h->version);
    printf("  flags         : 0x%x%s\n", h->flags,
           (h->flags & QI_TDB_FLAG_HADAMARD_EXPLICIT_POST) ? " [HADAMARD explicit-post / Loyal 6GB]" : "");
    printf("  tensors       : %llu\n", (unsigned long long)h->entry_count);
    printf("  total_params  : %llu\n", (unsigned long long)h->total_params);
    printf("  data_offset   : %llu (4KB aligned=%s)\n",
           (unsigned long long)h->data_offset, (h->data_offset % 4096 == 0) ? "yes" : "no");
    printf("  arena_ram     : %.2f MiB (2 x %.2f MiB slots, O_DIRECT=%s)\n",
           (double)st.total_arena_bytes / (1024.0 * 1024.0),
           (double)st.slot_capacity_bytes / (1024.0 * 1024.0),
           st.direct_io_active ? "ON" : "fallback+DONTNEED");

    uint64_t show = h->entry_count < 8 ? h->entry_count : 8;
    for (uint64_t i = 0; i < show; ++i) {
        const qi_tdb_entry_t *e = qi_pager_entry(p, i);
        printf("  [%3llu] %-28s key=%016llx layer=%2d type=%2u size=%10llu B\n",
               (unsigned long long)i,
               qi_pager_entry_name(p, i),
               (unsigned long long)e->key64,
               e->layer_id,
               e->ggml_type,
               (unsigned long long)e->nbytes);
    }
    qi_pager_close(p);
    return 0;
}

static int cmd_stream_bench(const char *tdb_path, size_t slot_mb) {
    qi_flash_pager_t *p = NULL;
    int rc = qi_pager_open(tdb_path, slot_mb * 1024u * 1024u, true, &p);
    if (rc != 0) {
        fprintf(stderr, "error: qi_pager_open('%s') failed (%d)\n", tdb_path, rc);
        return 1;
    }

    const qi_tdb_header_t *h = qi_pager_header(p);
    qi_proc_mem_t mem_before, mem_after;
    qi_read_proc_mem(&mem_before);

    /* Dummy input vector for real TQ1_0 ternary dot-product execution during stream */
    float x_vec[4096];
    for (int i = 0; i < 4096; ++i) x_vec[i] = (float)((i & 7) - 3) * 0.125f;

    uint64_t t0 = now_ns();
    double checksum_sink = 0.0;

    if (h->entry_count > 0) {
        qi_pager_prefetch(p, 0);
    }
    for (uint64_t i = 0; i < h->entry_count; ++i) {
        const void *buf = NULL;
        uint64_t nbytes = 0;
        rc = qi_pager_acquire(p, i, &buf, &nbytes);
        if (rc != 0) {
            fprintf(stderr, "error: acquire(%llu) failed (%d)\n", (unsigned long long)i, rc);
            qi_pager_close(p);
            return 1;
        }
        /* Prefetch NEXT block into background slot while computing current block */
        if (i + 1 < h->entry_count) {
            (void)qi_pager_prefetch(p, i + 1);
        }

        const qi_tdb_entry_t *e = qi_pager_entry(p, i);
        if (e->ggml_type == QI_GGML_TYPE_TQ1_0 && e->ne0 > 0 && e->ne0 <= 4096 && (e->ne0 % QI_QK_K) == 0) {
            /* Compute sample ternary rows directly from the Flash-as-RAM slot */
            const size_t row_blocks = e->ne0 / QI_QK_K;
            const size_t row_bytes  = row_blocks * sizeof(qi_block_tq1_0_t);
            uint32_t rows = (e->ne1 < 16u) ? e->ne1 : 16u;
            for (uint32_t r = 0; r < rows && (size_t)(r + 1) * row_bytes <= nbytes; ++r) {
                const qi_block_tq1_0_t *row_ptr =
                    (const qi_block_tq1_0_t *)((const uint8_t *)buf + (size_t)r * row_bytes);
                checksum_sink += (double)qi_dot_tq1_0_f32(row_ptr, x_vec, e->ne0);
            }
        } else if (nbytes > 0) {
            checksum_sink += (double)((const uint8_t *)buf)[0];
        }

        qi_pager_release(p, i);
    }

    uint64_t dt_ns = now_ns() - t0;
    qi_read_proc_mem(&mem_after);

    qi_pager_stats_t st;
    qi_pager_get_stats(p, &st);
    double secs = (double)dt_ns / 1e9;
    double gb_read = (double)st.bytes_read / (1024.0 * 1024.0 * 1024.0);
    double gb_per_s = (secs > 0.0) ? (gb_read / secs) : 0.0;

    printf("=== QI Flash-as-RAM Stream Benchmark ===\n");
    printf("  file            : %s\n", tdb_path);
    printf("  O_DIRECT        : %s\n", st.direct_io_active ? "YES (zero page-cache)" : "NO (POSIX_FADV_DONTNEED fallback)");
    printf("  fixed RAM arena : %.2f MiB (2 x %.2f MiB ping-pong slots)\n",
           (double)st.total_arena_bytes / (1024.0 * 1024.0),
           (double)st.slot_capacity_bytes / (1024.0 * 1024.0));
    printf("  blocks streamed : %llu (prefetch_hits=%llu)\n",
           (unsigned long long)st.blocks_loaded,
           (unsigned long long)st.prefetch_hits);
    printf("  data streamed   : %.2f MiB in %.3f s -> %.2f GiB/s\n",
           (double)st.bytes_read / (1024.0 * 1024.0), secs, gb_per_s);
    printf("  VmRSS (current) : %.2f MiB (before: %.2f MiB)\n",
           (double)mem_after.vm_rss_kb / 1024.0, (double)mem_before.vm_rss_kb / 1024.0);
    printf("  VmHWM (peak)    : %.2f MiB\n", (double)mem_after.vm_hwm_kb / 1024.0);
    printf("  compute sink    : %.4f\n", checksum_sink);

    qi_pager_close(p);
    return 0;
}

static int cmd_learn(const char *db_path, const char *verdict_s,
                     const char *prompt, const char *resp, const char *corr) {
    qi_verdict_t v;
    int16_t conf = 1;
    if (strcmp(verdict_s, "CERTA") == 0) { v = QI_VERDICT_CERTA; conf = 10; }
    else if (strcmp(verdict_s, "ERRADA") == 0) { v = QI_VERDICT_ERRADA; conf = -10; }
    else if (strcmp(verdict_s, "CONTEXTO") == 0) { v = QI_VERDICT_CONTEXTO; conf = 5; }
    else {
        fprintf(stderr, "error: verdict must be CERTA, ERRADA, or CONTEXTO\n");
        return 1;
    }

    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_learn_db_t *db = NULL;
    int rc = qi_learn_open(db_path, &tbl, &db);
    if (rc != 0) {
        fprintf(stderr, "error: qi_learn_open('%s') failed (%d)\n", db_path, rc);
        return 1;
    }

    uint32_t rec_id = 0;
    rc = qi_learn_append(db, v, conf, prompt, resp, corr ? corr : "", &rec_id);
    if (rc != 0) {
        fprintf(stderr, "error: qi_learn_append failed (%d)\n", rc);
        qi_learn_close(db);
        return 1;
    }

    qi_prompt_sig_t sig;
    qi_prompt_analyze(&tbl, (const uint8_t *)prompt, strlen(prompt), &sig);
    printf("[QI Learn] Gravado registro #%u (%s) | seq_op64=0x%016llx | total=%u\n",
           rec_id, verdict_s, (unsigned long long)sig.seq_op64, qi_learn_count(db));
    qi_learn_close(db);
    return 0;
}

static int cmd_query(const char *db_path, const char *prompt) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_learn_db_t *db = NULL;
    int rc = qi_learn_open(db_path, &tbl, &db);
    if (rc != 0) {
        fprintf(stderr, "error: qi_learn_open('%s') failed (%d)\n", db_path, rc);
        return 1;
    }

    uint64_t t0 = now_ns();
    qi_prompt_sig_t sig;
    qi_prompt_analyze(&tbl, (const uint8_t *)prompt, strlen(prompt), &sig);

    qi_learn_hit_t exact;
    int hit = qi_learn_lookup_exact(db, &sig, &exact);
    uint64_t dt_us = (now_ns() - t0) / 1000u;

    if (hit == 1) {
        printf("[HIT EXATO em %llu us — 27B nem acordou!]\n", (unsigned long long)dt_us);
        printf("  seq_op64 : 0x%016llx (reg #%u, CERTA)\n",
               (unsigned long long)sig.seq_op64, exact.record_id);
        printf("  resposta : %s\n", exact.response);
        /* Zero-copy audio hook: hand exact response address directly to audio engine */
        (void)qi_audio_emit_sentences(exact.response, strlen(exact.response),
                                      sig.seq_op64, QI_AUDIO_FLAG_CACHE_HIT);
        qi_learn_hit_free(&exact);
        qi_learn_close(db);
        return 0;
    }

    qi_learn_hit_t ctxs[5];
    size_t nctx = 0;
    rc = qi_learn_query_contexts(db, &sig, ctxs, 5, &nctx);
    dt_us = (now_ns() - t0) / 1000u;

    printf("[MISS exato -> %zu contexto(s) recuperado(s) em %llu us para injetar no 27B]\n",
           nctx, (unsigned long long)dt_us);
    printf("  seq_op64 : 0x%016llx | bag_op64 : 0x%016llx\n",
           (unsigned long long)sig.seq_op64, (unsigned long long)sig.bag_op64);

    for (size_t i = 0; i < nctx; ++i) {
        const char *tag = (ctxs[i].verdict == QI_VERDICT_CERTA) ? "CERTA" :
                          (ctxs[i].verdict == QI_VERDICT_ERRADA) ? "ERRADA (ANTIPADRAO)" : "CONTEXTO";
        printf("  [%zu] score=%u [%s] prompt=\"%s\"\n", i + 1, ctxs[i].match_score, tag, ctxs[i].prompt);
        if (ctxs[i].verdict == QI_VERDICT_ERRADA) {
            printf("      EVITAR   : %s\n", ctxs[i].response);
            printf("      CORRECAO : %s\n", ctxs[i].correction);
        } else {
            printf("      SABER    : %s\n", ctxs[i].response);
        }
        qi_learn_hit_free(&ctxs[i]);
    }

    qi_learn_close(db);
    return (rc == 0) ? 0 : 1;
}

static int cmd_dpo_export(const char *db_path, const char *out_path) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_learn_db_t *db = NULL;
    if (qi_learn_open(db_path, &tbl, &db) != 0) return 1;
    uint32_t pairs = 0;
    int rc = qi_learn_export_dpo_jsonl(db, out_path, &pairs);
    qi_learn_close(db);
    if (rc != 0) return 1;
    printf("[QI DPO] Exportados %u pares (chosen/rejected) para %s\n", pairs, out_path);
    return 0;
}

static int cmd_policy(void) {
    qi_sys_meminfo_t mi;
    qi_ram_policy_t pol;
    if (qi_read_sys_meminfo(&mi) != 0) {
        fprintf(stderr, "error: cannot read /proc/meminfo\n");
        return 1;
    }
    qi_compute_ram_policy(mi.mem_total_bytes, mi.mem_avail_bytes, 0, 0, &pol);
    printf("QI Adaptive 1/8 RAM Cache Policy (on-demand ceiling, zero upfront allocation)\n");
    printf("  MemTotal        : %.0f MiB (%.2f GiB)\n",
           (double)mi.mem_total_bytes / (1024.0 * 1024.0),
           (double)mi.mem_total_bytes / (1024.0 * 1024.0 * 1024.0));
    printf("  MemAvailable    : %.0f MiB (%.2f GiB)\n",
           (double)mi.mem_avail_bytes / (1024.0 * 1024.0),
           (double)mi.mem_avail_bytes / (1024.0 * 1024.0 * 1024.0));
    printf("  Base 1/8 cap    : %.0f MiB (clamp [%.0f .. %.0f] MiB)\n",
           (double)pol.base_budget_bytes / (1024.0 * 1024.0),
           (double)pol.min_cap_bytes / (1024.0 * 1024.0),
           (double)pol.max_cap_bytes / (1024.0 * 1024.0));
    printf("  Effective cap   : %.0f MiB (anti-LMK halvings=%u, pressure=%s)\n",
           (double)pol.effective_budget_bytes / (1024.0 * 1024.0),
           pol.lmk_halvings,
           pol.under_pressure ? "YES" : "NO");
    printf("  Ping-pong slots : up to 2 x %.0f MiB (grows only on demand)\n",
           (double)pol.max_slot_bytes / (1024.0 * 1024.0));
    return 0;
}

static int parse_verdict(const char *verdict_s, qi_verdict_t *out_v, int16_t *out_conf) {
    if (strcmp(verdict_s, "CERTA") == 0)         { *out_v = QI_VERDICT_CERTA;    *out_conf = 10;  return 0; }
    if (strcmp(verdict_s, "ERRADA") == 0)        { *out_v = QI_VERDICT_ERRADA;   *out_conf = -10; return 0; }
    if (strcmp(verdict_s, "CONTEXTO") == 0)      { *out_v = QI_VERDICT_CONTEXTO; *out_conf = 5;   return 0; }
    fprintf(stderr, "error: verdict must be CERTA, ERRADA, or CONTEXTO\n");
    return -1;
}

static int cmd_vault_stage(const char *dir, const char *verdict_s,
                           const char *prompt, const char *resp, const char *corr) {
    qi_verdict_t v;
    int16_t conf = 1;
    if (parse_verdict(verdict_s, &v, &conf) != 0) return 1;

    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_vault_t *vault = NULL;
    int rc = qi_vault_open(dir, &tbl, 0, &vault);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_open('%s') failed (%d)\n", dir, rc);
        return 1;
    }

    uint32_t pos = 0;
    rc = qi_vault_stage(vault, v, conf, prompt, resp, corr ? corr : "", &pos);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_stage failed (%d)\n", rc);
        qi_vault_close(vault);
        return 1;
    }

    qi_vault_status_t st;
    qi_vault_get_status(vault, &st);
    printf("[QI Vault STAGE] Quarentena #%u/%u (%s) | banco principal intacto (%u commitados)\n",
           st.staging_cursor, st.staging_total, verdict_s, st.committed_records);
    qi_vault_close(vault);
    return 0;
}

static int cmd_vault_step(const char *dir, int direction) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_vault_t *vault = NULL;
    int rc = qi_vault_open(dir, &tbl, 0, &vault);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_open('%s') failed (%d)\n", dir, rc);
        return 1;
    }

    uint32_t cur = 0;
    if (direction < 0)      rc = qi_vault_undo(vault, &cur);
    else if (direction > 0) rc = qi_vault_redo(vault, &cur);
    else                    rc = qi_vault_discard(vault);

    qi_vault_status_t st;
    qi_vault_get_status(vault, &st);
    if (rc != 0) {
        fprintf(stderr, "error: vault staging op failed (%d)\n", rc);
        qi_vault_close(vault);
        return 1;
    }
    if (direction < 0)      printf("[QI Vault UNDO] Cursor voltou para %u/%u\n", st.staging_cursor, st.staging_total);
    else if (direction > 0) printf("[QI Vault REDO] Cursor avancou para %u/%u\n", st.staging_cursor, st.staging_total);
    else                    printf("[QI Vault DISCARD] Cache de quarentena limpo (0/0). Banco principal intacto (%u).\n", st.committed_records);
    qi_vault_close(vault);
    return 0;
}

static int cmd_vault_commit(const char *dir) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_vault_t *vault = NULL;
    int rc = qi_vault_open(dir, &tbl, 0, &vault);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_open('%s') failed (%d)\n", dir, rc);
        return 1;
    }

    uint32_t committed = 0;
    rc = qi_vault_commit(vault, &committed);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_commit failed (%d)\n", rc);
        qi_vault_close(vault);
        return 1;
    }

    qi_vault_status_t st;
    qi_vault_get_status(vault, &st);
    printf("[QI Vault COMMIT] %u registro(s) promovido(s) ao banco principal!\n", committed);
    printf("  total_commitados : %u | segmentos (<4GiB): %u | ativo: %s (%.2f KiB)\n",
           st.committed_records, st.segment_count,
           st.active_seg_name[0] ? st.active_seg_name : "(nenhum)",
           (double)st.active_seg_bytes / 1024.0);
    printf("  indice O(1)      : %u slots x 16 B (%.2f KiB)\n",
           st.hash_capacity, (double)st.hash_capacity * 16.0 / 1024.0);
    qi_vault_close(vault);
    return 0;
}

static int cmd_vault_query(const char *dir, const char *prompt, bool include_staging) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_vault_t *vault = NULL;
    int rc = qi_vault_open(dir, &tbl, 0, &vault);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_open('%s') failed (%d)\n", dir, rc);
        return 1;
    }

    uint64_t t0 = now_ns();
    qi_prompt_sig_t sig;
    qi_prompt_analyze(&tbl, (const uint8_t *)prompt, strlen(prompt), &sig);

    qi_learn_hit_t hit;
    int found = qi_vault_lookup_exact(vault, &sig, include_staging, &hit);
    uint64_t dt_ns = now_ns() - t0;

    if (found == 1) {
        printf("[VAULT HIT O(1) em %.2f us — 27B nem acordou!]\n", (double)dt_ns / 1000.0);
        printf("  seq_op64 : 0x%016llx (reg #%u, CERTA)\n",
               (unsigned long long)sig.seq_op64, hit.record_id);
        printf("  resposta : %s\n", hit.response);
        (void)qi_audio_emit_sentences(hit.response, strlen(hit.response),
                                      sig.seq_op64, QI_AUDIO_FLAG_CACHE_HIT);
        qi_learn_hit_free(&hit);
        qi_vault_close(vault);
        return 0;
    }

    printf("[VAULT MISS em %.2f us] seq_op64=0x%016llx (staging=%s)\n",
           (double)dt_ns / 1000.0, (unsigned long long)sig.seq_op64,
           include_staging ? "ON" : "OFF");
    qi_vault_close(vault);
    return (found < 0) ? 1 : 0;
}

static int cmd_vault_status(const char *dir) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);
    qi_vault_t *vault = NULL;
    int rc = qi_vault_open(dir, &tbl, 0, &vault);
    if (rc != 0) {
        fprintf(stderr, "error: qi_vault_open('%s') failed (%d)\n", dir, rc);
        return 1;
    }

    qi_vault_status_t st;
    qi_vault_get_status(vault, &st);
    printf("QI Transactional Flash Vault: %s\n", dir);
    printf("  committed records : %u\n", st.committed_records);
    printf("  segments (<4GiB)  : %u (rollover cap: %.2f MiB, ESP32/FAT32 uint32_t native)\n",
           st.segment_count, (double)st.rollover_limit_bytes / (1024.0 * 1024.0));
    printf("  active segment    : %s (%.2f KiB)\n",
           st.active_seg_name[0] ? st.active_seg_name : "(none yet)",
           (double)st.active_seg_bytes / 1024.0);
    printf("  O(1) hash index   : %u slots x 16 B = %.2f KiB (4 slots / 64B cache line)\n",
           st.hash_capacity, (double)st.hash_capacity * 16.0 / 1024.0);
    printf("  quarantine cache  : cursor=%u / total=%u (undo=%u, redo=%u)\n",
           st.staging_cursor, st.staging_total,
           st.staging_cursor, st.staging_total - st.staging_cursor);
    qi_vault_close(vault);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "policy") == 0) {
        return cmd_policy();
    }
    if (strcmp(argv[1], "opcode") == 0 && argc >= 3) {
        return cmd_opcode(argv[2]);
    }
    if (strcmp(argv[1], "info") == 0 && argc >= 3) {
        return cmd_info(argv[2]);
    }
    if (strcmp(argv[1], "stream-bench") == 0 && argc >= 3) {
        size_t slot_mb = (argc >= 4) ? (size_t)atoi(argv[3]) : 0;
        return cmd_stream_bench(argv[2], slot_mb);
    }
    if (strcmp(argv[1], "learn") == 0 && argc >= 6) {
        return cmd_learn(argv[2], argv[3], argv[4], argv[5], argc >= 7 ? argv[6] : NULL);
    }
    if (strcmp(argv[1], "query") == 0 && argc >= 4) {
        return cmd_query(argv[2], argv[3]);
    }
    if (strcmp(argv[1], "dpo-export") == 0 && argc >= 4) {
        return cmd_dpo_export(argv[2], argv[3]);
    }
    if (strcmp(argv[1], "vault-stage") == 0 && argc >= 6) {
        return cmd_vault_stage(argv[2], argv[3], argv[4], argv[5], argc >= 7 ? argv[6] : NULL);
    }
    if (strcmp(argv[1], "vault-undo") == 0 && argc >= 3) {
        return cmd_vault_step(argv[2], -1);
    }
    if (strcmp(argv[1], "vault-redo") == 0 && argc >= 3) {
        return cmd_vault_step(argv[2], +1);
    }
    if (strcmp(argv[1], "vault-discard") == 0 && argc >= 3) {
        return cmd_vault_step(argv[2], 0);
    }
    if (strcmp(argv[1], "vault-commit") == 0 && argc >= 3) {
        return cmd_vault_commit(argv[2]);
    }
    if (strcmp(argv[1], "vault-query") == 0 && argc >= 4) {
        bool inc_staging = !(argc >= 5 && strcmp(argv[4], "--committed-only") == 0);
        return cmd_vault_query(argv[2], argv[3], inc_staging);
    }
    if (strcmp(argv[1], "vault-status") == 0 && argc >= 3) {
        return cmd_vault_status(argv[2]);
    }

    print_usage(argv[0]);
    return 1;
}
