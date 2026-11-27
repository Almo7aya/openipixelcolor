/* Little worlds and simulations: ocean, falling sand, Langton's ants, a flock (boids), a galaxy, snowfall,
 * an aquarium, fireflies, a maze that builds and solves itself, sorting, a pendulum wave, a self-playing
 * brick breaker and a meadow.
 * Same rules as effects.c: integer maths only, all state in the shared scratch memory (one effect runs at a
 * time), frame(t) gets the time in ms and is called ~40x per second. Everything is laid out for the drawing
 * size (GFX_W x GFX_H); on 32 x 32 every picture is the one it always was. */
#include "fx_sim.h"
#include "effects.h"
#include "fx_util.h"

#define NSTRIP (GFX_W / (2 * GFX_H) > 1 ? GFX_W / (2 * GFX_H) : 1)   /* square-ish stretches of a strip: 3 on 96 x 16 */

#define NANT   (FX_AREA(3) > 3 ? FX_AREA(3) : 3)
#define NBOID  (FX_AREA(24) < 12 ? 12 : FX_AREA(24) > 64 ? 64 : FX_AREA(24))   /* every boid looks at every other */
#define NSNOW  FX_AREA(40)
#define NFLY   FX_AREA(12)
#define NFISH  (FX_AREA(4) > 3 ? FX_AREA(4) : 3)
#define NSTREAM ((GFX_W + 10) / 16)                                   /* bubbles rise at x 6 and 24 of every 32 */
#define NBUB   (NSTREAM * 3)

typedef struct { int32_t x, y; int16_t vx, vy; } boid_t;              /* 1/256 px */
typedef struct { int32_t x; int16_t y; uint8_t sp, near; } flake_t;
typedef struct { int16_t x; uint8_t y, dir, sp, hue, ph; } fish_t;    /* x in 1/16 px */
typedef struct { int16_t y; uint8_t x, ph; } bubble_t;
typedef struct { int32_t x; int16_t y, vx, vy; uint8_t ph, per; } fly_t;

/* the maze: cells of 1 px with walls between them (15 x 15 cells on 32 x 32) */
#define MZW ((GFX_W - 1) / 2)
#define MZH ((GFX_H - 1) / 2)
#define MZN (MZW * MZH)

/* brick breaker: 3 px bricks across the width, a row of them for every ~6 rows of panel */
#define NCOL   (GFX_W / 4)
#define NROW   ((GFX_H * 5 + 16) / 32)
#define NBALL  NSTRIP

typedef union {
#if SAND_FITS                                                             /* fx_sim.h */
    struct { uint8_t g[GFX_H][GFX_W]; uint16_t n; uint8_t drain, hue; uint32_t since; } sand;
#endif
#if ANTS_FITS
    struct { uint8_t g[GFX_H][GFX_W]; struct { uint8_t x, y, d; } a[NANT]; uint16_t frames; } ant;
#endif
    struct { boid_t b[NBOID]; } flock;
    struct { flake_t f[NSNOW]; uint16_t pile[GFX_W]; uint8_t melt; } snow;   /* pile: 1/16 px */
    struct { fish_t f[NFISH]; bubble_t b[NBUB]; } aqua;
    struct { fly_t f[NFLY]; } fly;
    /* per cell: flags, and the distance from the start (mod 256: neighbours differ by one, that's all it needs) */
#if MAZE_FITS
    struct { uint8_t f[MZN], dist[MZN]; uint16_t stk[MZN], q[MZN], sp, qh, qt, cur; uint8_t phase, layer; uint32_t t0; } maze;
#endif
    struct { uint16_t a[GFX_W], i, j, k, lo, hi, hi1, hi2, wait; uint8_t algo, phase, dir; } sort;
    struct { uint8_t brick[NROW][NCOL]; int32_t bx[NBALL], by[NBALL], px; int16_t vx[NBALL], vy[NBALL]; uint8_t wait; } brk;
} fx_t;

_Static_assert(sizeof(fx_t) <= FX_SCRATCH_BYTES, "fx_sim state does not fit the shared effect memory");
#define X (*(fx_t *)fx_scratch())

/* ---- ocean: the sea seen from above, crests catching the light ------------------------------- */
void ocean_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int w1 = SN(x * 9 + y * 4 + (int)(t / 9));
            int w2 = SN(x * 5 - y * 7 + (int)(t / 13) + 60);
            int w3 = SN(y * 11 + (int)(t / 7) + SN(x * 6 + (int)(t / 17)) / 4);
            int v = w1 + w2 + w3, k = v + 384;                         /* 0..765 */
            rgb_t c = RGB(0, 35 + k / 7, 80 + k / 5);
            if (v > 150) c = fx_mix(c, RGB(180, 240, 255), (v - 150) * 256 / 234);
            gfx_px(x, y, c);
        }
}

#if SAND_FITS
/* ---- falling sand: a moving spout fills the box (one per 32 columns), then the floor opens ------ */
#define SAND_FULL   FX_AREA(600)                                       /* grains: then the floor opens */
#define NSPOUT      (GFX_W / 32 > 1 ? GFX_W / 32 : 1)
#define SPOUT_W     (SAND_FULL / 300 / NSPOUT > 2 ? 2 : SAND_FULL / 300 / NSPOUT < 1 ? 1 : SAND_FULL / 300 / NSPOUT)   /* full in ~300 frames */

void sand_init(void)
{
    for (int y = 0; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) X.sand.g[y][x] = 0;
    X.sand.n = 0; X.sand.drain = 0; X.sand.hue = (uint8_t)gfx_rand(); X.sand.since = 0;
}

