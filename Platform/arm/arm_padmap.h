/* arm_padmap.h -- buttons.txt for the console build (included by kos_maple_arm.c).
 *
 * Which pad button is which N64 button comes from buttons.txt (made by the AGSP Game Tool's Controls tab and put
 * next to the game when it converts), or from the built-in layout (padmap_default.inc: the same text).
 *
 * buttons.txt has a section per kind of pad:
 *   [console]  the console's own pad (ShanWan joystick): numbered buttons j0.., the hat hu hd hl hr
 *   [ps4]      PlayStation pads: numbered buttons (j0..), plus lt rt, lsu.. rsu..
 *   [pad]      any other pad (Xbox, Switch Pro ...): a b x y lb rb lt rt back start ls rs du dd dl dr lsu lsd lsl lsr rsu rsd rsl rsr
 * and lines   name = source source ...   (a source "j7+hu" is a chord: both held; "none" = nothing) for the N64 buttons
 * a b z l r start cu cd cl cr, and   stick = left|right|hat|none   (flies the Arwing). */
#include <ctype.h>
#include <stdlib.h>
#include <stdarg.h>

#define MAXTOK 4                    /* buttons in one chord */
#define MAXSRCS 10                  /* sources for one N64 button */

enum { K_CONSOLE = 0, K_PS4 = 1, K_PAD = 2 };
enum { ST_LEFT, ST_RIGHT, ST_HAT, ST_NONE };

static void pm_log(const char *fmt, ...)
{
    char line[200];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    arm_log_write(line);
}

typedef struct { char tok[MAXTOK][8]; int n; } Chord;
typedef struct { Chord c[MAXSRCS]; int n; } SrcList;
typedef struct { int stick, stick2; SrcList act[16]; } Map;

enum { PM_A = 1, PM_B = 2, PM_Z = 4, PM_L = 8, PM_R = 16, PM_START = 32, PM_CU = 64, PM_CD = 128, PM_CL = 256, PM_CR = 512 };
static const struct { const char *name; unsigned mask; } sActs[] = {
    {"a", PM_A}, {"b", PM_B}, {"z", PM_Z}, {"l", PM_L}, {"r", PM_R}, {"start", PM_START},
    {"cu", PM_CU}, {"cd", PM_CD}, {"cl", PM_CL}, {"cr", PM_CR},
};
#define NACT ((int)(sizeof(sActs) / sizeof(sActs[0])))
static Map sMap[3];
static int sMapsLoaded;

#include "padmap_default.inc"

static const char *const sSecName[3] = { "console", "ps4", "pad" };

static int stick_mode(const char *v) {
    if (!strcmp(v, "right")) return ST_RIGHT;
    if (!strcmp(v, "hat")) return ST_HAT;
    if (!strcmp(v, "none")) return ST_NONE;
    return ST_LEFT;
}

static void parse_sources(SrcList *l, char *val) {
    char *w;
    l->n = 0;
    for (w = strtok(val, " \t"); w && l->n < MAXSRCS; w = strtok(NULL, " \t")) {
        Chord *c = &l->c[l->n];
        char *p = w, *q;
        c->n = 0;
        if (!strcmp(w, "none")) continue;
        while (p && *p && c->n < MAXTOK) {
            q = strchr(p, '+');
            if (q) *q = 0;
            snprintf(c->tok[c->n++], sizeof(c->tok[0]), "%s", p);
            p = q ? q + 1 : NULL;
        }
        if (c->n) l->n++;
    }
}

