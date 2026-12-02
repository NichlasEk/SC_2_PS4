#include "recomp_cpu.h"

#include <ctype.h>
#include <pthread.h>

/* --------------------------------------------------------------------------
 * Minimal PE32 loader into our flat 32-bit arena
 * -------------------------------------------------------------------------- */
typedef struct RecompImportEntry {
    uint32_t iat_va;
    char     dll[64];
    char     name[128];
} RecompImportEntry;

#define MAX_RECOMP_IMPORTS 2048
static RecompImportEntry g_imports[MAX_RECOMP_IMPORTS];
static uint32_t g_import_count = 0;

typedef struct RecompLoadedModule {
    char     name[64];
    uint32_t base;
    uint32_t size;
    uint32_t entry;
    uint32_t exp_rva;
    uint32_t exp_size;
    uint32_t ord_base;
    uint32_t num_funcs;
    uint32_t num_names;
    uint32_t funcs_rva;
    uint32_t names_rva;
    uint32_t ords_rva;
} RecompLoadedModule;

#define MAX_LOADED_MODULES 16
static RecompLoadedModule g_modules[MAX_LOADED_MODULES];
static uint32_t g_module_count = 0;
extern uint8_t *g_recomp_mem;

static uint16_t rd_u16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static uint32_t rd_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

uint32_t recomp_find_export_by_base(uint32_t base, const char *name_or_ord) {
    if (!base || !name_or_ord || !g_recomp_mem) return 0;
    for (uint32_t i = 0; i < g_module_count; ++i) {
        if (g_modules[i].base == base) {
            return recomp_find_module_export(g_modules[i].name, name_or_ord);
        }
    }
    return 0;
}

uint32_t recomp_find_module_base(const char *dll) {
    if (!dll) return 0;
    const char *base_name = strrchr(dll, '\\');
    if (base_name) dll = base_name + 1;
    base_name = strrchr(dll, '/');
    if (base_name) dll = base_name + 1;
    for (uint32_t i = 0; i < g_module_count; ++i) {
        if (strcasecmp(g_modules[i].name, dll) == 0) return g_modules[i].base;
    }
    return 0;
}

uint32_t recomp_find_module_export(const char *dll, const char *name_or_ord) {
    if (!dll || !name_or_ord || !g_recomp_mem) return 0;
    const char *base_name = strrchr(dll, '\\');
    if (base_name) dll = base_name + 1;
    base_name = strrchr(dll, '/');
    if (base_name) dll = base_name + 1;
    for (uint32_t i = 0; i < g_module_count; ++i) {
        RecompLoadedModule *m = &g_modules[i];
        if (strcasecmp(m->name, dll) != 0) continue;
        if (!m->exp_rva || !m->num_funcs) return 0;
        if (strncmp(name_or_ord, "ord#", 4) == 0) {
            uint32_t ord = (uint32_t)atoi(name_or_ord + 4);
            if (ord < m->ord_base) return 0;
            uint32_t idx = ord - m->ord_base;
            if (idx >= m->num_funcs) return 0;
            uint32_t frva = rd_u32(g_recomp_mem + m->base + m->funcs_rva + idx * 4u);
            return frva ? (m->base + frva) : 0;
        }
        for (uint32_t j = 0; j < m->num_names; ++j) {
            uint32_t nrva = rd_u32(g_recomp_mem + m->base + m->names_rva + j * 4u);
            const char *enm = (const char *)(g_recomp_mem + m->base + nrva);
            if (strcmp(enm, name_or_ord) == 0) {
                uint16_t idx = rd_u16(g_recomp_mem + m->base + m->ords_rva + j * 2u);
                if (idx < m->num_funcs) {
                    uint32_t frva = rd_u32(g_recomp_mem + m->base + m->funcs_rva + idx * 4u);
                    return frva ? (m->base + frva) : 0;
                }
            }
        }
    }
    return 0;
}

const char *recomp_import_dll(uint32_t idx) {
    return (idx < g_import_count) ? g_imports[idx].dll : "UNKNOWN";
}
const char *recomp_import_name(uint32_t idx) {
    return (idx < g_import_count) ? g_imports[idx].name : "UNKNOWN";
}
uint32_t recomp_import_count(void) {
    return g_import_count;
}