void sand_frame(uint32_t t)
{
    if (!X.sand.since) X.sand.since = t | 1u;
    if (!X.sand.drain) {
        if (X.sand.n > SAND_FULL || t - X.sand.since > 45000u) X.sand.drain = 1;
        else {
            uint8_t v = (uint8_t)((t / 45 + X.sand.hue) | 1u);        /* never 0 (= empty); layers of colour */
            for (int s = 0; s < NSPOUT; s++) {
                const int seg = GFX_W / NSPOUT;
                int sx = s * seg + seg / 2 - 1 + SN(t / 40 + (unsigned)s * 85u) * (seg / 2 - 3) / 128;
                for (int k = 0; k < SPOUT_W; k++) if (!X.sand.g[0][sx + k]) { X.sand.g[0][sx + k] = v; X.sand.n++; }
            }
        }
    }
    int ltr = (int)((t / 25) & 1);
    for (int y = GFX_H - 2; y >= 0; y--)
        for (int i = 0; i < GFX_W; i++) {
            int x = ltr ? i : GFX_W - 1 - i;
            uint8_t v = X.sand.g[y][x];
            if (!v) continue;
            int d = (gfx_rand() & 1) ? 1 : -1, nx = -1;
            if (!X.sand.g[y + 1][x]) nx = x;
            else if ((unsigned)(x + d) < GFX_W && !X.sand.g[y + 1][x + d]) nx = x + d;
            else if ((unsigned)(x - d) < GFX_W && !X.sand.g[y + 1][x - d]) nx = x - d;
            if (nx >= 0) { X.sand.g[y + 1][nx] = v; X.sand.g[y][x] = 0; }
        }
    if (X.sand.drain && (t / 25) % 2 == 0) {                          /* the floor is open */
        for (int x = 0; x < GFX_W; x++) if (X.sand.g[GFX_H - 1][x]) { X.sand.g[GFX_H - 1][x] = 0; X.sand.n--; }
        if (!X.sand.n) { X.sand.drain = 0; X.sand.since = t | 1u; X.sand.hue = (uint8_t)(X.sand.hue + 85); }
    }
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            uint8_t v = X.sand.g[y][x];
            gfx_px(x, y, v ? gfx_hsv(v, 190, (uint8_t)(175 + ((x * 7 + y * 13 + v) % 5) * 20)) : RGB(3, 3, 9));
        }
}

#endif /* SAND_FITS */

#if ANTS_FITS
/* ---- Langton's ants: three ants (more on big panels) turning on the colours they leave ---------- */
void ants_init(void)
{
    for (int y = 0; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) X.ant.g[y][x] = 0;
    for (int i = 0; i < NANT; i++) {
        X.ant.a[i].x = (uint8_t)((i + 1) * GFX_W / (NANT + 1)); X.ant.a[i].y = (uint8_t)(FX_CY - 4 + (i % 3) * 4);
        X.ant.a[i].d = (uint8_t)(i & 3);
    }
    X.ant.frames = 0;
}

void ants_frame(uint32_t t)
{
    static const int8_t DX[4] = { 0, 1, 0, -1 }, DY[4] = { -1, 0, 1, 0 };
    static const uint8_t HUE[3] = { 0, 90, 165 };
    (void)t;
    if (++X.ant.frames > 3200) ants_init();                          /* ~80 s, then a fresh start */
    for (int s = 0; s < 5; s++)
        for (int i = 0; i < NANT; i++) {
            uint8_t *c = &X.ant.g[X.ant.a[i].y][X.ant.a[i].x];
            if (!*c) { X.ant.a[i].d = (uint8_t)((X.ant.a[i].d + 1) & 3); *c = (uint8_t)(i % 3 + 1); }
            else     { X.ant.a[i].d = (uint8_t)((X.ant.a[i].d + 3) & 3); *c = 0; }
            X.ant.a[i].x = (uint8_t)((X.ant.a[i].x + DX[X.ant.a[i].d] + GFX_W) % GFX_W);
            X.ant.a[i].y = (uint8_t)((X.ant.a[i].y + DY[X.ant.a[i].d] + GFX_H) % GFX_H);
        }
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            uint8_t v = X.ant.g[y][x];
            gfx_px(x, y, v ? gfx_hsv(HUE[v - 1], 220, 150) : RGB(2, 2, 5));
        }
    for (int i = 0; i < NANT; i++) gfx_px(X.ant.a[i].x, X.ant.a[i].y, RGB(255, 255, 255));
}

#endif /* ANTS_FITS */

/* ---- flock: boids keeping together, lining up, keeping apart (a lure for each stretch of a strip) */
#define FLW (GFX_W * 256)                                             /* the world wraps around: 1/256 px */
#define FLH (GFX_H * 256)

void flock_init(void)
{
    for (int i = 0; i < NBOID; i++) {
        X.flock.b[i].x = (int32_t)gfx_rnd(FLW); X.flock.b[i].y = (int32_t)gfx_rnd(FLH);
        X.flock.b[i].vx = (int16_t)((int)gfx_rnd(300) - 150); X.flock.b[i].vy = (int16_t)((int)gfx_rnd(300) - 150);
    }
    gfx_fill(0);
}

static int wrapd(int d, int n) { return d > n / 2 ? d - n : d < -n / 2 ? d + n : d; }

void flock_frame(uint32_t t)
{
    static const uint8_t HUE[3] = { 140, 200, 20 };
    const int seg = GFX_W / NSTRIP;
    int lx[NSTRIP], ly[NSTRIP];
    gfx_fade(185);
    for (int k = 0; k < NSTRIP; k++) {                               /* wandering lures */
        lx[k] = (k * seg + seg / 2) * 256 + SN(t / 60 + (unsigned)k * 90u) * (seg * 10 / 32) * 256 / 128;
        ly[k] = FX_CY * 256 + SN(t / 83 + 64 + (unsigned)k * 50u) * (GFX_H * 10 / 32) * 256 / 128;
    }
    for (int i = 0; i < NBOID; i++) {
        boid_t *b = &X.flock.b[i];
        int cx = 0, cy = 0, ax = 0, ay = 0, sx = 0, sy = 0, n = 0;
        for (int j = 0; j < NBOID; j++) {
            if (j == i) continue;
            int dx = wrapd(X.flock.b[j].x - b->x, FLW), dy = wrapd(X.flock.b[j].y - b->y, FLH);
            int d2 = (dx >> 4) * (dx >> 4) + (dy >> 4) * (dy >> 4);   /* (1/16 px)^2 */
            if (d2 > 96 * 96) continue;                              /* sees 6 px */
            n++; cx += dx; cy += dy; ax += X.flock.b[j].vx; ay += X.flock.b[j].vy;
            if (d2 < 40 * 40) { sx -= dx; sy -= dy; }                /* too close: 2.5 px */
        }
        int vx = b->vx, vy = b->vy;
        if (n) { vx += cx / n / 32 + (ax / n - vx) / 10; vy += cy / n / 32 + (ay / n - vy) / 10; }
        vx += sx / 20 + wrapd(lx[i % NSTRIP] - b->x, FLW) / 250; vy += sy / 20 + wrapd(ly[i % NSTRIP] - b->y, FLH) / 250;
        int sp = (int)fx_isqrt((unsigned)(vx * vx + vy * vy));
        if (sp > 260) { vx = vx * 260 / sp; vy = vy * 260 / sp; }
        else if (sp < 110 && sp > 0) { vx = vx * 110 / sp; vy = vy * 110 / sp; }
        b->vx = (int16_t)vx; b->vy = (int16_t)vy;
    }
    for (int i = 0; i < NBOID; i++) {
        boid_t *b = &X.flock.b[i];
        b->x = fx_wrap(b->x + b->vx, FLW); b->y = fx_wrap(b->y + b->vy, FLH);
        gfx_px(b->x >> 8, b->y >> 8, gfx_hsv((uint8_t)(HUE[i % 3] + t / 200), 170, 255));
    }
}

