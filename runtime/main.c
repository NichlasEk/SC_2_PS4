#include "recomp_cpu.h"
#include "recomp_hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __PS4__
#include <fcntl.h>
#include <orbis/libkernel.h>
static int g_ps4_debug_log = 0;
void ps4_trace(const char *msg) {
    if (!g_ps4_debug_log) return;
    int fd = open("/data/starcraft/recomp.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        (void)write(fd, msg, strlen(msg));
        (void)write(fd, "\n", 1);
        close(fd);
    }
}
#endif

uint8_t *g_recomp_mem = NULL;
uint32_t g_recomp_mem_size = 0;

extern void recomp_set_game_root(const char *root);

#ifdef __PS4__
#define RECOMP_ARENA_SIZE (256u * 1024u * 1024u) /* 256 MB fits PS4 OpenOrbis libc heap */
#else
#define RECOMP_ARENA_SIZE (768u * 1024u * 1024u) /* 768 MB */
#endif
#define RECOMP_STORM_BASE 0x01000000u
#define RECOMP_SMACK_BASE 0x01100000u
#define RECOMP_SNP_BASE   0x01200000u
#define RECOMP_STACK_TOP  0x03800000u
#define RECOMP_HEAP_BASE  0x04000000u

int main(int argc, char **argv) {
#ifdef __PS4__
    FILE *df = fopen("/data/starcraft/debug.flag", "rb");
    if (df) {
        fclose(df);
        g_ps4_debug_log = 1;
        unlink("/data/starcraft/recomp.log");
        if (freopen("/data/starcraft/stderr.log", "w", stderr)) {
            setvbuf(stderr, NULL, _IONBF, 0);
        }
    }
    ps4_trace("[1] main() entered");
    const char *root_dir = "/app0/app";
    FILE *probe = fopen("/app0/app/StarCraft.exe", "rb");
    if (probe) {
        fclose(probe);
    } else {
        root_dir = "/data/starcraft";
    }
    recomp_set_game_root(root_dir);
#else
    const char *root_dir = "extracted/game";
    recomp_set_game_root(root_dir);
#endif
    const char *screenshot = NULL;
    int headless = 0;
    int max_frames = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            screenshot = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
        } else {
            root_dir = argv[i];
            recomp_set_game_root(root_dir);
        }
    }

    if (hal_init(640, 480, "StarCraft (Static Recomp)", headless, screenshot, max_frames) != 0) {
        fprintf(stderr, "[recomp] HAL init failed\n");
        return 1;
    }

    RecompCpu cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.mem_size = RECOMP_ARENA_SIZE;
#ifdef __PS4__
    ps4_trace("[2] allocating arena");
    off_t dm_off = 0;
    void *dm_base = NULL;
    size_t want = 512u * 1024u * 1024u;
    if (sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), want, 0x200000u, ORBIS_KERNEL_WB_ONION, &dm_off) == 0 &&
        sceKernelMapDirectMemory(&dm_base, want, 0x3, 0, dm_off, 0x200000u) == 0 && dm_base) {
        memset(dm_base, 0, want);
        cpu.mem = (uint8_t *)dm_base;
        cpu.mem_size = (uint32_t)want;
        ps4_trace("[2] arena OK: 512 MB via DirectMemory (WB_ONION cached)");
    } else {
        cpu.mem_size = 256u * 1024u * 1024u;
        cpu.mem = (uint8_t *)calloc(1, cpu.mem_size);
        ps4_trace(cpu.mem ? "[2] arena OK: 256 MB via calloc" : "[2-ERR] arena FAILED");
    }
#else
    cpu.mem = (uint8_t *)calloc(1, cpu.mem_size);
#endif
    if (!cpu.mem) {
        fprintf(stderr, "[recomp] Failed to allocate %u-byte arena\n", cpu.mem_size);
        hal_shutdown();
        return 1;
    }
#ifdef __PS4__
    ps4_trace("[3] loading PE modules");
