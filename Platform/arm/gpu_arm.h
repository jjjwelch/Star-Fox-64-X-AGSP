/* gpu_arm.h -- the console's renderer. The game's display lists (src/gfx/gfx_retro_dc.c) describe a picture into a GpuFrame (gfx_arm.c, on the
 * game's thread): vertices in clip space, each once, the triangles that use them, and what each is drawn with. gpu_draw_arm.c draws it with
 * OpenGL ES 2 and shows it, on a thread of its own. */
#ifndef GPU_ARM_H
#define GPU_ARM_H
#include <stddef.h>
#include <stdint.h>

typedef struct GpuVtx {
    float x, y, z, w;                   /* clip space */
    float u, v;
    uint32_t col, ofs;                  /* ARGB: the colour; what is added after the texture, and in its top byte how much of the fog's colour is */
} GpuVtx;                               /* 32 bytes, sent as they are */

enum { GPU_OPAQUE = 0, GPU_CUTOUT = 1, GPU_BLENDED = 2 };

/* what triangles are drawn with */
typedef struct GpuMat {
    uint8_t list;                       /* GPU_* */
    uint8_t loose;                      /* the order it is drawn in doesn't matter: nearer wins, depth written, nothing blended */
    uint8_t src, dst;                   /* enum gfx_blend_factor */
    uint8_t test, write;                /* nearer or equal, or everything; depth written */
    uint8_t textured, env, fog;         /* enum gfx_tex_env */
    uint8_t filter, wu, wv;             /* 1 linear; 0 repeat, 1 mirror, 2 clamp */
    int32_t tex;                        /* a texture's number */
    uint32_t fogCol;
    uint32_t colAnd, ofsOr;             /* of every vertex drawn with it in this picture (not compared) */
} GpuMat;
#define GPU_MAT_KEY offsetof(GpuMat, colAnd)

typedef struct GpuRun { uint32_t first, count; uint16_t mat, seg; float z; } GpuRun;    /* triangles that aren't blended, in the order they came */
typedef struct GpuTri { float key; uint16_t mat, i[3]; } GpuTri;                         /* a blended one */
/* no data: away with it. levels: the smaller copies are in the data too, so many in all (0: there are none); format GPU_ETC1: that. keep: the data stays
 * where it is */
#define GPU_ETC1 0x8D64
typedef struct GpuUpload { int32_t tex; uint16_t w, h; uint32_t format, type; void *data; uint8_t levels, keep; } GpuUpload;

#define GPU_MAX_VERTS 40000
#define GPU_MAX_IDX   (3 * 40000)
#define GPU_MAX_TRIS  20000
#define GPU_MAX_RUNS  8192
#define GPU_MAX_MATS  4096
#define GPU_MAX_TEX   4096

typedef struct GpuFrame {
    GpuVtx *v;
    uint16_t *idx;
    GpuRun *run;
    GpuTri *tri;
    GpuMat *mat;
    GpuUpload *up;
    uint32_t nv, ni, nrun, ntri, nmat, nup, upMax;
    int wide;                           /* a 16:9 picture (else 4:3) */
    int sorted;                         /* the blended ones far to near, not in their order */
    int blank;                          /* nothing is shown */
    int keep;                           /* the next picture is drawn over this one ... */
    float over;                         /* ... and this one over the last: that much of it stays (0: none), the rest is the background */
    float bg[3];
} GpuFrame;

/* ---- the game's side of it (gfx_arm.c) */
typedef struct GpuAux { float zw; uint32_t seg; } GpuAux;               /* its depth times w; the piece of the depth map it is in */
extern struct GpuBuild {
    GpuFrame *f;
    GpuAux *aux;
    GpuMat *m;                          /* what is drawn with now */
    uint16_t mi;
    uint8_t dirty;                      /* the state has changed since m was made */
    float ax, bx, ay, by;               /* clip space of the game's viewport to the picture's: x * ax + w * bx */
    float us, vs;                       /* the bound texture's padding */
    uint32_t dropped, tris;
} gGpu;