/* ---- galaxy: a tilted two-armed spiral turning slowly; on strips smaller ones beside it ---------- */
#define GAL_SEG (GFX_W / NSTRIP)
#define GAL_SH  ((GFX_H / 2 - 1) * 5 / 3)                             /* size in 1/16 of the 32 x 32 galaxy: */
#define GAL_SW  ((GAL_SEG / 2 - 1) * 16 / 15)                         /* as big as the height and width allow */
#define GAL_S   (GAL_SH < GAL_SW ? GAL_SH : GAL_SW)                    /* (16 on 32 x 32) */

void galaxy_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)                                  /* far stars */
        for (int x = 0; x < GFX_W; x++)
            gfx_px(x, y, (fx_hash((uint32_t)(y * GFX_W + x)) >> 26) == 0 ? RGB(30, 30, 45) : 0);
    for (int g = 0; g < NSTRIP; g++) {                               /* the bulges */
        int s = g == NSTRIP / 2 ? GAL_S : GAL_S * 2 / 3, cx = g * GAL_SEG + GAL_SEG / 2, cy = FX_CY, lim = 140 * s * s / 256;
        for (int y = cy - s / 4 - 2; y <= cy + s / 4 + 2; y++)
            for (int x = cx - s / 2 - 2; x <= cx + s / 2 + 2; x++) {
                int dx = x * 2 - (cx * 2 - 1), dy = (y * 2 - (cy * 2 - 1)) * 5 / 3, r2 = dx * dx + dy * dy;
                if (r2 < lim) gfx_px(x, y, gfx_scale(RGB(255, 200, 140), (uint8_t)((lim - r2) * 170 / lim)));
            }
    }
    for (int g = 0; g < NSTRIP; g++) {                               /* the arms: the others turn the other way */
        int big = g == NSTRIP / 2, s = big ? GAL_S : GAL_S * 2 / 3, tilt = big ? 12 : 9;
        int dir = ((g + NSTRIP / 2) & 1) ? -1 : 1, cx = g * GAL_SEG + GAL_SEG / 2, cy = FX_CY;
        uint8_t rot = (uint8_t)(dir * (int)(t / (big ? 45u : 60u)));
        for (int i = 0; i < 170 * s * s / 256; i++) {
            uint32_t h = fx_hash((uint32_t)i + 7u + (uint32_t)g * 1009u);
            int r = 1 + (int)((h >> 8) & 255) * 15 / 256;                  /* 1..15: denser towards the middle */
            uint8_t a = (uint8_t)((i & 1) * 128 + dir * r * 14 + (int)((h >> 24) & 31) - 16 + rot);
            int x = cx * 4 + CS(a) * r * s / 4 / 128, y = cy * 4 + SN(a) * r * tilt * s / 80 / 128;   /* 1/4 px, tilted */
            rgb_t c = r < 3 ? RGB(255, 230, 180) : (h & 7) == 0 ? RGB(255, 110, 170) : RGB(140, 175, 255);
            int v = 255 - r * 11 + (int)((h >> 4) & 31);
            gfx_px_add(x >> 2, y >> 2, gfx_scale(c, (uint8_t)(v > 255 ? 255 : v)));
        }
    }
}

/* ---- snowfall: flakes drift down, pile up between the trees, melt, again ---------------------- */
#define PILE_MAX (GFX_H * 14 / 32 * 16)                                /* 1/16 px: 14 px on 32 rows */

static void flake_reset(flake_t *f, int anywhere)
{
    f->x = (int32_t)gfx_rnd(GFX_W * 256);
    f->y = (int16_t)(anywhere ? (int)gfx_rnd(GFX_H * 256) : -(int)gfx_rnd(FX_SY(8) * 256));
    f->near = (uint8_t)(gfx_rnd(3) == 0);
    f->sp = (uint8_t)(f->near ? 40 + gfx_rnd(30) : 16 + gfx_rnd(16));
}

void snow_init(void)
{
    for (int i = 0; i < NSNOW; i++) flake_reset(&X.snow.f[i], 1);
    for (int x = 0; x < GFX_W; x++) X.snow.pile[x] = 0;
    X.snow.melt = 0;
}