static void parse_text(const char *text) {
    char line[200];
    int sec = -1;
    const char *p = text;
    while (*p) {
        size_t n = strcspn(p, "\n");
        char *h, *eq;
        if (n >= sizeof(line)) n = sizeof(line) - 1;
        memcpy(line, p, n); line[n] = 0;
        p += strcspn(p, "\n"); if (*p) p++;
        if ((h = strchr(line, '#')) != NULL) *h = 0;
        for (h = line; *h == ' ' || *h == '\t' || *h == '\r'; ) h++;
        if (*h == '[') {
            int i; sec = -1;
            for (i = 0; i < 3; i++) if (!strncmp(h + 1, sSecName[i], strlen(sSecName[i]))) sec = i;
            continue;
        }
        if (sec < 0 || !(eq = strchr(h, '='))) continue;
        {
            char key[24], *v = eq + 1, *e;
            int i;
            *eq = 0;
            for (e = eq; e > h && (e[-1] == ' ' || e[-1] == '\t'); ) e--;
            *e = 0;
            snprintf(key, sizeof(key), "%s", h);
            for (i = 0; key[i]; i++) key[i] = (char)tolower((unsigned char)key[i]);
            for (e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'); ) e--;
            *e = 0;
            while (*v == ' ' || *v == '\t') v++;
            if (!strcmp(key, "stick")) sMap[sec].stick = stick_mode(v);
            else if (!strcmp(key, "stick2")) sMap[sec].stick2 = stick_mode(v);
            else for (i = 0; i < NACT; i++) if (!strcmp(key, sActs[i].name)) parse_sources(&sMap[sec].act[i], v);
        }
    }
}

static void load_maps(void) {
    FILE *f;
    int i;
    sMapsLoaded = 1;
    memset(sMap, 0, sizeof(sMap));
    for (i = 0; i < 3; i++) { sMap[i].stick = ST_LEFT; sMap[i].stick2 = (i == K_CONSOLE) ? ST_NONE : ST_RIGHT; }
    parse_text(sDefaultText);            /* the built-in layout; a buttons.txt then replaces whatever it lists */
    f = fopen("buttons.txt", "r");
    if (f) {
        static char buf[8192];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = 0;
        {   /* a section that buttons.txt has replaces the built-in one whole */
            int s;
            for (s = 0; s < 3; s++) {
                char tag[16];
                snprintf(tag, sizeof(tag), "[%s]", sSecName[s]);
                if (strstr(buf, tag)) memset(&sMap[s], 0, sizeof(Map)), sMap[s].stick = ST_LEFT, sMap[s].stick2 = (s == K_CONSOLE) ? ST_NONE : ST_RIGHT;
            }
        }
        parse_text(buf);
        pm_log("pad: buttons.txt loaded (%d bytes)\n", (int)n);
    } else {
        pm_log("pad: no buttons.txt, built-in layout\n");
    }
}


static int raw_axis(const Src *s, int i) {
    return (s->js && i < SDL_JoystickNumAxes(s->js)) ? SDL_JoystickGetAxis(s->js, i) : 0;
}

/* the left / right stick of a pad, -32768..32767 */
static void stick_xy(const Src *s, int right, int *x, int *y) {
    if (s->gc) {
        *x = SDL_GameControllerGetAxis(s->gc, right ? SDL_CONTROLLER_AXIS_RIGHTX : SDL_CONTROLLER_AXIS_LEFTX);
        *y = SDL_GameControllerGetAxis(s->gc, right ? SDL_CONTROLLER_AXIS_RIGHTY : SDL_CONTROLLER_AXIS_LEFTY);
    } else if (!right) {
        *x = raw_axis(s, 0); *y = raw_axis(s, 1);
    } else if (s->js && SDL_JoystickNumAxes(s->js) >= 6) {       /* PlayStation order: X Y Z(right X) Rx(L2) Ry(R2) Rz(right Y) */
        *x = raw_axis(s, 2); *y = raw_axis(s, 5);
    } else {
        *x = raw_axis(s, 2); *y = raw_axis(s, 3);
    }
}

static int hat_bits(const Src *s) { return (s->js && SDL_JoystickNumHats(s->js) > 0) ? SDL_JoystickGetHat(s->js, 0) : 0; }

/* is one named button of this pad held? */
static int tok_down(const Src *s, const char *t) {
    static const struct { const char *n; int gcb; int rawb; } B[] = {
        {"a", SDL_CONTROLLER_BUTTON_A, 0}, {"b", SDL_CONTROLLER_BUTTON_B, 1}, {"x", SDL_CONTROLLER_BUTTON_X, 2}, {"y", SDL_CONTROLLER_BUTTON_Y, 3},
        {"lb", SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 4}, {"rb", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 5},
        {"back", SDL_CONTROLLER_BUTTON_BACK, 6}, {"start", SDL_CONTROLLER_BUTTON_START, 7},
        {"ls", SDL_CONTROLLER_BUTTON_LEFTSTICK, 9}, {"rs", SDL_CONTROLLER_BUTTON_RIGHTSTICK, 10},
        {"du", SDL_CONTROLLER_BUTTON_DPAD_UP, -1}, {"dd", SDL_CONTROLLER_BUTTON_DPAD_DOWN, -1},
        {"dl", SDL_CONTROLLER_BUTTON_DPAD_LEFT, -1}, {"dr", SDL_CONTROLLER_BUTTON_DPAD_RIGHT, -1},
    };
    int i, x, y;
    if (t[0] == 'j' && isdigit((unsigned char)t[1])) {
        int n = atoi(t + 1);
        return s->js && n < SDL_JoystickNumButtons(s->js) && SDL_JoystickGetButton(s->js, n);
    }
    if (!strcmp(t, "hu")) return (hat_bits(s) & SDL_HAT_UP) != 0;
    if (!strcmp(t, "hd")) return (hat_bits(s) & SDL_HAT_DOWN) != 0;
    if (!strcmp(t, "hl")) return (hat_bits(s) & SDL_HAT_LEFT) != 0;
    if (!strcmp(t, "hr")) return (hat_bits(s) & SDL_HAT_RIGHT) != 0;
    if (!strcmp(t, "lt")) return (s->gc ? SDL_GameControllerGetAxis(s->gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT) : (s->js && SDL_JoystickNumAxes(s->js) >= 5 ? raw_axis(s, 3) : -32768)) > 8000;
    if (!strcmp(t, "rt")) return (s->gc ? SDL_GameControllerGetAxis(s->gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) : (s->js && SDL_JoystickNumAxes(s->js) >= 5 ? raw_axis(s, 4) : -32768)) > 8000;
    if ((t[0] == 'l' || t[0] == 'r') && t[1] == 's' && t[2] && !t[3]) {      /* lsu lsd lsl lsr rsu rsd rsl rsr */
        stick_xy(s, t[0] == 'r', &x, &y);
        switch (t[2]) {
            case 'u': return y < -16000;
            case 'd': return y > 16000;
            case 'l': return x < -16000;
            case 'r': return x > 16000;
        }
        return 0;
    }
    for (i = 0; i < (int)(sizeof(B) / sizeof(B[0])); i++) {
        if (strcmp(t, B[i].n)) continue;
        if (s->gc) return SDL_GameControllerGetButton(s->gc, (SDL_GameControllerButton)B[i].gcb) != 0;
        if (B[i].rawb >= 0) return s->js && B[i].rawb < SDL_JoystickNumButtons(s->js) && SDL_JoystickGetButton(s->js, B[i].rawb);
        if (!strcmp(t, "du")) return (hat_bits(s) & SDL_HAT_UP) != 0;
        if (!strcmp(t, "dd")) return (hat_bits(s) & SDL_HAT_DOWN) != 0;
        if (!strcmp(t, "dl")) return (hat_bits(s) & SDL_HAT_LEFT) != 0;
        return (hat_bits(s) & SDL_HAT_RIGHT) != 0;
    }
    return 0;
}

static int list_down(const Src *s, const SrcList *l) {
    int i, k;
    for (i = 0; i < l->n; i++) {
        int all = 1;
        for (k = 0; k < l->c[i].n; k++) if (!tok_down(s, l->c[i].tok[k])) { all = 0; break; }
        if (all) return 1;
    }
    return 0;
}

static void src_stick(const Src *s, int mode, int *x, int *y) {
    *x = *y = 0;
    if (mode == ST_NONE) return;
    if (mode == ST_HAT) {
        int h = hat_bits(s);
        *x = (h & SDL_HAT_RIGHT) ? 32767 : (h & SDL_HAT_LEFT) ? -32767 : 0;
        *y = (h & SDL_HAT_DOWN) ? 32767 : (h & SDL_HAT_UP) ? -32767 : 0;
        if (!*x && !*y) { *x = raw_axis(s, 0); *y = raw_axis(s, 1); }       /* a stick that is an axis pair, not a hat */
        return;
    }
    stick_xy(s, mode == ST_RIGHT, x, y);
}


/* debug: log the first buttons pressed on each pad (numbers as buttons.txt calls them) */
static void log_presses(Src *s)
{
    static int budget = 120;
    uint32_t now = 0;
    int i, nb;

    if (!s->js || budget <= 0)
        return;
    nb = SDL_JoystickNumButtons(s->js);
    for (i = 0; i < nb && i < 32; i++)
        if (SDL_JoystickGetButton(s->js, i))
            now |= 1u << i;
    for (i = 0; i < nb && i < 32; i++)
        if (((now ^ s->prev) >> i) & 1)
        {
            pm_log("pad: #%d button j%d %s\n", s->idx, i, ((now >> i) & 1) ? "down" : "up");
            budget--;
        }
    s->prev = now;
}
