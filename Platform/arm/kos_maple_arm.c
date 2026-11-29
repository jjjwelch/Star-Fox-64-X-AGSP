/* kos_maple_arm.c -- the Dreamcast's maple bus on the console's USB and
 * built-in pads (SDL2 game controllers). See Platform/xbox/dc/maple.h for
 * the device layout, which is the same.
 *
 * Players. Every pad SDL sees is a player, in the order SDL lists them,
 * except that the console's own pad (the ShanWan "Twin USB Joystick",
 * which shows up as two HID interfaces) comes last and is one player: its
 * two interfaces are read together. Port A is the first pad; there are four.
 *
 * Buttons, by position, as the Xbox build reads its pad (the game's own
 * mapping is in src/sys/sys_joybus.c):
 *   A (bottom)        -> game A            X (left)   -> game B
 *   Y (top)           -> C-left            B (right)  -> C-down
 *   D-pad up / right  -> C-up / C-right    right stick -> the C buttons
 *   L1 -> L   R1 -> R   L2 or R2 -> Z      START -> start
 * The console's stock pad has only A, B, a left bumper (Menu), a right
 * bumper (Trigger), Select, Start and Home: A is game A, B is game B, Menu
 * is L, Trigger is R, Select is Z.
 *
 * The game quits on START+A+B+X+Y (sys_joybus.c) and, here, on Home held
 * for a second (arm_video.c). */
#include "xbox_xtl.h"

#include <string.h>
#include <stdio.h>
#include <SDL2/SDL.h>

#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/purupuru.h>
#include <kos/dbglog.h>
#include <arch/timer.h>

#include "xbox_settings.h"
#include <time.h>
#include <stdint.h>

extern volatile uint64_t arm_pad_guide_ms;   /* arm_video.c: Home held on a pad quits the game */
static uint64_t mono_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
#include "arm.h"

#define PADS 4
#define MAXSRC 8

typedef struct
{
    int a, b, x, y, l1, r1, l2, r2, start, select, guide;
    int du, dd, dl, dr;
    int lx, ly, rx, ry;             /* -32768..32767, +y down */
    unsigned act;                   /* the game's buttons, as buttons.txt (or the built-in layout) puts them: PM_* */
    int sx, sy;                     /* the stick that flies (buttons.txt "stick ="), -32768..32767, +y down */
    int stock;                      /* the console's own pad */
} Raw;

typedef struct
{
    SDL_JoystickID id;
    SDL_GameController *gc;
    SDL_Joystick *js;
    int stock;
    int slot;                       /* player order key */
    int kind;                       /* K_CONSOLE, K_PS4 or K_PAD: the buttons.txt section */
    int idx;                        /* SDL's device index (for the log) */
    uint32_t prev;
} Src;

#include "arm_padmap.h"

typedef struct
{
    maple_device_t cont;            /* unit 0 */
    maple_device_t puru;            /* unit 1 */
    int present;
    cont_state_t state;
    Raw raw;
    SDL_Haptic *haptic;
} Pad;

static Pad sPads[PADS];
static Src sSrc[MAXSRC];
static int sSrcN;
static maple_device_t sCard;
static int sReady;
static volatile int sCaptured;      /* the port's menu has the pads (xbox_pad_capture) */
static void rescan(void);
static CRITICAL_SECTION sLock, sScan;
static int sRescan = 1;
static unsigned sFrame;

static int is_stock(int idx)
{
    const char *n = SDL_JoystickNameForIndex(idx);

    return (n && (strstr(n, "ShanWan") || strstr(n, "Shanwan") || strstr(n, "SHANWAN"))) ||
           SDL_JoystickGetDeviceVendor(idx) == 0x20bc;
}

void xbox_maple_init(void)
{
    int i;

    if (sReady)
        return;
    InitializeCriticalSection(&sLock);
    InitializeCriticalSection(&sScan);
    for (i = 0; i < PADS; i++)
    {
        Pad *p = &sPads[i];

        memset(p, 0, sizeof(*p));
        p->cont.valid = 1;
        p->cont.port = i;
        p->cont.unit = 0;
        p->cont.info.functions = MAPLE_FUNC_CONTROLLER;
        strncpy(p->cont.info.product_name, "Console Controller", sizeof(p->cont.info.product_name));
        p->cont.status = &p->state;
        p->puru.valid = 1;
        p->puru.port = i;
        p->puru.unit = 1;
        p->puru.info.functions = MAPLE_FUNC_PURUPURU;
        strncpy(p->puru.info.product_name, "Console Controller Rumble", sizeof(p->puru.info.product_name));
    }
    memset(&sCard, 0, sizeof(sCard));
    sCard.valid = 1;
    sCard.port = 0;
    sCard.unit = 2;
    sCard.info.functions = MAPLE_FUNC_MEMCARD;
    strncpy(sCard.info.product_name, "Save folder", sizeof(sCard.info.product_name));
    sReady = 1;
}

