/* gfx_arm.c -- the console's rendering backend: what src/gfx/gfx_pvr.c is on the Dreamcast, without a Dreamcast.
 *
 * The display-list interpreter (src/gfx/gfx_retro_dc.c) hands over what the N64's modes ask for (texture, blending, depth, fog) and vertices; here that
 * becomes a picture for the graphics chip (gpu_arm.h), which gpu_draw_arm.c draws. There is no texture memory to keep, nothing is twiddled, there are
 * no polygon headers: a texture is sent as the interpreter made it, a change of state is a new material, a vertex is written once.
 *
 *   opaque and cutout triangles   are grouped by material and drawn near to far where the depth buffer settles the result
 *   blended ones                  in the N64's order, or far to near (the port's SORT TRANSLUCENCY option)
 *   a picture over the last one   (the N64 not clearing its frame buffer) is done on the graphics chip: gfx_arm_over */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <GLES2/gl2.h>
#include <PR/gbi.h>
#include <kos.h>
#include <kos/dbglog.h>

#include "gfx_cc.h"
#include "gfx_rendering_api.h"
#include "xbox_settings.h"
#include "arm.h"
#include "gpu_arm.h"
#include "tex_hd.h"

struct GpuBuild gGpu;
int xbox_pvr_tr_sorted;                 /* the menu's SORT TRANSLUCENCY */

/* ================================================================ depth */
#define ZMAX 4200.0
const float gGpuDepthZ[4] = { 1.5e-4f, 0.12f, 2.1f, (float)ZMAX };
/* depth 0, 0.10, 0.78, 0.80 and 1 there */
#define FIRST(d0, d1, z0, z1) (float)(2.0 * ((d0) - (z0) * ((d1) - (d0)) / ((z1) - (z0))) - 1.0)
#define SECOND(d0, d1, z0, z1) (float)(2.0 * ((d1) - (d0)) / ((z1) - (z0)))
const float gGpuDepthA[4] = { FIRST(0.0, 0.10, 0.0, 1.5e-4), FIRST(0.10, 0.78, 1.5e-4, 0.12), FIRST(0.78, 0.80, 0.12, 2.1), FIRST(0.80, 1.0, 2.1, ZMAX) };
const float gGpuDepthB[4] = { SECOND(0.0, 0.10, 0.0, 1.5e-4), SECOND(0.10, 0.78, 1.5e-4, 0.12), SECOND(0.78, 0.80, 0.12, 2.1), SECOND(0.80, 1.0, 2.1, ZMAX) };

/* ================================================================ textures */
#define TEX_MAX 1024                    /* the interpreter's: 1.. in the order it first meets them since the last scene */
typedef struct Tex {
    int32_t gpu;                        /* its number for the graphics chip, 0 none */
    uint32_t used;                      /* the picture that last drew with it */
    uint8_t filter, wu, wv, opaque;
    float us, vs;                       /* how much of it is the texture, not padding */
} Tex;
static Tex sTex[TEX_MAX];
static uint32_t sTexN, sBound, sPic;
static uint32_t sTexMade;

/* the chip's numbers: one that is let go of comes back when the pictures that may name it are done */
static int32_t sFree[GPU_MAX_TEX];
static int sFreeN, sNext = 1;
typedef struct Gone { int32_t tex; uint32_t pic; } Gone;
static Gone sGone[GPU_MAX_TEX];
static uint32_t sGoneAt, sGoneN;
#define KEEP 4
static HdPic sPicHd = { .kind = 255 };  /* the next texture's finer picture, if its kind isn't 255 */

static void upload(int32_t tex, int w, int h, uint32_t type, void *data)
{
    GpuFrame *f = gGpu.f;
    GpuUpload *u;

    if (f->nup == f->upMax)
    {
        GpuUpload *n = realloc(f->up, (f->upMax ? f->upMax * 2 : 256) * sizeof(*n));

        if (n == NULL) { if (sPicHd.kind == 255) free(data); return; }
        f->up = n;
        f->upMax = f->upMax ? f->upMax * 2 : 256;
    }
    u = &f->up[f->nup++];
    u->tex = tex; u->w = (uint16_t)w; u->h = (uint16_t)h; u->format = GL_RGBA; u->type = type; u->data = data; u->levels = u->keep = 0;
}

static void tex_let_go(int32_t t)
{
    if (t == 0 || sGoneN == GPU_MAX_TEX) return;
    sGone[(sGoneAt + sGoneN) % GPU_MAX_TEX] = (Gone){ t, sPic };
    sGoneN++;
}

