/* arm_video.c -- the window, the GLES2 context, the ini file, the log and
 * the quit (Home held for a second) of the console build. SDL2 on KMS/DRM
 * with the Mali driver; everything else is Platform/arm/pvr_arm.c. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>

#include <SDL2/SDL.h>

#include "arm.h"
#include <kos/dbglog.h>

/* ------------------------------------------------------------------ ini */

typedef struct { char key[32]; char val[64]; } IniEnt;
static IniEnt sIni[64];
static int sIniN;
static int sIniDone;

static void ini_load(void)
{
    FILE *f;
    char line[160];

    if (sIniDone)
        return;
    sIniDone = 1;
    f = fopen("sf64.ini", "r");
    if (f == NULL)
        return;
    while (fgets(line, sizeof(line), f) && sIniN < 64)
    {
        char *eq, *e;

        if (line[0] == '#' || line[0] == ';' || line[0] == '[')
            continue;
        eq = strchr(line, '=');
        if (eq == NULL)
            continue;
        *eq++ = 0;
        for (e = eq + strlen(eq); e > eq && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); )
            *--e = 0;
        while (*eq == ' ')
            eq++;
        snprintf(sIni[sIniN].key, sizeof(sIni[0].key), "%s", line);
        snprintf(sIni[sIniN].val, sizeof(sIni[0].val), "%s", eq);
        sIniN++;
    }
    fclose(f);
}

int arm_cfg_int(const char *key, int def)
{
    int i;

    ini_load();
    for (i = 0; i < sIniN; i++)
        if (strcmp(sIni[i].key, key) == 0)
            return atoi(sIni[i].val);
    return def;
}

float arm_cfg_float(const char *key, float def)
{
    int i;

    ini_load();
    for (i = 0; i < sIniN; i++)
        if (strcmp(sIni[i].key, key) == 0)
            return (float)atof(sIni[i].val);
    return def;
}

/* ------------------------------------------------------------------ log */

static FILE *sLog;

void arm_log_open(void)
{
    if (sLog)
        return;
    rename("sf64.log", "sf64.prev.log");
    sLog = fopen("sf64.log", "w");
    arm_log_write("Star Fox 64 console port\n");
}

void arm_log_write(const char *s)
{
    if (sLog == NULL)
        return;
    fputs(s, sLog);
    fflush(sLog);
}

/* ---------------------------------------------------------------- video */

static SDL_Window *sWin;
static SDL_GLContext sCtx;
static int sSwapInt;

void *arm_gl_proc(const char *name)
{
    void *p = SDL_GL_GetProcAddress(name);

    if (p == NULL)
        p = dlsym(RTLD_DEFAULT, name);
    return p;
}

int arm_video_swap_interval(void)
{
    return sSwapInt;
}

int arm_video_open(int *w, int *h)
{
    SDL_DisplayMode dm;
    char line[160];

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0)
    {
        snprintf(line, sizeof(line), "video: SDL_Init failed: %s\n", SDL_GetError());
        arm_log_write(line);
        return -1;
    }
    if (SDL_GL_LoadLibrary("libmali.so.1") != 0)
        SDL_GL_LoadLibrary(NULL);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    if (SDL_GetDesktopDisplayMode(0, &dm) != 0)
    {
        dm.w = 1280;
        dm.h = 720;
    }
    sWin = SDL_CreateWindow("Star Fox 64", 0, 0, dm.w, dm.h,
                            SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN);
    if (sWin == NULL)
    {
        snprintf(line, sizeof(line), "video: window failed: %s\n", SDL_GetError());
        arm_log_write(line);
        return -1;
    }
    sCtx = SDL_GL_CreateContext(sWin);
    if (sCtx == NULL)
    {
        snprintf(line, sizeof(line), "video: GL context failed: %s\n", SDL_GetError());
        arm_log_write(line);
        return -1;
    }
    {
        int r, g, b, a, d;

        SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &r);
        SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &g);
        SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &b);
        SDL_GL_GetAttribute(SDL_GL_ALPHA_SIZE, &a);
        SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &d);
        snprintf(line, sizeof(line), "video: surface R%d G%d B%d A%d depth %d\n", r, g, b, a, d);
        arm_log_write(line);
    }
    sSwapInt = arm_cfg_int("vsync", 1) ? 1 : 0;
    if (SDL_GL_SetSwapInterval(sSwapInt) != 0)
        sSwapInt = 0;
    snprintf(line, sizeof(line), "video: swap interval %d: ok (now %d)\n", arm_cfg_int("vsync", 1),
             SDL_GL_GetSwapInterval());
    arm_log_write(line);
    SDL_ShowCursor(SDL_DISABLE);
    SDL_GL_GetDrawableSize(sWin, w, h);
    return 0;
}