void snow_frame(uint32_t t)
{
    static const uint8_t TX[4] = { 4, 11, 21, 28 }, TH[4] = { 13, 9, 15, 10 };
    uint16_t *pile = X.snow.pile;
    for (int y = 0; y < GFX_H; y++) {
        rgb_t c = fx_mix(RGB(2, 4, 16), RGB(22, 28, 62), y * 256 / (GFX_H - 1));
        for (int x = 0; x < GFX_W; x++) gfx_px(x, y, c);
    }
    for (int b = 0; b * 32 < GFX_W; b++)                             /* fir trees, four in every 32 columns */
        for (int i = 0; i < 4; i++) {
            int tx = b * 32 + TX[i] + (b ? (int)(fx_hash((uint32_t)(b * 4 + i)) % 5u) - 2 : 0);
            int th = TH[(i + b) % 4] * GFX_H / 32;
            for (int k = 0; k <= th; k++) {
                int half = k / 3, y = GFX_H - 1 - th + k;
                for (int x = tx - half; x <= tx + half; x++) gfx_px(x, y, RGB(4, 22, 12));
            }
        }
    int total = 0;
    for (int x = 0; x < GFX_W; x++) total += pile[x];
    if (total > GFX_W * (GFX_H * 9 / 32) * 16) X.snow.melt = 1;
    if (X.snow.melt) {
        for (int x = 0; x < GFX_W; x++) if (pile[x] && (t / 25) % 3 == 0) pile[x]--;
        if (total < GFX_W * 16) X.snow.melt = 0;
    }
    for (int i = 0; i < NSNOW; i++) {
        flake_t *f = &X.snow.f[i];
        f->y = (int16_t)(f->y + f->sp);
        f->x = fx_wrap(f->x + SN(t / 8 + (unsigned)i * 37u) / (f->near ? 2 : 4), GFX_W * 256);
        int x = f->x >> 8, y = f->y >> 8;
        if (y >= GFX_H - 1 - (pile[x] >> 4)) {
            if (!X.snow.melt && pile[x] < PILE_MAX) pile[x] = (uint16_t)(pile[x] + 5);
            flake_reset(f, 0);
            continue;
        }
        if (y >= 0) gfx_px(x, y, f->near ? RGB(240, 245, 255) : RGB(110, 120, 150));
    }
    for (int x = 0; x < GFX_W; x++) {                                /* snow slides off steep steps */
        int l = x ? pile[x - 1] : pile[x], r = x < GFX_W - 1 ? pile[x + 1] : pile[x];
        if (pile[x] > l + 24) { pile[x] = (uint16_t)(pile[x] - 4); pile[x - 1] = (uint16_t)(pile[x - 1] + 4); }
        else if (pile[x] > r + 24) { pile[x] = (uint16_t)(pile[x] - 4); pile[x + 1] = (uint16_t)(pile[x + 1] + 4); }
    }
    for (int x = 0; x < GFX_W; x++) {
        int h = pile[x], full = h >> 4;
        for (int k = 0; k < full; k++) gfx_px(x, GFX_H - 1 - k, RGB(215, 225, 250));
        if (h & 15) gfx_px(x, GFX_H - 1 - full, gfx_scale(RGB(215, 225, 250), (uint8_t)((h & 15) * 16)));
    }
}

/* ---- aquarium: fish, swaying weed, bubbles, light from above ---------------------------------- */
static const char FISH[5][8] = { "..###..", "#.####.", "#######", "#.####.", "..###.." };
#define SAND_Y (GFX_H - (GFX_H >= 24 ? 3 : 2))                         /* the sand on the bottom: rows 29..31 */

void aqua_init(void)
{
    for (int i = 0; i < NFISH; i++) {
        fish_t *f = &X.aqua.f[i];
        f->x = (int16_t)(gfx_rnd(GFX_W) * 16); f->y = (uint8_t)(5 + (i % 4) * 5 * (GFX_H - 10) / 22 + (int)gfx_rnd(3));
        f->dir = (uint8_t)gfx_rnd(2);
        f->sp = (uint8_t)(3 + gfx_rnd(5)); f->hue = (uint8_t)(i * 64 + gfx_rnd(40)); f->ph = (uint8_t)gfx_rand();
    }
    for (int i = 0; i < NBUB; i++) {
        int s = i / 3;
        X.aqua.b[i].y = (int16_t)(gfx_rnd(GFX_H - 2) * 16); X.aqua.b[i].x = (uint8_t)(32 * (s >> 1) + ((s & 1) ? 24 : 6));
        X.aqua.b[i].ph = (uint8_t)gfx_rand();
    }
}

void aqua_frame(uint32_t t)
{
    static const uint8_t WX[3] = { 3, 13, 27 }, WH[3] = { 12, 9, 15 };
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            rgb_t c = fx_mix(RGB(20, 110, 165), RGB(0, 20, 65), y * 256 / (SAND_Y - 1));
            int r = SN(x * 6 + y * 3 - (int)(t / 20));
            if (y < SAND_Y - 2 && r > 80) c = fx_mix(c, RGB(130, 220, 255), (r - 80) * (SAND_Y - 2 - y) / (SAND_Y - 2));
            if (y >= SAND_Y) c = ((x * 5 + y * 3) % 7) ? RGB(150, 125, 70) : RGB(110, 90, 50);   /* sand */
            gfx_px(x, y, c);
        }
    for (int b = 0; b * 32 < GFX_W; b++)                             /* weed, three in every 32 columns */
        for (int p = 0; p < 3; p++) {
            int wx = b * 32 + WX[p] + (b ? (int)(fx_hash((uint32_t)(b * 3 + p)) % 5u) - 2 : 0);
            int wh = (WH[(p + b) % 3] * GFX_H + 16) / 32;
            for (int k = 0; k < wh; k++) {
                int x = wx + SN(k * 12 + (int)(t / 8) + (p + 3 * b) * 60) * k / 384;
                gfx_px(x, SAND_Y - 1 - k, (k & 1) ? RGB(30, 150, 60) : RGB(20, 110, 45));
            }
        }
    for (int i = 0; i < NBUB; i++) {
        bubble_t *b = &X.aqua.b[i];
        b->y = (int16_t)(b->y - 5);
        if (b->y < 0) { b->y = (int16_t)((SAND_Y - 1) * 16); b->ph = (uint8_t)gfx_rand(); }
        gfx_px(b->x + SN(b->y * 2 + b->ph) / 100, b->y >> 4, RGB(170, 220, 255));
    }
    for (int i = 0; i < NFISH; i++) {
        fish_t *f = &X.aqua.f[i];
        f->x = (int16_t)(f->x + (f->dir ? -f->sp : f->sp));
        if ((!f->dir && f->x > (GFX_W + 8) * 16) || (f->dir && f->x < -9 * 16)) {
            f->dir ^= 1; f->y = (uint8_t)(4 + gfx_rnd(GFX_H - 10)); f->sp = (uint8_t)(3 + gfx_rnd(5));
            if (gfx_rnd(3) == 0) f->hue = (uint8_t)gfx_rand();
        }
        int fx = f->x >> 4, fy = f->y + SN(t / 15 + f->ph) * 2 / 128;
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 7; c++) {
                if (FISH[r][c] != '#') continue;
                int x = f->dir ? fx + 6 - c : fx + c;
                rgb_t col = c < 2 ? gfx_hsv((uint8_t)(f->hue + 20), 255, 150)
                          : (c == 5 && r == 1) ? RGB(10, 10, 20)
                          : gfx_hsv(f->hue, (uint8_t)(c == 3 ? 120 : 230), 255);
                gfx_px(x, fy + r - 2, col);
            }
    }
}