int recomp_find_import(const char *dll, const char *name) {
    for (uint32_t i = 0; i < g_import_count; ++i) {
        if (strcasecmp(g_imports[i].dll, dll) == 0 && strcmp(g_imports[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int recomp_register_dynamic_import(const char *dll, const char *name) {
    int existing = recomp_find_import(dll, name);
    if (existing >= 0) return existing;
    if (g_import_count >= MAX_RECOMP_IMPORTS) return -1;
    uint32_t idx = g_import_count++;
    g_imports[idx].iat_va = 0;
    snprintf(g_imports[idx].dll, sizeof(g_imports[idx].dll), "%s", dll);
    snprintf(g_imports[idx].name, sizeof(g_imports[idx].name), "%s", name);
    return (int)idx;
}

int recomp_load_pe(RecompCpu *cpu, const char *exe_path, uint32_t *out_entry) {
    return recomp_load_pe_ex(cpu, exe_path, 0, out_entry);
}

int recomp_load_pe_ex(RecompCpu *cpu, const char *exe_path, uint32_t override_base, uint32_t *out_entry) {
    FILE *f = fopen(exe_path, "rb");
    if (!f) {
        fprintf(stderr, "[recomp] Failed to open %s\n", exe_path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0 || fsize > 64 * 1024 * 1024) {
        fclose(f);
        fprintf(stderr, "[recomp] Invalid file size: %ld\n", fsize);
        return -1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)fsize);
    if (!buf || fread(buf, 1, (size_t)fsize, f) != (size_t)fsize) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    if (buf[0] != 'M' || buf[1] != 'Z') {
        free(buf);
        fprintf(stderr, "[recomp] Not a PE file\n");
        return -1;
    }
    uint32_t pe_off = rd_u32(buf + 0x3C);
    if (pe_off + 24 > (uint32_t)fsize || memcmp(buf + pe_off, "PE\0\0", 4) != 0) {
        free(buf);
        fprintf(stderr, "[recomp] Invalid PE header\n");
        return -1;
    }
    uint16_t num_sections = rd_u16(buf + pe_off + 6);
    uint16_t opt_hdr_size = rd_u16(buf + pe_off + 20);
    uint32_t opt_off = pe_off + 24;

    uint32_t entry_rva = rd_u32(buf + opt_off + 16);
    uint32_t orig_base = rd_u32(buf + opt_off + 28);
    uint32_t image_base = override_base ? override_base : orig_base;
    uint32_t size_of_image = rd_u32(buf + opt_off + 56);
    uint32_t size_of_headers = rd_u32(buf + opt_off + 60);
    uint32_t export_rva = rd_u32(buf + opt_off + 96 + 0);
    uint32_t export_size = rd_u32(buf + opt_off + 96 + 4);
    uint32_t import_rva = rd_u32(buf + opt_off + 96 + 8);
    uint32_t reloc_rva  = rd_u32(buf + opt_off + 96 + 40);
    uint32_t reloc_size = rd_u32(buf + opt_off + 96 + 44);

    if (image_base + size_of_image >= cpu->mem_size) {
        free(buf);
        fprintf(stderr, "[recomp] Image exceeds arena size (base=0x%08x size=0x%x)\n", image_base, size_of_image);
        return -1;
    }

    /* Copy PE headers */
    memcpy(cpu->mem + image_base, buf, size_of_headers);

    /* Copy sections */
    uint32_t sec_off = opt_off + opt_hdr_size;
    for (uint16_t i = 0; i < num_sections; ++i) {
        const uint8_t *s = buf + sec_off + i * 40;
        uint32_t vsize = rd_u32(s + 8);
        uint32_t vaddr = rd_u32(s + 12);
        uint32_t rsize = rd_u32(s + 16);
        uint32_t rptr = rd_u32(s + 20);
        if (rsize > 0 && rptr + rsize <= (uint32_t)fsize) {
            memcpy(cpu->mem + image_base + vaddr, buf + rptr, rsize);
        }
        if (vsize > rsize) {
            memset(cpu->mem + image_base + vaddr + rsize, 0, vsize - rsize);
        }
    }

    /* Apply base relocations if relocated */
    if (image_base != orig_base && reloc_rva && reloc_size) {
        uint32_t delta = image_base - orig_base;
        uint32_t pos = reloc_rva;
        uint32_t end = reloc_rva + reloc_size;
        uint32_t fixups = 0;
        while (pos + 8 <= end && pos + 8 <= size_of_image) {
            uint32_t page_rva = mem_r32(cpu, image_base + pos);
            uint32_t blk_sz   = mem_r32(cpu, image_base + pos + 4u);
            if (blk_sz < 8u) break;
            uint32_t n_ent = (blk_sz - 8u) / 2u;
            for (uint32_t j = 0; j < n_ent; ++j) {
                uint16_t ent = mem_r16(cpu, image_base + pos + 8u + j * 2u);
                uint16_t rtype = ent >> 12;
                uint16_t roff  = ent & 0x0FFFu;
                if (rtype == 3u) {
                    uint32_t va = image_base + page_rva + roff;
                    mem_w32(cpu, va, mem_r32(cpu, va) + delta);
                    fixups++;
                }
            }
            pos += blk_sz;
        }
        fprintf(stderr, "[recomp] Relocated %s: 0x%08x -> 0x%08x (%u fixups)\n",
                exe_path, orig_base, image_base, fixups);
    }

    /* Register module + export table */
    if (g_module_count < MAX_LOADED_MODULES) {
        RecompLoadedModule *m = &g_modules[g_module_count++];
        memset(m, 0, sizeof(*m));
        const char *bn = strrchr(exe_path, '/');
        bn = bn ? bn + 1 : exe_path;
        snprintf(m->name, sizeof(m->name), "%s", bn);
        m->base = image_base;
        m->size = size_of_image;
        m->entry = image_base + entry_rva;
        if (export_rva && export_rva + 40u <= size_of_image) {
            m->exp_rva   = export_rva;
            m->exp_size  = export_size;
            m->ord_base  = mem_r32(cpu, image_base + export_rva + 16u);
            m->num_funcs = mem_r32(cpu, image_base + export_rva + 20u);
            m->num_names = mem_r32(cpu, image_base + export_rva + 24u);
            m->funcs_rva = mem_r32(cpu, image_base + export_rva + 28u);
            m->names_rva = mem_r32(cpu, image_base + export_rva + 32u);
            m->ords_rva  = mem_r32(cpu, image_base + export_rva + 36u);
        }
    }

    /* Populate IAT: resolve loaded lifted DLLs directly, otherwise Win32 trampoline */
    uint32_t direct_bound = 0, tramp_bound = 0;
    if (import_rva != 0) {
        uint32_t desc_va = image_base + import_rva;
        for (;;) {
            uint32_t ilt_rva = mem_r32(cpu, desc_va + 0);
            uint32_t name_rva = mem_r32(cpu, desc_va + 12);
            uint32_t iat_rva = mem_r32(cpu, desc_va + 16);
            if (name_rva == 0 && iat_rva == 0) break;

            const char *dll_name = (const char *)(cpu->mem + image_base + name_rva);
            uint32_t thunk_va = image_base + (ilt_rva ? ilt_rva : iat_rva);
            uint32_t iat_slot_va = image_base + iat_rva;

            for (;;) {
                uint32_t thunk = mem_r32(cpu, thunk_va);
                if (thunk == 0) break;
                char sym_name[128];
                if (thunk & 0x80000000u) {
                    snprintf(sym_name, sizeof(sym_name), "ord#%u", thunk & 0xFFFFu);
                } else {
                    const char *fn_name = (const char *)(cpu->mem + image_base + thunk + 2);
                    snprintf(sym_name, sizeof(sym_name), "%s", fn_name);
                }
                uint32_t lifted_va = recomp_find_module_export(dll_name, sym_name);
                if (lifted_va != 0) {
                    mem_w32(cpu, iat_slot_va, lifted_va);
                    direct_bound++;
                } else {
                    if (g_import_count >= MAX_RECOMP_IMPORTS) {
                        fprintf(stderr, "[recomp] Too many imports!\n");
                        free(buf);
                        return -1;
                    }
                    uint32_t idx = g_import_count++;
                    g_imports[idx].iat_va = iat_slot_va;
                    snprintf(g_imports[idx].dll, sizeof(g_imports[idx].dll), "%s", dll_name);
                    snprintf(g_imports[idx].name, sizeof(g_imports[idx].name), "%s", sym_name);
                    mem_w32(cpu, iat_slot_va, RECOMP_IAT_TRAMPOLINE_BASE + idx * 4u);
                    tramp_bound++;
                }
                thunk_va += 4u;
                iat_slot_va += 4u;
            }
            desc_va += 20u;
        }
    }

    free(buf);
    if (out_entry) *out_entry = image_base + entry_rva;
    fprintf(stderr, "[recomp] Loaded %s: base=0x%08x entry=0x%08x direct=%u tramp=%u\n",
            exe_path, image_base, image_base + entry_rva, direct_bound, tramp_bound);
    return 0;
}

/* Segregated free-list allocator inside the 32-bit arena (16-byte header per block) */
#define HEAP_MAGIC_USED 0x48454150u
#define HEAP_MAGIC_FREE 0x46524545u
#define HEAP_NUM_BUCKETS 24
static uint32_t g_free_buckets[HEAP_NUM_BUCKETS];

static int heap_bucket_for(uint32_t sz) {
    int b = 0;
    uint32_t s = 32u;
    while (b < HEAP_NUM_BUCKETS - 1 && s < sz) { s <<= 1; b++; }
    return b;
}

static pthread_mutex_t g_heap_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_heap_cursor = 0x04000000u;

uint32_t recomp_heap_alloc(RecompCpu *cpu, uint32_t size, int zero_init) {
    if (size == 0) size = 16;
    size = (size + 15u) & ~15u;
    int b = heap_bucket_for(size);

    pthread_mutex_lock(&g_heap_mtx);
    if (cpu->heap_cursor > g_heap_cursor) g_heap_cursor = cpu->heap_cursor;

    /* First-fit within the target bucket */
    uint32_t prev = 0;
    uint32_t cur = g_free_buckets[b];
    int steps = 0;
    while (cur != 0 && steps < 32) {
        uint32_t bsz = mem_r32(cpu, cur - 16u);
        uint32_t nxt = mem_r32(cpu, cur - 8u);
        if (bsz >= size) {
            if (prev == 0) g_free_buckets[b] = nxt;
            else mem_w32(cpu, prev - 8u, nxt);
            mem_w32(cpu, cur - 12u, HEAP_MAGIC_USED);
            mem_w32(cpu, cur - 8u, 0u);
            cpu->heap_cursor = g_heap_cursor;
            pthread_mutex_unlock(&g_heap_mtx);
            if (zero_init) memset(cpu->mem + cur, 0, size);
            return cur;
        }
        prev = cur;
        cur = nxt;
        steps++;
    }

    /* Bump allocate with 16-byte header */
    uint32_t total = 16u + size;
    if (g_heap_cursor + total >= cpu->mem_size - 4096u) {
        pthread_mutex_unlock(&g_heap_mtx);
        fprintf(stderr, "[recomp] Out of arena heap memory! requested=%u\n", size);
#ifdef __PS4__
        {
            extern void ps4_trace(const char *msg);
            char oom[128];
            snprintf(oom, sizeof(oom), "[OOM] requested=%u cursor=0x%08x mem_size=0x%08x", size, g_heap_cursor, cpu->mem_size);
            ps4_trace(oom);
        }
#endif
        return 0;
    }
    uint32_t hdr = g_heap_cursor;
    g_heap_cursor += total;
    cpu->heap_cursor = g_heap_cursor;
    uint32_t addr = hdr + 16u;
    mem_w32(cpu, hdr + 0u, size);
    mem_w32(cpu, hdr + 4u, HEAP_MAGIC_USED);
    mem_w32(cpu, hdr + 8u, 0u);
    mem_w32(cpu, hdr + 12u, 0u);
    pthread_mutex_unlock(&g_heap_mtx);
    if (zero_init) {
        memset(cpu->mem + addr, 0, size);
    }
    return addr;
}

/* Win32 VirtualAlloc(NULL, ...) MUST return 64 KB-aligned regions (dwAllocationGranularity)
 * rounded up to 64 KB so storm.dll's SMem allocator (which masks ptr & ~0xFFFFu to find its
 * heap header) never aliases into unrelated HeapAlloc buffers. */
uint32_t recomp_virtual_alloc(RecompCpu *cpu, uint32_t size) {
    if (size == 0) size = 65536u;
    size = (size + 65535u) & ~65535u;
    int b = heap_bucket_for(size);

    pthread_mutex_lock(&g_heap_mtx);
    if (cpu->heap_cursor > g_heap_cursor) g_heap_cursor = cpu->heap_cursor;

    /* Reuse only 64 KB-aligned free blocks */
    uint32_t prev = 0;
    uint32_t cur = g_free_buckets[b];
    int steps = 0;
    while (cur != 0 && steps < 32) {
        uint32_t bsz = mem_r32(cpu, cur - 16u);
        uint32_t nxt = mem_r32(cpu, cur - 8u);
        if ((cur & 0xFFFFu) == 0u && bsz >= size) {
            if (prev == 0) g_free_buckets[b] = nxt;
            else mem_w32(cpu, prev - 8u, nxt);
            mem_w32(cpu, cur - 12u, HEAP_MAGIC_USED);
            mem_w32(cpu, cur - 8u, 0u);
            cpu->heap_cursor = g_heap_cursor;
            pthread_mutex_unlock(&g_heap_mtx);
            memset(cpu->mem + cur, 0, size);
            return cur;
        }
        prev = cur;
        cur = nxt;
        steps++;
    }

    uint32_t addr = (g_heap_cursor + 16u + 0xFFFFu) & ~0xFFFFu;
    if ((uint64_t)addr + size >= cpu->mem_size - 4096u) {
        pthread_mutex_unlock(&g_heap_mtx);
        fprintf(stderr, "[recomp] Out of arena virtual memory! requested=%u\n", size);
        return 0;
    }
    uint32_t hdr = addr - 16u;
    g_heap_cursor = addr + size;
    cpu->heap_cursor = g_heap_cursor;
    mem_w32(cpu, hdr + 0u, size);
    mem_w32(cpu, hdr + 4u, HEAP_MAGIC_USED);
    mem_w32(cpu, hdr + 8u, 0u);
    mem_w32(cpu, hdr + 12u, 0u);
    pthread_mutex_unlock(&g_heap_mtx);
    memset(cpu->mem + addr, 0, size);
    return addr;
}

void recomp_heap_free(RecompCpu *cpu, uint32_t addr) {
    pthread_mutex_lock(&g_heap_mtx);
    if (addr < 0x04000010u || addr >= g_heap_cursor) { pthread_mutex_unlock(&g_heap_mtx); return; }
    uint32_t magic = mem_r32(cpu, addr - 12u);
    if (magic != HEAP_MAGIC_USED) { pthread_mutex_unlock(&g_heap_mtx); return; }
    uint32_t sz = mem_r32(cpu, addr - 16u);
    int b = heap_bucket_for(sz);
    mem_w32(cpu, addr - 12u, HEAP_MAGIC_FREE);
    mem_w32(cpu, addr - 8u, g_free_buckets[b]);
    g_free_buckets[b] = addr;
    pthread_mutex_unlock(&g_heap_mtx);
}

uint32_t recomp_heap_size(const RecompCpu *cpu, uint32_t addr) {
    pthread_mutex_lock(&g_heap_mtx);
    uint32_t ret = 0;
    if (addr >= 0x04000010u && addr < g_heap_cursor && mem_r32(cpu, addr - 12u) == HEAP_MAGIC_USED) {
        ret = mem_r32(cpu, addr - 16u);
    }
    pthread_mutex_unlock(&g_heap_mtx);
    return ret;
}

void recomp_unimplemented(RecompCpu *cpu, uint32_t pc, const char *detail) {
    fprintf(stderr, "[recomp] UNIMPLEMENTED at 0x%08x: %s (eax=0x%08x esp=0x%08x)\n",
            pc, detail, cpu->eax, cpu->esp);
    cpu->halted = 1;
    cpu->exit_code = 1;
}

/* Track SCodeCompile loop types -> handle for 100% accurate native SCodeExecute */
typedef struct SCodeEntry {
    uint32_t handle;
    int      kind;         /* 0=default/remap, 1=copy, 2=fill, 3=interp_h2, 4=interp_v2, 5=double_h2, 6/7=blend */
    uint32_t step_bytes;   /* bytes per xit for kind 1/2 (1, 2, or 4) */
    uint32_t extra_bytes;  /* prolog + epilog extra bytes per row for kind 1/2 */
} SCodeEntry;
#define MAX_SCODE_ENTRIES 64
static SCodeEntry g_scode_entries[MAX_SCODE_ENTRIES];
static uint32_t   g_scode_count = 0;

static uint32_t scode_count_ops_bytes(const char *s) {
    if (!s || !*s) return 0u;
    uint32_t total = 0u, cur_sz = 1u;
    for (const char *p = s; *p; ++p) {
        if (*p == '1') cur_sz = 1u;
        else if (*p == '2') cur_sz = 2u;
        else if (*p == '4') cur_sz = 4u;
        else if (*p == 'D' && p[1] == '=') total += cur_sz;
    }
    return total;
}

static int scode_classify(const char *loop, uint32_t *out_step) {
    if (out_step) *out_step = 4u;
    if (!loop) return 0;
    if (strcmp(loop, "4 D=S") == 0) { if (out_step) *out_step = 4u; return 1; }
    if (strcmp(loop, "2 D=S") == 0) { if (out_step) *out_step = 2u; return 1; }
    if (strcmp(loop, "1 D=S") == 0) { if (out_step) *out_step = 1u; return 1; }
    if (strcmp(loop, "4 D=A") == 0) { if (out_step) *out_step = 4u; return 2; }
    if (strcmp(loop, "2 D=A") == 0) { if (out_step) *out_step = 2u; return 2; }
    if (strcmp(loop, "1 D=A") == 0) { if (out_step) *out_step = 1u; return 2; }
    if (strstr(loop, "W1=W2") && strstr(loop, "2 D=W")) return 3;
    if (strstr(loop, "W2=SC") && strstr(loop, "D=TW")) return 4;
    if (strstr(loop, "W2=W1") && strstr(loop, "2 D=W")) return 5;
    if (strstr(loop, "A=S B=D") && strstr(loop, "C4=TW")) return 6;
    if (strstr(loop, "A=D B=S") && strstr(loop, "C4=TW")) return 7;
    return 0;
}

static const SCodeEntry *scode_find_entry(uint32_t handle) {
    for (uint32_t i = 0; i < g_scode_count; ++i) {
        if (g_scode_entries[i].handle == handle) return &g_scode_entries[i];
    }
    return NULL;
}

static int g_trace_calls = -1;
static __thread uint32_t g_call_ring[16];
static __thread uint32_t g_call_ring_pos = 0;

void recomp_dump_call_ring(void) {
    fprintf(stderr, "[recomp] recent calls:");
#ifdef __PS4__
    extern void ps4_trace(const char *msg);
    char buf[512];
    int pos = snprintf(buf, sizeof(buf), "[ring]");
#endif
    for (int i = 0; i < 16; ++i) {
        uint32_t a = g_call_ring[(g_call_ring_pos + i) & 15u];
        if (a >= RECOMP_IAT_TRAMPOLINE_BASE && a < RECOMP_IAT_TRAMPOLINE_BASE + g_import_count * 4u) {
            uint32_t idx = (a - RECOMP_IAT_TRAMPOLINE_BASE) / 4u;
            fprintf(stderr, " %s", g_imports[idx].name);
#ifdef __PS4__
            if (pos < (int)sizeof(buf) - 1) pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " %s", g_imports[idx].name);
#endif
        } else {
            fprintf(stderr, " 0x%08x", a);
#ifdef __PS4__
            if (pos < (int)sizeof(buf) - 1) pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " 0x%08x", a);
#endif
        }
    }
    fprintf(stderr, "\n");
#ifdef __PS4__
    ps4_trace(buf);
#endif
}

void recomp_call(RecompCpu *cpu, uint32_t addr) {
    if (cpu->halted) return;
    if (g_trace_calls < 0) g_trace_calls = getenv("RECOMP_TRACE") != NULL;
    cpu->call_count++;
    g_call_ring[g_call_ring_pos++ & 15u] = addr;
    if (g_trace_calls) {
        fprintf(stderr, "[call #%llu] 0x%08x (esp=0x%08x, ret=0x%08x)\n",
                (unsigned long long)cpu->call_count, addr, cpu->esp,
                cpu->esp < cpu->mem_size - 4u ? mem_r32(cpu, cpu->esp) : 0u);
    }
    /* Intercept SCodeCompile(prolog, loop, epilog, max_iter, flags, out_handle) to record exact mode */
    if (addr == 0x01005870u) {
        uint32_t prolog_va = mem_r32(cpu, cpu->esp + 4u);
        uint32_t loop_va   = mem_r32(cpu, cpu->esp + 8u);
        uint32_t epilog_va = mem_r32(cpu, cpu->esp + 12u);
        uint32_t out_ptr   = mem_r32(cpu, cpu->esp + 24u);
        const char *pstr = (prolog_va && prolog_va < cpu->mem_size) ? (const char *)(cpu->mem + prolog_va) : "";
        const char *lstr = (loop_va   && loop_va   < cpu->mem_size) ? (const char *)(cpu->mem + loop_va)   : "";
        const char *estr = (epilog_va && epilog_va < cpu->mem_size) ? (const char *)(cpu->mem + epilog_va) : "";
        uint32_t step_b = 4u;
        int kind = scode_classify(lstr, &step_b);
        uint32_t extra_b = scode_count_ops_bytes(pstr) + scode_count_ops_bytes(estr);
#ifdef __PS4__
        if (kind == 0) {
            extern void ps4_trace(const char *msg);
            char sm[160];
            snprintf(sm, sizeof(sm), "[SCode] unknown loop=\"%s\" pro=\"%s\" epi=\"%s\"", lstr, pstr, estr);
            ps4_trace(sm);
        }
#endif
        uint32_t fake_h = 0x010F0000u + (g_scode_count + 1u) * 16u;
        if (g_scode_count < MAX_SCODE_ENTRIES) {
            g_scode_entries[g_scode_count].handle = fake_h;
            g_scode_entries[g_scode_count].kind = kind;
            g_scode_entries[g_scode_count].step_bytes = step_b;
            g_scode_entries[g_scode_count].extra_bytes = extra_b;
            g_scode_count++;
        }
        if (out_ptr && out_ptr + 4u <= cpu->mem_size) mem_w32(cpu, out_ptr, fake_h);
        cpu->eax = 1u;
        cpu->esp += 28u; /* stdcall: 6 args + retaddr */
        return;
    }

    /* Native fast-path for storm.dll SCodeExecute(handle, SCODEEXECUTEDATA *data) */
    if (addr == 0x01006090u) {
        uint32_t handle = mem_r32(cpu, cpu->esp + 4u);
        uint32_t data   = mem_r32(cpu, cpu->esp + 8u);
        const SCodeEntry *se = scode_find_entry(handle);
        int kind = se ? se->kind : 0;
        uint32_t step_b = se ? se->step_bytes : 4u;
        uint32_t extra_b = se ? se->extra_bytes : 0u;
        if (data && data + 48u <= cpu->mem_size) {
            uint32_t xit   = mem_r32(cpu, data + 0x08u);
            uint32_t yit   = mem_r32(cpu, data + 0x0Cu);
            int32_t  adj_d = (int32_t)mem_r32(cpu, data + 0x10u);
            int32_t  adj_s = (int32_t)mem_r32(cpu, data + 0x14u);
            uint32_t dst   = mem_r32(cpu, data + 0x18u);
            uint32_t src   = mem_r32(cpu, data + 0x1Cu);
            uint32_t tbl   = mem_r32(cpu, data + 0x20u);
            uint32_t reg_a = mem_r32(cpu, data + 0x24u);
            uint32_t reg_c = mem_r32(cpu, data + 0x2Cu);
            if ((xit > 0 || extra_b > 0) && yit > 0 && dst && dst < cpu->mem_size) {
                for (uint32_t y = 0; y < yit; ++y) {
                    if (kind == 1) { /* D=S (4/2/1 + prolog/epilog) */
                        uint32_t n = xit * step_b + extra_b;
                        if (src && dst + n <= cpu->mem_size && src + n <= cpu->mem_size)
                            memcpy(cpu->mem + dst, cpu->mem + src, n);
                        dst = (uint32_t)((int32_t)dst + (int32_t)n + adj_d);
                        if (src) src = (uint32_t)((int32_t)src + (int32_t)n + adj_s);
                    } else if (kind == 2) { /* D=A (4/2/1 + prolog/epilog) */
                        uint32_t n = xit * step_b + extra_b;
                        if (dst + n <= cpu->mem_size) {
                            memset(cpu->mem + dst, (int)(reg_a & 0xFFu), n);
                        }
                        dst = (uint32_t)((int32_t)dst + (int32_t)n + adj_d);
                    } else if (kind == 3) { /* prolog: '1 W2=S W1=W2 2 D=W', loop: '1 W1=W2 W2=S W1=TW 2 D=W' */
                        if (src && dst + (xit + 1u) * 2u <= cpu->mem_size && src + xit + 1u <= cpu->mem_size) {
                            uint8_t prev = cpu->mem[src];
                            cpu->mem[dst + 0u] = prev;
                            cpu->mem[dst + 1u] = prev;
                            for (uint32_t x = 0; x < xit; ++x) {
                                uint8_t cur = cpu->mem[src + 1u + x];
                                uint8_t mid = (tbl && tbl + 65536u <= cpu->mem_size)
                                              ? cpu->mem[tbl + (((uint32_t)cur << 8) | prev)]
                                              : prev;
                                cpu->mem[dst + 2u + x * 2u + 0u] = mid;
                                cpu->mem[dst + 2u + x * 2u + 1u] = cur;
                                prev = cur;
                            }
                        }
                        dst = (uint32_t)((int32_t)dst + (int32_t)((xit + 1u) * 2u) + adj_d);
                        if (src) src = (uint32_t)((int32_t)src + (int32_t)(xit + 1u) + adj_s);
                    } else if (kind == 4) { /* 1 W1=S W2=SC D=TW (vertical 2x blended) */
                        if (src && dst + xit <= cpu->mem_size && src + reg_c + xit <= cpu->mem_size) {
                            for (uint32_t x = 0; x < xit; ++x) {
                                uint8_t p1 = cpu->mem[src + x];
                                uint8_t p2 = cpu->mem[src + reg_c + x];
                                cpu->mem[dst + x] = (tbl && tbl + 65536u <= cpu->mem_size)
                                                    ? cpu->mem[tbl + (((uint32_t)p2 << 8) | p1)]
                                                    : p1;
                            }
                        }
                        dst = (uint32_t)((int32_t)dst + (int32_t)xit + adj_d);
                        if (src) src = (uint32_t)((int32_t)src + (int32_t)xit + adj_s);
                    } else if (kind == 5) { /* 1 W1=S W2=W1 2 D=W (horizontal 2x doubled) */
                        if (src && dst + xit * 2u <= cpu->mem_size && src + xit <= cpu->mem_size) {
                            for (uint32_t x = 0; x < xit; ++x) {
                                uint8_t p = cpu->mem[src + x];
                                cpu->mem[dst + x * 2u + 0u] = p;
                                cpu->mem[dst + x * 2u + 1u] = p;
                            }
                        }
                        dst = (uint32_t)((int32_t)dst + (int32_t)(xit * 2u) + adj_d);
                        if (src) src = (uint32_t)((int32_t)src + (int32_t)xit + adj_s);
                    } else if (kind == 6 || kind == 7) { /* Storm 4px+rem blended blit: xit is in bytes! */
                        uint32_t n = xit;
                        if (src && tbl && dst + n <= cpu->mem_size && src + n <= cpu->mem_size && tbl + 65536u <= cpu->mem_size) {
                            for (uint32_t x = 0; x < n; ++x) {
                                uint8_t s = cpu->mem[src + x];
                                uint8_t d = cpu->mem[dst + x];
                                uint32_t idx = (kind == 6) ? (((uint32_t)d << 8) | s) : (((uint32_t)s << 8) | d);
                                cpu->mem[dst + x] = cpu->mem[tbl + idx];
                            }
                        }
                        dst = (uint32_t)((int32_t)dst + (int32_t)n + adj_d);
                        if (src) src = (uint32_t)((int32_t)src + (int32_t)n + adj_s);
                    } else { /* Default: remap/transparent blit */
                        if (dst + xit > cpu->mem_size) break;
                        if (src && src + xit <= cpu->mem_size) {
                            if (tbl && tbl + 256u <= cpu->mem_size) {
                                for (uint32_t x = 0; x < xit; ++x) {
                                    uint8_t px = cpu->mem[src + x];
                                    if (px) cpu->mem[dst + x] = cpu->mem[tbl + px];
                                }
                            } else {
                                for (uint32_t x = 0; x < xit; ++x) {
                                    uint8_t px = cpu->mem[src + x];
                                    if (px) cpu->mem[dst + x] = px;
                                }
                            }
                        } else if (tbl && tbl + 256u <= cpu->mem_size) {
                            for (uint32_t x = 0; x < xit; ++x) {
                                cpu->mem[dst + x] = cpu->mem[tbl + cpu->mem[dst + x]];
                            }
                        }
                        dst = (uint32_t)((int32_t)dst + (int32_t)xit + adj_d);
                        if (src) src = (uint32_t)((int32_t)src + (int32_t)xit + adj_s);
                    }
                }
            }
        }
        cpu->eax = 1u;
        cpu->esp += 12u; /* stdcall: 2 args + retaddr */
        return;
    }

    /* Native fast-path for storm.dll SBltROP3 (replaces runtime x86 JIT blitter!) */
    if (addr == 0x01001380u) {
        uint32_t dst_va    = mem_r32(cpu, cpu->esp + 4u);
        uint32_t src_va    = mem_r32(cpu, cpu->esp + 8u);
        int32_t  w         = (int32_t)mem_r32(cpu, cpu->esp + 12u);
        int32_t  h         = (int32_t)mem_r32(cpu, cpu->esp + 16u);
        int32_t  dst_pitch = (int32_t)mem_r32(cpu, cpu->esp + 20u);
        int32_t  src_pitch = (int32_t)mem_r32(cpu, cpu->esp + 24u);
        uint32_t pattern   = mem_r32(cpu, cpu->esp + 28u);
        uint32_t rop3      = mem_r32(cpu, cpu->esp + 32u);
        if (w > 0 && h > 0 && dst_va && dst_va < cpu->mem_size) {
            uint8_t rop8 = (uint8_t)((rop3 >> 16) & 0xFFu);
            uint8_t pat = (uint8_t)(pattern & 0xFFu);
            for (int32_t y = 0; y < h; ++y) {
                uint32_t drow = (uint32_t)((int32_t)dst_va + y * dst_pitch);
                uint32_t srow = (uint32_t)((int32_t)src_va + y * src_pitch);
                if (drow + (uint32_t)w > cpu->mem_size) break;
                if (rop8 == 0xCCu && src_va && srow + (uint32_t)w <= cpu->mem_size) {
                    memcpy(cpu->mem + drow, cpu->mem + srow, (size_t)w);
                } else if (rop8 == 0xF0u) {
                    memset(cpu->mem + drow, pat, (size_t)w);
                } else if (rop8 == 0x00u) {
                    memset(cpu->mem + drow, 0, (size_t)w);
                } else if (rop8 == 0xFFu) {
                    memset(cpu->mem + drow, 0xFF, (size_t)w);
                } else {
                    for (int32_t x = 0; x < w; ++x) {
                        uint8_t d = cpu->mem[drow + (uint32_t)x];
                        uint8_t s = (src_va && srow + (uint32_t)x < cpu->mem_size) ? cpu->mem[srow + (uint32_t)x] : 0u;
                        uint8_t out = 0u;
                        if (rop8 & 0x01u) out |= (uint8_t)(~pat & ~s & ~d);
                        if (rop8 & 0x02u) out |= (uint8_t)(~pat & ~s &  d);
                        if (rop8 & 0x04u) out |= (uint8_t)(~pat &  s & ~d);
                        if (rop8 & 0x08u) out |= (uint8_t)(~pat &  s &  d);
                        if (rop8 & 0x10u) out |= (uint8_t)( pat & ~s & ~d);
                        if (rop8 & 0x20u) out |= (uint8_t)( pat & ~s &  d);
                        if (rop8 & 0x40u) out |= (uint8_t)( pat &  s & ~d);
                        if (rop8 & 0x80u) out |= (uint8_t)( pat &  s &  d);
                        cpu->mem[drow + (uint32_t)x] = out;
                    }
                }
            }
        }
        cpu->eax = 1u;
        cpu->esp += 36u; /* stdcall: 8 args + retaddr */
        return;
    }

    /* Native fast-path for MSVC __chkstk (storm.dll + StarCraft.exe) */
    /* Native fast-path for StarCraft.exe MSVC memmove (Brood War v1.04: 0x004c5680, cdecl):
     * avoids lifted disassembly desync in MSVC's backward-overlap jump table,
     * which corrupted StarCraft's unitFinderX/Y arrays (breaking unit selection & pathing!). */
    if (addr == 0x004c5680u) {
        uint32_t dst = mem_r32(cpu, cpu->esp + 4u);
        uint32_t src = mem_r32(cpu, cpu->esp + 8u);
        uint32_t n   = mem_r32(cpu, cpu->esp + 12u);
        if (n > 0u && dst && src && dst + n <= cpu->mem_size && src + n <= cpu->mem_size) {
            memmove(cpu->mem + dst, cpu->mem + src, n);
        }
        cpu->eax = dst;
        cpu->esp += 4u;
        return;
    }

    if (addr == 0x01028390u || addr == 0x004c53a0u) {
        cpu->esp = (cpu->esp + 4u) - cpu->eax;
        return;
    }

    /* Brood War v1.04: tiny 13-byte dialog focus-next helper (passed via edx to 0x004d6360) */
    if (addr == 0x004d6350u) {
        uint32_t a = mem_r32(cpu, cpu->ecx);
        if (!a) {
            a = mem_r32(cpu, cpu->ecx + 0x32u);
            a = mem_r32(cpu, a + 0x42u);
        }
        cpu->eax = a;
        cpu->esp += 4u;
        return;
    }

    /* Brood War v1.04: font.gid / font.clh / font.ccd in our patch_rt.mpq are already plaintext */
    if (addr == 0x0040c1b0u) {
        uint32_t ret_va = mem_r32(cpu, cpu->esp);
        if (ret_va == 0x00461dd0u || ret_va == 0x00461e2eu || ret_va == 0x00462018u) {
            uint32_t buf_va = cpu->ecx;
            uint32_t slen = (buf_va && buf_va < cpu->mem_size) ? (uint32_t)strlen((const char *)(cpu->mem + buf_va)) : 0u;
            cpu->eax = slen;
            cpu->esp += 8u; /* fastcall + 1 stack arg + retaddr */
            return;
        }
    }

    /* SFileOpenArchive(name, prio, flags, phMpq): clear CD-ROM async flag so Install.exe reads synchronously */
    if (addr == 0x01012620u) {
        uint32_t fl = mem_r32(cpu, cpu->esp + 12u);
        if (fl & 1u) mem_w32(cpu, cpu->esp + 12u, fl & ~1u);
    }
    /* Because we stripped the async CD flag on SFileOpenArchive,
     * SFileOpenFileEx(NULL, name, dwSearchScope=1, &h) would skip D:\Install.exe!
     * Map dwSearchScope=1 -> 0 so campaign maps inside Install.exe are found. */
    if (addr == 0x01012d50u) {
        uint32_t hmpq = mem_r32(cpu, cpu->esp + 4u);
        uint32_t scope = mem_r32(cpu, cpu->esp + 12u);
        if (hmpq == 0u && scope == 1u) {
            mem_w32(cpu, cpu->esp + 12u, 0u);
        }
    }

    if (addr == 0x004c90c0u) {
        fprintf(stderr, "[sc] FATAL_ERROR(msg=\"%s\", err=0x%08x)\n",
                (cpu->ecx && cpu->ecx < cpu->mem_size) ? (const char *)(cpu->mem + cpu->ecx) : "?",
                cpu->edx);
    }

    /* Win32 IAT trampoline */
    if (addr >= RECOMP_IAT_TRAMPOLINE_BASE && addr < RECOMP_COM_TRAMPOLINE_BASE) {
        uint32_t idx = (addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2;
        recomp_win32_dispatch(cpu, idx);
        return;
    }

    /* COM vtable trampoline */
    if (addr >= RECOMP_COM_TRAMPOLINE_BASE && addr < RECOMP_RETURN_SENTINEL) {
        uint32_t idx = (addr - RECOMP_COM_TRAMPOLINE_BASE) >> 2;
        recomp_com_dispatch(cpu, idx);
        return;
    }

    /* Binary search in generated dispatch table */
    size_t lo = 0, hi = g_recomp_dispatch_count;
    while (lo < hi) {
        size_t mid = lo + ((hi - lo) >> 1);
        uint32_t mid_addr = g_recomp_dispatch_table[mid].addr;
        if (mid_addr == addr) {
            g_recomp_dispatch_table[mid].fn(cpu);
            return;
        }
        if (mid_addr < addr) lo = mid + 1;
        else hi = mid;
    }

    fprintf(stderr, "[recomp] UNKNOWN CALL TARGET 0x%08x (esp=0x%08x, ret=0x%08x) recent:",
            addr, cpu->esp, mem_r32(cpu, cpu->esp));
    for (uint32_t k = 8; k > 0; --k) {
        fprintf(stderr, " 0x%08x", g_call_ring[(g_call_ring_pos - k) & 15u]);
    }
    fprintf(stderr, "\n");
    cpu->halted = 1;
    cpu->exit_code = 2;
}