static void tex_gone(void)
{
    while (sGoneN > 0 && sPic - sGone[sGoneAt].pic >= KEEP)
    {
        upload(sGone[sGoneAt].tex, 0, 0, 0, NULL);
        sFree[sFreeN++] = sGone[sGoneAt].tex;
        sGoneAt = (sGoneAt + 1) % GPU_MAX_TEX;
        sGoneN--;
    }
}

static int32_t tex_number(void) { return sFreeN > 0 ? sFree[--sFreeN] : sNext < GPU_MAX_TEX ? sNext++ : 0; }

/* ---- "Stale TEXEL1" (Sector X's warp-zone enemies, SETUPDL_35/87): they sample a texture that was never loaded, so on the N64 they show what
 * earlier textures left in texture memory, read in the wrong format: coloured garbage that moves. Here it is the last textures' own bytes. */
#define JUNK 128
static uint16_t sJunk[JUNK * JUNK];
static uint32_t sJunkAt, sJunkPic, sRng = 0x9E3779B9u;
static int32_t sJunkTex;
static uint8_t sStale;

static void junk_tex(void)
{
    uint16_t *d;

    if (sJunkTex && sPic - sJunkPic < 2) return;
    d = malloc(sizeof(sJunk));
    if (d == NULL) return;
    if (sJunkTex) tex_let_go(sJunkTex);
    sRng = sRng * 1664525u + 1013904223u;
    {
        const uint32_t at = sRng >> 8 & (JUNK * JUNK - 1);

        memcpy(d, sJunk + at, (JUNK * JUNK - at) * 2);
        memcpy(d + (JUNK * JUNK - at), sJunk, at * 2);
    }
    sJunkTex = tex_number();
    sJunkPic = sPic;
    if (sJunkTex) upload(sJunkTex, JUNK, JUNK, GL_UNSIGNED_SHORT_4_4_4_4, d);
    else free(d);
}

/* ================================================================ the state */
static struct { uint8_t test, write, env, fog, textured, kind, src, dst; uint32_t fogCol; } sS = { 1, 1, GFX_TEXENV_MODULATE, 0, 0, 0, GFX_BLENDF_SRCALPHA, GFX_BLENDF_INVSRCALPHA, 0 };
static int sFilter = -1;                /* sf64.ini filter: 0 or 1 for every texture */

#define MAT_HASH 1024
static uint16_t sMatOf[MAT_HASH];
static uint32_t sMatPic[MAT_HASH];

static void mat_use(const GpuMat *want)
{
    GpuFrame *f = gGpu.f;
    uint32_t h = (uint32_t)want->tex * 2654435761u, k;
    const uint32_t *p = (const uint32_t *)want;

    for (k = 0; k < GPU_MAT_KEY / 4; k++) h = (h ^ p[k]) * 16777619u;
    for (h = (h ^ h >> 15) & (MAT_HASH - 1); sMatPic[h] == sPic; h = (h + 1) & (MAT_HASH - 1))
        if (memcmp(&f->mat[sMatOf[h]], want, GPU_MAT_KEY) == 0)
        {
            gGpu.mi = sMatOf[h];
            gGpu.m = &f->mat[gGpu.mi];
            return;
        }
    if (f->nmat >= MAT_HASH * 3 / 4) { gGpu.dropped++; return; }        /* (the last one is drawn with, then) */
    sMatPic[h] = sPic;
    sMatOf[h] = gGpu.mi = (uint16_t)f->nmat++;
    gGpu.m = &f->mat[gGpu.mi];
    *gGpu.m = *want;
    gGpu.m->colAnd = 0xFFFFFFFFu;
    gGpu.m->ofsOr = 0;
}

void gpu_material(void)
{
    GpuMat m;

    memset(&m, 0, sizeof(m));
    m.list = sS.kind;
    m.test = sS.test;
    m.write = sS.write;
    m.src = GFX_BLENDF_ONE;
    m.dst = GFX_BLENDF_ZERO;
    m.env = GFX_TEXENV_MODULATE;
    if (sS.kind == GPU_BLENDED)
    {
        /* blended surfaces are hidden by what is nearer, whatever their mode says: those that aren't tested have a depth of their own (the backdrops'
         * and the layers' of the interpreter) */
        m.test = 1;
        m.src = sS.src;
        m.dst = sS.dst;
    }
    if (sS.textured && sBound && sTex[sBound].gpu)
    {
        Tex *t = &sTex[sBound];

        m.textured = 1;
        m.env = sS.env;
        m.tex = t->gpu;
        m.filter = sFilter >= 0 ? (uint8_t)sFilter : t->filter;
        m.wu = t->wu;
        m.wv = t->wv;
        t->used = sPic;
        if (sStale)
        {
            junk_tex();
            if (sJunkTex) { m.tex = sJunkTex; m.filter = m.wu = m.wv = 0; }
        }
    }
    m.fog = sS.fog;
    if (m.fog) m.fogCol = sS.fogCol;
    m.loose = m.list != GPU_BLENDED && m.write && m.test;
    mat_use(&m);
    gGpu.dirty = 0;
}