/* ---- fireflies: blinking lights over a dark forest -------------------------------------------- */
void ffly_init(void)
{
    for (int i = 0; i < NFLY; i++) {
        fly_t *f = &X.fly.f[i];
        f->x = (int32_t)gfx_rnd(GFX_W * 256); f->y = (int16_t)((FX_SY(8) + (int)gfx_rnd(FX_SY(20))) * 256); f->vx = 0; f->vy = 0;
        f->ph = (uint8_t)gfx_rand(); f->per = (uint8_t)(3 + gfx_rnd(5));
    }
}

void ffly_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++) {                                /* dusk: lighter towards the horizon */
        int k = y * 256 / FX_SY(22);
        rgb_t c = fx_mix(RGB(2, 4, 20), RGB(26, 34, 70), k > 256 ? 256 : k);
        for (int x = 0; x < GFX_W; x++) gfx_px(x, y, c);
    }
    gfx_circle(GFX_W - 6, 2 + FX_SY(3), 2, RGB(210, 210, 180), 1);
    for (int x = 0; x < GFX_W; x++) {                                /* tree line, then grass */
        int top = FX_SY(17) + (SN(x * 29) / 40 + SN(x * 11 + 40) / 50) * GFX_H / 32;
        for (int y = top; y < GFX_H; y++) gfx_px(x, y, RGB(1, 6, 4));
        int g = (2 + (int)(fx_hash((uint32_t)x) % 3u)) * GFX_H / 32;
        for (int k = 0; k < g; k++) gfx_px(x, GFX_H - 1 - k, RGB(5, 30, 12));
    }
    for (int i = 0; i < NFLY; i++) {
        fly_t *f = &X.fly.f[i];
        f->vx = (int16_t)((f->vx + (int)gfx_rnd(13) - 6) * 15 / 16);
        f->vy = (int16_t)((f->vy + (int)gfx_rnd(13) - 6) * 15 / 16);
        f->x = fx_wrap(f->x + f->vx, GFX_W * 256);
        f->y = (int16_t)(f->y + f->vy);
        if (f->y < FX_SY(6) * 256) { f->y = FX_SY(6) * 256; f->vy = (int16_t)-f->vy; }
        if (f->y > FX_SY(28) * 256) { f->y = FX_SY(28) * 256; f->vy = (int16_t)-f->vy; }
        int b = SN(t * f->per / 64 + f->ph);
        if (b <= 40) continue;
        int g = (b - 40) * 255 / 87, x = f->x >> 8, y = f->y >> 8;
        gfx_px(x, y, RGB(g * 210 / 255, g, g * 50 / 255));
        rgb_t halo = RGB(g / 6, g / 4, 0);
        gfx_px_add(x + 1, y, halo); gfx_px_add(x - 1, y, halo); gfx_px_add(x, y + 1, halo); gfx_px_add(x, y - 1, halo);
    }
}

#if MAZE_FITS
/* ---- maze: carved (depth first), flooded from the start, the way out traced -------------------- */
/* about as long at every size: carving steps and flood layers a frame grow with the maze */
#define MZ_STEPS  (MZN / 72 > 4 ? MZN / 72 : 4)
#define MZ_LAYERS ((MZW + MZH) / 15 > 2 ? (MZW + MZH) / 15 : 2)
/* a cell's flags; the wall to its right and the one below it are its own */
enum { MZ_CUT = 1, MZ_RIGHT = 2, MZ_DOWN = 4, MZ_PATH = 8, MZ_PRIGHT = 16, MZ_PDOWN = 32, MZ_SEEN = 64 };

void maze_init(void)
{
    for (int i = 0; i < MZN; i++) X.maze.f[i] = 0;
    X.maze.f[0] = MZ_CUT; X.maze.stk[0] = 0; X.maze.sp = 1; X.maze.phase = 0; X.maze.t0 = 0;
}

static void maze_set(int a, int b, uint8_t right, uint8_t down)       /* flag the wall between two neighbours */
{
    if (b < a) { int c = a; a = b; b = c; }
    X.maze.f[a] |= b == a + 1 ? right : down;
}

static int maze_open(int a, int b)                                    /* the wall between two cells is open */
{
    if (b < a) { int c = a; a = b; b = c; }
    return (X.maze.f[a] & (b == a + 1 ? MZ_RIGHT : MZ_DOWN)) != 0;
}

static int maze_nbrs(int c, int *n)
{
    int cx = c % MZW, cy = c / MZW, k = 0;
    if (cy > 0) n[k++] = c - MZW;
    if (cx < MZW - 1) n[k++] = c + 1;
    if (cy < MZH - 1) n[k++] = c + MZW;
    if (cx > 0) n[k++] = c - 1;
    return k;
}

