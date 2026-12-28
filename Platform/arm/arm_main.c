/* arm_main.c -- the console entry point: what xbox_main.c does on the Xbox
 * (the game's own main is src/sys/sys_main.c's, compiled as sf64_main).
 * Also the crash report: a fault writes sf64.crash.log, with the registers,
 * the addresses on the stack that point into the program, and the memory
 * map, before the process ends -- addresses to look up in the unstripped
 * build. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <ucontext.h>
#include <libgen.h>
#include <limits.h>
#include <SDL2/SDL.h>

#include <dc/maple.h>
#include <kos/dbglog.h>
#include <arch/arch.h>

#include "xbox_settings.h"
#include "arm.h"
#include "arm_window.h"

int sf64_main(int argc, char **argv);
void xbox_fpu_setup(void);
void kos_log_flush(void);

/* The SH-4 runs the game with its FPU flushing denormals to zero (FPSCR.DN);
 * the A7's FZ bit is the same rule. Every thread that runs game code calls this. */
void xbox_fpu_setup(void)
{
    unsigned int fpscr;

    __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
    fpscr |= (1u << 24);
    __asm__ volatile("vmsr fpscr, %0" : : "r"(fpscr));
}

void arm_log_flush_exit(void)
{
    kos_log_flush();
    fflush(NULL);
    _exit(0);
}

static void crash(int sig, siginfo_t *si, void *uc_)
{
    static volatile int once;
    ucontext_t *uc = (ucontext_t *)uc_;
    int fd;
    char buf[512];
    int n;

    if (__sync_lock_test_and_set(&once, 1))
        _exit(2);
    fd = open("sf64.crash.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
    {
        const uint32_t *sp = (const uint32_t *)(uintptr_t)uc->uc_mcontext.arm_sp;
        int i;
        FILE *m;

        n = snprintf(buf, sizeof(buf), "signal %d code %d fault address %08lx\n"
                     "pc %08lx lr %08lx sp %08lx fp %08lx\n"
                     "r0 %08lx r1 %08lx r2 %08lx r3 %08lx r4 %08lx r5 %08lx r6 %08lx r7 %08lx\n"
                     "r8 %08lx r9 %08lx r10 %08lx ip %08lx cpsr %08lx\n",
                     sig, si->si_code, (unsigned long)(uintptr_t)si->si_addr,
                     uc->uc_mcontext.arm_pc, uc->uc_mcontext.arm_lr, uc->uc_mcontext.arm_sp,
                     uc->uc_mcontext.arm_fp, uc->uc_mcontext.arm_r0, uc->uc_mcontext.arm_r1,
                     uc->uc_mcontext.arm_r2, uc->uc_mcontext.arm_r3, uc->uc_mcontext.arm_r4,
                     uc->uc_mcontext.arm_r5, uc->uc_mcontext.arm_r6, uc->uc_mcontext.arm_r7,
                     uc->uc_mcontext.arm_r8, uc->uc_mcontext.arm_r9, uc->uc_mcontext.arm_r10,
                     uc->uc_mcontext.arm_ip, uc->uc_mcontext.arm_cpsr);
        (void)!write(fd, buf, (size_t)n);
        n = snprintf(buf, sizeof(buf), "stack words in the program:");
        for (i = 0; i < 1024; i++)
        {
            uint32_t w = sp[i];

            if (w >= 0x20000000u && w < 0x22000000u)
            {
                n += snprintf(buf + n, sizeof(buf) - (size_t)n, " %08x", w);
                if (n > (int)sizeof(buf) - 16)
                {
                    (void)!write(fd, buf, (size_t)n);
                    n = 0;
                }
            }
        }
        n += snprintf(buf + n, sizeof(buf) - (size_t)n, "\n\nmaps:\n");
        (void)!write(fd, buf, (size_t)n);
        m = fopen("/proc/self/maps", "r");
        if (m)
        {
            char ln[200];

            while (fgets(ln, sizeof(ln), m))
                (void)!write(fd, ln, strlen(ln));
            fclose(m);
        }
        close(fd);
    }
    kos_log_flush();
    _exit(128 + sig);
}

static void atexit_flush(void)
{
    kos_log_flush();
}

int main(int argc, char **argv)
{
    static char *gargv[] = { "sf64.arm", NULL };
    char exe[PATH_MAX];
    ssize_t k;
    struct sigaction sa;

    if (argc > 1 && strcmp(argv[1], "--hold-screen") == 0)
        return arm_hold_screen(argc, argv);
    /* run from the game's own folder: data/, save/, sf64.ini are there */
    k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (k > 0)
    {
        exe[k] = 0;
        if (chdir(dirname(exe)) != 0)
            ;
    }
    (void)argc;
    (void)argv;
    arm_log_open();
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    xbox_fpu_setup();
    atexit(atexit_flush);
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_Init(SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);
    /* the game ports enumerate pads as it starts: have them known by then */
    xbox_maple_init();
    xbox_settings_load();
    {
        extern int xbox_pvr_tr_sorted;

        xbox_pvr_tr_sorted = gXboxCfg.trSorted;
    }
    gfx_arm_open();
    dbglog(DBG_CRITICAL, "main: the game's main returned %d\n", sf64_main(1, gargv));
    arch_exit();
    return 0;
}