/* ================================================================ triangles */
static uint16_t sSeg;                   /* counts the places that drawing can't be moved across */
static int sHeld;                       /* the last triangles had to keep their place */
static float sNearest;                  /* of the 2D layers drawn so far */

void gpu_run_new(void)
{
    GpuFrame *f = gGpu.f;
    GpuRun *u;

    if (f->nrun >= GPU_MAX_RUNS) { gGpu.dropped++; f->nrun--; f->ni = f->run[f->nrun].first; }
    u = &f->run[f->nrun++];
    /* one that isn't settled by depth alone: what came before is drawn before it, what comes after, after */
    if (!gGpu.m->loose || sHeld) { sSeg++; sHeld = !gGpu.m->loose; }
    u->first = f->ni;
    u->count = 0;
    u->mat = gGpu.mi;
    u->seg = sSeg;
    u->z = -1.0f;
}

static float depth_of(unsigned a) { return gGpu.aux[a].zw / gGpu.f->v[a].w; }
static float sWhole;                    /* the nearest z of the triangle that pieces are being cut from; 0 none is */

void gpu_tri_blend(unsigned a, unsigned b, unsigned c)
{
    GpuFrame *f = gGpu.f;
    GpuTri *t = &f->tri[f->ntri];

    if (f->ntri >= GPU_MAX_TRIS) { gGpu.dropped++; return; }
    f->ntri++;
    t->mat = gGpu.mi; t->i[0] = (uint16_t)a; t->i[1] = (uint16_t)b; t->i[2] = (uint16_t)c;
    t->key = 0.0f;
    if (f->sorted)
    {
        const float x = depth_of(a), y = depth_of(b), z = depth_of(c);

        t->key = sWhole > 0.0f ? sWhole : x > y ? (x > z ? x : z) : y > z ? y : z;
    }
}

/* the point of the edge a..b where the depth is z, as the last of piece s or the first of the next: in clip space everything is straight */
static unsigned between(unsigned a, unsigned b, float z, uint32_t s)
{
    GpuFrame *f = gGpu.f;
    const GpuVtx *p = &f->v[a], *q = &f->v[b];
    const unsigned n = f->nv;
    GpuVtx *o = &f->v[n];
    const float da = gGpu.aux[a].zw - z * p->w, db = gGpu.aux[b].zw - z * q->w, t = da / (da - db);
    int i;

    f->nv = n + 1;
    o->x = p->x + (q->x - p->x) * t;
    o->y = p->y + (q->y - p->y) * t;
    o->w = p->w + (q->w - p->w) * t;
    o->u = p->u + (q->u - p->u) * t;
    o->v = p->v + (q->v - p->v) * t;
    o->col = o->ofs = 0;
    for (i = 0; i < 32; i += 8)
    {
        const float c0 = (float)(p->col >> i & 255), c1 = (float)(q->col >> i & 255), o0 = (float)(p->ofs >> i & 255), o1 = (float)(q->ofs >> i & 255);

        o->col |= (uint32_t)(c0 + (c1 - c0) * t + 0.5f) << i;
        o->ofs |= (uint32_t)(o0 + (o1 - o0) * t + 0.5f) << i;
    }
    gGpu.aux[n].zw = z * o->w;
    gGpu.aux[n].seg = s;
    o->z = (gGpuDepthA[s] + gGpuDepthB[s] * z) * o->w;
    return n;
}

void gpu_tri_cut(unsigned a, unsigned b, unsigned c)
{
    unsigned p[10] = { a, b, c }, n = 3, i, s;

    if (gGpu.f->nv + 64 > GPU_MAX_VERTS) { gGpu.dropped++; return; }
    if (gGpu.f->sorted && gGpu.m->list == GPU_BLENDED)
    {
        const float x = depth_of(a), y = depth_of(b), z = depth_of(c);

        sWhole = x > y ? (x > z ? x : z) : y > z ? y : z;
    }
    for (s = 0; s < 4 && n >= 3; s++)           /* the part of it in each piece of the depth map */
    {
        unsigned lo[10], hi[10], nl = 0, nh = 0;

        for (i = 0; i < n; i++)
        {
            const unsigned v = p[i], w = p[(i + 1) % n];
            const int vin = gGpu.aux[v].seg <= s, win = gGpu.aux[w].seg <= s;

            if (vin) lo[nl++] = v;
            else hi[nh++] = v;
            if (vin != win && nl < 8 && nh < 8)
            {
                lo[nl++] = between(v, w, gGpuDepthZ[s], s);
                hi[nh++] = between(v, w, gGpuDepthZ[s], s + 1);
            }
        }
        for (i = 1; i + 1 < nl; i++) gpu_tri_out(lo[0], lo[i], lo[i + 1]);
        memcpy(p, hi, sizeof(hi));
        n = nh;
    }
    sWhole = 0.0f;
}

