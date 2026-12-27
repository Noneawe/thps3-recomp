/* Tony Hawk's Pro Skater 3 (Xbox, Europe, title 0x41560004): the Linux host for the recompiled program.
 * Run from the project folder: ./build/bin/thps3. The game's files are game_files/, saves go to saves/.
 * Settings are the toolkit's RECOMP_* variables; the ones set below are defaults. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kernel.h"
#include "enhance/enhance.h"
#include "overlay/xbox_settings.h"
#include "xbox_memory_layout.h"
#include "xbox_crash.h"
#include "usb/ohci.h"
#include "video/video_player.h"
#include "platform/recomp_env.h"
#include "recomp_types.h"

#define GAME_DIR   "game_files"
#define SAVE_DIR   save_dir()
#define D3D_DEVICE 0x0019A440u      /* D3D8 4039 keeps its device pointer here */

typedef struct MCPXAPUState MCPXAPUState;
extern MCPXAPUState *mcpx_apu_init_standalone(uint8_t *ram_ptr);
extern MCPXAPUState *g_apu_state;
extern void xbox_InputPanicStop(int wait_ms);
extern void xbox_WatchdogStart(void);
extern void xbe_entry_point(void);
extern int recomp_dispatch_init(void);

/* RECOMP_SAVE_DIR: a test's own saves. */
static const char *save_dir(void)
{
    const char *e = getenv("RECOMP_SAVE_DIR");
    return e && *e ? e : "saves";
}

static void on_fault(int sig, siginfo_t *si, void *uc)
{
    static volatile sig_atomic_t again;
    uintptr_t addr = (uintptr_t)si->si_addr, base = (uintptr_t)xbox_GetMemoryOffset();
    char head[160];

    /* Trapped device registers (APU, USB) are carried out here and the title goes on. */
    if ((sig == SIGBUS || sig == SIGSEGV) && xbox_PosixMmioFault(uc, addr))
        return;
    if (!again) {
        again = 1;
        xbox_InputPanicStop(100);
        snprintf(head, sizeof head, "\n[FAULT] signal %d, address 0x%llX", sig, (unsigned long long)addr);
        xbox_crash_begin("crash", head);
        if (base && addr >= base && addr < base + 0xF0000000u)
            xbox_crash_printf("  = guest 0x%08X\n", (uint32_t)(addr - base));
        xbox_crash_host_backtrace(uc);
        xbox_crash_guest_state();
        xbox_crash_end();
        xbox_crash_log_flush(500);
    }
    signal(sig, SIG_DFL);           /* the instruction runs again and ends the process */
}

static void install_fault_handler(void)
{
    static const int sigs[] = { SIGBUS, SIGSEGV, SIGILL, SIGFPE, SIGABRT };
    static char stack[1 << 17];
    stack_t ss = { .ss_sp = stack, .ss_size = sizeof stack };
    struct sigaction sa = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER };

    sigaltstack(&ss, NULL);
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
        sigaction(sigs[i], &sa, NULL);
}

static void *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    void *data = NULL;
    long n;

    if (!f)
        return NULL;
    if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) > 0 && !fseek(f, 0, SEEK_SET)
            && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        data = NULL;
    }
    fclose(f);
    if (data)
        *size = (size_t)n;
    return data;
}

static int guest_main(void)
{
    size_t size = 0;
    void *xbe = read_file(GAME_DIR "/default.xbe", &size);

    install_fault_handler();        /* here: the signal stack belongs to the guest's thread */
    if (!xbe) {
        fprintf(stderr, "Cannot read " GAME_DIR "/default.xbe. Start the game from the project folder.\n");
        return 1;
    }
    if (mkdir(SAVE_DIR, 0755) && access(SAVE_DIR, W_OK)) {
        perror(SAVE_DIR);
        return 1;
    }
    recomp_dispatch_init();
    if (!xbox_MemoryLayoutInit(xbe, size)) {
        fprintf(stderr, "The Xbox address space could not be reserved.\n");
        return 1;
    }
    g_xbox_mem_offset = xbox_GetMemoryOffset();
    g_apu_state = mcpx_apu_init_standalone((uint8_t *)(uintptr_t)g_xbox_mem_offset);
    xbox_OhciInit();
    xbox_WatchdogStart();
    xbox_kernel_init();
    xbox_path_init(GAME_DIR, SAVE_DIR);
    xbox_kernel_bridge_init();
    g_esp = XBOX_STACK_TOP;
    xbox_Nv2aMirrorFence(D3D_DEVICE, 0x30u, 0x34u);
    xbox_Nv2aFenceEvent(0x25C0u);
    xbox_Nv2aSwapInterval(0x25E4u);
    xbox_crash_thread_register("host-main");
    xbox_crash_watchdog_start();

    xbe_entry_point();

    xbox_kernel_shutdown();
    xbox_MemoryLayoutShutdown();
    free(xbe);
    return 0;
}

