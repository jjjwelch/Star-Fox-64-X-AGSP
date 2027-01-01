/* tex_hd.h -- finer pictures for the game's textures (tex_hd.c) */
#ifndef TEX_HD_H
#define TEX_HD_H
#include <stdint.h>
/* What an emulator's texture packs call a texture by: a sum of its texels as they lie in the N64's memory (width x height of them, `stride` bytes from row
 * to row), and for one of colour numbers (*pal) one of the palette as far as it uses it.
 * lead (0-3): so many bytes past a multiple of 4 is where it starts on the N64. */
uint32_t tex_crc(const uint8_t *s, int lead, int siz, int w, int h, int stride, int turned);
uint32_t tex_crc_palette(const uint8_t *s, int siz, int w, int h, int stride, const uint8_t *tlut);

/* ---- the finer pictures themselves (tools/arm/hdpack.py makes their file). The file lies in the memory as it is: mapped, and read through once by a
 * thread of its own, so a picture is there at once. */
enum { HD_ETC1, HD_4444, HD_5551, HD_LA88, HD_ROW8, HD_PAL5551, HD_PAL4444 };      /* the last two: 256 colours, and a byte a texel (plane) */
typedef struct HdPic { uint32_t format, type; uint16_t w, h; uint8_t kind, levels; uint32_t bytes; const void *data; const uint8_t *plane; } HdPic;     /* format, type: OpenGL's */
int hd_open(const char *file);                          /* how many there are */
/* whether there is one; pal: of colour numbers, the palette's sum (one that goes with any palette is taken where there is none with that) */
int hd_find(uint32_t crc, uint32_t pal, int fmt, int siz, HdPic *p);
/* What the chip takes, made of those that it can't take as they are (HD_PAL...), or of several: n pictures one below the other, as a game loads a texture that is
 * too large for the N64's texture memory. Of the same kind and size; `out`'s data is the caller's then. 0: it can't be made.
 * over: two sprites' halves that share rows, so many of them (of these pictures' rows). */
int hd_join(const HdPic *p, int n, int over, HdPic *out);
#endif
