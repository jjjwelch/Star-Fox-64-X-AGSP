/* testsdl.c -- stands in for SDL's video half in the test build (tools/arm/test/link_test.py): an off-screen Mesa context, run under
 * qemu-arm in a game folder. What it does is set in the environment:
 *   SB_SHOT="every:from:to"  saves what is on the "screen" at those swaps as SB_SHOTDIR/fNNNNN.ppm    SB_SW, SB_SH  the screen's size
 *   SB_FRAMES=n              leaves after n swaps; SB_QUIT=n: Home is held then (the game's own way out)
 *   SB_LEVEL=n  SB_PHASE=n  SB_STATE=n   once the title would come, that level (LevelId) or game state (3 menu, 4 map, 8 ending) instead
 *   SB_CP="ground,progress,index"   ... from there on, as at a checkpoint    SB_CFG="invincible=1,widescreen=0"   options of the game's own menu
 *   SB_AT="n field value"           (testgame.c)
 *   SB_PAD=file              made-up pads: lines "from to pad buttons(hex, 1 << SDL_CONTROLLER_BUTTON_x) leftx lefty rightx righty"
 *   SB_HEAT=1 (2: also straight on the screen)  every pixel drawn adds 1/255 of white: the picture is the number of times each was shaded
 *   SB_PROF=n                from swap n on, where the CPU is, every millisecond of its time: prof.txt (address count, 16-byte blocks) */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <dlfcn.h>
#include "arm.h"
#define E(n) ((__typeof__(n)*)eglsym(#n))
static void* eglsym(const char* n) { static void* h; if (!h) h = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL); void* f = h ? dlsym(h, n) : 0; if (!f) { fprintf(stderr, "no %s: %s\n", n, dlerror()); abort(); } return f; }
static EGLDisplay d; static EGLSurface s; static EGLContext c; static int W = 640, H = 480;
int gTestSwaps;
static int env(const char* n, int def) { const char* p = getenv(n); return p ? (int)strtol(p, 0, 0) : def; }
int TS_InitSubSystem(Uint32 f) { return SDL_InitSubSystem(f & ~(SDL_INIT_VIDEO)); } int TS_Init(Uint32 f) { return SDL_Init((f & ~(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER)) | SDL_INIT_EVENTS); }
int TS_GetDesktopDisplayMode(int i, SDL_DisplayMode* m) { memset(m, 0, sizeof *m); m->w = env("SB_SW", 640); m->h = env("SB_SH", 480); m->refresh_rate = 60; return 0; }
int TS_GL_GetAttribute(SDL_GLattr a, int* v) { *v = 0; return 0; }
int TS_GL_LoadLibrary(const char* p) { return 0; }
int TS_GL_SetAttribute(SDL_GLattr a, int v) { return 0; } void TS_GL_ResetAttributes(void) {}
SDL_Window* TS_CreateWindow(const char* t, int x, int y, int w, int h, Uint32 f) {
    W = env("SB_SW", 640); H = env("SB_SH", 480);
    PFNEGLGETPLATFORMDISPLAYEXTPROC gp = (PFNEGLGETPLATFORMDISPLAYEXTPROC)E(eglGetProcAddress)("eglGetPlatformDisplayEXT");
    d = gp(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, 0);
    if (!E(eglInitialize)(d, 0, 0)) { fprintf(stderr, "egl init %x\n", E(eglGetError)()); return 0; }
    E(eglBindAPI)(EGL_OPENGL_ES_API); return (SDL_Window*)1; }
SDL_GLContext TS_GL_CreateContext(SDL_Window* w) {
    EGLint n, ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, a[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE }, pa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
    EGLConfig g; if (!E(eglChooseConfig)(d, a, &g, 1, &n) || !n) { fprintf(stderr, "no config\n"); return 0; }
    s = E(eglCreatePbufferSurface)(d, g, pa); c = E(eglCreateContext)(d, g, 0, ca);
    if (!E(eglMakeCurrent)(d, s, s, c)) { fprintf(stderr, "make current %x\n", E(eglGetError)()); return 0; } return c; }
