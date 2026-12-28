/* arm_video.c -- the ini file, the log, the display's beat and the game's pace, and the quit (Home held for a second) of the console build. The window
 * is Platform/arm/arm_window.c, the renderer gfx_arm.c and gpu_draw_arm.c. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>

#include <SDL2/SDL.h>

#include "arm.h"
#include "arm_window.h"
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

void arm_log(const char *fmt, ...)
{
    char s[512];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(s, sizeof(s), fmt, ap);
    va_end(ap);
    dbglog(DBG_NOTICE, "%s", s);
}

/* -------------------------------------------------- the display's beat
 * The game counts vertical blanks: its steps last two of them (three or more in places) and its music is stepped by them. Its blanks come from the
 * clock, moved a little at a time into step with the display's own (the times the thread that draws is let go after showing a picture): steps and
 * pictures then keep in step too, and neither depends on how long a picture takes. */
#define BEAT 16666.667
static volatile double sBeatAt;
static volatile uint32_t sBeats;
static pthread_mutex_t sBeatMu = PTHREAD_MUTEX_INITIALIZER;

static double now_us(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
}

void arm_display_beat(double us)
{
    pthread_mutex_lock(&sBeatMu);
    sBeatAt = us;
    sBeats++;
    pthread_mutex_unlock(&sBeatMu);
}

/* kos_extra_xbox.c's vertical-blank thread sleeps here between two of them */
void D3DDevice_BlockUntilVerticalBlank(void)
{
    static double next;
    static uint32_t seen;
    double now = now_us(), at = 0;
    struct timespec ts;

    if (next == 0 || now - next > 200000.0) next = now;
    next += BEAT;
    pthread_mutex_lock(&sBeatMu);
    if (sBeats != seen) { seen = sBeats; at = sBeatAt + 1500.0; }       /* a little after the display's */
    pthread_mutex_unlock(&sBeatMu);
    if (at > 0)
    {
        double e = fmod(at - next, BEAT);

        if (e > BEAT / 2) e -= BEAT;
        if (e < -BEAT / 2) e += BEAT;
        e *= 0.05;
        next += e > 200.0 ? 200.0 : e < -200.0 ? -200.0 : e;
    }
    ts.tv_sec = (time_t)(next / 1e6);
    ts.tv_nsec = (long)((next - (double)ts.tv_sec * 1e6) * 1e3);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

/* ------------------------------------------------------- the game's pace
 * A step that took too long is made up for: the next ones start at once, and where a step's time is over before its picture is begun, it goes without
 * one (never two in a row; sf64.ini keepspeed=0: every step is drawn, and the game slows down). */
extern volatile uint64_t vblticker;
extern int genwait_wait(void *obj, const char *mesg, int timeout, void (*callback)(void *));
unsigned gArmSkipped, gArmLate;
static uint64_t sStepEnd;
static unsigned sLateEver;
unsigned arm_late_steps(void) { return sLateEver; }

void arm_pace(int blanks)
{
    const uint64_t now = vblticker;

    sStepEnd += (uint64_t)blanks;
    if (now > sStepEnd) { gArmLate++; sLateEver++; }
    if (now > sStepEnd + 8 || !arm_cfg_int("keepspeed", 1)) { if (now > sStepEnd) sStepEnd = now; }     /* too far behind (a scene was loaded): start again from here */
    while (vblticker < sStepEnd) genwait_wait((void *)&vblticker, NULL, 20, NULL);
}

int arm_step_late(int blanks)
{
    static int skipped;
    const uint64_t now = vblticker;

    if (skipped || now < sStepEnd + (uint64_t)blanks || now > sStepEnd + 8 || !arm_cfg_int("keepspeed", 1)) { skipped = 0; return 0; }
    skipped = 1;
    gArmSkipped++;
    return 1;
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

static uint64_t now_ms(void) { return (uint64_t)(now_us() / 1e3); }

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

/* leave now */
void arm_exit_now(void)
{
    if (__atomic_exchange_n(&sQuit, 1, __ATOMIC_ACQ_REL))       /* another thread is already at it */
        for (;;)
            pause();
    arm_window_quit();                  /* the picture first: black, and held until RetroArch shows its own */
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
            arm_exit_now();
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
