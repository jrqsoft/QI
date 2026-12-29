/*
 * QI — Queiroz Intelligence
 * gguf2tdb: Zero-dependency C11 GGUF v2/v3 -> TiozaoDB (.tdb) ingestor.
 *
 * Converts any GGUF model (starting with LoyalAI/loyal-6gb TQ1_0, and ready
 * for future 70B / MoE models) into a 4KB-aligned, forward-pass-ordered .tdb
 * file ready for Flash-as-RAM O_DIRECT streaming — using < 8 MB RAM during
 * conversion even for 6+ GB or 50+ GB GGUF files.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../src/qi_tdb.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* GGUF metadata value types */
enum {
    GGUF_TYPE_UINT8   = 0,
    GGUF_TYPE_INT8    = 1,
    GGUF_TYPE_UINT16  = 2,
    GGUF_TYPE_INT16   = 3,
    GGUF_TYPE_UINT32  = 4,
    GGUF_TYPE_INT32   = 5,
    GGUF_TYPE_FLOAT32 = 6,
    GGUF_TYPE_BOOL    = 7,
    GGUF_TYPE_STRING  = 8,
    GGUF_TYPE_ARRAY   = 9,
    GGUF_TYPE_UINT64  = 10,
    GGUF_TYPE_INT64   = 11,
    GGUF_TYPE_FLOAT64 = 12,
};

typedef struct {
    uint32_t blck_size;
    uint32_t type_size;
} ggml_type_info_t;

static ggml_type_info_t ggml_type_info(uint32_t t) {
    switch (t) {
        case 0:  return (ggml_type_info_t){ 1,   4 };   /* F32 */
        case 1:  return (ggml_type_info_t){ 1,   2 };   /* F16 */
        case 2:  return (ggml_type_info_t){ 32,  18 };  /* Q4_0 */
        case 3:  return (ggml_type_info_t){ 32,  20 };  /* Q4_1 */
        case 6:  return (ggml_type_info_t){ 32,  22 };  /* Q5_0 */
        case 7:  return (ggml_type_info_t){ 32,  24 };  /* Q5_1 */
        case 8:  return (ggml_type_info_t){ 32,  34 };  /* Q8_0 */
        case 9:  return (ggml_type_info_t){ 32,  36 };  /* Q8_1 */
        case 10: return (ggml_type_info_t){ 256, 84 };  /* Q2_K */
        case 11: return (ggml_type_info_t){ 256, 110 }; /* Q3_K */
        case 12: return (ggml_type_info_t){ 256, 144 }; /* Q4_K */
        case 13: return (ggml_type_info_t){ 256, 176 }; /* Q5_K */
        case 14: return (ggml_type_info_t){ 256, 210 }; /* Q6_K */
        case 15: return (ggml_type_info_t){ 256, 292 }; /* Q8_K */
        case 16: return (ggml_type_info_t){ 256, 66 };  /* IQ2_XXS */
        case 17: return (ggml_type_info_t){ 256, 74 };  /* IQ2_XS */
        case 18: return (ggml_type_info_t){ 256, 98 };  /* IQ3_XXS */
        case 19: return (ggml_type_info_t){ 256, 50 };  /* IQ1_S */
        case 20: return (ggml_type_info_t){ 32,  18 };  /* IQ4_NL */
        case 21: return (ggml_type_info_t){ 256, 110 }; /* IQ3_S */
        case 22: return (ggml_type_info_t){ 256, 82 };  /* IQ2_S */
        case 23: return (ggml_type_info_t){ 256, 136 }; /* IQ4_XS */
        case 24: return (ggml_type_info_t){ 1,   1 };   /* I8 */
        case 25: return (ggml_type_info_t){ 1,   2 };   /* I16 */
        case 26: return (ggml_type_info_t){ 1,   4 };   /* I32 */
        case 27: return (ggml_type_info_t){ 1,   8 };   /* I64 */
        case 28: return (ggml_type_info_t){ 1,   8 };   /* F64 */
        case 29: return (ggml_type_info_t){ 256, 56 };  /* IQ1_M */
        case 30: return (ggml_type_info_t){ 1,   2 };   /* BF16 */
        case 34: return (ggml_type_info_t){ 256, 54 };  /* TQ1_0 (Loyal 6GB) */
        case 35: return (ggml_type_info_t){ 256, 66 };  /* TQ2_0 */
        default: return (ggml_type_info_t){ 0,   0 };
    }
}

static int read_exact(FILE *fp, void *buf, size_t n) {
    return fread(buf, 1, n, fp) == n ? 0 : -1;
}

static int read_u32(FILE *fp, uint32_t *out) { return read_exact(fp, out, 4); }
static int read_u64(FILE *fp, uint64_t *out) { return read_exact(fp, out, 8); }