/* ================================================== attach / detach
 * KallistiOS v2.2.1 keeps a user attach and detach callback in each maple
 * driver (maple_driver.c); maple_attach_callback sets it in every driver
 * serving one of the given functions. The drivers here are the ones whose
 * devices this layer reports. */
typedef struct
{
    uint32_t functions;
    maple_attach_callback_t user_attach;
    maple_detach_callback_t user_detach;
} Driver;

static Driver sDrivers[] = {
    { MAPLE_FUNC_CONTROLLER },
    { MAPLE_FUNC_PURUPURU },
    { MAPLE_FUNC_MEMCARD | MAPLE_FUNC_LCD | MAPLE_FUNC_CLOCK },     /* KOS's vmu driver */
};
#define DRIVERS ((int)(sizeof(sDrivers) / sizeof(sDrivers[0])))

void maple_attach_callback(uint32_t functions, maple_attach_callback_t cb)
{
    int i;

    if (!functions)
        functions = 0xffffffff;
    for (i = 0; i < DRIVERS && functions; i++)
    {
        if (sDrivers[i].functions & functions)
        {
            sDrivers[i].user_attach = cb;
            functions &= ~sDrivers[i].functions;
        }
    }
}

void maple_detach_callback(uint32_t functions, maple_detach_callback_t cb)
{
    int i;

    if (!functions)
        functions = 0xffffffff;
    for (i = 0; i < DRIVERS && functions; i++)
    {
        if (sDrivers[i].functions & functions)
        {
            sDrivers[i].user_detach = cb;
            functions &= ~sDrivers[i].functions;
        }
    }
}

static Driver *driver_of(const maple_device_t *dev)
{
    int i;

    for (i = 0; i < DRIVERS; i++)
        if (sDrivers[i].functions & dev->info.functions)
            return &sDrivers[i];
    return NULL;
}

static void user_attach(maple_device_t *dev)
{
    Driver *d = driver_of(dev);

    if (d != NULL && d->user_attach != NULL)
        d->user_attach(dev);
}

static void user_detach(maple_device_t *dev)
{
    Driver *d = driver_of(dev);

    if (d != NULL && d->user_detach != NULL)
        d->user_detach(dev);
}

void xbox_maple_attach(maple_device_t *dev)
{
    user_attach(dev);
}

void xbox_maple_detach(maple_device_t *dev)
{
    user_detach(dev);
}

maple_device_t *maple_enum_dev(int p, int u)
{
    if (p < 0 || p >= PADS)
        return NULL;
    if (!sReady)
        xbox_maple_init();
    if (sRescan && SDL_WasInit(SDL_INIT_JOYSTICK))
    {
        /* the game looks at the ports once, early: the pads must be known then */
        sRescan = 0;
        rescan();
        arm_pads_update();
    }
    if (p == 0 && u == 2)
        return &sCard;
    if (!sPads[p].present)
        return NULL;
    if (u == 0)
        return &sPads[p].cont;
    if (u == 1)
        return &sPads[p].puru;
    return NULL;
}

maple_device_t *maple_enum_type(int n, uint32_t func)
{
    int p, u, seen = 0;

    for (p = 0; p < PADS; p++)
    {
        for (u = 0; u < 3; u++)
        {
            maple_device_t *d = maple_enum_dev(p, u);

            if (d != NULL && (d->info.functions & func))
            {
                if (seen == n)
                    return d;
                seen++;
            }
        }
    }
    return NULL;
}

/* ================================================== sources and players */

static void close_sources(void)
{
    int i;

    for (i = 0; i < sSrcN; i++)
    {
        if (sSrc[i].gc)
            SDL_GameControllerClose(sSrc[i].gc);
        else if (sSrc[i].js)
            SDL_JoystickClose(sSrc[i].js);
    }
    sSrcN = 0;
}

/* Open every joystick, order them (stock last), and give out the players.
 * Attach callbacks run for pads that appeared, detach for ones that left. */