/* the game's viewport and the picture's shape: pixels of 640x480 are 640 (or, widescreen, 853.3 with the same middle) across the picture */
static float sVp[4] = { 320.0f, 320.0f, -240.0f, 240.0f }, sKx = 1.0f / 320.0f;

void gpu_viewport(float xs, float xb, float ys, float yb)
{
    sVp[0] = xs; sVp[1] = xb; sVp[2] = ys; sVp[3] = yb;
    gGpu.ax = xs * sKx;
    gGpu.bx = (xb - 320.0f) * sKx;
    gGpu.ay = -ys * (1.0f / 240.0f);
    gGpu.by = (240.0f - yb) * (1.0f / 240.0f);
}

/* a rectangle: upper left, lower left, upper right, lower right, in pixels, all at depth z */
void gfx_arm_quad(const pvr_vertex_t *q, float z)
{
    GpuFrame *f = gGpu.f;
    unsigned n = f->nv;
    int i;

    if (gGpu.dirty || gGpu.m == NULL) gpu_material();
    if (gGpu.m->list == GPU_BLENDED && gGpu.m->src == GFX_BLENDF_SRCALPHA && gGpu.m->dst != GFX_BLENDF_ZERO && gGpu.m->env != GFX_TEXENV_REPLACE &&
        gGpu.m->env != GFX_TEXENV_MODULATE && ((q[0].argb | q[1].argb | q[2].argb | q[3].argb) >> 24) == 0) return;    /* clear glass: a fade that is over */
    if (gGpu.m->list == GPU_BLENDED && !gGpu.m->textured && ((q[0].argb | q[1].argb | q[2].argb | q[3].argb) >> 24) == 0 && gGpu.m->src == GFX_BLENDF_SRCALPHA) return;
    if (n == 0 && gGpu.m->list == GPU_OPAQUE && !gGpu.m->textured && !f->keep && q[0].argb == q[3].argb && q[0].argb == q[1].argb && q[0].argb == q[2].argb &&
        q[0].x < 17.0f && q[0].y < 17.0f && q[3].x > 623.0f && q[3].y > 463.0f)
    {
        /* the background, before anything else (inside the N64's edge, which is seen here): what the picture is cleared to, not a layer of pixels */
        for (i = 0; i < 3; i++)
        {
            const uint32_t c = (q[0].argb >> (16 - 8 * i) & 255) + (q[0].oargb >> (16 - 8 * i) & 255);

            f->bg[i] = c > 255 ? 1.0f : (float)c / 255.0f;
        }
        return;
    }
    if (gGpu.m->list != GPU_BLENDED && !gGpu.m->test && gGpu.m->write && z > sNearest)
    {
        /* drawn over everything so far, and nearer than all of it: the depth buffer settles it */
        GpuMat m = *gGpu.m;

        m.test = m.loose = 1;
        mat_use(&m);
        gGpu.dirty = 1;
    }
    if (z > sNearest) sNearest = z;
    if (n + 4 > GPU_MAX_VERTS) { gGpu.dropped++; return; }
    for (i = 0; i < 4; i++)
    {
        GpuVtx *o;

        gpu_vertex(0, 0, 1.0f, z, q[i].u, q[i].v, q[i].argb, q[i].oargb & 0xFFFFFFu);
        o = &f->v[n + i];
        o->x = (q[i].x - 320.0f) * sKx;
        o->y = 1.0f - q[i].y * (1.0f / 240.0f);
    }
    gpu_tri_out(n, n + 1, n + 2);
    gpu_tri_out(n + 1, n + 2, n + 3);
}

/* ================================================================ the interpreter's table */
struct ShaderProgram { uint32_t id; uint8_t textured; int inputs; };
static struct ShaderProgram sProg[64];
static int sProgN;

static void none(void) {}
static void set1(uint8_t *p, uint8_t v) { if (*p != v) { *p = v; gGpu.dirty = 1; } }

static struct ShaderProgram *new_shader(uint32_t id)
{
    struct CCFeatures f;
    struct ShaderProgram *p = &sProg[sProgN < 63 ? sProgN++ : 63];

    gfx_cc_get_features(id, &f);
    p->id = id;
    p->textured = f.used_textures[0];
    p->inputs = f.num_inputs;
    return p;
}

