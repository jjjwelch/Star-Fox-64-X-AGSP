/* pvr_arm.c -- KallistiOS's PowerVR API on OpenGL ES 2 (Mali-400, KMS/DRM
 * through SDL), for the RK3036 console.
 *
 * This is pvr_xbox.c with its Direct3D 8 half replaced; the PVR half -- the
 * texture-memory allocator, pvr_txr_load*, the twiddle, the header compiler,
 * the register file, the polygon-header decode, the strip-to-triangle logic
 * and the translucent sort -- is the same code, so the game draws exactly
 * what it draws on the Xbox. Read the top of pvr_xbox.c for the rules.
 *
 * What differs:
 *  - The game's 640x480 picture is drawn into an off-screen RGBA FBO at
 *    "renderheight" lines (sf64.ini, default 480; 4:3 wide, or 16:9 with
 *    widescreen), and that is scaled to the window, with black bars, at the
 *    end of each frame.
 *  - Vertices are drawn in clip space (x*w, y*w, d*w, w = 1/z), so GL's
 *    perspective-correct interpolation gets the PVR's 1/w texturing.
 *  - Depth: the port's z (1/w; far backdrops ~3e-5, the 3D scene to ~0.1,
 *    2D layers from 1.0 up, the edge mask at 1e6) does not fit one 24-bit
 *    fixed-point range, so each triangle is put into one of three bands by
 *    its nearest vertex (far 0..0.1, scene 0.1..0.9, 2D 0.9..1.0), affine in
 *    z inside a band. The depth buffer is cleared to 0 and the test is
 *    GL_NEVER + the PVR's compare code (larger z = nearer, as on the PVR).
 *  - Textures are expanded to RGBA8888 on the CPU. A paletted texture is
 *    expanded with the palette as it is when its header is submitted and its
 *    cache key includes that palette's generation.
 *  - Palettes, fog, texture environments and the secondary accumulation
 *    buffer follow pvr_xbox.c, with the combiner written as a shader.
 */

#include "arm.h"
#include "xbox_xtl.h"
#define GL_GLES_PROTOTYPES 0
#include <GLES2/gl2.h>

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <unistd.h>

#include <kos/dbglog.h>
#include <dc/pvr.h>
#include <dc/video.h>
#include <dc/sq.h>

#include "pvr_texdecode.h"
#include "xbox_settings.h"

void xbox_maple_rumble_pump(void);
void xbox_maple_poll(void);

#define SCR_W 640
#define SCR_H 480

#define VRAM_SIZE   (8u * 1024u * 1024u)
#define VRAM_PAGE   4096u
#define VRAM_PAGES  (VRAM_SIZE / VRAM_PAGE)

#define MAX_VERTS   (64 * 1024)
#define MAX_STATES  16384
#define MAX_BATCHES 32768
#define TEX_SLOTS   4096
#define FREE_DELAY  3

#define ARGB(a, r, g, b) ((uint32_t)(((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))

/* the depth bands (see the top) */
#define Z_FAR_MAX   1.2e-4f
#define Z_SCENE_MAX 0.3f
#define Z_2D_MAX    16384.0f   /* the 2D paint-order z counts up per rectangle (the starfield alone is up to 1000), so it must not clamp */

enum { ADDR_WRAP = 0, ADDR_MIRROR = 1, ADDR_CLAMP = 2 };

typedef struct XbVert
{
    float x, y, z, w;               /* clip space */
    uint32_t diffuse;               /* 0xAARRGGBB */
    uint32_t specular;              /* offset colour; alpha = fog density */
    float u, v;
} XbVert;

typedef struct XbState
{
    uint8_t list;
    uint8_t blend_src, blend_dst;
    uint8_t src_sel, dst_sel;
    uint8_t depth_cmp, depth_write;
    uint8_t cull;
    uint8_t use_alpha;
    uint8_t textured;
    uint8_t env;
    uint8_t ignore_tex_alpha;
    uint8_t filter;
    uint8_t addr_u, addr_v;
    uint8_t offset;
    uint8_t gouraud;
    uint8_t linear;                 /* texture takes render-target (RTT/secondary) coordinates */
    uint8_t fog;
    uint8_t pad[1];
    uint32_t fog_color;
    float tex_w, tex_h;
    uint32_t tex;                   /* GL texture name */
    uint32_t pad2;
} XbState;

typedef struct XbBatch
{
    uint32_t state;
    uint32_t first;
    uint32_t count;
} XbBatch;

typedef struct XbTri
{
    float key;
    uint32_t order;
    uint32_t state;
    uint32_t first;
} XbTri;

/* ============================================================ globals */

static int sInited;
static uint32_t sFrame;

static int sWinW = SCR_W, sWinH = SCR_H;    /* the window */
static int sFboW, sFboH;                    /* the scene FBO */
static int sRenderLines = 360;
static float sDispScaleX = 1.0f, sDispScaleY = 1.0f, sDispOffX = 0.0f, sDispOffY = 0.0f;
static int sDisp16x9;
static int sWsActive;
static int sAutosort = 1;
static int sCullSwap, sFilterForce = -1;

/* this scene's: the FBO's, or 1, 0, 0 for a scene drawn to a texture */
static float sXfScaleX = 1.0f, sXfScaleY = 1.0f, sXfOffX = 0.0f, sXfOffY = 0.0f;

static uint8_t *sVram;
static uint32_t sPageGen[VRAM_PAGES];
static uint32_t sGenCounter = 1;
static CRITICAL_SECTION sVramLock;

static uint32_t sPal[1024];
static uint32_t sPalBankGen[64];
static int sPalFmt = PVR_PAL_ARGB1555;
static uint32_t sPtAlphaRef = 0xFF;
static uint32_t sTxrStride;
static float sBgR, sBgG, sBgB;
static float sZClip = 0.0001f;
static uint32_t sFogVertexColor;
static uint32_t sFogTableColor, sFogDensity, sObjectClip, sScalerCfg;
static int sVideoEnabled = 1;

int xbox_pvr_tr_sorted = 0;

static XbVert *sVerts;
static uint32_t sVertCount;
static XbState *sStates;
static uint32_t sStateCount;
static XbBatch *sBatches[3];
static uint32_t sBatchCount[3];
static XbTri *sTris;
static uint32_t sTriCount;
static int sCurList = -1;
static uint32_t sCurState = 0xFFFFFFFF;
static int sHaveHeader;
static pvr_vertex_t sStrip[2];
static int sStripLen;
static int sSceneOpen;
static uint32_t sDropped;
static int sUsesSecondary;

/* render to texture */
static void *sRttAddr;
static GLuint sRttTex, sRttFbo, sRttDepth;
static uint32_t sRttW, sRttH;
static int sSceneToTexture;

/* the scene FBO and the secondary accumulation buffer */
static GLuint sSceneTex, sSceneFbo, sSceneDepth;
static GLuint sSecTex, sSecFbo;
static int sDepth24;

/* ================================================================== GL */

