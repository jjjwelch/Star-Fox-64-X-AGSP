/* arm_window.c -- SDL2 on KMSDRM: a full-screen window and an OpenGL ES 2 context on the Mali-400 (libmali.so.1). */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <SDL2/SDL.h>
#ifndef SDL_VIDEO_DRIVER_KMSDRM
#define SDL_VIDEO_DRIVER_KMSDRM 1        /* the console's SDL has it; SDL_syswm.h only shows the part when this is set */
#endif
#include <SDL2/SDL_syswm.h>
#include <GLES2/gl2.h>
#include "loading_picture.h"

#include "arm.h"
#include "arm_window.h"

static SDL_Window *sWin;
static SDL_GLContext sCtx;
static pthread_t sOwner;                /* the thread the GL context is current in */
static int sOwned;
static int sW, sH;

static void own(void)
{
    SDL_GL_MakeCurrent(sWin, sCtx);
    sOwner = pthread_self();
    sOwned = 1;
}

int arm_window_open(int *w, int *h)
{
    int dw = 0, dh = 0;

    if (sWin != NULL)
    {
        own();
        *w = sW;
        *h = sH;
        return 0;
    }
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    /* the pads: the pad layer (kos_maple_arm.c) reads SDL's joysticks and game controllers */
    if (SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0)
    {
        arm_log("window: SDL video init failed: %s\n", SDL_GetError());
        return -1;
    }
    if (SDL_GL_LoadLibrary("libmali.so.1") != 0)
        arm_log("window: libmali.so.1: %s (trying the default GL library)\n", SDL_GetError());
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);     /* (for renderheight=720: straight to the screen) */
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    sWin = SDL_CreateWindow("Star Fox 64", 0, 0, 0, 0,
                            SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN);
    if (sWin == NULL)
    {
        arm_log("window: SDL_CreateWindow failed: %s\n", SDL_GetError());
        return -1;
    }
    sCtx = SDL_GL_CreateContext(sWin);
    if (sCtx == NULL)
    {
        arm_log("window: no ES2 context: %s\n", SDL_GetError());
        return -1;
    }
    own();
    SDL_ShowCursor(SDL_DISABLE);
    SDL_GL_SetSwapInterval(arm_cfg_int("novsync", 0) ? 0 : 1);
    SDL_GL_GetDrawableSize(sWin, &dw, &dh);
    if (dw <= 0 || dh <= 0)
        SDL_GetWindowSize(sWin, &dw, &dh);
    *w = sW = dw;
    *h = sH = dh;
    arm_log("window: %dx%d, %s\n", dw, dh, SDL_GetCurrentVideoDriver());
    return 0;
}

void arm_window_swap(void)
{
    SDL_GL_SwapWindow(sWin);
}

void *arm_window_proc(const char *name)
{
    return SDL_GL_GetProcAddress(name);
}

/* ---- the picture while the game starts: the television loses its signal when nothing is shown for a few seconds */
void arm_window_loading(void)
{
    int k;

    /* the console's own LOADING... picture (loading_picture.h: from its firmware) */
    for (k = 0; k < 2; k++)             /* both buffers, so that whichever is shown is right */
    {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        loading_draw_gl(sW, sH);
        SDL_GL_SwapWindow(sWin);
    }
    glFinish();
}

/* the thread that draws takes the context over: released by one, owned by the other */
void arm_window_own(void) { own(); }

void arm_window_release(void)
{
    SDL_GL_MakeCurrent(sWin, NULL);
    sOwned = 0;
}

/* ---- the way out.
 * The thread that draws has to be between two pictures when the process goes: a page flip or a GPU job that is under way
 * then leaves the display driver waiting for it. And when the last user of our frame buffer goes, the kernel switches the
 * display off, so the television loses its signal until RetroArch is back. So the drawing thread shows black and stops, and
 * a small helper process (this program again, "--hold-screen") keeps the frame buffer until another program shows its own. */
static volatile int sQuit, sParked;

static int get_crtc(int fd, unsigned crtc, struct drm_mode_crtc *c)
{
    memset(c, 0, sizeof(*c));
    c->crtc_id = crtc;
    return ioctl(fd, DRM_IOCTL_MODE_GETCRTC, c);
}

/* RetroArch's process number, 0 when there is none, and its state (R running, S sleeping, D in the kernel) */
static int frontend(char *state) {
    int pid = 0;
    DIR *d = opendir("/proc");
    struct dirent *e;
    *state = 0;
    while (d && !pid && (e = readdir(d)) != NULL) {
        char p[64], line[256];
        FILE *f;
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(p, sizeof(p), "/proc/%.12s/stat", e->d_name);
        if ((f = fopen(p, "r")) != NULL) {
            if (fgets(line, sizeof(line), f) && strstr(line, "(retroarch)")) {
                const char *st = strrchr(line, ')');
                if (st && st[1] && st[2] != 'Z') { pid = atoi(e->d_name); *state = st[2]; }     /* (Z: gone already) */
            }
            fclose(f);
        }
    }
    if (d) closedir(d);
    return pid;
}