static struct ShaderProgram *lookup_shader(uint32_t id)
{
    int i;

    for (i = 0; i < sProgN; i++) if (sProg[i].id == id) return &sProg[i];
    return NULL;
}

static uint8_t shader_info(struct ShaderProgram *p, uint8_t *n) { *n = (uint8_t)p->inputs; return p->textured; }

static uint32_t new_texture(void)
{
    uint32_t id = ++sTexN;

    if (id >= TEX_MAX)
    {
        static int told;

        if (told++ < 4) dbglog(DBG_WARNING, "gpu: more than %d textures in a scene\n", TEX_MAX);
        id = TEX_MAX - 1;
        tex_let_go(sTex[id].gpu);
    }
    memset(&sTex[id], 0, sizeof(sTex[id]));
    sTex[id].us = sTex[id].vs = 1.0f;
    return id;
}

static void select_texture(uint32_t id)
{
    if (sBound == id) return;
    sBound = id;
    gGpu.dirty = 1;
}

static uint8_t sInvert;                 /* channels stored as 1 - t (pvr_combiner_tex_invert_mask) */
extern int gfx_pvr_next_opaque;

static uint32_t pot(uint32_t v) { uint32_t p = 8; while (p < v) p <<= 1; return p; }

extern uint16_t gTextCharPalettes[4][16];

/* ---- finer pictures (tex_hd.h), from sf64hd.dat if it is there and sf64.ini doesn't say hdtextures=0 */
static int sHd, sTexLog;

/* The texture in N64 memory that the interpreter is about to convert: its texels (16 and 32-bit ones are kept in our byte order), bytes, the tile's line, what is
 * loaded and what the tile has; tlut: the palettes as the game has them, or none, and which of them (of 16 colours). */
void gfx_arm_finer(const void *addr, uint32_t bytes, uint32_t line, int fmt, int siz, int tw, int th, const uint16_t *tlut, int number)
{
    static uint8_t t[8192];
    uint16_t pal[256];
    const int stride = siz == G_IM_SIZ_32b ? (int)line * 2 : (int)line, w = siz == G_IM_SIZ_4b ? stride * 2 : stride >> (siz - 1), h = stride ? (int)bytes / stride : 0;
    uint32_t i, crc = 0, palSum = 0;
    int k, there = 0, letters, which = number;

    sPicHd.kind = 255;
    if ((!sHd && !sTexLog) || sInvert || !addr || w < 1 || h < 1 || bytes > sizeof(t)) return;
    memcpy(t, addr, bytes);
    if (siz == G_IM_SIZ_16b) for (i = 0; i + 1 < bytes; i += 2) { const uint8_t c = t[i]; t[i] = t[i + 1]; t[i + 1] = c; }
    if (siz == G_IM_SIZ_32b) for (i = 0; i + 3 < bytes; i += 4) { uint32_t c; memcpy(&c, t + i, 4); c = __builtin_bswap32(c); memcpy(t + i, &c, 4); }
    if (fmt == G_IM_FMT_CI)
    {
        if (!tlut) return;
        /* (the emulators look at twice the distance for a 16-colour palette that isn't the first; the packs' sums are so) */
        letters = siz == G_IM_SIZ_4b && tlut == gTextCharPalettes[0];
        if (letters && number > 1) number = 0;          /* past the letters' palettes: below */
        else letters = 0;
        for (i = 0; i < 256; i++) { const uint16_t c = siz != G_IM_SIZ_4b || i < 16 ? tlut[i + (siz == G_IM_SIZ_4b ? number * 32 : 0)] : 0; pal[i] = (uint16_t)(c << 8 | c >> 8); }
    }
    for (k = 0; k < 2 && !there; k++)   /* what the emulators add up is the tile, mostly all that is loaded */
    {
        const int cols = k ? w : tw < w ? tw : w, rows = k ? h : th < h ? th : h;

        if (k && cols == (tw < w ? tw : w) && rows == (th < h ? th : h)) break;
        crc = tex_crc(t, 0, siz, cols, rows, stride, 0);
        if (fmt == G_IM_FMT_CI) palSum = tex_crc_palette(t, siz, cols, rows, stride, (const uint8_t *)pal);
        if (fmt == G_IM_FMT_CI && letters)              /* what lies there on the N64 comes to these, for the third letter and the fourth of each four */
        {
            static const uint32_t past[2][4] = { { 0x21BA231D, 0x259E26AC, 0x2B127ECF, 0x0CE04832 }, { 0x146C7862, 0x2D53630B, 0x44342DFF, 0 } };

            for (i = 0; i < 4 && !there; i++) { palSum = past[which == 3][i]; there = hd_find(crc, palSum, fmt, siz, &sPicHd) && sPicHd.kind < HD_ROW8; }
        }
        else there = hd_find(crc, palSum, fmt, siz, &sPicHd) && sPicHd.kind < HD_ROW8;
        if (sTexLog) arm_log("tex: %08X %d %d %dx%d %08X of %dx%d%s\n", crc, fmt, siz, cols, rows, palSum, w, h, there ? " there" : "");
        if (sTexLog && fmt == G_IM_FMT_CI && tlut == gTextCharPalettes[0]) arm_log("letter: %08X of %d%s\n", crc, which, there ? "" : " missed");
    }
    if (!there) sPicHd.kind = 255;
}

