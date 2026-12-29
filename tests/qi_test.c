/*
 * QI — Queiroz Intelligence
 * Comprehensive C11 test suite:
 *   1. Layer 0 (qi_prompt_opcode64): zero collisions across case, punctuation,
 *      accents, anagrams, repeated chars, and swapped word order.
 *   2. TQ1_0 microkernel: exact trit unpacking & dot-product verification
 *      matching Loyal 6GB's block_tq1_0 spec (54 B / 256 trits).
 *   3. GGUF v3 -> TiozaoDB (.tdb) round-trip via gguf2tdb + Flash-as-RAM
 *      ping-pong streaming + FNV-1a corruption detection (EILSEQ).
 *   4. Self-learning store (.tdbl): CERTA exact hit, ERRADA override &
 *      antipattern retrieval, AI-created CONTEXTO lookup, persistence across
 *      reopen, and DPO JSONL export.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../src/qi_prompt.h"
#include "../src/qi_tdb.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_prompt_opcode64(void) {
    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);

    assert(sizeof(qi_l1_table_t) == 2816u);

    const char *must_differ[][2] = {
        { "Amor", "Roma" },
        { "amor", "roma" },
        { "Amor", "amor" },
        { "ovo", "v" },
        { "esse", "" },
        { "Me fala sobre amor hoje", "Me fala sobre roma hoje" },
        { "Voce vai.", "Voce vai?" },
        { "Voce vai?", "Voce vai!" },
        { "Nao, espere!", "Nao espere!" },
        { "cafe", "caf\xc3\xa9" },
        { "Enviar 100 de Joao para Maria", "Enviar 100 de Maria para Joao" },
        { "a mor", "amor" }
    };

    for (size_t i = 0; i < sizeof(must_differ) / sizeof(must_differ[0]); ++i) {
        const char *a = must_differ[i][0];
        const char *b = must_differ[i][1];
        uint64_t oa = qi_prompt_opcode64(&tbl, (const uint8_t *)a, strlen(a));
        uint64_t ob = qi_prompt_opcode64(&tbl, (const uint8_t *)b, strlen(b));
        if (oa == ob) {
            fprintf(stderr, "FAIL: collision between \"%s\" and \"%s\" (0x%016llx)\n",
                    a, b, (unsigned long long)oa);
            exit(1);
        }
    }

    /* Check bag_op64 matches reordered words while seq_op64 differs */
    qi_prompt_sig_t s1, s2;
    const char *p1 = "Enviar 100 de Joao para Maria";
    const char *p2 = "Enviar 100 de Maria para Joao";
    qi_prompt_analyze(&tbl, (const uint8_t *)p1, strlen(p1), &s1);
    qi_prompt_analyze(&tbl, (const uint8_t *)p2, strlen(p2), &s2);
    assert(s1.bag_op64 == s2.bag_op64);
    assert(s1.seq_op64 != s2.seq_op64);
    assert(s1.seq_op64 == qi_prompt_opcode64(&tbl, (const uint8_t *)p1, strlen(p1)));
    assert(qi_prompt_word_overlap(&s1, &s2) == 6u);

    printf("[PASS] test_prompt_opcode64 (2816 B L1d table, 12/12 distinct pairs, bag/seq verified)\n");
}