void maze_frame(uint32_t t)
{
    int n[4];
    switch (X.maze.phase) {
    case 0:                                                           /* carve */
        for (int s = 0; s < MZ_STEPS && X.maze.sp; s++) {
            int c = X.maze.stk[X.maze.sp - 1], free[4], k = 0, m = maze_nbrs(c, n);
            for (int i = 0; i < m; i++) if (!(X.maze.f[n[i]] & MZ_CUT)) free[k++] = n[i];
            if (!k) { X.maze.sp--; continue; }
            int d = free[gfx_rnd((uint32_t)k)];
            maze_set(c, d, MZ_RIGHT, MZ_DOWN);
            X.maze.f[d] |= MZ_CUT;
            X.maze.stk[X.maze.sp++] = (uint16_t)d;
        }
        if (!X.maze.sp) { X.maze.phase = 1; X.maze.t0 = t; }
        break;
    case 1:                                                           /* a breath, then flood from the start */
        if (t - X.maze.t0 < 600) break;
        X.maze.f[0] |= MZ_SEEN; X.maze.dist[0] = 0;
        X.maze.q[0] = 0; X.maze.qh = 0; X.maze.qt = 1; X.maze.layer = 0; X.maze.phase = 2;
        break;
    case 2:
        for (int s = 0; s < MZ_LAYERS && X.maze.phase == 2; s++) {
            while (X.maze.qh < X.maze.qt && X.maze.dist[X.maze.q[X.maze.qh]] == X.maze.layer) {
                int c = X.maze.q[X.maze.qh++], m = maze_nbrs(c, n);
                for (int i = 0; i < m; i++)
                    if (!(X.maze.f[n[i]] & MZ_SEEN) && maze_open(c, n[i])) {
                        X.maze.f[n[i]] |= MZ_SEEN; X.maze.dist[n[i]] = (uint8_t)(X.maze.layer + 1);
                        X.maze.q[X.maze.qt++] = (uint16_t)n[i];
                    }
            }
            X.maze.layer++;
            if ((X.maze.f[MZN - 1] & MZ_SEEN) || X.maze.qh >= X.maze.qt) { X.maze.phase = 3; X.maze.cur = MZN - 1; }
        }
        break;
    case 3:                                                           /* trace back from the exit */
        for (int s = 0; s < MZ_LAYERS && X.maze.phase == 3; s++) {
            int c = X.maze.cur;
            X.maze.f[c] |= MZ_PATH;
            if (c == 0 || !(X.maze.f[c] & MZ_SEEN)) { X.maze.phase = 4; X.maze.t0 = t; break; }
            int m = maze_nbrs(c, n);
            for (int i = 0; i < m; i++)
                if ((X.maze.f[n[i]] & MZ_SEEN) && X.maze.dist[n[i]] == (uint8_t)(X.maze.dist[c] - 1) && maze_open(c, n[i])) {
                    maze_set(c, n[i], MZ_PRIGHT, MZ_PDOWN);
                    X.maze.cur = (uint16_t)n[i];
                    break;
                }
        }
        break;
    default:
        if (t - X.maze.t0 > 3000) maze_init();
        break;
    }
    for (int y = 0; y < GFX_H; y++)                                   /* cells at odd x and y, walls between */
        for (int x = 0; x < GFX_W; x++) {
            int g = 0, cell = 0;
            if (x > 0 && y > 0 && x <= 2 * MZW && y <= 2 * MZH) {
                cell = ((y - 1) >> 1) * MZW + ((x - 1) >> 1);          /* the cell, or the one left of / above the wall */
                uint8_t f = X.maze.f[cell];
                if (x & y & 1)  g = (f & MZ_CUT) ? ((f & MZ_PATH) ? 2 : 1) : 0;
                else if (y & 1) g = (f & MZ_RIGHT) ? ((f & MZ_PRIGHT) ? 2 : 1) : 0;
                else if (x & 1) g = (f & MZ_DOWN) ? ((f & MZ_PDOWN) ? 2 : 1) : 0;
            }
            rgb_t c;
            if (!g) c = RGB(22, 28, 70);
            else if (g == 2) c = RGB(255, 215, 60);
            else c = (X.maze.f[cell] & MZ_SEEN) ? gfx_hsv((uint8_t)(X.maze.dist[cell] * 3 + 120), 255, 70) : RGB(0, 0, 0);
            gfx_px(x, y, c);
        }
    gfx_px(1, 1, RGB(60, 255, 90)); gfx_px(2 * MZW - 1, 2 * MZH - 1, RGB(255, 60, 60));
    if (X.maze.phase == 0 && X.maze.sp) { int c = X.maze.stk[X.maze.sp - 1]; gfx_px(2 * (c % MZW) + 1, 2 * (c / MZW) + 1, RGB(255, 255, 255)); }
}

#endif /* MAZE_FITS */

/* ---- sorting: bubble, cocktail shaker, insertion and selection sort, one after another ---------- */
/* a bar for every column; on wide panels more comparisons a frame, so a sort takes about as long */
#define NSORT      GFX_W
#define SORT_STEPS (3 * NSORT * NSORT / 1024 > 3 ? 3 * NSORT * NSORT / 1024 : 3)
#define SORT_NONE  0xFFFFu

void sort_init(void)
{
    for (int i = 0; i < NSORT; i++) X.sort.a[i] = (uint16_t)(i + 1);
    X.sort.algo = 0; X.sort.phase = 0; X.sort.i = NSORT - 1; X.sort.wait = 0; X.sort.hi1 = X.sort.hi2 = SORT_NONE;
}

static void sort_start(void)
{
    X.sort.i = X.sort.algo == 2 ? 1 : X.sort.algo == 0 ? NSORT - 1 : 0; X.sort.j = X.sort.algo == 2 ? 1 : X.sort.algo == 3 ? 1 : 0;
    X.sort.k = 0; X.sort.lo = 0; X.sort.hi = NSORT - 1; X.sort.dir = 0; X.sort.phase = 1;
}

static void swap16(uint16_t *a, uint16_t *b) { uint16_t v = *a; *a = *b; *b = v; }

static int sort_step(void)                                            /* one comparison; 1 when sorted */
{
    uint16_t *a = X.sort.a;
    switch (X.sort.algo) {
    case 0:                                                           /* bubble */
        X.sort.hi1 = X.sort.j; X.sort.hi2 = (uint16_t)(X.sort.j + 1);
        if (a[X.sort.j] > a[X.sort.j + 1]) swap16(&a[X.sort.j], &a[X.sort.j + 1]);
        if (++X.sort.j >= X.sort.i) { X.sort.j = 0; if (--X.sort.i == 0) return 1; }
        return 0;
    case 1:                                                           /* cocktail shaker */
        X.sort.hi1 = X.sort.j; X.sort.hi2 = (uint16_t)(X.sort.j + 1);
        if (a[X.sort.j] > a[X.sort.j + 1]) swap16(&a[X.sort.j], &a[X.sort.j + 1]);
        if (!X.sort.dir) { if (++X.sort.j >= X.sort.hi) { X.sort.hi--; X.sort.dir = 1; X.sort.j = (uint16_t)(X.sort.hi - 1); } }
        else if (X.sort.j <= X.sort.lo) { X.sort.lo++; X.sort.dir = 0; X.sort.j = X.sort.lo; }
        else X.sort.j--;
        return X.sort.lo >= X.sort.hi;
    case 2:                                                           /* insertion */
        X.sort.hi1 = X.sort.j; X.sort.hi2 = (uint16_t)(X.sort.j - 1);
        if (X.sort.j > 0 && a[X.sort.j - 1] > a[X.sort.j]) { swap16(&a[X.sort.j - 1], &a[X.sort.j]); X.sort.j--; return 0; }
        X.sort.i++; X.sort.j = X.sort.i;
        return X.sort.i > NSORT - 1;
    default:                                                          /* selection */
        X.sort.hi1 = X.sort.j; X.sort.hi2 = X.sort.k;
        if (a[X.sort.j] < a[X.sort.k]) X.sort.k = X.sort.j;
        if (++X.sort.j > NSORT - 1) {
            swap16(&a[X.sort.i], &a[X.sort.k]);
            X.sort.i++; X.sort.j = (uint16_t)(X.sort.i + 1); X.sort.k = X.sort.i;
            return X.sort.i >= NSORT - 1;
        }
        return 0;
    }
}