static void upload_texture(const uint16_t *src, int w, int h, unsigned int fmt)
{
    Tex *t = &sTex[sBound];
    const int is4444 = fmt == PVR_TXRFMT_ARGB4444;
    const uint32_t pw = pot((uint32_t)w), ph = pot((uint32_t)h);
    uint16_t flip = 0, *d;
    uint32_t x, y;

    if (w <= 0 || h <= 0 || pw > 1024 || ph > 1024 || sBound == 0) return;
    d = malloc(pw * ph * 2);
    if (d == NULL) return;
    if (sInvert & 1) flip |= is4444 ? 0x0F00 : 0x7C00;
    if (sInvert & 2) flip |= is4444 ? 0x00F0 : 0x03E0;
    if (sInvert & 4) flip |= is4444 ? 0x000F : 0x001F;
    for (y = 0; y < (uint32_t)h; y++)           /* ARGB as the Dreamcast has it to GL's RGBA; past the texture its edge goes on */
    {
        const uint16_t *s = src + y * (uint32_t)w;
        uint16_t *o = d + y * pw;

        if (is4444) for (x = 0; x < (uint32_t)w; x++) { const uint16_t c = s[x] ^ flip; o[x] = (uint16_t)(c << 4 | c >> 12); }
        else for (x = 0; x < (uint32_t)w; x++) { const uint16_t c = s[x] ^ flip; o[x] = (uint16_t)(c << 1 | c >> 15); }
        for (; x < pw; x++) o[x] = o[w - 1];
    }
    for (; y < ph; y++) memcpy(d + y * pw, d + (uint32_t)(h - 1) * pw, pw * 2);
    {
        const uint32_t n = pw * ph < 1024 ? pw * ph : 1024;

        if (sJunkAt + n > JUNK * JUNK) sJunkAt = 0;
        memcpy(sJunk + sJunkAt, d, n * 2);
        sJunkAt += n;
    }
    /* one that this picture has drawn with already, or that a waiting one may: the new one gets its own number */
    if (t->gpu && t->used == sPic) { tex_let_go(t->gpu); t->gpu = 0; }
    if (t->gpu == 0) t->gpu = tex_number();
    if (t->gpu == 0) { free(d); return; }
    if (sPicHd.kind != 255)
    {
        GpuFrame *f = gGpu.f;
        const uint32_t had = f->nup;

        free(d);
        upload(t->gpu, sPicHd.w, sPicHd.h, sPicHd.type, (void *)sPicHd.data);
        if (f->nup > had) { f->up[had].format = sPicHd.format; f->up[had].levels = sPicHd.levels; f->up[had].keep = 1; }
        t->us = t->vs = 1.0f;
        sPicHd.kind = 255;
    }
    else
    {
        upload(t->gpu, (int)pw, (int)ph, is4444 ? GL_UNSIGNED_SHORT_4_4_4_4 : GL_UNSIGNED_SHORT_5_5_5_1, d);
        t->us = (float)w / (float)pw;
        t->vs = (float)h / (float)ph;
    }
    t->opaque = (uint8_t)gfx_pvr_next_opaque;
    gfx_pvr_next_opaque = 0;
    sTexMade++;
    gGpu.dirty = 1;
}

static void set_sampler(uint8_t linear, uint32_t cms, uint32_t cmt)
{
    Tex *t = &sTex[sBound];
    const uint8_t f = linear ? 1 : 0, u = cms & G_TX_CLAMP ? 2 : cms & G_TX_MIRROR ? 1 : 0, v = cmt & G_TX_CLAMP ? 2 : cmt & G_TX_MIRROR ? 1 : 0;

    if (t->filter != f || t->wu != u || t->wv != v) { t->filter = f; t->wu = u; t->wv = v; gGpu.dirty = 1; }
}

static void set_depth_test(uint8_t on) { set1(&sS.test, on ? 1 : 0); }
static void set_depth_mask(uint8_t on) { set1(&sS.write, on ? 1 : 0); }
static void set_tex_env(uint32_t env) { set1(&sS.env, (uint8_t)env); }