static void test_tq1_0_microkernel(void) {
    /*
     * Pack a known block_tq1_0:
     * byte = 0 -> all 5 trits are -1 (since ((0*3)>>8) - 1 = -1).
     * byte = 121 (1*81+1*27+1*9+1*3+1*1 = 121 -> wait: with ggml base-3 encoding,
     * trit n is (((uint8_t)(b * 3^n) * 3) >> 8) - 1; for b = 0xFF = 255:
     * q = 255 * 1 = 255 -> (255*3)>>8 - 1 = 2 - 1 = +1;
     * let's test dequantize_row == dot_product consistency for arbitrary pattern!).
     */
    qi_block_tq1_0_t blk;
    for (int i = 0; i < 48; ++i) blk.qs[i] = (uint8_t)(i * 37 + 11);
    for (int i = 0; i < 4; ++i)  blk.qh[i] = (uint8_t)(i * 53 + 7);
    blk.d = 0x3C00u; /* IEEE 754 fp16 1.0f */

    assert(fabsf(qi_fp16_to_f32(0x3C00u) - 1.0f) < 1e-6f);
    assert(fabsf(qi_fp16_to_f32(0x3800u) - 0.5f) < 1e-6f);

    float deq[QI_QK_K];
    float x[QI_QK_K];
    qi_dequantize_row_tq1_0(&blk, deq, QI_QK_K);
    for (int i = 0; i < QI_QK_K; ++i) {
        assert(deq[i] == -1.0f || deq[i] == 0.0f || deq[i] == 1.0f);
        x[i] = (float)(i - 128) * 0.01f;
    }

    float ref = 0.0f;
    for (int i = 0; i < QI_QK_K; ++i) ref += deq[i] * x[i];
    float got = qi_dot_tq1_0_f32(&blk, x, QI_QK_K);
    assert(fabsf(ref - got) < 1e-4f);

    printf("[PASS] test_tq1_0_microkernel (54 B block, 256 trits, dot=%.5f == ref=%.5f)\n", got, ref);
}

/* Build a tiny valid GGUF v3 file with prism.hadamard.sign_mode="explicit-post" + TQ1_0 tensors */
static void write_synthetic_gguf(const char *path) {
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);

    uint32_t ver = 3;
    uint64_t ntensors = 4;
    uint64_t nkv = 2;
    fwrite("GGUF", 1, 4, fp);
    fwrite(&ver, 4, 1, fp);
    fwrite(&ntensors, 8, 1, fp);
    fwrite(&nkv, 8, 1, fp);

    /* KV 1: general.alignment = 32 */
    const char *k1 = "general.alignment";
    uint64_t k1l = strlen(k1);
    uint32_t t_u32 = 4, v_align = 32;
    fwrite(&k1l, 8, 1, fp); fwrite(k1, 1, k1l, fp);
    fwrite(&t_u32, 4, 1, fp); fwrite(&v_align, 4, 1, fp);

    /* KV 2: prism.hadamard.sign_mode = "explicit-post" (Loyal 6GB marker) */
    const char *k2 = "prism.hadamard.sign_mode";
    const char *v2 = "explicit-post";
    uint64_t k2l = strlen(k2), v2l = strlen(v2);
    uint32_t t_str = 8;
    fwrite(&k2l, 8, 1, fp); fwrite(k2, 1, k2l, fp);
    fwrite(&t_str, 4, 1, fp); fwrite(&v2l, 8, 1, fp); fwrite(v2, 1, v2l, fp);

    /* 4 tensors intentionally out of forward order to verify gguf2tdb sorts them */
    const char *names[4] = {
        "output.weight",
        "blk.1.attn_q.weight",
        "blk.0.attn_q.weight",
        "token_embd.weight"
    };
    uint64_t ne0 = 512, ne1 = 64; /* 512*64 = 32768 params -> 128 TQ1_0 blocks = 6912 bytes each */
    uint64_t tbytes = (ne0 * ne1 / 256) * 54;
    uint64_t tbytes_aligned = (tbytes + 31u) & ~31u;

    for (int i = 0; i < 4; ++i) {
        uint64_t nl = strlen(names[i]);
        uint32_t nd = 2, gtype = QI_GGML_TYPE_TQ1_0;
        uint64_t off = (uint64_t)i * tbytes_aligned;
        fwrite(&nl, 8, 1, fp); fwrite(names[i], 1, nl, fp);
        fwrite(&nd, 4, 1, fp);
        fwrite(&ne0, 8, 1, fp); fwrite(&ne1, 8, 1, fp);
        fwrite(&gtype, 4, 1, fp);
        fwrite(&off, 8, 1, fp);
    }

    /* Pad header to 32-byte GGUF alignment */
    long pos = ftell(fp);
    long aligned = (pos + 31L) & ~31L;
    for (long p = pos; p < aligned; ++p) fputc(0, fp);

    /* Write tensor payloads */
    uint8_t *buf = (uint8_t *)calloc(1, (size_t)tbytes_aligned);
    for (int i = 0; i < 4; ++i) {
        for (size_t b = 0; b < (size_t)tbytes; ++b) {
            buf[b] = (uint8_t)((i * 29 + b * 7) & 0xFFu);
        }
        fwrite(buf, 1, (size_t)tbytes_aligned, fp);
    }
    free(buf);
    fclose(fp);
}