/* Depth. The game's z (1/w, so larger is nearer) goes from 3e-5, the farthest backdrop, over the scene (to 0.1, the near plane) to the 2D layers, which
 * count up from 1; that is more than a depth buffer holds, so it is mapped straight in four pieces. depth * 2 - 1 = A + B z in each. */
extern const float gGpuDepthZ[4], gGpuDepthA[4], gGpuDepthB[4];

void gpu_material(void);                /* gGpu.m for the state as it is now */
void gpu_tri_cut(unsigned a, unsigned b, unsigned c);                   /* across an edge of the depth map */
void gpu_tri_blend(unsigned a, unsigned b, unsigned c);
void gpu_run_new(void);
void gpu_viewport(float xs, float xb, float ys, float yb);             /* screen pixel = xs * x/w + xb, ys * y/w + yb of the game's 640x480 */

/* a vertex, by its number; x, y, w in the game's clip space, zw its depth times w, u and v as the texture coordinates are sent */
static inline __attribute__((always_inline)) unsigned gpu_vertex(float x, float y, float w, float zw, float u, float v, uint32_t col, uint32_t ofs)
{
    GpuFrame *f = gGpu.f;
    unsigned n = f->nv;
    GpuVtx *o = &f->v[n];
    GpuAux *a = &gGpu.aux[n];
    const uint32_t seg = (zw > gGpuDepthZ[0] * w) + (zw > gGpuDepthZ[1] * w) + (zw > gGpuDepthZ[2] * w);

    if (__builtin_expect(n < GPU_MAX_VERTS - 1, 1)) f->nv = n + 1;
    else gGpu.dropped++;
    a->zw = zw; a->seg = seg;
    o->x = x * gGpu.ax + w * gGpu.bx;
    o->y = y * gGpu.ay + w * gGpu.by;
    o->z = gGpuDepthA[seg] * w + gGpuDepthB[seg] * zw;
    o->w = w;
    o->u = u;
    o->v = v;
    o->col = col;
    o->ofs = ofs;
    gGpu.m->colAnd &= col;
    gGpu.m->ofsOr |= ofs;
    return n;
}

static inline __attribute__((always_inline)) void gpu_tri_out(unsigned a, unsigned b, unsigned c)
{
    GpuFrame *f = gGpu.f;

    gGpu.tris++;
    if (gGpu.m->list == GPU_BLENDED) gpu_tri_blend(a, b, c);
    else
    {
        uint16_t *o = &f->idx[f->ni];

        if (__builtin_expect(f->ni + 3 > GPU_MAX_IDX, 0)) { gGpu.dropped++; return; }
        if (f->nrun == 0 || f->run[f->nrun - 1].mat != gGpu.mi) gpu_run_new();
        o[0] = (uint16_t)a; o[1] = (uint16_t)b; o[2] = (uint16_t)c;
        if (f->run[f->nrun - 1].count == 0) f->run[f->nrun - 1].z = f->v[a].z / f->v[a].w;
        f->ni += 3;
        f->run[f->nrun - 1].count += 3;
    }
}

static inline __attribute__((always_inline)) void gpu_tri(unsigned a, unsigned b, unsigned c)
{
    const uint32_t s = gGpu.aux[a].seg;

    if (__builtin_expect(s != gGpu.aux[b].seg || s != gGpu.aux[c].seg, 0)) gpu_tri_cut(a, b, c);
    else gpu_tri_out(a, b, c);
}

/* ---- the drawing side (gpu_draw_arm.c) */
int gpu_draw_start(void);               /* the window is there and the picture's size set */
GpuFrame *gpu_frame_get(void);          /* the next one to fill in, empty; waits for it */
void gpu_frame_put(GpuFrame *f);        /* filled in: drawn and shown when its turn comes */
void gpu_frame_wait(void);              /* until there is room for another */
int gpu_screen_wide(void);              /* the screen is 16:9 */
void gpu_perf(double *draw, double *swap, double *wait, unsigned *pics);
#endif
