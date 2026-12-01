#include "recomp_cpu.h"

#include <ctype.h>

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

uint32_t recomp_heap_alloc(RecompCpu *cpu, uint32_t size, int zero_init) {
    if (size == 0) size = 16;
    size = (size + 15u) & ~15u;
    int b = heap_bucket_for(size);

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
            if (zero_init) memset(cpu->mem + cur, 0, size);
            return cur;
        }
        prev = cur;
        cur = nxt;
        steps++;
    }

    /* Bump allocate with 16-byte header */
    uint32_t total = 16u + size;
    if (cpu->heap_cursor + total >= cpu->mem_size - 4096u) {
        fprintf(stderr, "[recomp] Out of arena heap memory! requested=%u\n", size);
        return 0;
    }
    uint32_t hdr = cpu->heap_cursor;
    cpu->heap_cursor += total;
    uint32_t addr = hdr + 16u;
    mem_w32(cpu, hdr + 0u, size);
    mem_w32(cpu, hdr + 4u, HEAP_MAGIC_USED);
    mem_w32(cpu, hdr + 8u, 0u);
    mem_w32(cpu, hdr + 12u, 0u);
    if (zero_init) {
        memset(cpu->mem + addr, 0, size);
    }
    return addr;
}

void recomp_heap_free(RecompCpu *cpu, uint32_t addr) {
    if (addr < 0x04000010u || addr >= cpu->heap_cursor) return;
    uint32_t magic = mem_r32(cpu, addr - 12u);
    if (magic != HEAP_MAGIC_USED) return;
    uint32_t sz = mem_r32(cpu, addr - 16u);
    int b = heap_bucket_for(sz);
    mem_w32(cpu, addr - 12u, HEAP_MAGIC_FREE);
    mem_w32(cpu, addr - 8u, g_free_buckets[b]);
    g_free_buckets[b] = addr;
}

uint32_t recomp_heap_size(const RecompCpu *cpu, uint32_t addr) {
    if (addr < 0x04000010u || addr >= cpu->heap_cursor) return 0;
    if (mem_r32(cpu, addr - 12u) != HEAP_MAGIC_USED) return 0;
    return mem_r32(cpu, addr - 16u);
}

void recomp_unimplemented(RecompCpu *cpu, uint32_t pc, const char *detail) {
    fprintf(stderr, "[recomp] UNIMPLEMENTED at 0x%08x: %s (eax=0x%08x esp=0x%08x)\n",
            pc, detail, cpu->eax, cpu->esp);
    cpu->halted = 1;
    cpu->exit_code = 1;
}

static int g_trace_calls = -1;

void recomp_call(RecompCpu *cpu, uint32_t addr) {
    if (cpu->halted) return;
    if (g_trace_calls < 0) g_trace_calls = getenv("RECOMP_TRACE") != NULL;
    cpu->call_count++;
    if (g_trace_calls) {
        fprintf(stderr, "[call #%llu] 0x%08x (esp=0x%08x, ret=0x%08x)\n",
                (unsigned long long)cpu->call_count, addr, cpu->esp,
                cpu->esp < cpu->mem_size - 4u ? mem_r32(cpu, cpu->esp) : 0u);
    }
    if (addr == 0x00440a30u) {
        fprintf(stderr, "[sc] LoadFile(\"%s\", opt=%u)\n",
                (cpu->ecx && cpu->ecx < cpu->mem_size) ? (const char *)(cpu->mem + cpu->ecx) : "?",
                mem_r32(cpu, cpu->esp + 20u));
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

    fprintf(stderr, "[recomp] UNKNOWN CALL TARGET 0x%08x (esp=0x%08x, ret=0x%08x)\n",
            addr, cpu->esp, mem_r32(cpu, cpu->esp));
    cpu->halted = 1;
    cpu->exit_code = 2;
}