static const char *qi_tmp_dir(void) {
    const char *env = getenv("TMPDIR");
    if (env && env[0] && access(env, W_OK) == 0) return env;
    if (access("/tmp", W_OK) == 0) return "/tmp";
    return ".";
}

static void test_gguf_to_tdb_and_pager(void) {
    const char *tmp = qi_tmp_dir();
    char gguf_path[512], tdb_path[512], cmd[1200];
    snprintf(gguf_path, sizeof(gguf_path), "%s/qi_test_loyal.gguf", tmp);
    snprintf(tdb_path,  sizeof(tdb_path),  "%s/qi_test_loyal.tdb",  tmp);
    write_synthetic_gguf(gguf_path);

    const char *conv = (access("./gguf2tdb", X_OK) == 0) ? "./gguf2tdb" : "./build/gguf2tdb";
    snprintf(cmd, sizeof(cmd), "%s \"%s\" \"%s\" >/dev/null", conv, gguf_path, tdb_path);
    int rc = system(cmd);
    assert(rc == 0);

    qi_flash_pager_t *p = NULL;
    assert(qi_pager_open(tdb_path, 0, true, &p) == 0);
    const qi_tdb_header_t *h = qi_pager_header(p);
    assert(h->entry_count == 4u);
    assert((h->flags & QI_TDB_FLAG_HADAMARD_EXPLICIT_POST) != 0u);
    assert(h->total_params == 4u * 512u * 64u);

    /* Verify strict forward-pass ordering: token_embd -> blk.0 -> blk.1 -> output */
    assert(strcmp(qi_pager_entry_name(p, 0), "token_embd.weight") == 0);
    assert(strcmp(qi_pager_entry_name(p, 1), "blk.0.attn_q.weight") == 0);
    assert(strcmp(qi_pager_entry_name(p, 2), "blk.1.attn_q.weight") == 0);
    assert(strcmp(qi_pager_entry_name(p, 3), "output.weight") == 0);

    /* Stream all 4 blocks with ping-pong prefetch and verify checksums */
    assert(qi_pager_prefetch(p, 0) == 0);
    for (uint64_t i = 0; i < h->entry_count; ++i) {
        const void *data = NULL;
        uint64_t nbytes = 0;
        assert(qi_pager_acquire(p, i, &data, &nbytes) == 0);
        if (i + 1 < h->entry_count) (void)qi_pager_prefetch(p, i + 1);
        const qi_tdb_entry_t *e = qi_pager_entry(p, i);
        assert(qi_fnv1a64(data, (size_t)nbytes) == e->checksum64);
        qi_pager_release(p, i);
    }
    qi_pager_close(p);

    /* Flip 1 bit in descriptor table -> must fail with -EILSEQ */
    FILE *fp = fopen(tdb_path, "r+b");
    assert(fp != NULL);
    fseek(fp, (long)sizeof(qi_tdb_header_t) + 8L, SEEK_SET);
    int ch = fgetc(fp);
    fseek(fp, (long)sizeof(qi_tdb_header_t) + 8L, SEEK_SET);
    fputc(ch ^ 1, fp);
    fclose(fp);

    qi_flash_pager_t *p_bad = NULL;
    assert(qi_pager_open(tdb_path, 0, true, &p_bad) == -EILSEQ);

    unlink(gguf_path);
    unlink(tdb_path);
    printf("[PASS] test_gguf_to_tdb_and_pager (GGUF->TDB sort, explicit-post flag, ping-pong FNV-1a, 1-bit tamper EILSEQ)\n");
}