static void rescan_locked(void);
static void rescan(void)
{
    EnterCriticalSection(&sScan);
    rescan_locked();
    LeaveCriticalSection(&sScan);
}

static void rescan_locked(void)
{
    int n = SDL_NumJoysticks(), i, k, order, np = 0;
    int was[PADS], now[PADS];
    char line[160];
    static int logged = -1;

    for (i = 0; i < PADS; i++)
        was[i] = sPads[i].present;
    close_sources();
    for (order = 0; order < 2; order++)          /* pass 0: external, pass 1: the console's own */
    {
        for (i = 0; i < n && sSrcN < MAXSRC; i++)
        {
            Src *s = &sSrc[sSrcN];
            int stock = is_stock(i);

            if ((order == 0) == (stock != 0))
                continue;
            memset(s, 0, sizeof(*s));
            s->stock = stock;
            s->idx = i;
            s->kind = stock ? K_CONSOLE : (SDL_JoystickGetDeviceVendor(i) == 0x054c ? K_PS4 : K_PAD);
            if (SDL_IsGameController(i))
                s->gc = SDL_GameControllerOpen(i);
            if (s->gc)
                s->js = SDL_GameControllerGetJoystick(s->gc);
            else
                s->js = SDL_JoystickOpen(i);
            if (s->js == NULL)
                continue;
            s->id = SDL_JoystickInstanceID(s->js);
            sSrcN++;
        }
    }
    if (logged != n)
    {
        snprintf(line, sizeof(line), "pad: %d joystick(s) seen\n", n);
        arm_log_write(line);
        for (i = 0; i < n; i++)
        {
            snprintf(line, sizeof(line), "pad: #%d \"%s\" %04x:%04x is a gamecontroller: %d%s\n", i,
                     SDL_JoystickNameForIndex(i) ? SDL_JoystickNameForIndex(i) : "?",
                     SDL_JoystickGetDeviceVendor(i), SDL_JoystickGetDeviceProduct(i),
                     SDL_IsGameController(i) ? 1 : 0,
                     is_stock(i) ? " (console pad, [console])" : (SDL_JoystickGetDeviceVendor(i) == 0x054c ? " ([ps4])" : " ([pad])"));
            arm_log_write(line);
        }
        logged = n;
    }
    /* player k = the k-th source, the stock interfaces folded into one */
    EnterCriticalSection(&sLock);
    for (i = 0; i < PADS; i++)
        now[i] = 0;
    {
        int stock_player = -1;

        for (k = 0; k < sSrcN && np < PADS; k++)
        {
            if (sSrc[k].stock)
            {
                if (stock_player < 0)
                    stock_player = np++;
                sSrc[k].slot = stock_player;
            }
            else
                sSrc[k].slot = np++;
        }
    }
    for (i = 0; i < np; i++)
        now[i] = 1;
    for (i = 0; i < PADS; i++)
        sPads[i].present = now[i];
    LeaveCriticalSection(&sLock);
    snprintf(line, sizeof(line), "pads: %d on %c%c%c%c\n", np, now[0] ? 'A' : '.', now[1] ? 'B' : '.',
             now[2] ? 'C' : '.', now[3] ? 'D' : '.');
    if (memcmp(was, now, sizeof(was)) != 0)
    {
        arm_log_write(line);
        for (i = 0; i < PADS; i++)
        {
            if (was[i] && !now[i])
            {
                maple_device_t *a = &sPads[i].puru, *b = &sPads[i].cont;
                /* the callbacks look the device up again: it is already gone */
                extern void xbox_maple_detach(maple_device_t *);
                xbox_maple_detach(a);
                xbox_maple_detach(b);
            }
            else if (!was[i] && now[i])
            {
                extern void xbox_maple_attach(maple_device_t *);
                xbox_maple_attach(&sPads[i].cont);
                xbox_maple_attach(&sPads[i].puru);
            }
        }
    }
}

static int btn(SDL_GameController *gc, SDL_GameControllerButton b)
{
    return SDL_GameControllerGetButton(gc, b) ? 1 : 0;
}