void sort_frame(uint32_t t)
{
    (void)t;
    switch (X.sort.phase) {
    case 0:                                                           /* shuffle, one swap a frame */
        if (X.sort.i == 0) { sort_start(); break; }
        swap16(&X.sort.a[X.sort.i], &X.sort.a[gfx_rnd(X.sort.i + 1u)]);
        X.sort.hi1 = X.sort.i; X.sort.hi2 = SORT_NONE;
        X.sort.i--;
        break;
    case 1:
        for (int s = 0; s < SORT_STEPS; s++) if (sort_step()) { X.sort.phase = 2; X.sort.k = 0; X.sort.hi1 = X.sort.hi2 = SORT_NONE; break; }
        break;
    case 2:                                                           /* sorted: a green sweep */
        X.sort.k = (uint16_t)(X.sort.k + (NSORT / 32 > 1 ? NSORT / 32 : 1));
        if (X.sort.k > NSORT) { X.sort.phase = 3; X.sort.wait = 40; }
        break;
    default:
        if (!--X.sort.wait) { X.sort.algo = (uint8_t)((X.sort.algo + 1) & 3); X.sort.phase = 0; X.sort.i = NSORT - 1; }
        break;
    }
    gfx_fill(0);
    for (int x = 0; x < NSORT; x++) {
        int v = X.sort.a[x], h = (v * GFX_H + NSORT - 1) / NSORT;     /* 1..32 on 32 x 32 */
        rgb_t c = (x == X.sort.hi1 || x == X.sort.hi2) ? RGB(255, 255, 255)
                : (X.sort.phase >= 2 && x < X.sort.k) ? RGB(40, 230, 90) : gfx_hsv((uint8_t)(v * 224 / NSORT), 220, 210);
        for (int y = GFX_H - h; y < GFX_H; y++) gfx_px(x, y, c);
    }
}

/* ---- pendulum wave: pendulums each a little faster than the one before. In rows swinging sideways,
 * or on wide panels side by side across the whole width, swinging up and down ------------------- */
#define PEND_X   (GFX_W > GFX_H)
#define PEND_LEN (PEND_X ? GFX_W : GFX_H)                              /* lined up along this */
#define PEND_SW  (PEND_X ? GFX_H : GFX_W)                              /* swinging along this */
#define NPEND    ((PEND_LEN - 2) / 2)                                  /* 15 on 32 x 32 */
#define PEND_M   ((NPEND + 12) / 14)                                   /* more pendulums: a longer cycle, same speeds */

void pend_init(void) { gfx_fill(0); }

void pend_frame(uint32_t t)
{
    const uint32_t per = 40000u * PEND_M;                             /* all in line again every 40 s (x M) */
    uint32_t p = t % per;
    gfx_fade(95);
    for (int k = 0; k < NPEND; k++) {
        uint8_t ph = (uint8_t)(p * (30u * PEND_M + (unsigned)k) % per * 256u / per);
        int s = PEND_SW / 2 * 4 + SN(ph) * (PEND_SW / 2 - 3) * 4 / 128, a = 2 + k * 2;
        rgb_t c = gfx_hsv((uint8_t)(k * 255 / NPEND), 190, 255);
#if PEND_X
        gfx_px(a, (s >> 2) - 1, c); gfx_px(a, s >> 2, c);
        gfx_px_add(a, PEND_SW / 2, RGB(12, 12, 16));
#else
        gfx_px((s >> 2) - 1, a, c); gfx_px(s >> 2, a, c);
        gfx_px_add(PEND_SW / 2, a, RGB(12, 12, 16));
#endif
    }
}

/* ---- brick breaker: the computer plays (with a ball for each stretch of a strip) --------------- */
#define BRK_Y  (GFX_H / 16)                                            /* the top row of bricks */
#define PADW   (6 + (GFX_W - 32) / 16)                                 /* the paddle */
#define PADY   (GFX_H - 2)

void brk_init(void)
{
    for (int r = 0; r < NROW; r++) for (int c = 0; c < NCOL; c++) X.brk.brick[r][c] = 1;
    for (int i = 0; i < NBALL; i++) {
        X.brk.bx[i] = (2 * i + 1) * GFX_W / (2 * NBALL) * 256; X.brk.by[i] = FX_SY(24) * 256;
        X.brk.vx[i] = (int16_t)((i & 1) ? -110 : 110); X.brk.vy[i] = -170;
    }
    X.brk.px = FX_CX * 256; X.brk.wait = 0;
}