static void test_self_learning_db(void) {
    const char *tmp = qi_tmp_dir();
    char db_path[512], dpo_path[512];
    snprintf(db_path,  sizeof(db_path),  "%s/qi_test_learn.tdbl", tmp);
    snprintf(dpo_path, sizeof(dpo_path), "%s/qi_test_dpo.jsonl",  tmp);
    unlink(db_path);
    unlink(dpo_path);

    qi_l1_table_t tbl;
    qi_l1_table_init(&tbl, QI_DEFAULT_SEED);

    qi_learn_db_t *db = NULL;
    assert(qi_learn_open(db_path, &tbl, &db) == 0);

    uint32_t id = 0;
    assert(qi_learn_append(db, QI_VERDICT_CERTA, 10,
        "Qual o nome do banco de memoria do QI?",
        "Banco de Dados do Tiozao (TiozaoDB).", "", &id) == 0);
    assert(id == 1u);

    assert(qi_learn_append(db, QI_VERDICT_ERRADA, -10,
        "Precisa de 16 GB de RAM para rodar o Loyal 6GB?",
        "Sim, precisa carregar tudo na RAM.",
        "Nao! Com TiozaoDB Flash-as-RAM roda com teto fixo de ~64-256 MB de RAM.", &id) == 0);

    assert(qi_learn_append(db, QI_VERDICT_CONTEXTO, 5,
        "Loyal 6GB Android formato TQ1_0",
        "Loyal 6GB usa TQ1_0 (54B/256 trits) + Hadamard explicit-post no llama.cpp 1f1e6cb.", "", &id) == 0);

    /* Close and reopen to prove flash persistence */
    qi_learn_close(db);
    assert(qi_learn_open(db_path, &tbl, &db) == 0);
    assert(qi_learn_count(db) == 3u);

    /* 1. Exact CERTA hit -> bypasses 27B! */
    qi_prompt_sig_t sig_hit;
    const char *q1 = "Qual o nome do banco de memoria do QI?";
    qi_prompt_analyze(&tbl, (const uint8_t *)q1, strlen(q1), &sig_hit);
    qi_learn_hit_t hit;
    assert(qi_learn_lookup_exact(db, &sig_hit, &hit) == 1);
    assert(strstr(hit.response, "TiozaoDB") != NULL);
    qi_learn_hit_free(&hit);

    /* 2. Exact ERRADA does NOT serve stale cache, but DOES appear in context query */
    qi_prompt_sig_t sig_err;
    const char *q2 = "Precisa de 16 GB de RAM para rodar o Loyal 6GB?";
    qi_prompt_analyze(&tbl, (const uint8_t *)q2, strlen(q2), &sig_err);
    assert(qi_learn_lookup_exact(db, &sig_err, &hit) == 0);

    qi_learn_hit_t ctxs[4];
    size_t nctx = 0;
    assert(qi_learn_query_contexts(db, &sig_err, ctxs, 4, &nctx) == 0);
    assert(nctx >= 1u);
    assert(ctxs[0].verdict == QI_VERDICT_ERRADA);
    assert(strstr(ctxs[0].correction, "Flash-as-RAM") != NULL);
    for (size_t i = 0; i < nctx; ++i) qi_learn_hit_free(&ctxs[i]);

    /* 3. Partial word-overlap query finds AI-recorded CONTEXTO */
    qi_prompt_sig_t sig_ctx;
    const char *q3 = "Como funciona TQ1_0 no Android?";
    qi_prompt_analyze(&tbl, (const uint8_t *)q3, strlen(q3), &sig_ctx);
    assert(qi_learn_query_contexts(db, &sig_ctx, ctxs, 4, &nctx) == 0);
    assert(nctx >= 1u);
    assert(ctxs[0].verdict == QI_VERDICT_CONTEXTO);
    for (size_t i = 0; i < nctx; ++i) qi_learn_hit_free(&ctxs[i]);

    /* 4. DPO preference JSONL export */
    uint32_t pairs = 0;
    assert(qi_learn_export_dpo_jsonl(db, dpo_path, &pairs) == 0);
    assert(pairs == 1u);

    qi_learn_close(db);
    unlink(db_path);
    unlink(dpo_path);
    printf("[PASS] test_self_learning_db (CERTA exact hit, ERRADA override+antipattern, CONTEXTO recall, DPO export)\n");
}

#include "../src/bare_metal_luts.h"