static void read_src(const Src *s, Raw *r)
{
    int axthresh = 8000;

    if (s->gc)
    {
        SDL_GameController *g = s->gc;

        r->a |= btn(g, SDL_CONTROLLER_BUTTON_A);
        r->b |= btn(g, SDL_CONTROLLER_BUTTON_B);
        r->x |= btn(g, SDL_CONTROLLER_BUTTON_X);
        r->y |= btn(g, SDL_CONTROLLER_BUTTON_Y);
        r->l1 |= btn(g, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
        r->r1 |= btn(g, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
        r->start |= btn(g, SDL_CONTROLLER_BUTTON_START);
        r->select |= btn(g, SDL_CONTROLLER_BUTTON_BACK);
        r->guide |= btn(g, SDL_CONTROLLER_BUTTON_GUIDE);
        if (r->guide)
            arm_pad_guide_ms = mono_ms();
        r->du |= btn(g, SDL_CONTROLLER_BUTTON_DPAD_UP);
        r->dd |= btn(g, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        r->dl |= btn(g, SDL_CONTROLLER_BUTTON_DPAD_LEFT);
        r->dr |= btn(g, SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
        if (SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > axthresh)
            r->l2 = 1;
        if (SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > axthresh)
            r->r2 = 1;
        {
            int v;

            v = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX);
            if (abs(v) > abs(r->lx)) r->lx = v;
            v = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY);
            if (abs(v) > abs(r->ly)) r->ly = v;
            v = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_RIGHTX);
            if (abs(v) > abs(r->rx)) r->rx = v;
            v = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_RIGHTY);
            if (abs(v) > abs(r->ry)) r->ry = v;
        }
    }
    else if (s->js)
    {
        SDL_Joystick *j = s->js;
        int nb = SDL_JoystickNumButtons(j), na = SDL_JoystickNumAxes(j), nh = SDL_JoystickNumHats(j), v;

        /* an unmapped pad: the common evdev order */
#define JB(i) ((i) < nb && SDL_JoystickGetButton(j, (i)))
        r->a |= JB(0);
        r->b |= JB(1);
        r->x |= JB(2);
        r->y |= JB(3);
        r->l1 |= JB(4);
        r->r1 |= JB(5);
        r->select |= JB(6);
        r->start |= JB(7);
        r->guide |= JB(8);
        if (r->guide)
            arm_pad_guide_ms = mono_ms();
        if (nh > 0)
        {
            Uint8 h = SDL_JoystickGetHat(j, 0);

            r->du |= (h & SDL_HAT_UP) != 0;
            r->dd |= (h & SDL_HAT_DOWN) != 0;
            r->dl |= (h & SDL_HAT_LEFT) != 0;
            r->dr |= (h & SDL_HAT_RIGHT) != 0;
        }
        if (na > 0) { v = SDL_JoystickGetAxis(j, 0); if (abs(v) > abs(r->lx)) r->lx = v; }
        if (na > 1) { v = SDL_JoystickGetAxis(j, 1); if (abs(v) > abs(r->ly)) r->ly = v; }
        if (na > 3) { v = SDL_JoystickGetAxis(j, 2); if (abs(v) > abs(r->rx)) r->rx = v; }
        if (na > 4) { v = SDL_JoystickGetAxis(j, 3); if (abs(v) > abs(r->ry)) r->ry = v; }
#undef JB
    }
    {
        const Map *m = &sMap[s->kind];
        int a, x, y;

        log_presses((Src *)s);
        for (a = 0; a < NACT; a++)
            if (list_down(s, &m->act[a]))
                r->act |= sActs[a].mask;
        src_stick(s, m->stick, &x, &y);
        if (abs(x) > abs(r->sx)) r->sx = x;
        if (abs(y) > abs(r->sy)) r->sy = y;
    }
}

static int thumb(int v)
{
    int j = v / 256;

    if (j > 127)
        j = 127;
    if (j < -128)
        j = -128;
    return j;
}

/* Raw pad state -> the Dreamcast pad the game reads (the game's own mapping is in src/sys/sys_joybus.c):
 * game A -> CONT_A, game B -> CONT_X, C-up / C-right -> D-pad up / right, C-down -> CONT_B, C-left -> CONT_Y,
 * L -> CONT_Z, Z -> the left trigger, R -> the right trigger. Which pad button is which comes from buttons.txt. */