int TS_GL_MakeCurrent(SDL_Window* w, SDL_GLContext x) { E(eglBindAPI)(EGL_OPENGL_ES_API); if (!E(eglMakeCurrent)(d, x ? s : EGL_NO_SURFACE, x ? s : EGL_NO_SURFACE, x ? c : EGL_NO_CONTEXT)) fprintf(stderr, "make current %x\n", E(eglGetError)()); return 0; }
void TS_GL_DeleteContext(SDL_GLContext x) {} void TS_DestroyWindow(SDL_Window* w) {}
void TS_GL_GetDrawableSize(SDL_Window* w, int* a, int* b) { *a = W; *b = H; } void TS_GetWindowSize(SDL_Window* w, int* a, int* b) { *a = W; *b = H; }
int TS_GL_SetSwapInterval(int i) { return 0; } int TS_GL_GetSwapInterval(void) { return 1; } int TS_ShowCursor(int i) { return 0; }
const char* TS_GetCurrentVideoDriver(void) { return "test"; }
SDL_bool TS_GetWindowWMInfo(SDL_Window* w, void* i) { return SDL_FALSE; } SDL_GLContext TS_GL_GetCurrentContext(void) { return (SDL_GLContext)1; }
/* the pads */
static struct { int a, b, p; unsigned m; int x[4]; } vl[256]; static int vn = -1, vpads; static unsigned vm; static int vx[4];
static void vpad(int pad) {
    if (vn < 0) { const char* p = getenv("SB_PAD"); FILE* f = p ? fopen(p, "r") : 0; vn = 0;
        while (f && vn < 256 && fscanf(f, "%d %d %d %x %d %d %d %d", &vl[vn].a, &vl[vn].b, &vl[vn].p, &vl[vn].m, &vl[vn].x[0], &vl[vn].x[1], &vl[vn].x[2], &vl[vn].x[3]) == 8) { if (vl[vn].p >= vpads) vpads = vl[vn].p + 1; vn++; }
        if (f) fclose(f); vpads = env("SB_PADS", vpads); if (!vpads) vpads = 1; }
    vm = 0; memset(vx, 0, sizeof vx);
    for (int i = 0; i < vn; i++) if (vl[i].p == pad && gTestSwaps >= vl[i].a && gTestSwaps < vl[i].b) { vm |= vl[i].m; for (int k = 0; k < 4; k++) if (vl[i].x[k]) vx[k] = vl[i].x[k]; } }