#include <pthread.h>
#ifdef THPS3_PGO_GEN
/* A profiling build: SIGUSR2 forgets what was counted so far (boot, menus), SIGUSR1 writes pgo/. */
#include <signal.h>
#if defined(__ANDROID__)            /* clang's; files pgo-reset and pgo-write in the app's folder instead of signals */
extern int __llvm_profile_write_file(void);
extern void __llvm_profile_reset_counters(void);
extern void __llvm_profile_set_filename(const char *);
static void *pgo_poll(void *arg)
{
    (void)arg;
    for (;; sleep(1)) {
        if (unlink("pgo-reset") == 0)
            __llvm_profile_reset_counters();
        if (unlink("pgo-write") == 0) {
            __llvm_profile_set_filename("thps3.profraw");
            fprintf(stderr, "[PGO] written: %d\n", __llvm_profile_write_file());
        }
    }
    return NULL;
}
static void pgo_start(void) { pthread_t t; pthread_create(&t, NULL, pgo_poll, NULL); }
#else
extern void __gcov_dump(void);
extern void __gcov_reset(void);
static void pgo_signal(int n) { if (n == SIGUSR1) __gcov_dump(); else __gcov_reset(); }
__attribute__((constructor)) static void pgo_init(void) { signal(SIGUSR1, pgo_signal); signal(SIGUSR2, pgo_signal); }
#endif
#endif

#if defined(__ANDROID__)            /* SDL's activity calls this one on a thread of its own */
#include "platform/android_host.h"
#include "input/touch_pad.h"
__attribute__((visibility("default"))) int SDL_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    xbox_InputTouchSetDiagonals(1);
    recomp_android_host_init("thps3", "game.log");       /* and into the app's files folder */
#ifdef THPS3_PGO_GEN
    pgo_start();
#endif
#else
int main(void)
{
#endif
    static const char *const defaults[][2] = {
        { "RECOMP_AC97_READY", "1" }, { "RECOMP_APU_DSP_ACK", "auto" },
        { "RECOMP_VBLANK", "1" }, { "RECOMP_FLIP_PACING", "vblank" }, { "RECOMP_VBLANK_SYNC", "display" },
        { "RECOMP_PRESENT_PACING", "sleep" }, { "RECOMP_PRESENT_OVERSCAN", "crop" },
        { "RECOMP_ASYNC_KICK", "1" },                /* the title beside the renderer, needs pacing sleep */
        { "RECOMP_VTX_THREAD", "1" },                /* vertices beside the renderer */
        /* cpuid_mmx: Bink has no blitter without MMX (black films); timer_spin_us: sleeps to the vblank, the power goes to the renderer */
        { "RECOMP_DEBUG", "timer_spin_us=0,cpuid_mmx=1" },
        { "RECOMP_ASYNC_IO", "1" },                 /* the WMA streamer stops after one read that is not pending */
        { "RECOMP_PB_BACKEND", "vulkan" }, { "RECOMP_PB_EXEC", "1" },
        { "RECOMP_USB", "1" }, { "RECOMP_USB_PADS", "2" },
        { "RECOMP_GFX_FILM_UPSCALE", "off" },       /* 43 ms a frame on an Intel iGPU */
        { "RECOMP_DISPLAY_WIDESCREEN", "1" },       /* 0: 4:3 */
        { "RECOMP_PRESENT_FULLSCREEN", "1" }, { "RECOMP_PRESENT_FILTER", "linear" },
        { "RECOMP_RENDER_SCALE", "1" },
#if defined(__ANDROID__)
        { "RECOMP_PRESENT_VSYNC", "0" },            /* paced by the vblank already */
#endif
    };

    char settings[512];

    /* The F1 menu keeps its changes here; a variable set by hand wins over it. */
    snprintf(settings, sizeof settings, "%s/settings.toml", SAVE_DIR);
    setenv("RECOMP_SETTINGS", settings, 0);
    xbox_SettingsInit("thps3");
    for (unsigned i = 0; i < sizeof defaults / sizeof defaults[0]; i++) {
        xbox_SettingsGameDefault(defaults[i][0], defaults[i][1]);
        setenv(defaults[i][0], defaults[i][1], 0);
    }
    xbox_SettingsFinish();
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    recomp_env_init();
    xbox_enhance_init(".", NULL);       /* scale, filter, pacing and the dashboard's 16:9 / 480p, from the variables */
    xbox_HostWindowSetTitle("Tony Hawk's Pro Skater 3");
    return xbox_HostWindowMain(guest_main);
}