static int read_gguf_str(FILE *fp, char **out_str) {
    uint64_t len = 0;
    if (read_u64(fp, &len) != 0) return -1;
    if (len > (16ULL << 20)) return -1;
    char *s = (char *)malloc((size_t)len + 1u);
    if (!s) return -1;
    if (len > 0 && read_exact(fp, s, (size_t)len) != 0) {
        free(s);
        return -1;
    }
    s[len] = '\0';
    *out_str = s;
    return 0;
}

static int skip_gguf_value(FILE *fp, uint32_t vtype) {
    switch (vtype) {
        case GGUF_TYPE_UINT8:
        case GGUF_TYPE_INT8:
        case GGUF_TYPE_BOOL:
            return fseeko(fp, 1, SEEK_CUR) == 0 ? 0 : -1;
        case GGUF_TYPE_UINT16:
        case GGUF_TYPE_INT16:
            return fseeko(fp, 2, SEEK_CUR) == 0 ? 0 : -1;
        case GGUF_TYPE_UINT32:
        case GGUF_TYPE_INT32:
        case GGUF_TYPE_FLOAT32:
            return fseeko(fp, 4, SEEK_CUR) == 0 ? 0 : -1;
        case GGUF_TYPE_UINT64:
        case GGUF_TYPE_INT64:
        case GGUF_TYPE_FLOAT64:
            return fseeko(fp, 8, SEEK_CUR) == 0 ? 0 : -1;
        case GGUF_TYPE_STRING: {
            uint64_t len = 0;
            if (read_u64(fp, &len) != 0) return -1;
            return fseeko(fp, (off_t)len, SEEK_CUR) == 0 ? 0 : -1;
        }
        case GGUF_TYPE_ARRAY: {
            uint32_t elem_type = 0;
            uint64_t count = 0;
            if (read_u32(fp, &elem_type) != 0 || read_u64(fp, &count) != 0) return -1;
            for (uint64_t i = 0; i < count; ++i) {
                if (skip_gguf_value(fp, elem_type) != 0) return -1;
            }
            return 0;
        }
        default:
            return -1;
    }
}

typedef struct {
    char    *name;
    uint32_t ggml_type;
    uint64_t src_offset; /* relative to GGUF data start */
    uint64_t nbytes;
    uint64_t nelems;
    uint32_t ne0;
    uint32_t ne1;
    int32_t  layer_id;
    int32_t  expert_id;
    int      stage_order; /* 0 = embd, 1 = blk.L, 2 = output_norm/lm_head */
} gguf_tensor_t;

static void classify_tensor(const char *name, int *stage, int32_t *layer_id, int32_t *expert_id) {
    *layer_id = -1;
    *expert_id = -1;
    if (strncmp(name, "blk.", 4) == 0) {
        *stage = 1;
        *layer_id = atoi(name + 4);
        const char *exp = strstr(name, "exp");
        if (exp) {
            /* Try to extract expert index if present (e.g. .expert.3.) */
            const char *dot = strchr(exp, '.');
            if (dot && dot[1] >= '0' && dot[1] <= '9') {
                *expert_id = atoi(dot + 1);
            }
        }
    } else if (strstr(name, "token_embd") != NULL) {
        *stage = 0;
    } else {
        *stage = 2;
    }
}

static int cmp_tensors_forward_order(const void *a, const void *b) {
    const gguf_tensor_t *ta = (const gguf_tensor_t *)a;
    const gguf_tensor_t *tb = (const gguf_tensor_t *)b;
    if (ta->stage_order != tb->stage_order) return ta->stage_order - tb->stage_order;
    if (ta->layer_id != tb->layer_id) return (ta->layer_id < tb->layer_id) ? -1 : 1;
    if (ta->expert_id != tb->expert_id) return (ta->expert_id < tb->expert_id) ? -1 : 1;
    return strcmp(ta->name, tb->name);
}

static uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <input.gguf> <output.tdb>\n", argv[0]);
        return 1;
    }
    const char *in_path  = argv[1];
    const char *out_path = argv[2];

    FILE *in = fopen(in_path, "rb");
    if (!in) {
        fprintf(stderr, "error: cannot open '%s': %s\n", in_path, strerror(errno));
        return 1;
    }

    char magic[4];
    uint32_t version = 0;
    uint64_t tensor_count = 0;
    uint64_t kv_count = 0;

    if (read_exact(in, magic, 4) != 0 || memcmp(magic, "GGUF", 4) != 0 ||
        read_u32(in, &version) != 0 || (version != 2u && version != 3u) ||
        read_u64(in, &tensor_count) != 0 || read_u64(in, &kv_count) != 0) {
        fprintf(stderr, "error: invalid GGUF header in '%s'\n", in_path);
        fclose(in);
        return 1;
    }

    uint64_t gguf_alignment = 32;
    uint32_t tdb_flags = 0;

    for (uint64_t i = 0; i < kv_count; ++i) {
        char *key = NULL;
        uint32_t vtype = 0;
        if (read_gguf_str(in, &key) != 0 || read_u32(in, &vtype) != 0) {
            fprintf(stderr, "error: malformed metadata KV #%llu\n", (unsigned long long)i);
            free(key);
            fclose(in);
            return 1;
        }
        if (strcmp(key, "general.alignment") == 0 && vtype == GGUF_TYPE_UINT32) {
            uint32_t a = 32;
            if (read_u32(in, &a) != 0) { free(key); fclose(in); return 1; }
            if (a > 0) gguf_alignment = a;
        } else if (strcmp(key, "prism.hadamard.sign_mode") == 0 && vtype == GGUF_TYPE_STRING) {
            char *mode = NULL;
            if (read_gguf_str(in, &mode) != 0) { free(key); fclose(in); return 1; }
            if (strcmp(mode, "explicit-post") == 0) {
                tdb_flags |= QI_TDB_FLAG_HADAMARD_EXPLICIT_POST;
            }
            free(mode);
        } else {
            if (skip_gguf_value(in, vtype) != 0) {
                fprintf(stderr, "error: failed skipping KV '%s' (type=%u)\n", key, vtype);
                free(key);
                fclose(in);
                return 1;
            }
        }
        free(key);
    }

    gguf_tensor_t *tensors = (gguf_tensor_t *)calloc((size_t)(tensor_count ? tensor_count : 1), sizeof(*tensors));
    if (!tensors) {
        fclose(in);
        return 1;
    }

    uint64_t total_params = 0;
    for (uint64_t i = 0; i < tensor_count; ++i) {
        uint32_t ndims = 0;
        uint64_t dims[4] = { 1, 1, 1, 1 };
        if (read_gguf_str(in, &tensors[i].name) != 0 || read_u32(in, &ndims) != 0 || ndims == 0 || ndims > 4) {
            fprintf(stderr, "error: bad tensor header #%llu\n", (unsigned long long)i);
            fclose(in);
            return 1;
        }
        uint64_t nelems = 1;
        for (uint32_t d = 0; d < ndims; ++d) {
            if (read_u64(in, &dims[d]) != 0) { fclose(in); return 1; }
            nelems *= dims[d];
        }
        if (read_u32(in, &tensors[i].ggml_type) != 0 || read_u64(in, &tensors[i].src_offset) != 0) {
            fclose(in);
            return 1;
        }
        ggml_type_info_t ti = ggml_type_info(tensors[i].ggml_type);
        if (ti.blck_size == 0) {
            fprintf(stderr, "error: unsupported ggml_type %u on tensor '%s'\n",
                    tensors[i].ggml_type, tensors[i].name);
            fclose(in);
            return 1;
        }
        tensors[i].nelems = nelems;
        tensors[i].nbytes = (nelems / ti.blck_size) * ti.type_size;
        tensors[i].ne0    = (uint32_t)dims[0];
        tensors[i].ne1    = (uint32_t)(ndims > 1 ? dims[1] : 1);
        classify_tensor(tensors[i].name, &tensors[i].stage_order, &tensors[i].layer_id, &tensors[i].expert_id);
        total_params += nelems;
    }

    off_t hdr_end = ftello(in);
    uint64_t gguf_data_start = align_up((uint64_t)hdr_end, gguf_alignment);

    /* Sort tensors into exact forward-pass execution order for sequential flash streaming */
    qsort(tensors, (size_t)tensor_count, sizeof(*tensors), cmp_tensors_forward_order);

    /* Compute TDB layout */
    uint64_t table_offset = sizeof(qi_tdb_header_t);
    uint64_t names_offset = table_offset + tensor_count * sizeof(qi_tdb_entry_t);
    uint64_t names_bytes  = 0;
    for (uint64_t i = 0; i < tensor_count; ++i) {
        names_bytes += strlen(tensors[i].name) + 1u;
    }
    uint64_t data_offset = align_up(names_offset + names_bytes, QI_TDB_ALIGN);

    qi_tdb_entry_t *entries = (qi_tdb_entry_t *)calloc((size_t)(tensor_count ? tensor_count : 1), sizeof(*entries));
    if (!entries) {
        fclose(in);
        return 1;
    }

    FILE *out = fopen(out_path, "wb");
    if (!out) {
        fprintf(stderr, "error: cannot create '%s': %s\n", out_path, strerror(errno));
        fclose(in);
        return 1;
    }

    /* Seek to data_offset and stream each tensor with 4KB alignment + FNV-1a checksum */
    if (fseeko(out, (off_t)data_offset, SEEK_SET) != 0) {
        fclose(out);
        fclose(in);
        return 1;
    }

    const size_t copy_buf_sz = 4u * 1024u * 1024u; /* 4 MB fixed copy buffer */
    uint8_t *copy_buf = (uint8_t *)malloc(copy_buf_sz);
    uint8_t zero_pad[QI_TDB_ALIGN];
    memset(zero_pad, 0, sizeof(zero_pad));

    uint64_t cur_off = data_offset;
    for (uint64_t i = 0; i < tensor_count; ++i) {
        const gguf_tensor_t *t = &tensors[i];
        uint64_t aligned_sz = align_up(t->nbytes, QI_TDB_ALIGN);
        if (aligned_sz == 0) aligned_sz = QI_TDB_ALIGN;

        if (fseeko(in, (off_t)(gguf_data_start + t->src_offset), SEEK_SET) != 0) {
            fprintf(stderr, "error: seek failed on tensor '%s'\n", t->name);
            return 1;
        }

        uint64_t rem = t->nbytes;
        uint64_t csum = UINT64_C(0xCBF29CE484222325);
        while (rem > 0) {
            size_t chunk = (rem > copy_buf_sz) ? copy_buf_sz : (size_t)rem;
            if (fread(copy_buf, 1, chunk, in) != chunk || fwrite(copy_buf, 1, chunk, out) != chunk) {
                fprintf(stderr, "error: stream copy failed on tensor '%s'\n", t->name);
                return 1;
            }
            csum = qi_fnv1a64_update(csum, copy_buf, chunk);
            rem -= chunk;
        }

        uint64_t pad = aligned_sz - t->nbytes;
        if (pad > 0 && fwrite(zero_pad, 1, (size_t)pad, out) != pad) {
            fprintf(stderr, "error: pad write failed\n");
            return 1;
        }

        entries[i].key64         = qi_fnv1a64(t->name, strlen(t->name));
        entries[i].offset        = cur_off;
        entries[i].nbytes        = t->nbytes;
        entries[i].aligned_bytes = aligned_sz;
        entries[i].checksum64    = csum;
        entries[i].layer_id      = t->layer_id;
        entries[i].expert_id     = t->expert_id;
        entries[i].ggml_type     = t->ggml_type;
        entries[i].flags         = (tdb_flags & QI_TDB_FLAG_HADAMARD_EXPLICIT_POST)
                                   ? QI_TENSOR_FLAG_HADAMARD_POST : 0u;
        entries[i].ne0           = t->ne0;
        entries[i].ne1           = t->ne1;

        cur_off += aligned_sz;
    }

    /* Write header, descriptor table, and names table at file start */
    qi_tdb_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, QI_TDB_MAGIC, 8);
    hdr.version          = QI_TDB_VERSION;
    hdr.flags            = tdb_flags;
    hdr.entry_count      = tensor_count;
    hdr.table_offset     = table_offset;
    hdr.names_offset     = names_offset;
    hdr.data_offset      = data_offset;
    hdr.total_params     = total_params;
    hdr.table_checksum64 = qi_fnv1a64(entries, (size_t)tensor_count * sizeof(qi_tdb_entry_t));

    fseeko(out, 0, SEEK_SET);
    fwrite(&hdr, sizeof(hdr), 1, out);
    fwrite(entries, sizeof(qi_tdb_entry_t), (size_t)tensor_count, out);
    for (uint64_t i = 0; i < tensor_count; ++i) {
        fwrite(tensors[i].name, 1, strlen(tensors[i].name) + 1u, out);
    }
    uint64_t hdr_pad = data_offset - (names_offset + names_bytes);
    while (hdr_pad > 0) {
        size_t chunk = (hdr_pad > sizeof(zero_pad)) ? sizeof(zero_pad) : (size_t)hdr_pad;
        fwrite(zero_pad, 1, chunk, out);
        hdr_pad -= chunk;
    }

    fclose(out);
    fclose(in);
    free(copy_buf);
    for (uint64_t i = 0; i < tensor_count; ++i) free(tensors[i].name);
    free(tensors);
    free(entries);

    printf("[gguf2tdb] OK: %s -> %s\n", in_path, out_path);
    printf("  tensors=%llu | total_params=%llu | flags=0x%x | total_tdb_bytes=%llu\n",
           (unsigned long long)tensor_count,
           (unsigned long long)total_params,
           tdb_flags,
           (unsigned long long)cur_off);
    return 0;
}