Uint32 TS_WasInit(Uint32 f) { return f; }
int TS_NumJoysticks(void) { vpad(0); return vpads; }
const char* TS_JoystickNameForIndex(int i) { return i < env("SB_STOCK", 0) ? "ShanWan Twin USB Joystick" : "test pad"; }
Uint16 TS_JoystickGetDeviceVendor(int i) { return i < env("SB_STOCK", 0) ? 0x20bc : 1; } Uint16 TS_JoystickGetDeviceProduct(int i) { return 1; }
SDL_bool TS_IsGameController(int i) { return SDL_TRUE; }
SDL_GameController* TS_GameControllerOpen(int i) { return (SDL_GameController*)(intptr_t)(i + 1); }
void TS_GameControllerClose(SDL_GameController* g) {} void TS_JoystickClose(SDL_Joystick* g) {} void TS_JoystickUpdate(void) {}
SDL_Joystick* TS_GameControllerGetJoystick(SDL_GameController* g) { return (SDL_Joystick*)g; }
SDL_Joystick* TS_JoystickOpen(int i) { return (SDL_Joystick*)(intptr_t)(i + 1); }
SDL_JoystickID TS_JoystickInstanceID(SDL_Joystick* j) { return (int)(intptr_t)j; }
int TS_JoystickNumButtons(SDL_Joystick* j) { return 21; } int TS_JoystickNumHats(SDL_Joystick* j) { return 0; } int TS_JoystickNumAxes(SDL_Joystick* j) { return 6; }
Uint8 TS_JoystickGetButton(SDL_Joystick* j, int b) { vpad((int)(intptr_t)j - 1); return vm >> b & 1; }
Uint8 TS_JoystickGetHat(SDL_Joystick* j, int h) { return 0; }
Sint16 TS_GameControllerGetAxis(SDL_GameController* g, SDL_GameControllerAxis a) { vpad((int)(intptr_t)g - 1); return a < 4 ? vx[a] * 327 : a == 4 && (vm >> 30 & 1) ? 32767 : a == 5 && (vm >> 31) ? 32767 : 0; }
Sint16 TS_JoystickGetAxis(SDL_Joystick* j, int a) { return a < 4 ? TS_GameControllerGetAxis((SDL_GameController*)j, a) : 0; }
Uint8 TS_GameControllerGetButton(SDL_GameController* g, SDL_GameControllerButton b) { vpad((int)(intptr_t)g - 1); return b < 21 && vm >> b & 1; }
char* TS_GameControllerMapping(SDL_GameController* g) { return 0; }
int TS_JoystickRumble(SDL_Joystick* j, Uint16 a, Uint16 b, Uint32 ms) { return 0; }
/* frames that are not saved are not drawn (the draw calls return at once), unless SB_DRAWALL=1, or from swap SB_DRAWFROM on */
static int every, from, to = 1 << 30, ini, last, heat; static const char* dir;
static void setup(void) { if (ini) return; ini = 1; const char* e = getenv("SB_SHOT"); if (e) sscanf(e, "%d:%d:%d", &every, &from, &to); dir = getenv("SB_SHOTDIR"); if (!dir) dir = "."; last = env("SB_FRAMES", 0); heat = env("SB_HEAT", 0); }
int gTestDraw(void) { static int all = -1; static int df; if (all < 0) { setup(); all = getenv("SB_DRAWALL") != 0; df = env("SB_DRAWFROM", 1 << 30); } if (gTestSwaps >= df) return 1; return all || (every && gTestSwaps >= from && gTestSwaps <= to && (gTestSwaps - from) % every == 0); }
static long nCalls, nVerts, nPrg, nTex, nUp, nBuf;
static void (*rDA)(GLenum, GLint, GLsizei); static void (*rDE)(GLenum, GLsizei, GLenum, const void*); static void (*rCl)(GLbitfield); static void (*rUse)(GLuint); static void (*rBT)(GLenum, GLuint);
static void (*rSS)(GLuint, GLsizei, const GLchar* const*, const GLint*); static void (*rEn)(GLenum); static void (*rDi)(GLenum); static void (*rBF)(GLenum, GLenum); static void (*rFB)(GLenum, GLuint); static void (*rCC)(GLfloat, GLfloat, GLfloat, GLfloat);
static void (*rTI)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*); static void (*rBD)(GLenum, GLsizeiptr, const void*, GLenum); static GLenum (*rCS)(GLuint, GLenum);
static GLuint fb; static int isFrag[4096]; static int blitting; GLuint gTestBlit;
static void pre(void) { if (heat) { if (fb || heat == 2) { rEn(GL_BLEND); rBF(GL_ONE, GL_ONE); } else { rDi(GL_BLEND); } } }
static void wDA(GLenum a, GLint b, GLsizei n) { nCalls++; nVerts += n; if (gTestDraw()) { pre(); rDA(a, b, n); } }
static void wDE(GLenum a, GLsizei n, GLenum t, const void* p) { nCalls++; nVerts += n; if (gTestDraw()) { pre(); rDE(a, n, t, p); } }
static void wCl(GLbitfield m) { if (gTestDraw()) rCl(m); }
static void wUse(GLuint p) { nPrg++; rUse(p); } static void wBT(GLenum t, GLuint x) { nTex++; rBT(t, x); }
static void wEn(GLenum x) { if (!heat || x != GL_BLEND) rEn(x); } static void wDi(GLenum x) { if (!heat || x != GL_BLEND) rDi(x); } static void wBF(GLenum a, GLenum b) { if (!heat) rBF(a, b); }
static void wFB(GLenum t, GLuint f) { fb = f; rFB(t, f); } static void wCC(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { if (heat) r = g = b = 0; rCC(r, g, b, a); }
static void wTI(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum y, const void* p) { nUp++; rTI(t, l, i, w, h, b, f, y, p); }
static void wBD(GLenum t, GLsizeiptr n, const void* p, GLenum u) { nBuf += n; rBD(t, n, p, u); }
static GLuint (*rCrS)(GLenum); static GLuint wCrS(GLenum t) { GLuint x = rCrS(t); if (x < 4096) isFrag[x] = t == GL_FRAGMENT_SHADER; return x; }
static void wSS(GLuint x, GLsizei n, const GLchar* const* p, const GLint* l) {
    if (heat && x < 4096 && isFrag[x]) { int blit = 0, i; for (i = 0; i < n; i++) if (strstr(p[i], "vUV).rgb, 1.0)")) blit = 1;
        if (!blit) { static const char* q = "precision mediump float; void main() { gl_FragColor = vec4(1.0 / 255.0); }"; rSS(x, 1, &q, 0); return; } }
    rSS(x, n, p, l); }
#define WR(nm, r, w) if (!strcmp(n, nm)) { r = f; return w; }
void* TS_GL_GetProcAddress(const char* n) { setup(); void* f = (void*)E(eglGetProcAddress)(n);
    if (!rEn) rEn = (void*)E(eglGetProcAddress)("glEnable"); if (!rDi) rDi = (void*)E(eglGetProcAddress)("glDisable"); if (!rBF) rBF = (void*)E(eglGetProcAddress)("glBlendFunc");
    WR("glDrawArrays", rDA, wDA) WR("glDrawElements", rDE, wDE) WR("glClear", rCl, wCl) WR("glUseProgram", rUse, wUse) WR("glBindTexture", rBT, wBT) WR("glShaderSource", rSS, wSS) WR("glCreateShader", rCrS, wCrS)
    WR("glEnable", rEn, wEn) WR("glDisable", rDi, wDi) WR("glBlendFunc", rBF, wBF) WR("glBindFramebuffer", rFB, wFB) WR("glClearColor", rCC, wCC) WR("glTexImage2D", rTI, wTI) WR("glBufferData", rBD, wBD) return f; }
/* a profile of the thread that draws, by its CPU time */
static unsigned* hist; static uintptr_t lo; extern char __executable_start[], _end[]; static timer_t tm; static pthread_t me;
static void tick(int sig, siginfo_t* i, void* u) { uintptr_t pc = ((ucontext_t*)u)->uc_mcontext.arm_pc; if (pc >= lo && pc < (uintptr_t)_end) hist[(pc - lo) >> 4]++; else hist[0]++; }
static void prof(void) { static int at = -1; if (at < 0) at = env("SB_PROF", 0); if (!at || gTestSwaps != at) return;
    lo = (uintptr_t)__executable_start; hist = calloc(((uintptr_t)_end - lo) / 16 + 2, 4); me = pthread_self();
    struct sigaction sa = { 0 }; sa.sa_sigaction = tick; sa.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK; sigaction(SIGPROF, &sa, 0); struct itimerval v = { { 0, 1000 }, { 0, 1000 } }; setitimer(ITIMER_PROF, &v, 0); }
static void bye(void) { fprintf(stderr, "TEST: %d swaps; per swap: %.1f draws, %.0f vertices, %.1f programs, %.1f textures bound, %.2f textures made, %.1f KB sent\n", gTestSwaps, (double)nCalls / gTestSwaps, (double)nVerts / gTestSwaps, (double)nPrg / gTestSwaps, (double)nTex / gTestSwaps, (double)nUp / gTestSwaps, nBuf / 1024.0 / gTestSwaps);
    if (hist) { FILE* f = fopen("prof.txt", "w"); for (size_t i = 0; f && i <= ((uintptr_t)_end - lo) / 16; i++) if (hist[i]) fprintf(f, "%lx %u\n", (unsigned long)(i << 4), hist[i]); if (f) fclose(f); }
    _exit(0); }
extern void arm_window_loading(void) __attribute__((weak));
void TS_GL_SwapWindow(SDL_Window* w) {
    { static int loading; if (arm_window_loading && loading < 1) { loading++; return; } }      /* the LOADING picture, in both buffers, counts as one */
    if (gTestDraw() && every) { char p[600]; unsigned char* b = malloc(W * H * 4); static void (*rp)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*); if (!rp) rp = (void*)E(eglGetProcAddress)("glReadPixels");
        rp(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, b); snprintf(p, sizeof p, "%s/f%05d.ppm", dir, gTestSwaps); FILE* f = fopen(p, "wb"); fprintf(f, "P6 %d %d 255\n", W, H);
        for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(b + (y * W + x) * 4, 1, 3, f); fclose(f); free(b); }
    { extern volatile uint64_t arm_pad_guide_ms; static int hm = -1; if (hm < 0) hm = env("SB_HOME", 1 << 30); if (gTestSwaps >= hm) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); arm_pad_guide_ms = ts.tv_sec * 1000ull + ts.tv_nsec / 1000000; } }     /* Home held from then on */
    /* SB_PACE=n: a 60 Hz display on which every picture takes n of its beats */
    static int pace = -1; static double next; if (pace < 0) pace = env("SB_PACE", 0);
    if (pace) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double now = ts.tv_sec + ts.tv_nsec / 1e9; next += pace / 60.0; if (next < now) next = now; else { double w = next - now; ts.tv_sec = (time_t)w; ts.tv_nsec = (long)((w - (time_t)w) * 1e9); nanosleep(&ts, 0); } }
    /* SB_WORK=ms: the graphics chip takes that long for a picture, which then waits for the next beat of a 60 Hz display */
    static int work = -1; if (work < 0) work = env("SB_WORK", 0);
    if (work) { struct timespec ts = { 0, work * 1000000L }; nanosleep(&ts, 0); clock_gettime(CLOCK_MONOTONIC, &ts); long ns = 16666667 - (long)((ts.tv_sec * 1000000000ll + ts.tv_nsec) % 16666667); ts.tv_sec = 0; ts.tv_nsec = ns; nanosleep(&ts, 0); }
    gTestSwaps++; if (env("SB_STAT", 0) && gTestSwaps == env("SB_STAT", 0)) nCalls = nVerts = nPrg = nTex = nUp = nBuf = 0;
    prof(); if (last && gTestSwaps >= last) bye(); static int q = -1; if (q < 0) q = env("SB_QUIT", 0); if (q && gTestSwaps >= q) arm_exit_now(); }
void T_no_swap(SDL_Window* w) {}