#define GLFUNCS \
    F(GLuint, CreateShader, (GLenum)) F(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) \
    F(void, CompileShader, (GLuint)) F(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    F(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) F(GLuint, CreateProgram, (void)) \
    F(void, AttachShader, (GLuint, GLuint)) F(void, BindAttribLocation, (GLuint, GLuint, const char *)) \
    F(void, LinkProgram, (GLuint)) F(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    F(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) F(void, UseProgram, (GLuint)) \
    F(GLint, GetUniformLocation, (GLuint, const char *)) F(void, Uniform1i, (GLint, GLint)) \
    F(void, Uniform1f, (GLint, GLfloat)) F(void, Uniform3f, (GLint, GLfloat, GLfloat, GLfloat)) \
    F(void, EnableVertexAttribArray, (GLuint)) F(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    F(void, DrawArrays, (GLenum, GLint, GLsizei)) F(void, GenTextures, (GLsizei, GLuint *)) \
    F(void, BindTexture, (GLenum, GLuint)) F(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    F(void, TexParameteri, (GLenum, GLenum, GLint)) F(void, DeleteTextures, (GLsizei, const GLuint *)) \
    F(void, GenFramebuffers, (GLsizei, GLuint *)) F(void, BindFramebuffer, (GLenum, GLuint)) \
    F(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    F(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) F(GLenum, CheckFramebufferStatus, (GLenum)) \
    F(void, DeleteFramebuffers, (GLsizei, const GLuint *)) F(void, GenRenderbuffers, (GLsizei, GLuint *)) \
    F(void, BindRenderbuffer, (GLenum, GLuint)) F(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    F(void, DeleteRenderbuffers, (GLsizei, const GLuint *)) F(void, Enable, (GLenum)) F(void, Disable, (GLenum)) \
    F(void, BlendFunc, (GLenum, GLenum)) F(void, DepthFunc, (GLenum)) F(void, DepthMask, (GLboolean)) \
    F(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) F(void, CullFace, (GLenum)) \
    F(void, FrontFace, (GLenum)) F(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) F(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    F(void, Clear, (GLbitfield)) F(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    F(void, ClearDepthf, (GLfloat)) F(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    F(const GLubyte *, GetString, (GLenum)) F(GLenum, GetError, (void)) F(void, PixelStorei, (GLenum, GLint)) \
    F(void, ActiveTexture, (GLenum)) F(void, GetIntegerv, (GLenum, GLint *)) F(void, Flush, (void))

#define F(r, n, a) static r (*gl##n) a;
GLFUNCS
#undef F

static int gl_load(void)
{
#define F(r, n, a) if ((gl##n = (r (*) a)arm_gl_proc("gl" #n)) == NULL) \
    { dbglog(DBG_CRITICAL, "gl: missing gl" #n "\n"); return -1; }
    GLFUNCS
#undef F
    return 0;
}


/* ====================================================== deferred release
 * A texture replaced while this frame's batches still name it is deleted
 * FREE_DELAY frames later. */

typedef struct Deferred { GLuint tex; uint32_t frame; } Deferred;
static Deferred *sDeferred;
static uint32_t sDeferredCount, sDeferredMax;

static void defer_release_tex(GLuint t)
{
    if (t == 0)
        return;
    if (sDeferredCount == sDeferredMax)
    {
        uint32_t n = sDeferredMax ? sDeferredMax * 2 : 1024;
        Deferred *d = (Deferred *)realloc(sDeferred, n * sizeof(*d));

        if (d == NULL)
            return;
        sDeferred = d;
        sDeferredMax = n;
    }
    sDeferred[sDeferredCount].tex = t;
    sDeferred[sDeferredCount].frame = sFrame;
    sDeferredCount++;
}

static void run_deferred(void)
{
    uint32_t i, kept = 0;

    for (i = 0; i < sDeferredCount; i++)
    {
        if (sFrame - sDeferred[i].frame >= FREE_DELAY)
            glDeleteTextures(1, &sDeferred[i].tex);
        else
            sDeferred[kept++] = sDeferred[i];
    }
    sDeferredCount = kept;
}

/* ===================================================== texture memory */

/* A first-fit allocator over the 8 MB, 32-byte aligned as KOS's is. Its
 * bookkeeping lives outside the memory it manages: the game may write any
 * byte of what it is given. */
typedef struct VBlock
{
    uint32_t off, size;
    int used;
} VBlock;
static VBlock *sBlocks;
static uint32_t sBlockCount, sBlockMax;

static void vram_init_alloc(void)
{
    sBlockMax = 1024;
    sBlocks = (VBlock *)malloc(sBlockMax * sizeof(VBlock));
    sBlocks[0].off = 0;
    sBlocks[0].size = VRAM_SIZE;
    sBlocks[0].used = 0;
    sBlockCount = 1;
}

static int vram_grow(void)
{
    uint32_t n = sBlockMax * 2;
    VBlock *b = (VBlock *)realloc(sBlocks, n * sizeof(VBlock));

    if (b == NULL)
        return -1;
    sBlocks = b;
    sBlockMax = n;
    return 0;
}

static void vram_dirty(uint32_t off, uint32_t n)
{
    uint32_t p, last;

    if (n == 0 || off >= VRAM_SIZE)
        return;
    if (off + n > VRAM_SIZE)
        n = VRAM_SIZE - off;
    last = (off + n - 1) / VRAM_PAGE;
    sGenCounter++;
    for (p = off / VRAM_PAGE; p <= last; p++)
        sPageGen[p] = sGenCounter;
}

static uint32_t vram_gen(uint32_t off, uint32_t n)
{
    uint32_t p, last, g = 0;

    if (n == 0 || off >= VRAM_SIZE)
        return 0;
    if (off + n > VRAM_SIZE)
        n = VRAM_SIZE - off;
    last = (off + n - 1) / VRAM_PAGE;
    for (p = off / VRAM_PAGE; p <= last; p++)
        if (sPageGen[p] > g)
            g = sPageGen[p];
    return g;
}

static int vram_owns(const void *p)
{
    return sVram != NULL && (const uint8_t *)p >= sVram && (const uint8_t *)p < sVram + VRAM_SIZE;
}

pvr_ptr_t pvr_mem_malloc(size_t size)
{
    uint32_t i, want;
    pvr_ptr_t rv = NULL;

    if (!sInited || size == 0)
        return NULL;
    want = (uint32_t)((size + 31) & ~(size_t)31);
    EnterCriticalSection(&sVramLock);
    for (i = 0; i < sBlockCount; i++)
    {
        VBlock *b = &sBlocks[i];

        if (b->used || b->size < want)
            continue;
        if (b->size > want)
        {
            if (sBlockCount == sBlockMax && vram_grow() < 0)
                break;
            b = &sBlocks[i];
            memmove(&sBlocks[i + 2], &sBlocks[i + 1], (sBlockCount - i - 1) * sizeof(VBlock));
            sBlocks[i + 1].off = b->off + want;
            sBlocks[i + 1].size = b->size - want;
            sBlocks[i + 1].used = 0;
            sBlockCount++;
            b->size = want;
        }
        b->used = 1;
        rv = sVram + b->off;
        break;
    }
    LeaveCriticalSection(&sVramLock);
    return rv;
}

static void rtt_forget(const void *p);

void pvr_mem_free(pvr_ptr_t chunk)
{
    uint32_t off, i;

    if (!vram_owns(chunk))
        return;
    off = (uint32_t)((uint8_t *)chunk - sVram);
    EnterCriticalSection(&sVramLock);
    for (i = 0; i < sBlockCount; i++)
    {
        if (sBlocks[i].off == off && sBlocks[i].used)
        {
            sBlocks[i].used = 0;
            /* the memory no longer holds what it held */
            vram_dirty(off, sBlocks[i].size);
            if (i + 1 < sBlockCount && !sBlocks[i + 1].used)
            {
                sBlocks[i].size += sBlocks[i + 1].size;
                memmove(&sBlocks[i + 1], &sBlocks[i + 2], (sBlockCount - i - 2) * sizeof(VBlock));
                sBlockCount--;
            }
            if (i > 0 && !sBlocks[i - 1].used)
            {
                sBlocks[i - 1].size += sBlocks[i].size;
                memmove(&sBlocks[i], &sBlocks[i + 1], (sBlockCount - i - 1) * sizeof(VBlock));
                sBlockCount--;
            }
            break;
        }
    }
    LeaveCriticalSection(&sVramLock);
    rtt_forget(chunk);
}

size_t pvr_mem_available(void)
{
    size_t total = 0;
    uint32_t i;

    if (!sInited)
        return 0;
    EnterCriticalSection(&sVramLock);
    for (i = 0; i < sBlockCount; i++)
        if (!sBlocks[i].used)
            total += sBlocks[i].size;
    LeaveCriticalSection(&sVramLock);
    return total;
}

void pvr_mem_reset(void)
{
    EnterCriticalSection(&sVramLock);
    sBlocks[0].off = 0;
    sBlocks[0].size = VRAM_SIZE;
    sBlocks[0].used = 0;
    sBlockCount = 1;
    vram_dirty(0, VRAM_SIZE);
    LeaveCriticalSection(&sVramLock);
}

/* sq_set32 on texture memory (Platform/xbox/kos_sys_xbox.c tells us) */
void pvr_xbox_vram_written(const void *p, size_t n)
{
    if (vram_owns(p))
    {
        EnterCriticalSection(&sVramLock);
        vram_dirty((uint32_t)((const uint8_t *)p - sVram), (uint32_t)n);
        LeaveCriticalSection(&sVramLock);
    }
}

void pvr_txr_load(const void *src, pvr_ptr_t dst, size_t count)
{
    if (!vram_owns(dst))
        return;
    if ((uint8_t *)dst + count > sVram + VRAM_SIZE)
        count = (size_t)(sVram + VRAM_SIZE - (uint8_t *)dst);
    memcpy(dst, src, count);
    EnterCriticalSection(&sVramLock);
    vram_dirty((uint32_t)((uint8_t *)dst - sVram), (uint32_t)count);
    LeaveCriticalSection(&sVramLock);
}

/* KOS's twiddle (kernel/arch/dreamcast/hardware/pvr/pvr_texture.c) */
#define TWIDTAB(x) ( ((x)&1)|(((x)&2)<<1)|(((x)&4)<<2)|(((x)&8)<<3)|(((x)&16)<<4)| \
                     (((x)&32)<<5)|(((x)&64)<<6)|(((x)&128)<<7)|(((x)&256)<<8)|(((x)&512)<<9) )
#define TWIDOUT(x, y) ( TWIDTAB((y)) | (TWIDTAB((x)) << 1) )

/* pvr_txr_load_ex as KOS does it: it always twiddles, whatever the flags
 * say; the port only uses it for 16-bit textures. */
void pvr_txr_load_ex(const void *src, pvr_ptr_t dst,
                                uint32_t w, uint32_t h, uint32_t flags)
{
    uint32_t x, y, yout, min, mask, bytes = 0;
    int invert = (flags & PVR_TXRLOAD_INVERT_Y) ? 1 : 0;

    if (!vram_owns(dst) || w == 0 || h == 0)
        return;
    min = w < h ? w : h;
    mask = min - 1;
    switch (flags & PVR_TXRLOAD_FMT_MASK)
    {
        case PVR_TXRLOAD_4BPP:
        {
            const uint8_t *pixels = (const uint8_t *)src;
            uint16_t *vtex = (uint16_t *)dst;

            for (y = 0; y < h; y += 2)
            {
                yout = invert ? (h - 1) - y : y;
                for (x = 0; x < w; x += 2)
                    vtex[TWIDOUT((x & mask) / 2, (yout & mask) / 2) +
                         (x / min + yout / min) * min * min / 4] =
                        (pixels[(x + y * w) >> 1] & 15) | ((pixels[(x + (y + 1) * w) >> 1] & 15) << 4) |
                        ((pixels[(x + y * w) >> 1] >> 4) << 8) | ((pixels[(x + (y + 1) * w) >> 1] >> 4) << 12);
            }
            bytes = w * h / 2;
            break;
        }
        case PVR_TXRLOAD_8BPP:
        {
            const uint8_t *pixels = (const uint8_t *)src;
            uint16_t *vtex = (uint16_t *)dst;

            for (y = 0; y < h; y += 2)
            {
                yout = invert ? (h - 1) - y : y;
                for (x = 0; x < w; x++)
                    vtex[TWIDOUT((yout & mask) / 2, x & mask) +
                         (x / min + yout / min) * min * min / 2] =
                        pixels[y * w + x] | (pixels[(y + 1) * w + x] << 8);
            }
            bytes = w * h;
            break;
        }
        case PVR_TXRLOAD_16BPP:
        default:
        {
            const uint16_t *pixels = (const uint16_t *)src;
            uint16_t *vtex = (uint16_t *)dst;

            for (y = 0; y < h; y++)
            {
                yout = invert ? (h - 1) - y : y;
                for (x = 0; x < w; x++)
                    vtex[TWIDOUT(x & mask, yout & mask) + (x / min + yout / min) * min * min] =
                        pixels[y * w + x];
            }
            bytes = w * h * 2;
            break;
        }
    }
    EnterCriticalSection(&sVramLock);
    vram_dirty((uint32_t)((uint8_t *)dst - sVram), bytes);
    LeaveCriticalSection(&sVramLock);
}

void pvr_txr_set_stride(size_t texture_width)
{
    sTxrStride = (uint32_t)texture_width;
}

size_t pvr_txr_get_stride(void)
{
    return sTxrStride;
}

/* =============================================================== palettes */

void pvr_set_pal_format(pvr_palfmt_t fmt)
{
    int b;

    if (sPalFmt != (int)fmt)
        for (b = 0; b < 64; b++)
            sPalBankGen[b]++;
    sPalFmt = (int)fmt;
}

void pvr_set_pal_entry(uint32_t idx, uint32_t value)
{
    idx &= 1023;
    if (sPal[idx] != value)
    {
        sPal[idx] = value;
        sPalBankGen[idx >> 4]++;
    }
}

static uint32_t pal_color(uint32_t v)
{
    uint32_t a, r, g, b;

    switch (sPalFmt)
    {
        case PVR_PAL_RGB565:
            r = (v >> 11) & 31; g = (v >> 5) & 63; b = v & 31;
            return ARGB(255, (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
        case PVR_PAL_ARGB4444:
            return ARGB(((v >> 12) & 15) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
        case PVR_PAL_ARGB8888:
            return v;
        case PVR_PAL_ARGB1555:
        default:
            a = (v >> 15) & 1; r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31;
            return ARGB(a ? 255 : 0, (r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2));
    }
}

/* the palette bank(s) a texture reads, as one number that changes when any
 * of its entries (or the entry format) does */
static uint32_t pal_gen(uint32_t first, uint32_t n)
{
    uint32_t gen = (uint32_t)sPalFmt + 1u, i;

    for (i = 0; i < n / 16; i++)
        gen = gen * 31u + sPalBankGen[((first >> 4) + i) & 63];
    return gen;
}

/* ================================================================ textures */

typedef struct TexEntry
{
    uint32_t key_off;
    uint32_t key_fmt;
    uint32_t key_pal;               /* palette generation, 0 if not paletted */
    GLuint tex;
    uint32_t gen;
    uint32_t bytes;
    uint32_t gl_bytes;
    uint32_t last_used;
    uint8_t used;
} TexEntry;
static TexEntry sTex[TEX_SLOTS];
static uint32_t sBadTexFmt;

#define TEX_BUDGET (24u * 1024u * 1024u)
static uint32_t sTexBytes;

static uint8_t *sScratch;
static size_t sScratchSize;
static uint8_t *sRgba;
static size_t sRgbaSize;

static void *scratch(size_t n)
{
    if (n > sScratchSize)
    {
        void *p = realloc(sScratch, n);

        if (p == NULL)
            return NULL;
        sScratch = (uint8_t *)p;
        sScratchSize = n;
    }
    return sScratch;
}

static uint32_t *rgba_buf(size_t texels)
{
    if (texels * 4 > sRgbaSize)
    {
        void *p = realloc(sRgba, texels * 4);

        if (p == NULL)
            return NULL;
        sRgba = (uint8_t *)p;
        sRgbaSize = texels * 4;
    }
    return (uint32_t *)sRgba;
}

static inline void put_rgba(uint8_t *o, uint32_t argb)
{
    o[0] = (uint8_t)(argb >> 16);
    o[1] = (uint8_t)(argb >> 8);
    o[2] = (uint8_t)argb;
    o[3] = (uint8_t)(argb >> 24);
}

/* The GL texture for a header's texture: texture memory to linear texels
 * (pvr_texdecode.h), then to RGBA8888 -- through the palette, for a
 * paletted one. 0 if the format is one the port does not use. */
static GLuint tex_build(uint32_t off, uint32_t w, uint32_t h, uint32_t m3)
{
    int pixfmt = (int)((m3 >> 27) & 7);
    GLuint t = 0;
    uint8_t *lin, *o;
    int bpp, known = 1;
    size_t n = (size_t)w * h, i;
    uint32_t palfirst = 0;

    switch (pixfmt)
    {
        case PVR_PIXEL_MODE_ARGB1555:
        case PVR_PIXEL_MODE_RGB565:
        case PVR_PIXEL_MODE_ARGB4444:
            break;
        case PVR_PIXEL_MODE_PAL_4BPP: palfirst = ((m3 >> 21) & 63) * 16; break;
        case PVR_PIXEL_MODE_PAL_8BPP: palfirst = ((m3 >> 25) & 3) * 256; break;
        default: known = 0; break;
    }
    lin = (uint8_t *)scratch(n * 2);
    o = (uint8_t *)rgba_buf(n);
    bpp = (lin != NULL && o != NULL && known)
          ? pvr_td_decode(sVram + off, w, h, m3, sTxrStride, VRAM_SIZE - off, lin) : 0;
    if (bpp == 0)
    {
        if (sBadTexFmt++ < 4)
            dbglog(DBG_ERROR, "pvr: texture at %06lx (mode3 %08lx, %lux%lu) is not drawn\n",
                   (unsigned long)off, (unsigned long)m3, (unsigned long)w, (unsigned long)h);
        return 0;
    }
    if (pixfmt == PVR_PIXEL_MODE_PAL_4BPP || pixfmt == PVR_PIXEL_MODE_PAL_8BPP)
    {
        uint32_t pc[256];
        uint32_t cnt = (pixfmt == PVR_PIXEL_MODE_PAL_4BPP) ? 16 : 256, k;

        for (k = 0; k < cnt; k++)
            pc[k] = pal_color(sPal[(palfirst + k) & 1023]);
        for (i = 0; i < n; i++)
            put_rgba(o + i * 4, pc[lin[i] & (cnt - 1)]);
    }
    else
    {
        const uint16_t *s = (const uint16_t *)lin;

        for (i = 0; i < n; i++)
        {
            uint32_t v = s[i], a, r, g, b, c;

            if (pixfmt == PVR_PIXEL_MODE_RGB565)
            {
                r = (v >> 11) & 31; g = (v >> 5) & 63; b = v & 31;
                c = ARGB(255, (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
            }
            else if (pixfmt == PVR_PIXEL_MODE_ARGB4444)
            {
                c = ARGB(((v >> 12) & 15) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
            }
            else
            {
                a = (v >> 15) & 1; r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31;
                c = ARGB(a ? 255 : 0, (r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2));
            }
            put_rgba(o + i * 4, c);
        }
    }
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, o);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

static uint32_t tex_hash(uint32_t off, uint32_t f)
{
    uint32_t h = off * 2654435761u ^ f * 2246822519u;

    return (h ^ (h >> 15)) & (TEX_SLOTS - 1);
}

/* The texture a header names, current. */
static GLuint tex_lookup(uint32_t m2, uint32_t m3)
{
    uint32_t off = ((m3 & 0x1FFFFF) << 3) & (VRAM_SIZE - 1);
    uint32_t w = 8u << ((m2 >> 3) & 7), h = 8u << (m2 & 7);
    uint32_t fbits = ((m3 >> 25) & 0x7F) | ((m2 & 0x3F) << 16);
    int pixfmt = (int)((m3 >> 27) & 7);
    uint32_t bytes = pvr_td_bytes(w, h, m3);
    uint32_t slot, i, gen, pgen = 0;
    TexEntry *e = NULL;

    if (pixfmt == PVR_PIXEL_MODE_PAL_4BPP)
        pgen = pal_gen(((m3 >> 21) & 63) * 16, 16);
    else if (pixfmt == PVR_PIXEL_MODE_PAL_8BPP)
        pgen = pal_gen(((m3 >> 25) & 3) * 256, 256);
    /* a strided texture's rows depend on the stride register */
    if (((m3 >> 26) & 1) && ((m3 >> 25) & 1))
        fbits ^= sTxrStride << 23;
    slot = tex_hash(off, fbits ^ (pgen * 0x9E3779B1u));
    EnterCriticalSection(&sVramLock);
    gen = vram_gen(off, bytes);
    LeaveCriticalSection(&sVramLock);

    for (i = 0; i < TEX_SLOTS; i++)
    {
        TexEntry *c = &sTex[(slot + i) & (TEX_SLOTS - 1)];

        if (!c->used)
        {
            if (e == NULL)
                e = c;
            break;
        }
        if (c->key_off == off && c->key_fmt == fbits && c->key_pal == pgen)
        {
            e = c;
            break;
        }
    }
    if (e == NULL)
        return 0;
    if (e->used && e->tex != 0 && e->gen == gen)
    {
        e->last_used = sFrame;
        return e->tex;
    }
    if (e->used && e->tex != 0)
    {
        defer_release_tex(e->tex);
        sTexBytes -= e->gl_bytes;
    }
    e->used = 1;
    e->key_off = off;
    e->key_fmt = fbits;
    e->key_pal = pgen;
    e->gen = gen;
    e->bytes = bytes;
    e->last_used = sFrame;
    e->tex = tex_build(off, w, h, m3);
    e->gl_bytes = e->tex != 0 ? w * h * 4u : 0;
    sTexBytes += e->gl_bytes;
    return e->tex;
}

static void tex_evict(TexEntry *e)
{
    defer_release_tex(e->tex);
    sTexBytes -= e->gl_bytes;
    e->tex = 0;
    e->gl_bytes = 0;
    e->gen = 0xFFFFFFFF;
}

static void tex_compact(void)
{
    static TexEntry live[TEX_SLOTS];
    uint32_t i, n = 0;

    for (i = 0; i < TEX_SLOTS; i++)
        if (sTex[i].used && sTex[i].tex != 0)
            live[n++] = sTex[i];
    memset(sTex, 0, sizeof(sTex));
    for (i = 0; i < n; i++)
    {
        uint32_t slot = tex_hash(live[i].key_off, live[i].key_fmt ^ (live[i].key_pal * 0x9E3779B1u)), j;

        for (j = 0; j < TEX_SLOTS; j++)
        {
            TexEntry *c = &sTex[(slot + j) & (TEX_SLOTS - 1)];

            if (!c->used)
            {
                *c = live[i];
                break;
            }
        }
    }
}

static void tex_sweep(void)
{
    static const uint32_t ages[] = { 600, 300, 120, 60, 30, 10, 2 };
    uint32_t i, a, claimed = 0;

    for (a = 0; a < sizeof(ages) / sizeof(ages[0]); a++)
    {
        if (a > 0 && sTexBytes <= TEX_BUDGET)
            break;
        if (a == 0 && (sFrame & 127) != 0 && sTexBytes <= TEX_BUDGET)
            continue;
        for (i = 0; i < TEX_SLOTS; i++)
        {
            TexEntry *e = &sTex[i];

            if (e->used && e->tex != 0 && sFrame - e->last_used > ages[a])
                tex_evict(e);
        }
    }
    for (i = 0; i < TEX_SLOTS; i++)
        claimed += sTex[i].used;
    if (claimed > TEX_SLOTS * 3 / 4)
        tex_compact();
}


/* ============================================================ render targets */

#define GL_DEPTH_COMPONENT24_OES 0x81A6

static GLuint sTargetFboNow = 0xFFFFFFFFu;
static int sTgtW = SCR_W, sTgtH = SCR_H;     /* the size of the target a scene draws to */

static GLuint make_depth(int w, int h)
{
    GLuint rb = 0;

    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, sDepth24 ? GL_DEPTH_COMPONENT24_OES : GL_DEPTH_COMPONENT16, w, h);
    return rb;
}

static void make_color_target(int w, int h, GLuint *tex, GLuint *fbo, GLuint depth)
{
    GLenum st;

    glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE)
        dbglog(DBG_ERROR, "gl: framebuffer %dx%d incomplete (%04x)\n", w, h, (unsigned)st);
    sTargetFboNow = 0xFFFFFFFFu;
}

static void fbo_free(void)
{
    if (sSecFbo) glDeleteFramebuffers(1, &sSecFbo);
    if (sSecTex) glDeleteTextures(1, &sSecTex);
    if (sSceneFbo) glDeleteFramebuffers(1, &sSceneFbo);
    if (sSceneTex) glDeleteTextures(1, &sSceneTex);
    if (sSceneDepth) glDeleteRenderbuffers(1, &sSceneDepth);
    sSecFbo = sSecTex = sSceneFbo = sSceneTex = sSceneDepth = 0;
}

static void fbo_ensure(int w, int h)
{
    if (sSceneFbo != 0 && sFboW == w && sFboH == h)
        return;
    fbo_free();
    sFboW = w;
    sFboH = h;
    sSceneDepth = make_depth(w, h);
    make_color_target(w, h, &sSceneTex, &sSceneFbo, sSceneDepth);
}

static void rtt_forget(const void *p)
{
    if (p != NULL && p == sRttAddr)
        sRttAddr = NULL;
}

static int rtt_target(uint32_t w, uint32_t h)
{
    if (sRttTex != 0 && (sRttW != w || sRttH != h))
    {
        glDeleteFramebuffers(1, &sRttFbo);
        glDeleteTextures(1, &sRttTex);
        glDeleteRenderbuffers(1, &sRttDepth);
        sRttTex = sRttFbo = sRttDepth = 0;
    }
    if (sRttTex == 0)
    {
        sRttDepth = make_depth((int)w, (int)h);
        make_color_target((int)w, (int)h, &sRttTex, &sRttFbo, sRttDepth);
        sRttW = w;
        sRttH = h;
    }
    return 0;
}

void pvr_scene_begin(void);

int pvr_scene_begin_rtt(pvr_ptr_t txr, uint32_t render_w,
                                   uint32_t render_h, uint32_t stride_px)
{
    if (!txr || render_w == 0 || render_h == 0 || stride_px < render_w || (stride_px & 3))
        return -1;
    if (!sInited || rtt_target(render_w, render_h) < 0)
        return -1;
    pvr_scene_begin();
    sSceneToTexture = 1;
    sRttAddr = txr;
    sXfScaleX = sXfScaleY = 1.0f;
    sXfOffX = sXfOffY = 0.0f;
    sTgtW = (int)render_w;
    sTgtH = (int)render_h;
    return 0;
}

static int secondary_target(void)
{
    if (sSecTex == 0 && sSceneFbo != 0)
        make_color_target(sFboW, sFboH, &sSecTex, &sSecFbo, sSceneDepth);
    return sSecTex != 0 ? 0 : -1;
}

/* ================================================================ shaders */

#define NPROG 1024
typedef struct Prog { GLuint id; GLint uTex, uFog, uRef; } Prog;
static Prog sProg[NPROG];
static const Prog *sProgNow;
static uint32_t sProgKey = 0xFFFFFFFFu;

static const char kVert[] =
    "attribute vec4 aPos; attribute vec4 aCol; attribute vec4 aOff; attribute vec2 aUV;\n"
    "varying lowp vec4 vCol; varying lowp vec4 vOff; varying vec2 vUV;\n"
    "void main() { gl_Position = aPos; vCol = aCol.zyxw; vOff = aOff.zyxw; vUV = aUV; }\n";

static const char kFrag[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"
    "varying lowp vec4 vCol; varying lowp vec4 vOff; varying vec2 vUV;\n"
    "uniform sampler2D uTex; uniform lowp vec3 uFog; uniform mediump float uRef;\n"
    "void main() {\n"
    "  mediump vec4 c = vCol;\n"
    "#if TEXTURED\n"
    "  mediump vec4 t = texture2D(uTex, vUV);\n"
    "#if IGN\n  t.a = 1.0;\n#endif\n"
    "#if ENV == 0\n  c = t;\n"
    "#elif ENV == 1\n  c = vec4(c.rgb * t.rgb, t.a);\n"
    "#elif ENV == 2\n  c = vec4(mix(c.rgb, t.rgb, t.a), c.a);\n"
    "#else\n  c = c * t;\n#endif\n"
    "#if OFFSET\n  c.rgb += vOff.rgb;\n#endif\n"
    "#endif\n"
    "#if FOG\n  c.rgb = mix(c.rgb, uFog, vOff.a);\n#endif\n"
    "#if NOALPHA\n  c.a = 1.0;\n#endif\n"
    "#if ATEST == 1\n  if (c.a < uRef) discard;\n"
    "#elif ATEST == 2\n  if (c.a < 0.002) discard;\n#endif\n"
    "  gl_FragColor = c;\n}\n";

static GLuint compile(GLenum type, const char *defs, const char *src)
{
    GLuint sh = glCreateShader(type);
    const char *parts[2];
    GLint ok = 0;

    parts[0] = defs;
    parts[1] = src;
    glShaderSource(sh, 2, parts, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[512];

        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        dbglog(DBG_CRITICAL, "gl: shader: %s\n", log);
        return 0;
    }
    return sh;
}

/* key: bit 0 textured, 1-2 env, 3 ignore tex alpha, 4 no alpha, 5 offset,
 * 6 fog, 7-8 alpha test (0 none, 1 >= ref, 2 > 0) */
static const Prog *prog_get(uint32_t key)
{
    Prog *p = &sProg[key];
    char defs[256];
    GLuint v, f, id;
    GLint ok = 0;

    if (p->id != 0)
        return p;
    snprintf(defs, sizeof(defs), "#define TEXTURED %u\n#define ENV %u\n#define IGN %u\n#define NOALPHA %u\n"
             "#define OFFSET %u\n#define FOG %u\n#define ATEST %u\n",
             key & 1, (key >> 1) & 3, (key >> 3) & 1, (key >> 4) & 1, (key >> 5) & 1, (key >> 6) & 1, (key >> 7) & 3);
    v = compile(GL_VERTEX_SHADER, "", kVert);
    f = compile(GL_FRAGMENT_SHADER, defs, kFrag);
    if (!v || !f)
        return NULL;
    id = glCreateProgram();
    glAttachShader(id, v);
    glAttachShader(id, f);
    glBindAttribLocation(id, 0, "aPos");
    glBindAttribLocation(id, 1, "aCol");
    glBindAttribLocation(id, 2, "aOff");
    glBindAttribLocation(id, 3, "aUV");
    glLinkProgram(id);
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[512];

        glGetProgramInfoLog(id, sizeof(log), NULL, log);
        dbglog(DBG_CRITICAL, "gl: link: %s\n", log);
        return NULL;
    }
    p->id = id;
    p->uTex = glGetUniformLocation(id, "uTex");
    p->uFog = glGetUniformLocation(id, "uFog");
    p->uRef = glGetUniformLocation(id, "uRef");
    return p;
}

static void use_prog(uint32_t key)
{
    const Prog *p;

    if (key == sProgKey && sProgNow != NULL)
        return;
    p = prog_get(key);
    if (p == NULL)
        return;
    glUseProgram(p->id);
    glUniform1i(p->uTex, 0);
    sProgNow = p;
    sProgKey = key;
}

/* ========================================================= header decode */

static const GLenum kBlendSrc[8] = {
    GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
    GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA,
};
static const GLenum kBlendDst[8] = {
    GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR,
    GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA,
};

static uint32_t sBadColorFmt;

static void decode_header(const uint32_t *w)
{
    uint32_t cmd = w[0], m1 = w[1], m2 = w[2], m3 = w[3];
    XbState s;

    memset(&s, 0, sizeof(s));
    s.list = (uint8_t)sCurList;
    s.depth_cmp = (uint8_t)((m1 >> 29) & 7);
    s.cull = (uint8_t)((m1 >> 27) & 3);
    s.depth_write = (uint8_t)!((m1 >> 26) & 1);
    s.blend_src = (uint8_t)((m2 >> 29) & 7);
    s.blend_dst = (uint8_t)((m2 >> 26) & 7);
    s.src_sel = (uint8_t)((m2 >> 25) & 1);
    s.dst_sel = (uint8_t)((m2 >> 24) & 1);
    s.use_alpha = (uint8_t)((m2 >> 20) & 1);
    s.gouraud = (uint8_t)((cmd >> 1) & 1);
    /* Vertex fog: the density is each vertex's offset-colour alpha, the
     * colour the PVR_FOG_VERTEX_COLOR register. The PVR reads the register
     * when it renders the tile; the colour is captured here, with the
     * batch, so a change between draws applies to the draws after it, as
     * the N64's G_SETFOGCOLOR does (the deferred-state rule above). Table
     * fog is not used by the port and is drawn unfogged. */
    s.fog = (uint8_t)((m2 >> 22) & 3);
    if (s.fog == PVR_FOG_VERTEX)
        s.fog_color = sFogVertexColor;
    else if (s.fog != PVR_FOG_DISABLE)
    {
        static int told;

        if (told++ < 4)
            dbglog(DBG_ERROR, "pvr: table fog (mode2 %08lx) is drawn without fog\n",
                   (unsigned long)m2);
        s.fog = PVR_FOG_DISABLE;
    }
    if (((cmd >> 4) & 3) != PVR_CLRFMT_ARGBPACKED && sBadColorFmt++ < 4)
        dbglog(DBG_ERROR, "pvr: colour format %u is drawn as packed ARGB\n",
               (unsigned)((cmd >> 4) & 3));

    if (s.src_sel)
    {
        /* the secondary buffer is the source colour: sampled pixel for pixel */
        if (secondary_target() == 0)
        {
            s.textured = 1;
            s.tex = sSecTex;
            s.linear = 1;
            s.tex_w = 1.0f;
            s.tex_h = 1.0f;
            s.env = PVR_TXRENV_REPLACE;
            s.filter = PVR_FILTER_NEAREST;
            s.addr_u = s.addr_v = ADDR_CLAMP;
        }
        sUsesSecondary = 1;
    }
    else if ((cmd & 8) && (m1 & (1u << 25)))
    {
        uint32_t off = ((m3 & 0x1FFFFF) << 3) & (VRAM_SIZE - 1);

        s.textured = 1;
        s.env = (uint8_t)((m2 >> 6) & 3);
        s.ignore_tex_alpha = (uint8_t)((m2 >> 19) & 1);
        s.filter = (uint8_t)((m2 >> 13) & 3);
        s.offset = (uint8_t)((cmd >> 2) & 1);
        s.tex_w = (float)(8u << ((m2 >> 3) & 7));
        s.tex_h = (float)(8u << (m2 & 7));
        if (sRttAddr != NULL && off == (uint32_t)((uint8_t *)sRttAddr - sVram) &&
            ((m3 >> 26) & 1) && sRttTex != 0)
        {
            /* the render-to-texture picture: a linear texture, texel UVs */
            s.tex = sRttTex;
            s.linear = 1;
        }
        else
        {
            s.tex = tex_lookup(m2, m3);
        }
        if (s.tex == 0)
            s.textured = 0;     /* drawn in its vertex colours, as a fallback */
        if (s.linear)
        {
            s.addr_u = s.addr_v = ADDR_CLAMP;
        }
        else
        {
            uint32_t clamp = (m2 >> 15) & 3, flip = (m2 >> 17) & 3;

            s.addr_u = (clamp & 2) ? ADDR_CLAMP : (flip & 2) ? ADDR_MIRROR : ADDR_WRAP;
            s.addr_v = (clamp & 1) ? ADDR_CLAMP : (flip & 1) ? ADDR_MIRROR : ADDR_WRAP;
        }
    }

    if (s.dst_sel)
    {
        sUsesSecondary = 1;
        if (secondary_target() < 0)
            s.dst_sel = 0;
    }

    if (sCurState == 0xFFFFFFFF || memcmp(&sStates[sCurState], &s, sizeof(s)) != 0)
    {
        if (sStateCount == MAX_STATES)
        {
            sDropped++;
            sHaveHeader = 0;
            return;
        }
        sStates[sStateCount] = s;
        sCurState = sStateCount++;
    }
    sHaveHeader = 1;
    sStripLen = 0;
}

/* ========================================================== the vertices */

/* One continuous, increasing map of z (1/w) per vertex. (Choosing a band per triangle from its
 * nearest vertex put a whole big near polygon, such as a wing or the hangar floor that reaches the
 * camera, in front of everything else; that hid the pilots inside their canopies.)
 * Knots: 0 -> 0, Z_FAR_MAX -> 0.1, Z_SCENE_MAX -> 0.9, then the 2D layers up to Z_2D_MAX -> 1.0. */
static inline float depth_map(float z, int band)
{
    float d;

    (void)band;
    if (!(z > 0.0f))
        z = 0.0f;
    if (z <= Z_FAR_MAX)
        d = z * (0.1f / Z_FAR_MAX);
    else if (z <= Z_SCENE_MAX)
        d = 0.1f + (z - Z_FAR_MAX) * (0.8f / (Z_SCENE_MAX - Z_FAR_MAX));
    else
        d = 0.9f + (z > Z_2D_MAX ? Z_2D_MAX - Z_SCENE_MAX : z - Z_SCENE_MAX) * (0.1f / (Z_2D_MAX - Z_SCENE_MAX));
    return d < 0.0f ? 0.0f : d > 1.0f ? 1.0f : d;
}

static inline void make_vert(XbVert *o, const pvr_vertex_t *v, const XbState *s, uint32_t uv16, int band)
{
    float z = v->z;
    float px = v->x * sXfScaleX + sXfOffX, py = v->y * sXfScaleY + sXfOffY;
    float w = 1.0f / ((z > 1e-30f) ? z : 1e-30f);
    float nx = px * (2.0f / (float)sTgtW) - 1.0f, ny = 1.0f - py * (2.0f / (float)sTgtH);
    float u, vv;

    o->x = nx * w;
    o->y = ny * w;
    o->z = (2.0f * depth_map(z, band) - 1.0f) * w;
    o->w = w;
    o->diffuse = v->argb;
    o->specular = v->oargb;
    if (s->src_sel)
    {
        /* the secondary buffer, sampled where it was drawn */
        o->u = px / (float)sTgtW;
        o->v = 1.0f - py / (float)sTgtH;
        return;
    }
    if (uv16)
    {
        union { float f; uint32_t i; } a, b;

        a.i = v->argb0 & 0xFFFF0000u;
        b.i = v->argb0 << 16;
        u = a.f;
        vv = b.f;
    }
    else
    {
        u = v->u;
        vv = v->v;
    }
    if (s->linear)
    {
        /* the render-to-texture picture: texel coordinates of the header's
         * (power-of-two) size, over the picture the target really is; the
         * target's row 0 is the bottom */
        u = u * s->tex_w / (float)sRttW;
        vv = 1.0f - vv * s->tex_h / (float)sRttH;
    }
    o->u = u;
    o->v = vv;
}

static int sUv16;

static void emit_tri(const pvr_vertex_t *a, const pvr_vertex_t *b, const pvr_vertex_t *c)
{
    const XbState *s = &sStates[sCurState];
    XbVert *o;
    float zm;
    int li, band;

    if (sVertCount + 3 > MAX_VERTS)
    {
        sDropped++;
        return;
    }
    zm = a->z;
    if (b->z > zm)
        zm = b->z;
    if (c->z > zm)
        zm = c->z;
    band = !(zm == zm) ? 0 : (zm <= Z_FAR_MAX) ? 0 : (zm <= Z_SCENE_MAX) ? 1 : 2;
    o = &sVerts[sVertCount];
    make_vert(&o[0], a, s, sUv16, band);
    make_vert(&o[1], b, s, sUv16, band);
    make_vert(&o[2], c, s, sUv16, band);
    if (!s->gouraud)
    {
        o[0].diffuse = o[1].diffuse = o[2].diffuse;
        o[0].specular = o[1].specular = o[2].specular;
    }

    if (s->list == PVR_LIST_TR_POLY || s->list == PVR_LIST_TR_MOD)
    {
        XbTri *t;
        float k = zm;

        if (!(k == k))
            k = 0.0f;
        t = &sTris[sTriCount];
        t->key = k;
        t->order = sTriCount;
        t->state = sCurState;
        t->first = sVertCount;
        sTriCount++;
        sVertCount += 3;
        return;
    }

    li = (s->list == PVR_LIST_PT_POLY) ? 1 : 0;
    if (sBatchCount[li] > 0)
    {
        XbBatch *last = &sBatches[li][sBatchCount[li] - 1];

        if (last->state == sCurState && last->first + last->count == sVertCount)
        {
            last->count += 3;
            sVertCount += 3;
            return;
        }
    }
    if (sBatchCount[li] == MAX_BATCHES)
    {
        sDropped++;
        return;
    }
    sBatches[li][sBatchCount[li]].state = sCurState;
    sBatches[li][sBatchCount[li]].first = sVertCount;
    sBatches[li][sBatchCount[li]].count = 3;
    sBatchCount[li]++;
    sVertCount += 3;
}

static void vertex_in(const pvr_vertex_t *v)
{
    if (!sHaveHeader || sCurState == 0xFFFFFFFF)
        return;
    if (sStripLen < 2)
    {
        sStrip[sStripLen++] = *v;
    }
    else
    {
        /* a strip of n vertices is n - 2 triangles; every second one is
         * wound the other way round, so its first two swap */
        if (sStripLen & 1)
            emit_tri(&sStrip[1], &sStrip[0], v);
        else
            emit_tri(&sStrip[0], &sStrip[1], v);
        sStrip[0] = sStrip[1];
        sStrip[1] = *v;
        sStripLen++;
    }
    if (v->flags & 0x10000000u)     /* end of strip */
        sStripLen = 0;
}

int pvr_prim(const void *data, size_t size)
{
    const uint32_t *w = (const uint32_t *)data;
    size_t n;

    if (!sSceneOpen || sCurList < 0)
        return -1;
    for (n = 0; n + 32 <= size; n += 32, w += 8)
    {
        switch (w[0] >> 29)
        {
            case 4:                 /* polygon header */
            case 5:                 /* sprite header: not used by the port */
                sUv16 = (int)(w[0] & 1);
                decode_header(w);
                break;
            case 7:                 /* vertex */
                vertex_in((const pvr_vertex_t *)w);
                break;
            default:                /* end of list, user clip: nothing to draw */
                sStripLen = 0;
                break;
        }
    }
    return 0;
}

/* ============================================================= the scene */

/* The picture for the frame about to be drawn: the scene FBO's size and the
 * scale and offset that put the game's 640x480 in it. */
static void update_picture(void)
{
    int ws = gXboxCfg.widescreen && sDisp16x9;
    int fh = sRenderLines, fw;
    float scale = (float)fh / (float)SCR_H;

    fw = ws ? (fh * 16 / 9) : (fh * 4 / 3);
    fw &= ~1;
    sDispScaleX = sDispScaleY = scale;
    sDispOffX = ((float)fw - (float)SCR_W * scale) * 0.5f;
    sDispOffY = 0.0f;
    sWsActive = ws;
    if (sInited)
        fbo_ensure(fw, fh);
}

int xbox_widescreen_active(void)
{
    return sWsActive;
}

int xbox_widescreen_available(void)
{
    return sDisp16x9;
}

void pvr_scene_begin(void)
{
    if (!sInited)
        return;
    sSceneOpen = 1;
    sSceneToTexture = 0;
    update_picture();
    sXfScaleX = sDispScaleX;
    sXfScaleY = sDispScaleY;
    sXfOffX = sDispOffX;
    sXfOffY = sDispOffY;
    sTgtW = sFboW;
    sTgtH = sFboH;
    sVertCount = 0;
    sStateCount = 0;
    sBatchCount[0] = sBatchCount[1] = sBatchCount[2] = 0;
    sTriCount = 0;
    sCurState = 0xFFFFFFFF;
    sHaveHeader = 0;
    sStripLen = 0;
    sCurList = -1;
    sUsesSecondary = 0;
}

int pvr_list_begin(pvr_list_t list)
{
    if (!sSceneOpen)
        return -1;
    sCurList = (int)list;
    sCurState = 0xFFFFFFFF;
    sHaveHeader = 0;
    sStripLen = 0;
    return 0;
}

int pvr_list_finish(void)
{
    sCurList = -1;
    sStripLen = 0;
    return 0;
}

/* --- drawing --- */

static const XbState *sApplied;

static void set_target(GLuint fbo, int w, int h)
{
    if (fbo != sTargetFboNow)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, w, h);
        sTargetFboNow = fbo;
        sApplied = NULL;
    }
}

static GLint tex_wrap(int m)
{
    return m == ADDR_CLAMP ? GL_CLAMP_TO_EDGE : m == ADDR_MIRROR ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

static uint32_t state_key(const XbState *s)
{
    uint32_t k = 0;
    int atest = 0;

    if (s->textured)
    {
        k |= 1u | ((uint32_t)(s->env & 3) << 1);
        if (s->ignore_tex_alpha)
            k |= 1u << 3;
        if (s->offset)
            k |= 1u << 5;
    }
    if (!s->use_alpha)
        k |= 1u << 4;
    if (s->fog == PVR_FOG_VERTEX)
        k |= 1u << 6;
    if (s->list == PVR_LIST_PT_POLY)
        atest = 1;
    else if (s->list == PVR_LIST_TR_POLY && s->depth_write)
        atest = 2;
    k |= (uint32_t)atest << 7;
    return k;
}

static void apply_state(const XbState *s)
{
    int blend = !(s->blend_src == PVR_BLEND_ONE && s->blend_dst == PVR_BLEND_ZERO);
    uint32_t key;
    GLenum cmp;

    if (sApplied != NULL && memcmp(sApplied, s, sizeof(*s)) == 0)
        return;
    sApplied = s;

    glEnable(GL_DEPTH_TEST);
    if (s->list == PVR_LIST_TR_POLY && sAutosort && (s->depth_cmp & 7) == PVR_DEPTHCMP_ALWAYS)
        cmp = GL_GEQUAL;                      /* see pvr_xbox.c: the PVR sorts these nearest-wins */
    else
        cmp = GL_NEVER + (s->depth_cmp & 7);  /* GL's compare enums run in the PVR's order */
    glDepthFunc(cmp);
    glDepthMask(s->depth_write ? GL_TRUE : GL_FALSE);
    if (s->cull == PVR_CULLING_CCW || s->cull == PVR_CULLING_CW)
    {
        /* D3D's CULL_CCW removes triangles that wind counter-clockwise on
         * the screen; the picture is upright in the FBO, so those are GL's
         * front faces (cullswap in sf64.ini flips it) */
        int ccw = (s->cull == PVR_CULLING_CCW) ^ sCullSwap;

        glEnable(GL_CULL_FACE);
        glCullFace(ccw ? GL_FRONT : GL_BACK);
    }
    else
        glDisable(GL_CULL_FACE);
    if (blend)
    {
        glEnable(GL_BLEND);
        glBlendFunc(kBlendSrc[s->blend_src & 7], kBlendDst[s->blend_dst & 7]);
    }
    else
        glDisable(GL_BLEND);

    key = state_key(s);
    use_prog(key);
    if (sProgNow != NULL)
    {
        if (key & (1u << 6))
            glUniform3f(sProgNow->uFog, (float)((s->fog_color >> 16) & 255) / 255.0f,
                        (float)((s->fog_color >> 8) & 255) / 255.0f, (float)(s->fog_color & 255) / 255.0f);
        if (((key >> 7) & 3) == 1)
            glUniform1f(sProgNow->uRef, ((float)(sPtAlphaRef & 0xFF) - 0.25f) / 255.0f);
    }
    if (s->textured)
    {
        GLint f = (s->filter == PVR_FILTER_NEAREST) ? GL_NEAREST : GL_LINEAR;

        if (sFilterForce == 0)
            f = GL_NEAREST;
        else if (sFilterForce == 1)
            f = GL_LINEAR;
        glBindTexture(GL_TEXTURE_2D, s->tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, tex_wrap(s->addr_u));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, tex_wrap(s->addr_v));
    }
}

static void draw_verts(const XbVert *v, uint32_t n)
{
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(XbVert), &v->x);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(XbVert), &v->diffuse);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(XbVert), &v->specular);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(XbVert), &v->u);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)n);
}

static void select_target(const XbState *s)
{
    if (s->dst_sel && sSecFbo != 0)
        set_target(sSecFbo, sFboW, sFboH);
    else if (sSceneToTexture)
        set_target(sRttFbo, (int)sRttW, (int)sRttH);
    else
        set_target(sSceneFbo, sFboW, sFboH);
}

/* trace=N in sf64.ini: log every draw of frames N and N+1 (list, depth z range, depth test, blend, texture) */
static int sTraceAt, sFrameNo, sTraceLines;

static struct { GLuint tex; int w, h; } sDump[48];
static int sDumpN;

static void dump_textures(void)
{
    int i;
    GLuint fbo = 0;

    if (sDumpN == 0)
        return;
    glGenFramebuffers(1, &fbo);
    for (i = 0; i < sDumpN; i++)
    {
        int w = sDump[i].w, h = sDump[i].h;
        unsigned char *px;
        char name[96];
        FILE *f;

        if (w <= 0 || h <= 0 || w > 1024 || h > 1024)
            continue;
        px = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
        if (px == NULL)
            continue;
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sDump[i].tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        {
            int k;

            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            snprintf(name, sizeof(name), "texdump_%u_%dx%d.tga", (unsigned)sDump[i].tex, w, h);
            f = fopen(name, "wb");
            if (f != NULL)
            {
                unsigned char hd[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, (unsigned char)w, (unsigned char)(w >> 8),
                                         (unsigned char)h, (unsigned char)(h >> 8), 32, 8 };

                fwrite(hd, 1, 18, f);
                for (k = 0; k < w * h; k++)
                {
                    unsigned char bgra[4] = { px[k * 4 + 2], px[k * 4 + 1], px[k * 4], px[k * 4 + 3] };

                    fwrite(bgra, 1, 4, f);
                }
                fclose(f);
            }
        }
        free(px);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    sTargetFboNow = 0xFFFFFFFFu;
    sApplied = NULL;
    sDumpN = 0;
}

static void trace_draw(const char *tag, const XbVert *v, uint32_t n, const XbState *s)
{
    uint32_t i;
    float zmin = 1e30f, zmax = 0.0f;

    if (sTraceAt <= 0 || sFrameNo < sTraceAt || sFrameNo > sTraceAt + 1 || sTraceLines > 1500)
        return;
    for (i = 0; i < n; i++)
    {
        float z = v[i].w > 0.0f ? 1.0f / v[i].w : 0.0f;

        if (z < zmin) zmin = z;
        if (z > zmax) zmax = z;
    }
    sTraceLines++;
    if (s->textured && sFrameNo == sTraceAt && sDumpN < 48 && s->tex != 0 && !s->linear)
    {
        int k, have = 0;

        for (k = 0; k < sDumpN; k++)
            if (sDump[k].tex == s->tex)
                have = 1;
        if (!have)
        {
            sDump[sDumpN].tex = s->tex;
            sDump[sDumpN].w = (int)s->tex_w;
            sDump[sDumpN].h = (int)s->tex_h;
            sDumpN++;
        }
    }
    dbglog(DBG_NOTICE, "trace f%d %s n=%u z=%g..%g cmp=%u wr=%u blend=%u/%u tex=%u alpha=%u\n", sFrameNo, tag,
           (unsigned)n, zmin, zmax, s->depth_cmp & 7, s->depth_write, s->blend_src, s->blend_dst,
           s->textured ? s->tex : 0u, s->use_alpha);
}

static void draw_batches(int li)
{
    uint32_t i;

    for (i = 0; i < sBatchCount[li]; i++)
    {
        const XbBatch *b = &sBatches[li][i];
        const XbState *s = &sStates[b->state];

        select_target(s);
        apply_state(s);
        trace_draw(li ? "PT" : "OP", &sVerts[b->first], b->count, s);
        draw_verts(&sVerts[b->first], b->count);
    }
}

static int tri_cmp(const void *pa, const void *pb)
{
    const XbTri *a = (const XbTri *)pa, *b = (const XbTri *)pb;

    if (a->key < b->key)
        return -1;
    if (a->key > b->key)
        return 1;
    return a->order < b->order ? -1 : a->order > b->order ? 1 : 0;
}

static XbVert *sSorted;

static void draw_translucent(void)
{
    uint32_t i, start, n;

    if (sTriCount == 0)
        return;
    if (xbox_pvr_tr_sorted)
        qsort(sTris, sTriCount, sizeof(XbTri), tri_cmp);
    for (i = 0; i < sTriCount; i++)
        memcpy(&sSorted[i * 3], &sVerts[sTris[i].first], 3 * sizeof(XbVert));
    start = 0;
    while (start < sTriCount)
    {
        const XbState *s = &sStates[sTris[start].state];

        n = 1;
        while (start + n < sTriCount && sTris[start + n].state == sTris[start].state)
            n++;
        select_target(s);
        apply_state(s);
        trace_draw("TR", &sSorted[start * 3], n * 3, s);
        draw_verts(&sSorted[start * 3], n * 3);
        start += n;
    }
}

/* The scene FBO to the window, the 4:3 (or 16:9) picture as large as fits,
 * black around it. */
static void present(void)
{
    XbVert q[4];
    XbState s;
    float fa = (float)sFboW / (float)sFboH, wa = (float)sWinW / (float)sWinH;
    float hx = 1.0f, hy = 1.0f;
    int i;
    static const float cx[4] = { -1, 1, -1, 1 }, cy[4] = { -1, -1, 1, 1 };
    static const float cu[4] = { 0, 1, 0, 1 }, cv[4] = { 0, 0, 1, 1 };

    if (fa > wa)
        hy = wa / fa;
    else
        hx = fa / wa;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    sTargetFboNow = 0;
    glViewport(0, 0, sWinW, sWinH);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (sVideoEnabled)
    {
        memset(&s, 0, sizeof(s));
        s.textured = 1;
        s.env = PVR_TXRENV_REPLACE;
        s.use_alpha = 0;
        s.blend_src = PVR_BLEND_ONE;
        s.blend_dst = PVR_BLEND_ZERO;
        s.depth_cmp = PVR_DEPTHCMP_ALWAYS;
        s.cull = PVR_CULLING_NONE;
        s.filter = (uint8_t)(arm_cfg_int("scalefilter", 1) ? PVR_FILTER_BILINEAR : PVR_FILTER_NEAREST);
        s.addr_u = s.addr_v = ADDR_CLAMP;
        s.tex = sSceneTex;
        sApplied = NULL;
        glDisable(GL_DEPTH_TEST);
        {
            /* apply_state turns the depth test back on: draw it through a
             * state of its own, then switch the test off again */
            apply_state(&s);
            glDisable(GL_DEPTH_TEST);
        }
        for (i = 0; i < 4; i++)
        {
            q[i].x = cx[i] * hx;
            q[i].y = cy[i] * hy;
            q[i].z = 0.0f;
            q[i].w = 1.0f;
            q[i].diffuse = q[i].specular = 0xFFFFFFFFu;
            q[i].u = cu[i];
            q[i].v = cv[i];
        }
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(XbVert), &q[0].x);
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(XbVert), &q[0].diffuse);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(XbVert), &q[0].specular);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(XbVert), &q[0].u);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glEnable(GL_DEPTH_TEST);
    }
    sApplied = NULL;
}

int pvr_scene_finish(void)
{
    GLuint fbo;
    int tw, th;
    float zc;

    if (!sSceneOpen)
        return -1;
    sSceneOpen = 0;
    XboxPerf_SubmitBegin();

    fbo = sSceneToTexture ? sRttFbo : sSceneFbo;
    tw = sSceneToTexture ? (int)sRttW : sFboW;
    th = sSceneToTexture ? (int)sRttH : sFboH;
    sApplied = NULL;
    sProgKey = 0xFFFFFFFFu;
    glEnable(GL_DEPTH_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    if (sUsesSecondary && sSecFbo != 0)
    {
        set_target(sSecFbo, sFboW, sFboH);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    set_target(fbo, tw, th);
    zc = depth_map(sZClip, 0);
    glClearColor(sBgR, sBgG, sBgB, 1.0f);
    glClearDepthf(zc);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    draw_batches(0);
    draw_batches(1);
    draw_translucent();

    if (!sSceneToTexture)
    {
        present();
        arm_video_swap();
        dump_textures();
        sFrameNo++;
        sTraceLines = 0;
        if (arm_quit_requested())
            arm_exit_now();
    }
    sSceneToTexture = 0;

    if (sDropped)
    {
        static uint32_t told;

        if (told++ < 8)
            dbglog(DBG_WARNING, "pvr: scene over budget, %u primitives dropped\n", (unsigned)sDropped);
        sDropped = 0;
    }
    {
        static int told;
        GLenum e = glGetError();

        if (e != GL_NO_ERROR && told++ < 8)
            dbglog(DBG_ERROR, "gl: error %04x in frame %u\n", (unsigned)e, (unsigned)sFrame);
    }

    sFrame++;
    run_deferred();
    tex_sweep();
    arm_poll();
    xbox_maple_poll();
    xbox_maple_rumble_pump();
    return 0;
}

int pvr_wait_ready(void)
{
    return 0;
}

int pvr_check_ready(void)
{
    return 0;
}

int pvr_wait_render_done(void)
{
    return 0;
}

/* ============================================================= init */

int pvr_init(const pvr_init_params_t *params)
{
    uint8_t *base;
    const char *ext, *ren, *ver;
    int i;

    sAutosort = (params == NULL) || !params->autosort_disabled;
    if (sInited)
        return 0;

    InitializeCriticalSection(&sVramLock);

    base = (uint8_t *)VirtualAlloc(NULL, 3 * VRAM_SIZE, MEM_RESERVE, PAGE_READWRITE);
    if (base == NULL)
    {
        dbglog(DBG_CRITICAL, "pvr: no address space for texture memory\n");
        return -1;
    }
    sVram = (uint8_t *)(((uintptr_t)base + 2 * VRAM_SIZE - 1) & ~(uintptr_t)(2 * VRAM_SIZE - 1));
    if (VirtualAlloc(sVram, VRAM_SIZE, MEM_COMMIT, PAGE_READWRITE) == NULL)
    {
        dbglog(DBG_CRITICAL, "pvr: no memory for the 8 MB of texture memory\n");
        return -1;
    }
    vram_init_alloc();

    sVerts = (XbVert *)malloc(MAX_VERTS * sizeof(XbVert));
    sSorted = (XbVert *)malloc(MAX_VERTS * sizeof(XbVert));
    sTris = (XbTri *)malloc((MAX_VERTS / 3) * sizeof(XbTri));
    sStates = (XbState *)malloc(MAX_STATES * sizeof(XbState));
    sBatches[0] = (XbBatch *)malloc(MAX_BATCHES * sizeof(XbBatch));
    sBatches[1] = (XbBatch *)malloc(MAX_BATCHES * sizeof(XbBatch));
    if (!sVerts || !sSorted || !sTris || !sStates || !sBatches[0] || !sBatches[1])
    {
        dbglog(DBG_CRITICAL, "pvr: no memory for the vertex and batch buffers\n");
        return -1;
    }

    sRenderLines = arm_cfg_int("renderheight", 480);
    if (sRenderLines < 120)
        sRenderLines = 120;
    if (sRenderLines > 1080)
        sRenderLines = 1080;
    sCullSwap = arm_cfg_int("cullswap", 0) ? 1 : 0;
    sTraceAt = arm_cfg_int("trace", 0);
    dbglog(DBG_NOTICE, "settings: renderheight=%d edgemask=%d cullswap=%d (build of Nov 29, border test)\n", sRenderLines,
           arm_cfg_int("edgemask", 0), sCullSwap);
    sFilterForce = arm_cfg_int("filter", -1);

    if (arm_video_open(&sWinW, &sWinH) != 0)
    {
        dbglog(DBG_CRITICAL, "pvr: no window\n");
        arm_exit_now();         /* nothing to show: do not hang around holding the sound device */
        return -1;
    }
    if (gl_load() != 0)
    {
        arm_exit_now();
        return -1;
    }
    ren = (const char *)glGetString(GL_RENDERER);
    ver = (const char *)glGetString(GL_VERSION);
    ext = (const char *)glGetString(GL_EXTENSIONS);
    dbglog(DBG_INFO, "gl: %s | %s\n", ren ? ren : "?", ver ? ver : "?");
    sDepth24 = ext != NULL && strstr(ext, "GL_OES_depth24") != NULL;
    dbglog(DBG_INFO, "gl: depth %d-bit\n", sDepth24 ? 24 : 16);
    if (!sDepth24)
        dbglog(DBG_WARNING, "gl: no 24-bit depth renderbuffer: far backdrops may z-fight\n");

    sDisp16x9 = (sWinW * 9 >= sWinH * 14);
    for (i = 0; i < 4; i++)
        glEnableVertexAttribArray((GLuint)i);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_DITHER);
    glEnable(GL_DEPTH_TEST);
    glFrontFace(GL_CCW);

    sInited = 1;
    update_picture();

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, sWinW, sWinH);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    arm_video_swap();

    dbglog(DBG_INFO, "pvr: GLES2 up, window %dx%d, picture lines %d (%dx%d), texture RAM at %p\n",
           sWinW, sWinH, sRenderLines, sFboW, sFboH, (void *)sVram);
    return 0;
}

int pvr_init_defaults(void)
{
    return pvr_init(NULL);
}

int pvr_shutdown(void)
{
    return 0;
}

/* ===================================================== header compiler
 * KallistiOS's own (kernel/arch/dreamcast/hardware/pvr/pvr_prim.c), so the
 * words the port's headers carry are exactly the Dreamcast's. */

void pvr_poly_compile(pvr_poly_hdr_t *dst, const pvr_poly_cxt_t *src)
{
    uint32_t cmd, mode2, mode3;

    cmd = PVR_CMD_POLYHDR
        | FIELD_PREP(PVR_TA_CMD_TXRENABLE, (uint32_t)src->txr.enable)
        | FIELD_PREP(PVR_TA_CMD_TYPE, (uint32_t)src->list_type)
        | FIELD_PREP(PVR_TA_CMD_CLRFMT, (uint32_t)src->fmt.color)
        | FIELD_PREP(PVR_TA_CMD_SHADE, (uint32_t)src->gen.shading)
        | FIELD_PREP(PVR_TA_CMD_UVFMT, (uint32_t)src->fmt.uv)
        | FIELD_PREP(PVR_TA_CMD_USERCLIP, (uint32_t)src->gen.clip_mode)
        | FIELD_PREP(PVR_TA_CMD_MODIFIER, (uint32_t)src->fmt.modifier)
        | FIELD_PREP(PVR_TA_CMD_MODIFIERMODE, (uint32_t)src->gen.modifier_mode)
        | FIELD_PREP(PVR_TA_CMD_SPECULAR, (uint32_t)src->gen.specular);
    dst->cmd = cmd;

    dst->mode1 = FIELD_PREP(PVR_TA_PM1_DEPTHCMP, (uint32_t)src->depth.comparison)
        | FIELD_PREP(PVR_TA_PM1_CULLING, (uint32_t)src->gen.culling)
        | FIELD_PREP(PVR_TA_PM1_DEPTHWRITE, (uint32_t)src->depth.write)
        | FIELD_PREP(PVR_TA_PM1_TXRENABLE, (uint32_t)src->txr.enable);

    mode2 = FIELD_PREP(PVR_TA_PM2_SRCBLEND, (uint32_t)src->blend.src)
        | FIELD_PREP(PVR_TA_PM2_DSTBLEND, (uint32_t)src->blend.dst)
        | FIELD_PREP(PVR_TA_PM2_SRCENABLE, (uint32_t)src->blend.src_enable)
        | FIELD_PREP(PVR_TA_PM2_DSTENABLE, (uint32_t)src->blend.dst_enable)
        | FIELD_PREP(PVR_TA_PM2_FOG, (uint32_t)src->gen.fog_type)
        | FIELD_PREP(PVR_TA_PM2_CLAMP, (uint32_t)src->gen.color_clamp)
        | FIELD_PREP(PVR_TA_PM2_ALPHA, (uint32_t)src->gen.alpha);

    if (!src->txr.enable)
    {
        mode3 = 0;
    }
    else
    {
        mode2 |= FIELD_PREP(PVR_TA_PM2_TXRALPHA, (uint32_t)src->txr.alpha)
            | FIELD_PREP(PVR_TA_PM2_UVFLIP, (uint32_t)src->txr.uv_flip)
            | FIELD_PREP(PVR_TA_PM2_UVCLAMP, (uint32_t)src->txr.uv_clamp)
            | FIELD_PREP(PVR_TA_PM2_FILTER, (uint32_t)src->txr.filter)
            | FIELD_PREP(PVR_TA_PM2_MIPBIAS, (uint32_t)src->txr.mipmap_bias)
            | FIELD_PREP(PVR_TA_PM2_TXRENV, (uint32_t)src->txr.env)
            | FIELD_PREP(PVR_TA_PM2_USIZE, (uint32_t)(__builtin_ctz(src->txr.width) - 3))
            | FIELD_PREP(PVR_TA_PM2_VSIZE, (uint32_t)(__builtin_ctz(src->txr.height) - 3));
        mode3 = FIELD_PREP(PVR_TA_PM3_MIPMAP, (uint32_t)src->txr.mipmap)
            | (uint32_t)src->txr.format
            | to_pvr_txr_ptr(src->txr.base);
    }
    dst->mode2 = mode2;
    dst->mode3 = mode3;
    if (src->fmt.modifier && src->gen.modifier_mode)
    {
        dst->mode2_1 = mode2;
        dst->mode3_1 = mode3;
    }
}

void pvr_poly_cxt_col(pvr_poly_cxt_t *dst, pvr_list_t list)
{
    bool alpha;

    memset(dst, 0, sizeof(pvr_poly_cxt_t));
    dst->list_type = list;
    alpha = list > PVR_LIST_OP_MOD;
    dst->fmt.color = PVR_CLRFMT_ARGBPACKED;
    dst->fmt.uv = false;
    dst->gen.shading = true;
    dst->depth.comparison = PVR_DEPTHCMP_GREATER;
    dst->depth.write = PVR_DEPTHWRITE_ENABLE;
    dst->gen.culling = PVR_CULLING_CCW;
    dst->txr.enable = false;
    dst->gen.alpha = alpha;
    if (!alpha)
    {
        dst->blend.src = PVR_BLEND_ONE;
        dst->blend.dst = PVR_BLEND_ZERO;
    }
    else
    {
        dst->blend.src = PVR_BLEND_SRCALPHA;
        dst->blend.dst = PVR_BLEND_INVSRCALPHA;
    }
    dst->blend.src_enable = PVR_BLEND_DISABLE;
    dst->blend.dst_enable = PVR_BLEND_DISABLE;
    dst->gen.fog_type = PVR_FOG_DISABLE;
    dst->gen.color_clamp = false;
}

void pvr_poly_cxt_txr(pvr_poly_cxt_t *dst, pvr_list_t list,
                                 int textureformat, int tw, int th, pvr_ptr_t textureaddr,
                                 int filtering)
{
    bool alpha;

    memset(dst, 0, sizeof(pvr_poly_cxt_t));
    dst->list_type = list;
    alpha = list > PVR_LIST_OP_MOD;
    dst->fmt.color = PVR_CLRFMT_ARGBPACKED;
    dst->fmt.uv = false;
    dst->gen.shading = true;
    dst->depth.comparison = PVR_DEPTHCMP_GREATER;
    dst->depth.write = PVR_DEPTHWRITE_ENABLE;
    dst->gen.culling = PVR_CULLING_CCW;
    dst->txr.enable = true;
    dst->gen.alpha = alpha;
    dst->txr.alpha = false;
    if (!alpha)
    {
        dst->blend.src = PVR_BLEND_ONE;
        dst->blend.dst = PVR_BLEND_ZERO;
        dst->txr.env = PVR_TXRENV_MODULATE;
    }
    else
    {
        dst->blend.src = PVR_BLEND_SRCALPHA;
        dst->blend.dst = PVR_BLEND_INVSRCALPHA;
        dst->txr.env = PVR_TXRENV_MODULATEALPHA;
    }
    dst->blend.src_enable = PVR_BLEND_DISABLE;
    dst->blend.dst_enable = PVR_BLEND_DISABLE;
    dst->gen.fog_type = PVR_FOG_DISABLE;
    dst->gen.color_clamp = false;
    dst->txr.uv_flip = PVR_UVFLIP_NONE;
    dst->txr.uv_clamp = PVR_UVCLAMP_NONE;
    dst->txr.filter = (pvr_filter_mode_t)filtering;
    dst->txr.mipmap_bias = PVR_MIPBIAS_NORMAL;
    dst->txr.width = tw;
    dst->txr.height = th;
    dst->txr.base = textureaddr;
    dst->txr.format = textureformat;
}

/* ================================================= registers and misc */

/* The vertex fog colour changed while a header is in force: the polygons
 * that follow take the new colour, so they get a state of their own (the
 * ones already queued keep theirs). */
static void fog_color_changed(void)
{
    XbState s;

    if (!sHaveHeader || sCurState == 0xFFFFFFFF)
        return;
    if (sStates[sCurState].fog != PVR_FOG_VERTEX || sStates[sCurState].fog_color == sFogVertexColor)
        return;
    if (sStateCount == MAX_STATES)
    {
        sDropped++;
        sHaveHeader = 0;
        return;
    }
    s = sStates[sCurState];
    s.fog_color = sFogVertexColor;
    sStates[sStateCount] = s;
    sCurState = sStateCount++;
}

void pvr_xbox_reg_write(uint32_t reg, uint32_t value)
{
    if (reg == PVR_PT_ALPHA_REF)
        sPtAlphaRef = value & 0xFF;
    else if (reg == PVR_TEXTURE_MODULO)
        sTxrStride = (value & 0x1F) * 32;
    else if (reg >= PVR_PALETTE_TABLE_BASE && reg < PVR_PALETTE_TABLE_BASE + 4 * 1024)
        pvr_set_pal_entry((reg - PVR_PALETTE_TABLE_BASE) / 4, value);
    else if (reg == PVR_FOG_VERTEX_COLOR)
    {
        sFogVertexColor = value;
        fog_color_changed();
    }
    else if (reg == PVR_FOG_TABLE_COLOR)
        sFogTableColor = value;
    else if (reg == PVR_FOG_DENSITY)
        sFogDensity = value;
    else if (reg == PVR_OBJECT_CLIP)
        sObjectClip = value;
    else if (reg == PVR_SCALER_CFG)
        sScalerCfg = value;     /* the display's scaler: the Xbox scales its own way */
    /* every other register is the TA's or the display's, which the backend
     * does not model */
}

uint32_t pvr_xbox_reg_read(uint32_t reg)
{
    if (reg == PVR_PT_ALPHA_REF)
        return sPtAlphaRef;
    if (reg == PVR_TEXTURE_MODULO)
        return sTxrStride / 32;
    if (reg >= PVR_PALETTE_TABLE_BASE && reg < PVR_PALETTE_TABLE_BASE + 4 * 1024)
        return sPal[(reg - PVR_PALETTE_TABLE_BASE) / 4];
    if (reg == PVR_FOG_VERTEX_COLOR)
        return sFogVertexColor;
    if (reg == PVR_FOG_TABLE_COLOR)
        return sFogTableColor;
    if (reg == PVR_FOG_DENSITY)
        return sFogDensity;
    if (reg == PVR_OBJECT_CLIP)
        return sObjectClip;
    if (reg == PVR_SCALER_CFG)
        return sScalerCfg;
    return 0;
}

/* ================================================ the TA input and DR */

/* pvr_dr_target's two store-queue slots */
static uint32_t sDrSlot[2][8] __attribute__((aligned(32)));

void *pvr_xbox_dr_slot(uint32_t which)
{
    return sDrSlot[which & 1];
}

void pvr_xbox_dr_commit(void *addr)
{
    pvr_prim(addr, 32);
}

/* dc/sq.h: blocks for the TA's input go to the emulated TA */
void *sq_fast_cpy(void *dest, const void *src, size_t cnt)
{
    if ((uintptr_t)dest == (uintptr_t)SQ_MASK_DEST(PVR_TA_INPUT))
    {
        pvr_prim(src, cnt * 32);
    }
    else
    {
        static int told;

        if (told++ < 4)
            dbglog(DBG_ERROR, "sq_fast_cpy: store-queue target %08lx is not the TA\n",
                   (unsigned long)(uintptr_t)dest);
    }
    return dest;
}

/* ========================================== the framebuffer, for vram_s */

static uint16_t *sVramMirror;
static uint32_t sVramFrame = 0xFFFFFFFF;
static uint8_t *sReadBuf;
static size_t sReadSize;

/* A 640x480 RGB565 picture of the last frame shown (the motion blur reads
 * every 4th pixel of every 4th row), read back from the scene FBO. */
uint16_t *pvr_xbox_vram_s(void)
{
    int x, y;
    size_t need;

    if (sVramMirror == NULL)
    {
        sVramMirror = (uint16_t *)calloc(SCR_W * SCR_H, sizeof(uint16_t));
        if (sVramMirror == NULL)
        {
            static uint16_t dummy[SCR_W * SCR_H];

            sVramMirror = dummy;
        }
    }
    if (!sInited || sVramFrame == sFrame || sSceneFbo == 0)
        return sVramMirror;
    sVramFrame = sFrame;
    need = (size_t)sFboW * sFboH * 4;
    if (need > sReadSize)
    {
        void *p = realloc(sReadBuf, need);

        if (p == NULL)
            return sVramMirror;
        sReadBuf = (uint8_t *)p;
        sReadSize = need;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, sSceneFbo);
    sTargetFboNow = 0xFFFFFFFFu;
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, sFboW, sFboH, GL_RGBA, GL_UNSIGNED_BYTE, sReadBuf);
    for (y = 0; y < SCR_H; y += 4)
    {
        int fy = (int)((float)y * sDispScaleY + sDispOffY);
        const uint8_t *row;

        if (fy >= sFboH)
            break;
        row = sReadBuf + (size_t)(sFboH - 1 - fy) * sFboW * 4;
        for (x = 0; x < SCR_W; x += 4)
        {
            int fx = (int)((float)x * sDispScaleX + sDispOffX);
            const uint8_t *p;

            if (fx < 0)
                fx = 0;
            if (fx >= sFboW)
                fx = sFboW - 1;
            p = row + fx * 4;
            sVramMirror[y * SCR_W + x] = (uint16_t)(((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3));
        }
    }
    return sVramMirror;
}

int pvr_xbox_device_ready(void)
{
    return sInited;
}

void pvr_set_bg_color(float r, float g, float b)
{
    sBgR = r < 0 ? 0 : r > 1 ? 1 : r;
    sBgG = g < 0 ? 0 : g > 1 ? 1 : g;
    sBgB = b < 0 ? 0 : b > 1 ? 1 : b;
}

void pvr_set_zclip(float zc)
{
    sZClip = zc;
}

int pvr_get_vbl_count(void)
{
    return (int)sFrame;
}

int pvr_get_stats(pvr_stats_t *stat)
{
    if (!sInited || stat == NULL)
        return -1;
    memset(stat, 0, sizeof(*stat));
    stat->frame_count = sFrame;
    stat->vbl_count = sFrame;
    stat->vtx_buffer_used = sVertCount * sizeof(XbVert);
    stat->vtx_buffer_used_max = MAX_VERTS * sizeof(XbVert);
    stat->frame_rate = 60.0f;
    stat->enabled_list_mask = (1u << PVR_LIST_OP_POLY) | (1u << PVR_LIST_PT_POLY) |
                              (1u << PVR_LIST_TR_POLY);
    return 0;
}

/* ================================================================ video */

void vid_set_mode(int dm, vid_pixel_mode_t pm)
{
    (void)dm;
    (void)pm;
}

void vid_waitvbl(void)
{
    usleep(16000);
}

void vid_border_color(int r, int g, int b)
{
    (void)r;
    (void)g;
    (void)b;
}

void vid_set_enabled(int val)
{
    sVideoEnabled = val ? 1 : 0;
}

int vid_check_cable(void)
{
    return CT_VGA;
}