#endif
    g_recomp_mem = cpu.mem;
    g_recomp_mem_size = cpu.mem_size;

    cpu.esp = RECOMP_STACK_TOP;
    cpu.heap_cursor = RECOMP_HEAP_BASE;
    cpu.fp_cw = 0x037Fu;
    cpu.fs0 = 0xFFFFFFFFu;
    cpu.fs_teb = 0x00100000u;

    char storm_path[512], smack_path[512], snp_path[512], local_path[512], exe_path[512];
    snprintf(storm_path, sizeof(storm_path), "%s/storm.dll", root_dir);
    snprintf(smack_path, sizeof(smack_path), "%s/smackw32.dll", root_dir);
    snprintf(snp_path, sizeof(snp_path), "%s/standard.snp", root_dir);
    snprintf(local_path, sizeof(local_path), "%s/local.dll", root_dir);
    snprintf(exe_path, sizeof(exe_path), "%s/StarCraft.exe", root_dir);

    /* 1. Load storm.dll (0x01000000), smackw32.dll (0x01100000), standard.snp (0x01200000), local.dll (0x02000000) */
    uint32_t storm_entry = 0, smack_entry = 0, snp_entry = 0;
    if (recomp_load_pe_ex(&cpu, storm_path, RECOMP_STORM_BASE, &storm_entry) != 0) {
        free(cpu.mem);
        hal_shutdown();
        return 1;
    }
    (void)recomp_load_pe_ex(&cpu, smack_path, RECOMP_SMACK_BASE, &smack_entry);
    (void)recomp_load_pe_ex(&cpu, snp_path, RECOMP_SNP_BASE, &snp_entry);
    (void)recomp_load_pe_ex(&cpu, local_path, 0, NULL);

    /* 2. Load StarCraft.exe at its native base (0x00400000), binding storm.dll exports directly */
    uint32_t entry = 0;
    if (recomp_load_pe_ex(&cpu, exe_path, 0, &entry) != 0) {
        free(cpu.mem);
        hal_shutdown();
        return 1;
    }

    /* Call storm.dll DllMain(hinstDLL, DLL_PROCESS_ATTACH=1, lpvReserved=1 for static import!) */
#ifdef __PS4__
    ps4_trace("[4] calling storm.dll DllMain");
#endif
    fprintf(stderr, "[recomp] Calling storm.dll DllMain @ 0x%08x...\n", storm_entry);
    push32(&cpu, 1u);
    push32(&cpu, 1u);
    push32(&cpu, RECOMP_STORM_BASE);
    push32(&cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(&cpu, storm_entry);
    fprintf(stderr, "[recomp] storm.dll DllMain returned eax=0x%08x halted=%d\n", cpu.eax, cpu.halted);

    if (!cpu.halted && smack_entry) {
#ifdef __PS4__
        ps4_trace("[5] calling smackw32.dll DllMain");
#endif
        fprintf(stderr, "[recomp] Calling smackw32.dll DllMain @ 0x%08x...\n", smack_entry);
        push32(&cpu, 1u);
        push32(&cpu, 1u);
        push32(&cpu, RECOMP_SMACK_BASE);
        push32(&cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(&cpu, smack_entry);
        fprintf(stderr, "[recomp] smackw32.dll DllMain returned eax=0x%08x halted=%d\n", cpu.eax, cpu.halted);
    }

    if (!cpu.halted && snp_entry) {
#ifdef __PS4__
        ps4_trace("[6] calling standard.snp DllMain");
#endif
        fprintf(stderr, "[recomp] Calling standard.snp DllMain @ 0x%08x...\n", snp_entry);
        push32(&cpu, 1u);
        push32(&cpu, 1u);
        push32(&cpu, RECOMP_SNP_BASE);
        push32(&cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(&cpu, snp_entry);
        fprintf(stderr, "[recomp] standard.snp DllMain returned eax=0x%08x halted=%d\n", cpu.eax, cpu.halted);
    }

    if (!cpu.halted) {
#ifdef __PS4__
        ps4_trace("[7] entering StarCraft.exe");
#endif
        push32(&cpu, RECOMP_RETURN_SENTINEL);
        fprintf(stderr, "[recomp] Entering StarCraft.exe @ 0x%08x...\n", entry);
        recomp_call(&cpu, entry);
    }

    fprintf(stderr, "[recomp] Stopped: halted=%d exit_code=%u calls=%llu eax=0x%08x esp=0x%08x\n",
            cpu.halted, cpu.exit_code, (unsigned long long)cpu.call_count, cpu.eax, cpu.esp);
#ifdef __PS4__
    {
        char stop_msg[192];
        snprintf(stop_msg, sizeof(stop_msg), "[STOP] halted=%d exit=%u calls=%llu eax=0x%08x esp=0x%08x heap=0x%08x",
                 cpu.halted, cpu.exit_code, (unsigned long long)cpu.call_count, cpu.eax, cpu.esp, cpu.heap_cursor);
        ps4_trace(stop_msg);
    }
#endif
    { extern void recomp_dump_call_ring(void); recomp_dump_call_ring(); }

    hal_shutdown();
#ifdef __PS4__
    for (;;) {
        sceKernelUsleep(100000u);
    }
#endif
    _exit((int)cpu.exit_code);
}