static void build_state(const Raw *r, cont_state_t *s)
{
    memset(s, 0, sizeof(*s));
    if (r->act & PM_A)
        s->buttons |= CONT_A;
    if (r->act & PM_B)
        s->buttons |= CONT_X;
    if (r->act & PM_CL)
        s->buttons |= CONT_Y;
    if (r->act & PM_CD)
        s->buttons |= CONT_B;
    if (r->act & PM_CU)
        s->buttons |= CONT_DPAD_UP;
    if (r->act & PM_CR)
        s->buttons |= CONT_DPAD_RIGHT;
    if (r->act & PM_L)
        s->buttons |= CONT_Z;
    if (r->act & PM_START)
        s->buttons |= CONT_START;
    s->ltrig = (r->act & PM_Z) ? 255 : 0;
    s->rtrig = (r->act & PM_R) ? 255 : 0;
    s->joyx = thumb(r->sx);
    s->joyy = thumb(r->sy);
    if (s->joyy > 127)
        s->joyy = 127;
}

/* once a frame from the render thread (arm_poll) */
void arm_pads_update(void)
{
    int i, k;
    Raw raw[PADS];

    if (!sReady)
        xbox_maple_init();
    if (!sMapsLoaded)
        load_maps();
    SDL_JoystickUpdate();
    if (sRescan || (++sFrame % 120) == 0)
    {
        int n = SDL_NumJoysticks();
        static int lastN = -1;

        if (sRescan || n != lastN)
            rescan();
        lastN = n;
        sRescan = 0;
    }
    memset(raw, 0, sizeof(raw));
    for (k = 0; k < sSrcN; k++)
    {
        if (sSrc[k].slot < PADS)
        {
            raw[sSrc[k].slot].stock |= sSrc[k].stock;
            read_src(&sSrc[k], &raw[sSrc[k].slot]);
        }
    }
    EnterCriticalSection(&sLock);
    for (i = 0; i < PADS; i++)
    {
        sPads[i].raw = raw[i];
        build_state(&raw[i], &sPads[i].state);
        if (sCaptured)
            memset(&sPads[i].state, 0, sizeof(sPads[i].state));
    }
    LeaveCriticalSection(&sLock);
}

void xbox_maple_poll(void)
{
    /* the frame hook (pvr_arm.c) calls arm_poll, which reads the pads */
}

void xbox_maple_rumble_pump(void)
{
}

void *maple_dev_status(maple_device_t *dev)
{
    Pad *p;

    if (dev == NULL || dev->unit != 0 || dev->port < 0 || dev->port >= PADS)
        return NULL;
    p = &sPads[dev->port];
    if (!p->present)
        return NULL;
    return &p->state;
}

/* the menu's own reading (xbox_menu.c), and all buttons while it holds the input */
int xbox_pad_buttons(int port)
{
    Pad *p;
    const Raw *r;
    int b = 0;

    if (port < 0 || port >= PADS)
        return -1;
    p = &sPads[port];
    if (!p->present)
        return -1;
    r = &p->raw;
    if (r->a) b |= XPAD_A;
    if (r->b) b |= XPAD_B;
    if (r->x) b |= XPAD_X;
    if (r->y) b |= XPAD_Y;
    if (r->l1) b |= XPAD_BLACK;
    if (r->r1) b |= XPAD_WHITE;
    if (r->l2) b |= XPAD_LT;
    if (r->r2) b |= XPAD_RT;
    if (r->start) b |= XPAD_START;
    if (r->select) b |= XPAD_BACK;
    if (r->du || r->ly < -16384) b |= XPAD_UP;
    if (r->dd || r->ly > 16384) b |= XPAD_DOWN;
    if (r->dl || r->lx < -16384) b |= XPAD_LEFT;
    if (r->dr || r->lx > 16384) b |= XPAD_RIGHT;
    if (r->dd) b |= XPAD_DPAD_DOWN;
    if (r->du) b |= XPAD_DPAD_UP;
    if (r->dl) b |= XPAD_DPAD_LEFT;
    if (r->dr) b |= XPAD_DPAD_RIGHT;
    return b;
}

void xbox_pad_capture(int on)
{
    sCaptured = on;
}

/* ================================================================ rumble */

int purupuru_rumble(maple_device_t *dev, const purupuru_effect_t *effect)
{
    (void)effect;
    if (dev == NULL || dev->unit != 1 || dev->port < 0 || dev->port >= PADS)
        return MAPLE_EINVALID;
    return MAPLE_EOK;      /* the console has no rumble motors to drive */
}

int purupuru_rumble_raw(maple_device_t *dev, uint32_t effect)
{
    purupuru_effect_t e;

    e.raw = effect;
    return purupuru_rumble(dev, &e);
}