int gfx_pvr_bound_texture_opaque(void) { return sTex[sBound].opaque; }
float gfx_pvr_get_u_scale(void) { return sTex[sBound].us; }
float gfx_pvr_get_v_scale(void) { return sTex[sBound].vs; }
void gfx_pvr_set_tex_invert_mask(uint8_t mask) { sInvert = mask & 7; }
void gfx_pvr_set_fog(uint8_t on) { set1(&sS.fog, on ? 1 : 0); }
void gfx_pvr_set_textured(uint8_t on) { set1(&sS.textured, on ? 1 : 0); }
void gfx_pvr_set_stale_texel1(uint8_t on) { set1(&sStale, on ? 1 : 0); }
void gfx_pvr_set_blend(uint8_t kind) { set1(&sS.kind, kind); }
void gfx_pvr_set_blend_factors(uint8_t s, uint8_t d) { set1(&sS.src, s); set1(&sS.dst, d); }

void gfx_pvr_set_fog_color(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    const uint32_t c = (uint32_t)r << 16 | (uint32_t)g << 8 | b;

    (void)a;
    if (c != sS.fogCol) { sS.fogCol = c; if (sS.fog) gGpu.dirty = 1; }
}

/* a scene is loaded: none of the last one's textures are needed (fox_load.c) */
extern void reset_texcache(void);
extern void AicaSynth_ClearSampleCache(void);

void nuke_everything(void)
{
    uint32_t i;

    for (i = 1; i <= sTexN && i < TEX_MAX; i++) { tex_let_go(sTex[i].gpu); sTex[i].gpu = 0; }
    sTexN = 0;
    sBound = 0;
    gGpu.dirty = 1;
    reset_texcache();
    AicaSynth_ClearSampleCache();
}

/* ================================================================ the picture */
static int sWide, sBlank, sKeep;
static float sOver;
static uint32_t sOverCol;

int xbox_widescreen_available(void) { return gpu_screen_wide(); }
int xbox_widescreen_active(void) { return sWide; }
void vid_set_enabled(int on) { sBlank = !on; }
int pvr_xbox_device_ready(void) { return 1; }             /* (arm_video.c has the display's beat from the start) */
void pvr_xbox_vram_written(const void *p, size_t n) { (void)p; (void)n; }

/* This picture is drawn over the last one, as the N64 does when it doesn't clear its frame buffer but fills it with a colour, share/255 of it (fox_game.c).
 * The first time there is no last one yet: it is only kept for the next. 255: this one stands alone. */
void gfx_arm_over(uint8_t r, uint8_t g, uint8_t b, uint8_t share)
{
    sKeep = share < 255;
    sOver = 1.0f - (float)share / 255.0f;
    sOverCol = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
}

static void on_resize(void) {}

/* first of all (arm_main.c): the LOADING picture is up, and the shaders are built on the thread that draws, while the game loads its files */
void gfx_arm_open(void)
{
    if (gGpu.aux) return;
    gGpu.aux = malloc(GPU_MAX_VERTS * sizeof(GpuAux));
    sFilter = arm_cfg_int("filter", -1);
    sTexLog = arm_cfg_int("texlog", 0);
    if (arm_cfg_int("hdtextures", 1)) sHd = hd_open("sf64hd.dat");
    if (!gGpu.aux || gpu_draw_start() != 0) { dbglog(DBG_CRITICAL, "gpu: the renderer did not start\n"); arm_exit_now(); }
}

/* where the display lists' own rules about what lies behind what start again: the interpreter's, see gfx_pvr.c */
static void depth_rules(void)
{
    extern int cur_frame_persp, prev_frame_had_persp, has_done_3d, has_done_3d_pending, has_drawn_persp_tri, force_paint_overlay, far_fill_count;
    extern float screen_2d_z, backdrop_far_z, quad_backdrop_z;
    extern const float pvr_backdrop_z0, pvr_quad_backdrop_z0;

    screen_2d_z = 1.0f;
    prev_frame_had_persp = cur_frame_persp;
    cur_frame_persp = 0;
    has_done_3d = has_done_3d_pending = has_drawn_persp_tri = force_paint_overlay = far_fill_count = 0;
    backdrop_far_z = pvr_backdrop_z0;
    quad_backdrop_z = pvr_quad_backdrop_z0;
}