void arm_video_swap(void)
{
    SDL_GL_SwapWindow(sWin);
}

/* ------------------------------------------------- home: the way out */

#define MAX_EV 12
static int sEv[MAX_EV];
static int sEvN;
static int sEvScanned;
static volatile int sQuit;
static int sHomeDown;
volatile uint64_t arm_pad_guide_ms;   /* last time a pad's Guide/PS button was seen down (kos_maple_arm.c) */
static uint64_t sHomeSince;

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int bit(const unsigned long *a, int n)
{
    return (a[n / (8 * sizeof(long))] >> (n % (8 * sizeof(long)))) & 1;
}

/* every event node that has KEY_HOME (the console's own button) or a pad's
 * BTN_MODE (guide) is watched, read directly: nothing to wait for in SDL */
static void ev_scan(void)
{
    DIR *d;
    struct dirent *de;

    sEvScanned = 1;
    d = opendir("/dev/input");
    if (d == NULL)
        return;
    while ((de = readdir(d)) != NULL && sEvN < MAX_EV)
    {
        char path[96];
        unsigned long keys[(KEY_MAX + 8 * sizeof(long)) / (8 * sizeof(long))];
        int fd;

        if (strncmp(de->d_name, "event", 5) != 0)
            continue;
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        memset(keys, 0, sizeof(keys));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 &&
            (bit(keys, KEY_HOME) || bit(keys, BTN_MODE)))
            sEv[sEvN++] = fd;
        else
            close(fd);
    }
    closedir(d);
    dbglog(DBG_NOTICE, "home: %d input device(s) with a Home/Mode key\n", sEvN);
}

extern void arm_log_flush_exit(void);

/* leave now: flush the log and end the process (SDL's DRM state is restored by the kernel
 * when the process goes) */
void arm_exit_now(void)
{
    sQuit = 1;
    arm_log_flush_exit();
}

int arm_quit_requested(void)
{
    return sQuit;
}

void arm_poll(void)
{
    SDL_Event e;
    int i;
    uint64_t t = now_ms();
    static int evHome;
    int homeNow;

    if (!sEvScanned)
        ev_scan();
    while (SDL_PollEvent(&e))
    {
        if (e.type == SDL_QUIT)
            sQuit = 1;
    }
    for (i = 0; i < sEvN; i++)
    {
        struct input_event ie[16];
        ssize_t n;

        while ((n = read(sEv[i], ie, sizeof(ie))) > 0)
        {
            int k, cnt = (int)(n / sizeof(ie[0]));

            for (k = 0; k < cnt; k++)
                if (ie[k].type == EV_KEY && (ie[k].code == KEY_HOME || ie[k].code == BTN_MODE))
                    evHome = ie[k].value ? 1 : 0;
        }
    }
    homeNow = evHome || (arm_pad_guide_ms && t - arm_pad_guide_ms < 150);
    if (homeNow && !sHomeDown)
        sHomeSince = t;
    if (homeNow && !sHomeDown)
        dbglog(DBG_NOTICE, "home down (%s)\n", evHome ? "evdev" : "pad");
    sHomeDown = homeNow;
    if (sHomeDown && t - sHomeSince >= 1000)
    {
        dbglog(DBG_NOTICE, "home held: quitting\n");
        arm_exit_now();
    }
    arm_pads_update();
}