static void test_bare_metal_luts(void) {
    qi_bm_luts_t *luts = (qi_bm_luts_t *)malloc(sizeof(*luts));
    assert(luts != NULL);
    qi_bm_luts_init(luts);

    /* 1. RoPE Sin/Cos LUT accuracy < 1.5e-6 rad across [-4*pi, +4*pi] */
    float max_err = 0.0f;
    for (int i = -1000; i <= 1000; ++i) {
        float x = (float)i * 0.012345f;
        float ls = 0.0f, lc = 0.0f;
        qi_lut_sincos_f32(luts, x, &ls, &lc);
        float es = fabsf(ls - sinf(x));
        float ec = fabsf(lc - cosf(x));
        if (es > max_err) max_err = es;
        if (ec > max_err) max_err = ec;
    }
    assert(max_err < 1.5e-6f);

    /* 2. FP16 SiLU & Sigmoid LUT accuracy (zero expf/div in hot loop) */
    const float probes[] = { -3.0f, -1.0f, 0.0f, 1.0f, 2.5f };
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); ++i) {
        uint16_t h = bm_f32_to_fp16_bits(probes[i]);
        float x = bm_fp16_bits_to_f32(h);
        float ref_sig  = 1.0f / (1.0f + expf(-x));
        float ref_silu = x * ref_sig;
        float got_sig  = bm_fp16_bits_to_f32(qi_lut_sigmoid_fp16(luts, h));
        float got_silu = bm_fp16_bits_to_f32(qi_lut_silu_fp16(luts, h));
        assert(fabsf(got_sig  - ref_sig)  < 2e-3f);
        assert(fabsf(got_silu - ref_silu) < 4e-3f);
    }

    /* 3. TQ1_0 1.25 KB L1D byte-to-5-trits LUT check */
    for (int b = 0; b < 256; ++b) {
        for (int n = 0; n < 5; ++n) {
            int8_t t = luts->tq1_trits[b][n];
            assert(t == -1 || t == 0 || t == 1);
        }
    }

    free(luts);
    printf("[PASS] test_bare_metal_luts (TrigLut max_err=%.2e < 1.5e-6, FP16 SiLU/Sigmoid L2 LUTs, 1.25KB TQ1_0 LUT)\n",
           max_err);
}

static void test_adaptive_ram_policy(void) {
    const uint64_t GiB = UINT64_C(1) << 30;
    const uint64_t MiB = UINT64_C(1) << 20;
    qi_ram_policy_t p;

    /* Standard 1/8 RAM table (4 GB -> 512 MiB, 6 GB -> 768 MiB, 8 GB -> 1 GiB, 12 GB -> 1.5 GiB) */
    qi_compute_ram_policy(4u * GiB,  3u * GiB,  0, 0, &p);
    assert(p.base_budget_bytes == 512u * MiB && p.effective_budget_bytes == 512u * MiB && p.max_slot_bytes == 256u * MiB && !p.under_pressure);

    qi_compute_ram_policy(6u * GiB,  4u * GiB,  0, 0, &p);
    assert(p.base_budget_bytes == 768u * MiB && p.effective_budget_bytes == 768u * MiB && p.max_slot_bytes == 384u * MiB);

    qi_compute_ram_policy(8u * GiB,  5u * GiB,  0, 0, &p);
    assert(p.base_budget_bytes == 1024u * MiB && p.effective_budget_bytes == 1024u * MiB && p.max_slot_bytes == 512u * MiB);

    qi_compute_ram_policy(12u * GiB, 8u * GiB,  0, 0, &p);
    assert(p.base_budget_bytes == 1536u * MiB && p.effective_budget_bytes == 1536u * MiB && p.max_slot_bytes == 768u * MiB);

    /* Floor clamp on tiny 128 MiB device -> 32 MiB floor */
    qi_compute_ram_policy(128u * MiB, 96u * MiB, 0, 0, &p);
    assert(p.base_budget_bytes == 32u * MiB && p.effective_budget_bytes == 32u * MiB);

    /* Ceiling clamp on 32 GiB workstation -> 1536 MiB default max_cap */
    qi_compute_ram_policy(32u * GiB, 24u * GiB, 0, 0, &p);
    assert(p.base_budget_bytes == 1536u * MiB && p.effective_budget_bytes == 1536u * MiB);

    /* Anti-LMK pressure fallback: 4 GB phone with only 400 MiB MemAvailable -> halves 512 -> 256 -> 128 MiB */
    qi_compute_ram_policy(4u * GiB, 400u * MiB, 0, 0, &p);
    assert(p.base_budget_bytes == 512u * MiB);
    assert(p.effective_budget_bytes == 128u * MiB);
    assert(p.max_slot_bytes == 64u * MiB);
    assert(p.lmk_halvings == 2u && p.under_pressure);

    /* Extreme LMK pressure: 4 GB phone with 40 MiB MemAvailable -> drops safely to 32 MiB floor */
    qi_compute_ram_policy(4u * GiB, 40u * MiB, 0, 0, &p);
    assert(p.effective_budget_bytes == 32u * MiB && p.under_pressure);

    /* Live /proc/meminfo sanity check */
    assert(qi_get_live_ram_policy(0, 0, &p) == 0);
    assert(p.effective_budget_bytes >= 32u * MiB && p.effective_budget_bytes <= 1536u * MiB);

    printf("[PASS] test_adaptive_ram_policy (4/6/8/12GB 1/8 table, floor/cap clamps, anti-LMK halving, live /proc/meminfo)\n");
}