void brk_frame(uint32_t t)
{
    if (X.brk.wait && !--X.brk.wait) brk_init();
    int pc = X.brk.px >> 8, tgt = 0, best = -1;                       /* paddle: PADW px around pc */
    for (int i = 0; i < NBALL; i++) {
        int nx = X.brk.bx[i] + X.brk.vx[i], ny = X.brk.by[i] + X.brk.vy[i];
        if (nx < 0) { nx = -nx; X.brk.vx[i] = (int16_t)-X.brk.vx[i]; }
        if (nx > (GFX_W - 1) * 256) { nx = 2 * (GFX_W - 1) * 256 - nx; X.brk.vx[i] = (int16_t)-X.brk.vx[i]; }
        if (ny < 0) { ny = -ny; X.brk.vy[i] = (int16_t)-X.brk.vy[i]; }
        int px = nx >> 8, py = ny >> 8;
        if (py >= BRK_Y && py < BRK_Y + NROW * 3 && (py - BRK_Y) % 3 < 2 && px % 4 < 3 && px / 4 < NCOL) {   /* a brick? */
            int r = (py - BRK_Y) / 3, c = px / 4;
            if (X.brk.brick[r][c]) { X.brk.brick[r][c] = 0; X.brk.vy[i] = (int16_t)-X.brk.vy[i]; ny = X.brk.by[i]; }
        }
        if (X.brk.vy[i] > 0 && py >= PADY - 1 && py <= PADY && px >= pc - PADW / 2 && px <= pc + PADW - PADW / 2 - 1) {
            X.brk.vy[i] = (int16_t)-X.brk.vy[i];
            int vx = X.brk.vx[i] + (px - pc) * 240 / PADW;
            X.brk.vx[i] = (int16_t)(vx > 200 ? 200 : vx < -200 ? -200 : vx);
            if (X.brk.vx[i] > -40 && X.brk.vx[i] < 40) X.brk.vx[i] = (int16_t)(X.brk.vx[i] < 0 ? -60 : 60);
            ny = (PADY - 1) * 256;
        }
        if (py > GFX_H - 1) { nx = X.brk.px; ny = (GFX_H - 4) * 256; X.brk.vy[i] = -170; }   /* missed: serve again */
        X.brk.bx[i] = nx; X.brk.by[i] = ny;
        int score = (X.brk.vy[i] > 0 ? 1000 : 0) + (ny >> 8);         /* follow the lowest ball on its way down */
        if (score > best) { best = score; tgt = i; }
    }
    int aim = X.brk.bx[tgt] + SN(t / 70) * 2 * 256 / 128;              /* not dead centre: angles */
    int d = aim - X.brk.px;
    X.brk.px += d > 230 ? 230 : d < -230 ? -230 : d;
    int left = 0;
    for (int r = 0; r < NROW; r++) for (int c = 0; c < NCOL; c++) left |= X.brk.brick[r][c];
    if (!left && !X.brk.wait) X.brk.wait = 50;
    gfx_fill(0);
    for (int r = 0; r < NROW; r++)
        for (int c = 0; c < NCOL; c++)
            if (X.brk.brick[r][c]) gfx_rect(c * 4, BRK_Y + r * 3, 3, 2, gfx_hsv((uint8_t)(r * 40), 230, 230), 1);
    gfx_rect((X.brk.px >> 8) - PADW / 2, PADY, PADW, 1, RGB(200, 210, 255), 1);
    for (int i = 0; i < NBALL; i++) gfx_px(X.brk.bx[i] >> 8, X.brk.by[i] >> 8, RGB(255, 255, 255));
}

/* ---- meadow: hills, clouds and grass in the wind --------------------------------------------- */
void meadow_frame(uint32_t t)
{
    static const uint8_t FX[5] = { 4, 10, 17, 23, 29 }, FH[5] = { 6, 8, 5, 7, 6 };
    static const rgb_t FC[5] = { RGB(255, 60, 60), RGB(255, 220, 40), RGB(190, 90, 255), RGB(255, 255, 255), RGB(255, 120, 190) };
    const int sx = GFX_W - 7, sy = 3 + FX_SY(2);                       /* the sun stays round: real pixels */
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int ys = y * 32 / GFX_H;                                  /* sky, clouds and hills: as on 32 rows */
            rgb_t c = fx_mix(RGB(40, 110, 225), RGB(170, 215, 255), ys * 256 / 20 > 256 ? 256 : ys * 256 / 20);
            if (ys < 11) {                                            /* clouds */
                int v = SN(x * 9 + (int)(t / 50)) + SN(x * 5 - (int)(t / 70) + ys * 25) - (ys - 5) * (ys - 5) * 6;
                if (v > 60) c = fx_mix(c, RGB(250, 250, 255), (v - 60) * 3 > 256 ? 256 : (v - 60) * 3);
            }
            int dx = x - sx, dy = y - sy, d2 = dx * dx + dy * dy;         /* sun */
            if (d2 <= 6) c = RGB(255, 245, 190); else if (d2 < 30) c = fx_mix(c, RGB(255, 240, 180), (30 - d2) * 6);
            if (ys >= 19 + SN(x * 6 + 30) * 3 / 128) c = RGB(70, 140, 115);       /* far hill */
            if (ys >= 23 + SN(x * 4 + 100) * 2 / 128) c = fx_mix(RGB(70, 170, 60), RGB(30, 100, 30), (ys - 21) * 25);   /* near hill */
            gfx_px(x, y, c);
        }
    int gust = 60 + SN(t / 37) / 2;                                    /* the wind comes and goes */
    for (int x = 0; x < GFX_W; x++) {
        int h = ((3 + (int)(fx_hash((uint32_t)x * 3u) % 4u)) * GFX_H + 16) / 32;
        int off = SN((int)(t / 12) - x * 6) * gust * h / (128 * 128 * 2);
        gfx_line(x, GFX_H - 1, x + off, GFX_H - 1 - h, (x & 1) ? RGB(40, 160, 50) : RGB(90, 200, 60));
    }
    for (int b = 0; b * 32 < GFX_W; b++)                             /* flowers, five in every 32 columns */
        for (int i = 0; i < 5; i++) {
            int fx = b * 32 + FX[i] + (b ? (int)(fx_hash((uint32_t)(b * 5 + i) + 99u) % 5u) - 2 : 0);
            int fh = (FH[(i + 2 * b) % 5] * GFX_H + 16) / 32;
            rgb_t fc = FC[(i + b) % 5];
            int off = SN((int)(t / 12) - fx * 6) * gust * fh / (128 * 128 * 2);
            gfx_line(fx, GFX_H - 1, fx + off, GFX_H - 1 - fh, RGB(30, 120, 40));
            int hx = fx + off, hy = GFX_H - 1 - fh;
            gfx_px(hx, hy - 1, fc); gfx_px(hx - 1, hy, fc); gfx_px(hx + 1, hy, fc); gfx_px(hx, hy + 1, fc);
            gfx_px(hx, hy, RGB(255, 200, 40));
        }
}