static void start_frame(void)
{
    GpuFrame *f = gpu_frame_get();
    extern int gXboxDrawVIs;
    extern uint8_t gVIsPerFrame;

    sPic++;
    gGpu.f = f;
    sWide = gXboxCfg.widescreen && gpu_screen_wide();
    f->wide = sWide;
    f->sorted = xbox_pvr_tr_sorted;
    f->blank = sBlank;
    f->keep = sKeep;
    f->over = 0.0f;
    f->bg[0] = f->bg[1] = f->bg[2] = 0.0f;
    if (sKeep)
    {
        /* one of several pictures of the same step: its share of what fades */
        f->over = gXboxDrawVIs > 0 && gVIsPerFrame > 0 ? powf(sOver, (float)gXboxDrawVIs / (float)gVIsPerFrame) : sOver;
        f->bg[0] = (float)(sOverCol >> 16 & 255) / 255.0f;
        f->bg[1] = (float)(sOverCol >> 8 & 255) / 255.0f;
        f->bg[2] = (float)(sOverCol & 255) / 255.0f;
    }
    sKx = sWide ? 0.75f / 320.0f : 1.0f / 320.0f;
    gpu_viewport(sVp[0], sVp[1], sVp[2], sVp[3]);
    gGpu.m = NULL;
    gGpu.dirty = 1;
    sSeg = 0;
    sHeld = 0;
    sNearest = 0.13f;
    tex_gone();
    depth_rules();
}

/* edgemask=1 in sf64.ini: the N64's black edge, eight of its pixels */
static void edge_mask(void)
{
    static int on = -1;
    int r, k;
    __typeof__(sS) was;

    if (on < 0) on = arm_cfg_int("edgemask", 0) ? 1 : 0;
    if (!on) return;
    was = sS;
    sS.textured = 0; sS.fog = 0; sS.test = sS.write = 1; sS.kind = GPU_OPAQUE;
    gGpu.dirty = 1;
    for (r = 0; r < 4; r++)
    {
        const float l = sWide ? 320.0f - 320.0f / 0.75f : 0.0f, right = 640.0f - l;
        const float box[4][4] = { { l, 0, l + 16, 480 }, { right - 16, 0, right, 480 }, { l, 0, right, 16 }, { l, 464, right, 480 } };
        pvr_vertex_t q[4];

        memset(q, 0, sizeof(q));
        for (k = 0; k < 4; k++) { q[k].x = box[r][k & 2]; q[k].y = box[r][k & 1 ? 3 : 1]; q[k].argb = 0xFF000000u; }
        gfx_arm_quad(q, (float)ZMAX);
    }
    sS = was;
    gGpu.dirty = 1;
}

static void perf(void)
{
    static uint64_t last;
    static uint32_t n, verts, mats;
    struct timespec ts;
    uint64_t now;
    double d, s, w;
    unsigned pics;
    extern unsigned gArmSkipped, gArmLate;
    extern unsigned int XboxPerf_LastBusyUs(void);
    static uint64_t busy;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    now = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
    n++; verts += gGpu.f->nv; mats += gGpu.f->nmat; busy += XboxPerf_LastBusyUs();
    if (last == 0) last = now;
    if (now - last < 10000) return;
    gpu_perf(&d, &s, &w, &pics);
    dbglog(DBG_NOTICE, "gpu: %.1f pictures a second, each %u triangles, %u vertices, %u materials; the game %.1f ms, drawing %.1f ms, showing %.1f ms, waited for %.1f ms; %u steps without a picture, %u late; %u textures made%s\n",
           pics * 1000.0 / (double)(now - last), (unsigned)(gGpu.tris / n), (unsigned)(verts / n), (unsigned)(mats / n), (double)busy / n / 1000.0, d, s, w, gArmSkipped, gArmLate, (unsigned)sTexMade, gGpu.dropped ? "; PARTS LEFT OUT" : "");
    last = now; n = verts = mats = gGpu.tris = sTexMade = gGpu.dropped = 0; gArmSkipped = gArmLate = 0; busy = 0;
}

static void end_frame(void) { edge_mask(); }

static void finish_render(void)
{
    GpuFrame *f = gGpu.f;

    if (f == NULL) return;
    perf();
    XboxPerf_SubmitBegin();
    gGpu.f = NULL;
    gGpu.m = NULL;
    gpu_frame_put(f);
    gpu_frame_wait();
    arm_poll();
    {
        void xbox_maple_poll(void);
        void xbox_maple_rumble_pump(void);

        xbox_maple_poll();
        xbox_maple_rumble_pump();
    }
}

struct GfxRenderingAPI gfx_pvr_api = {
    (void *)none, (void *)none, new_shader, lookup_shader, shader_info, new_texture, select_texture, upload_texture, set_sampler, set_depth_test, set_depth_mask,
    (void *)none, set_tex_env, (void *)none, (void *)none, (void *)none, (void *)none, (void *)none, gfx_arm_open, on_resize, start_frame, end_frame, finish_render,
};