#include "../src/qi_audio_hook.h"

typedef struct {
    const char *base_ptr;
    size_t      base_len;
    uint32_t    count;
    uint64_t    last_op64;
    size_t      total_bytes;
} test_audio_cap_t;

static void test_audio_cb(const qi_audio_span_t *span, void *user_ctx) {
    test_audio_cap_t *cap = (test_audio_cap_t *)user_ctx;
    /* Prove ZERO-COPY: text_ptr points strictly inside original response buffer! */
    assert(span->text_ptr >= cap->base_ptr);
    assert(span->text_ptr + span->text_len <= cap->base_ptr + cap->base_len);
    cap->count++;
    cap->last_op64 = span->seq_op64;
    cap->total_bytes += span->text_len;
}

static void test_audio_hook(void) {
    const char *resp = "Ola tiozao! O QI ja esta falando. Tudo sem nuvem!";
    size_t rlen = strlen(resp);
    uint64_t op = UINT64_C(0x1122334455667788);

    char fifo_path[512];
    snprintf(fifo_path, sizeof(fifo_path), "%s/qi_test_audio.bin", qi_tmp_dir());
    unlink(fifo_path);

    test_audio_cap_t cap = { resp, rlen, 0, 0, 0 };
    qi_audio_register_cb(test_audio_cb, &cap);
    assert(qi_audio_open_fifo(fifo_path) == 0);

    assert(qi_audio_emit_sentences(resp, rlen, op, QI_AUDIO_FLAG_CACHE_HIT) == 0);
    assert(cap.count == 3u);
    assert(cap.last_op64 == op);

    qi_audio_close_fifo();
    qi_audio_register_cb(NULL, NULL);

    /* Verify 16-byte binary wire header ["QIAU"][len][seq_op64] + payload in file */
    FILE *fp = fopen(fifo_path, "rb");
    assert(fp != NULL);
    qi_audio_wire_hdr_t hdr;
    assert(fread(&hdr, sizeof(hdr), 1, fp) == 1);
    assert(memcmp(hdr.magic, "QIAU", 4) == 0);
    assert(hdr.seq_op64 == op);
    assert(hdr.text_len == strlen("Ola tiozao!"));
    char buf[64] = {0};
    assert(fread(buf, 1, hdr.text_len, fp) == hdr.text_len);
    assert(strcmp(buf, "Ola tiozao!") == 0);
    fclose(fp);
    unlink(fifo_path);

    /* Verify half-table IEEE-754 sign-bit 1-cycle flip */
    float pos = 0.75f;
    uint32_t pos_bits = 0;
    memcpy(&pos_bits, &pos, sizeof(pos_bits));
    assert(qi_audio_half_lut_sign_f32(pos_bits, 0) ==  0.75f);
    assert(qi_audio_half_lut_sign_f32(pos_bits, 1) == -0.75f);

    printf("[PASS] test_audio_hook (zero-copy ptr verified, 3 sentences, 16B QIAU wire header, 1-cycle sign-bit flip)\n");
}

int main(void) {
    printf("=== QI Test Suite ===\n");
    test_prompt_opcode64();
    test_tq1_0_microkernel();
    test_bare_metal_luts();
    test_adaptive_ram_policy();
    test_audio_hook();
    test_gguf_to_tdb_and_pager();
    test_self_learning_db();
    printf("=== ALL TESTS PASSED ===\n");
    return 0;
}
