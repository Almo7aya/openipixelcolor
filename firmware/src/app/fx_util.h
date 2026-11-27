/* Small helpers for the effect and clock files (static inline: no RAM, no shared state). */
#pragma once
#include <stdint.h>
#include "gfx.h"
#include "tables.h"

#define SN(a) ((int)sin8[(uint8_t)(a)] - 128)                   /* sine, -128..127, a full turn = 256 */
#define CS(a) ((int)sin8[(uint8_t)((a) + 64)] - 128)

/* The drawing size is fixed at build time (GFX_W x GFX_H: 32 x 32, 48 x 24, 32 x 16, 96 x 16, 192 x 32, ...).
   Everything is laid out for it; on 32 x 32 every picture stays exactly as it was. */
#define FX_CX    (GFX_W / 2)                                     /* the centre column / row (16 on 32 x 32) */
#define FX_CY    (GFX_H / 2)
#define FX_MIN   (GFX_W < GFX_H ? GFX_W : GFX_H)
#define FX_MAX   (GFX_W > GFX_H ? GFX_W : GFX_H)
#define FX_WIDE  (GFX_W >= 2 * GFX_H)                            /* a strip: lay things out side by side */
#define FX_SX(v) ((v) * GFX_W / 32)                              /* a 32 x 32 position, scaled to the size */
#define FX_SY(v) ((v) * GFX_H / 32)
#define FX_AREA(n) ((n) * GFX_W * GFX_H / 1024)                  /* a count for 32 x 32, scaled by the area */

static inline int fx_wrap(int v, int n) { v %= n; return v < 0 ? v + n : v; }   /* 0..n-1, also for v < 0 */

static inline rgb_t fx_mix(rgb_t a, rgb_t b, int k)              /* k = 0..256: a -> b */
{
    int ar = (int)(a >> 16) & 255, ag = (int)(a >> 8) & 255, ab = (int)a & 255;
    int br = (int)(b >> 16) & 255, bg = (int)(b >> 8) & 255, bb = (int)b & 255;
    return RGB(ar + (br - ar) * k / 256, ag + (bg - ag) * k / 256, ab + (bb - ab) * k / 256);
}

static inline unsigned fx_isqrt(unsigned v)
{
    unsigned r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return r;
}

static inline uint32_t fx_hash(uint32_t v) { v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu; return v ^ (v >> 16); }