int arm_hold_screen(int argc, char **argv) {
    int fd, i, good = 0, waited = 0, stopped = 0, lastRa = 0;
    char lastState = 0;
    unsigned crtc, fb;
    if (argc < 5) return 1;
    fd = atoi(argv[2]);
    crtc = (unsigned)strtoul(argv[3], NULL, 10);
    fb = (unsigned)strtoul(argv[4], NULL, 10);
    for (i = 0; i < 1024; i++) if (i != fd) close(i);
    if (chdir("/") != 0) return 1;
    setsid();
    /* The console's launcher starts RetroArch as soon as the game is gone. It has the screen once a buffer that isn't ours is shown; if it
     * runs for 15 s without that, it hangs in its start, and is stopped: the launcher starts it again. */
    for (i = 0; i < 1200 && good < 60; i++) {   /* 50 ms each: a minute at most, 3 s once all is well */
        struct drm_mode_crtc c;
        int taken;
        if (get_crtc(fd, crtc, &c) != 0) break;
        taken = c.mode_valid && c.fb_id != 0 && c.fb_id != fb;
        good = taken ? good + 1 : 0;
        if (i % 10 == 0) {
            char state;
            const int ra = frontend(&state);
            if (ra != lastRa || state != lastState) { lastRa = ra; lastState = state; waited = 0; }     /* it is getting on */
            waited = ra && !taken ? waited + 1 : 0;
            if (waited >= 30 && stopped < 2) {
                stopped++;
                waited = 0;
                kill(ra, SIGKILL);
            }
        }
        usleep(50000);
    }
    return 0;
}

static void hold_screen(void)
{
    SDL_SysWMinfo info;
    struct drm_mode_card_res res;
    struct drm_mode_crtc c;
    unsigned crtcs[8], k;
    int fd;
    extern char **environ;

    if (!arm_cfg_int("holdscreen", 1))
        return;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(sWin, &info) || info.subsystem != SDL_SYSWM_KMSDRM)
        return;
    fd = info.info.kmsdrm.drm_fd;
    memset(&res, 0, sizeof(res));
    res.crtc_id_ptr = (uintptr_t)crtcs;
    res.count_crtcs = 8;
    if (fd < 0 || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0)
    {
        arm_log("exit: no display resources, the screen is not held\n");
        return;
    }
    for (k = 0; k < res.count_crtcs && k < 8; k++)
        if (get_crtc(fd, crtcs[k], &c) == 0 && c.fb_id != 0 && c.mode_valid)
            break;
    if (k >= res.count_crtcs || k >= 8)
    {
        arm_log("exit: no active display, the screen is not held\n");
        return;
    }
    /* RetroArch must be able to take the display while the helper still has it open */
    if (ioctl(fd, DRM_IOCTL_DROP_MASTER, 0) != 0)
    {
        arm_log("exit: the display cannot be handed over, the screen is not held\n");
        return;
    }
    {
        char a[3][16];
        char *av[6] = { (char *)"sf64-hold", (char *)"--hold-screen", a[0], a[1], a[2], NULL };
        pid_t pid;
        int rc;

        snprintf(a[0], sizeof(a[0]), "%d", fd);
        snprintf(a[1], sizeof(a[1]), "%u", c.crtc_id);
        snprintf(a[2], sizeof(a[2]), "%u", c.fb_id);
        fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) & ~FD_CLOEXEC);
        rc = posix_spawn(&pid, "/proc/self/exe", NULL, NULL, av, environ);
        arm_log("exit: screen held for the next program (crtc %u, buffer %u): %s\n", c.crtc_id, c.fb_id, rc ? strerror(rc) : "ok");
    }
}

static void park(void)
{
    int k;

    glFinish();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    for (k = 0; k < 3; k++)
    {
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(sWin);
    }
    glFinish();
    usleep(40000);                      /* the last flip */
    hold_screen();
}

/* called by the thread that draws, between two pictures */
void arm_window_quit_check(void)
{
    if (!__atomic_load_n(&sQuit, __ATOMIC_ACQUIRE))
        return;
    park();
    __atomic_store_n(&sParked, 1, __ATOMIC_RELEASE);
    for (;;)
        pause();
}

/* called by the thread that quits */
void arm_window_quit(void)
{
    int i;

    if (sWin == NULL)
        return;
    if (sOwned && pthread_equal(sOwner, pthread_self()))
    {
        park();
        return;
    }
    __atomic_store_n(&sQuit, 1, __ATOMIC_RELEASE);
    for (i = 0; i < 200 && !__atomic_load_n(&sParked, __ATOMIC_ACQUIRE); i++)
        usleep(10000);
    arm_log("exit: drawing %s after %d ms\n", i < 200 ? "stopped" : "did NOT stop", i * 10);
}
