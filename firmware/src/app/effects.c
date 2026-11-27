/* Procedural effects, drawn at the panel's size (GFX_W x GFX_H). Integer maths only; one effect runs at a
 * time, so all state lives in a shared union (RAM is tight on these chips). */
#include "effects.h"
#include "fx_more.h"
#include "fx_demo.h"
#include "fx_sim.h"
#include "fx_finals.h"
#include "fx_synth.h"
#include "fx_util.h"
#include "gfx.h"
#include "tables.h"

#define CLAMP8(v) ((v) < 0 ? 0 : (v) > 255 ? 255 : (v))

/* ------------------------------------------------------------------------------------------------ */
#define NSTAR FX_AREA(64)                    /* the same density of stars at every size */
#define NBALL (FX_AREA(7) > 0 ? FX_AREA(7) : 1)

/* fireworks: positions in 1/256 px; int16_t only reaches 127 px */
#if GFX_W > 120
typedef int32_t fw_pos_t;
#else
typedef int16_t fw_pos_t;
#endif

typedef struct { int16_t x, y, z; } star_t;
typedef struct { fw_pos_t x; int16_t y, vx, vy; uint8_t life, hue, rocket; } part_t;
typedef struct { int16_t y; uint8_t speed, active; } drop_t;
typedef struct { uint16_t x; int16_t y, vx, vy; uint8_t hue; } ball_t;      /* x: 1/256 px, up to 255 px */

/* fireworks: room for as many bursts as fit side by side (one per square of the panel's height), as far
   as the scratch allows */
#define FW_WANT (160 * GFX_W / GFX_H)
#define FW_FIT  ((FX_SCRATCH_BYTES - 8) / sizeof(part_t))
#define NPART   (FW_WANT < FW_FIT ? FW_WANT : FW_FIT)
#define FW_EDGE (6 * FX_MIN / 32)            /* rockets start this far from the sides */

/* ripples: two int16_t grids of the inner cells (the border stays 0 and isn't stored). Cells are a pixel
   where that fits the scratch, else 2 px wide (twice the panel's width in bytes at most) */
#define RIP_SX ((GFX_W - 2) * (GFX_H - 2) * 4 + 8 <= FX_SCRATCH_BYTES ? 1 : 2)
#define RIP_IW (GFX_W / RIP_SX - 2)
#define RIP_IH (GFX_H - 2)

/* What doesn't fit the effect memory is left out (the 192 x 32 panel, board.h): effects[] has a gap there,
   which the panel skips and the web app doesn't offer. The sums are at least the size of the state below. */
#define FIRE_FITS ((GFX_H + 2) * GFX_W <= FX_SCRATCH_BYTES)
#define LIFE_FITS (GFX_H * GFX_W + 3 * GFX_W + 16 <= FX_SCRATCH_BYTES)
#define RIP_FITS  (RIP_IH * RIP_IW * 4 + 12 <= FX_SCRATCH_BYTES)

/* snake: cells of 2 x 2 px; the body ring holds the whole board; an apple per square of the board */
#define SN_W (GFX_W / 2)
#define SN_H (GFX_H / 2)
#define SN_N (SN_W * SN_H)
#define SN_APPLES (SN_W / SN_H > 1 ? SN_W / SN_H : 1)

/* pong: paddles 2 * PG_HALF + 1 px tall; the ball crosses a wide panel a bit faster; the scores sit
   PG_SCORE px from the net, further out on wide panels */
#define PG_HALF  ((3 * GFX_H + 16) / 32)
#define PG_VX(v) ((v) * (GFX_W + 32) / 64)
#define PG_SCORE (GFX_W / 8 > 4 ? GFX_W / 8 : 4)

static union {
#if FIRE_FITS
    uint8_t heat[GFX_H + 2][GFX_W];                                 /* fire */
#endif
    struct { drop_t d[GFX_W]; } mx;                                 /* matrix */
    struct { star_t s[NSTAR]; } sf;                                 /* starfield */
#if LIFE_FITS
    struct { uint8_t c[GFX_H][GFX_W], row[2][GFX_W], top[GFX_W];    /* life: the grid and old rows */
             uint8_t hue; uint16_t gen, stale, pop; uint32_t last; } life;
#endif
    struct { part_t p[NPART]; uint32_t next; } fw;                  /* fireworks */
#if RIP_FITS
    struct { uint32_t next; int16_t a[RIP_IH][RIP_IW], b[RIP_IH][RIP_IW]; uint8_t flip; } rip;
#endif
    struct { uint8_t bx[SN_N], by[SN_N]; uint8_t occ[SN_H][SN_W]; uint16_t len, head;
             uint8_t ax[SN_APPLES], ay[SN_APPLES]; int8_t dx, dy; uint32_t last, dead; } sn;   /* snake */
    struct { int32_t bx, by, vx, vy, p1, p2; uint8_t s1, s2; } pong;
    struct { ball_t b[NBALL]; } balls;
    struct { uint8_t lvl[11], target[11]; uint32_t last; } eq;
    uint32_t scratch[FX_SCRATCH_BYTES / 4];                         /* the other fx_*.c files */
} M;

_Static_assert(sizeof M <= FX_SCRATCH_BYTES, "an effect's state does not fit the shared effect memory");

void *fx_scratch(void) { return &M; }

static void nop_init(void) { }

/* ---- plasma ---------------------------------------------------------------------------------- */
static void plasma_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            unsigned v = sin8[(uint8_t)(x * 10 + t / 12)] + sin8[(uint8_t)(y * 12 + t / 9)]
                       + sin8[(uint8_t)((x + y) * 7 + t / 15)] + sin8[(uint8_t)(dist_tab[y][x] * 2 - t / 7)];
            gfx_px(x, y, gfx_hsv((uint8_t)(v / 4 + t / 40), 255, 255));
        }
}

#if FIRE_FITS
/* ---- fire ------------------------------------------------------------------------------------ */
static rgb_t fire_pal(unsigned h)
{
    if (h < 85)  return RGB(h * 3, 0, 0);
    if (h < 170) return RGB(255, (h - 85) * 3, 0);
    return RGB(255, 255, (h - 170) * 3);
}

static void fire_init(void)
{
    for (int y = 0; y < GFX_H + 2; y++) for (int x = 0; x < GFX_W; x++) M.heat[y][x] = 0;
}

/* "Doom fire": intensity 0..36 spreads upwards with random sideways drift and decay -> flame tongues.
   The decay grows on shorter panels, so the flames always reach about 3/4 of the way up. */
static void fire_frame(uint32_t t)
{
    static const uint8_t DEC[4] = { 0, (32 + GFX_H / 2) / GFX_H, (64 + GFX_H / 2) / GFX_H, (96 + GFX_H / 2) / GFX_H };
    (void)t;
    for (int x = 0; x < GFX_W; x++) M.heat[GFX_H + 1][x] = (uint8_t)(gfx_rnd(100) < 92 ? 36 : 20);   /* flickering source */
    for (int y = 1; y < GFX_H + 2; y++)
        for (int x = 0; x < GFX_W; x++) {
            unsigned r = gfx_rand();
            int src = M.heat[y][x];
            int nx = x + (int)(r & 3u) - 1;
            int dec = DEC[(r >> 2) & 3u];                                          /* avg 1.5 on 32 rows */
            int v = src - dec;
            if (nx < 0) nx += GFX_W; else if (nx >= GFX_W) nx -= GFX_W;
            M.heat[y - 1][nx] = (uint8_t)(v < 0 ? 0 : v);
        }
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) gfx_px(x, y, fire_pal(M.heat[y + 1][x] * 7u));
}

#endif /* FIRE_FITS */

/* ---- matrix rain ----------------------------------------------------------------------------- */
static void matrix_init(void)
{
    gfx_fill(0);
    for (int i = 0; i < GFX_W; i++) M.mx.d[i].active = 0;
}

static void matrix_frame(uint32_t t)
{
    (void)t;
    gfx_fade(222);
    for (int x = 0; x < GFX_W; x++) {
        drop_t *d = &M.mx.d[x];
        if (!d->active) {
            if (gfx_rnd(100) < 5) { d->active = 1; d->y = (int16_t)(-(int)gfx_rnd(8) * 16); d->speed = (uint8_t)(6 + gfx_rnd(14)); }
            continue;
        }
        d->y = (int16_t)(d->y + d->speed);
        int py = d->y >> 4;
        gfx_px(x, py - 1, RGB(0, 200, 30));
        gfx_px(x, py, RGB(190, 255, 190));
        if (py > GFX_H + 12) d->active = 0;
    }
}

/* ---- starfield ------------------------------------------------------------------------------- */
/* Stars fill a box shaped like the panel: +-1024 a side on 32 x 32, where they come out of the middle
   quarter. On wider panels the box is up to twice as large, so they come out of the middle half. */
#define SF_BOX (32 * FX_MAX / FX_MIN < 64 ? 32 * FX_MAX / FX_MIN : 64)     /* half the box a pixel */

static void star_reset(int i, int far)
{
    M.sf.s[i].x = (int16_t)((int)gfx_rnd(GFX_W * SF_BOX * 2) - GFX_W * SF_BOX);
    M.sf.s[i].y = (int16_t)((int)gfx_rnd(GFX_H * SF_BOX * 2) - GFX_H * SF_BOX);
    M.sf.s[i].z = (int16_t)(far ? 1024 : 16 + (int)gfx_rnd(1008));
}

static void stars_init(void) { gfx_fill(0); for (int i = 0; i < NSTAR; i++) star_reset(i, 0); }

static void stars_frame(uint32_t t)
{
    (void)t;
    gfx_fade(110);
    for (int i = 0; i < NSTAR; i++) {
        star_t *s = &M.sf.s[i];
        s->z = (int16_t)(s->z - 10);
        if (s->z <= 16) { star_reset(i, 1); continue; }
        int sx = FX_CX + s->x * 4 / s->z, sy = FX_CY + s->y * 4 / s->z;
        if (sx < 0 || sx > GFX_W - 1 || sy < 0 || sy > GFX_H - 1) { star_reset(i, 1); continue; }
        int b = 255 - s->z / 4;
        gfx_px(sx, sy, RGB(b, b, CLAMP8(b + 40)));
    }
}

#if LIFE_FITS
/* ---- game of life ---------------------------------------------------------------------------- */
static void life_seed(void)
{
    for (int y = 0; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) M.life.c[y][x] = gfx_rnd(100) < 32 ? 1 : 0;
    M.life.hue = (uint8_t)gfx_rand();
    M.life.gen = M.life.stale = M.life.pop = 0;
}

static void life_init(void) { gfx_fill(0); life_seed(); M.life.last = 0; }

/* one generation in place: a row is rewritten once the old row above it and the old first row (for the
   wrap at the bottom) are kept aside, so the grid needs one byte a cell */
static void life_step(void)
{
    unsigned pop = 0;
    uint8_t *up = M.life.row[0], *mid = M.life.row[1];
    for (int x = 0; x < GFX_W; x++) { up[x] = M.life.c[GFX_H - 1][x]; M.life.top[x] = M.life.c[0][x]; }
    for (int y = 0; y < GFX_H; y++) {
        const uint8_t *dn = y + 1 < GFX_H ? M.life.c[y + 1] : M.life.top;
        uint8_t *cur = M.life.c[y];
        for (int x = 0; x < GFX_W; x++) mid[x] = cur[x];
        for (int x = 0; x < GFX_W; x++) {
            int l = x ? x - 1 : GFX_W - 1, r = x + 1 < GFX_W ? x + 1 : 0;
            int n = (up[l] != 0) + (up[x] != 0) + (up[r] != 0) + (mid[l] != 0) + (mid[r] != 0)
                  + (dn[l] != 0) + (dn[x] != 0) + (dn[r] != 0);
            uint8_t a = mid[x];
            uint8_t nv = (n == 3 || (a && n == 2)) ? (uint8_t)(a ? (a < 250 ? a + 1 : a) : 1) : 0;
            cur[x] = nv;
            pop += nv != 0;
        }
        uint8_t *tmp = up; up = mid; mid = tmp;
    }
    M.life.stale = (pop == M.life.pop) ? (uint16_t)(M.life.stale + 1) : 0;
    M.life.pop = (uint16_t)pop;
    if (++M.life.gen > 700 || M.life.stale > 40 || pop < FX_AREA(10)) life_seed();
}

static void life_frame(uint32_t t)
{
    if (t - M.life.last >= 110) { M.life.last = t; life_step(); }
    gfx_fade(150);
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++)
            if (M.life.c[y][x]) gfx_px(x, y, gfx_hsv((uint8_t)(M.life.hue + M.life.c[y][x] * 5), 210, 255));
}

#endif /* LIFE_FITS */

/* ---- fireworks ------------------------------------------------------------------------------- */
/* Speeds and gravity scale with the height, so rockets climb and bursts open to the same share of the
   panel at every size; on wide panels rockets go up more often, all across the width. */
static part_t *part_alloc(void)
{
    for (int i = 0; i < (int)NPART; i++) if (!M.fw.p[i].life) return &M.fw.p[i];
    return 0;
}

static void fw_init(void) { gfx_fill(0); for (int i = 0; i < (int)NPART; i++) M.fw.p[i].life = 0; M.fw.next = 0; }

static void fw_frame(uint32_t t)
{
    gfx_fade(200);
    if (t >= M.fw.next) {
        part_t *r = part_alloc();
        if (r) {
            r->x = (fw_pos_t)((FW_EDGE + gfx_rnd(GFX_W - 2 * FW_EDGE)) << 8); r->y = (GFX_H - 1) << 8;
            r->vx = (int16_t)((int)gfx_rnd(80) - 40); r->vy = (int16_t)(-(360 + (int)gfx_rnd(150)) * GFX_H / 32);
            r->life = 255; r->rocket = 1; r->hue = (uint8_t)gfx_rand();
        }
        M.fw.next = t + (350 + gfx_rnd(900)) * GFX_H / GFX_W;
    }
    for (int i = 0; i < (int)NPART; i++) {
        part_t *p = &M.fw.p[i];
        if (!p->life) continue;
        p->x = (fw_pos_t)(p->x + p->vx); p->y = (int16_t)(p->y + p->vy);
        p->vy = (int16_t)(p->vy + (p->rocket ? 10 : 4) * GFX_H / 32);
        int px = p->x >> 8, py = p->y >> 8;
        if (p->rocket) {
            gfx_px(px, py, RGB(255, 230, 160));
            gfx_px_add(px, py + 1, RGB(90, 50, 10));
            if (p->vy >= -30 * GFX_H / 32) {                    /* apex: explode */
                int n = 26 + (int)gfx_rnd(10);
                for (int k = 0; k < n; k++) {
                    part_t *q = part_alloc();
                    if (!q) break;
                    uint8_t a = (uint8_t)(k * 256 / n + gfx_rnd(8));
                    int sp = (110 + (int)gfx_rnd(150)) * GFX_H / 32;
                    q->x = p->x; q->y = p->y;
                    q->vx = (int16_t)(((int)cos8(a) - 128) * sp / 128);
                    q->vy = (int16_t)(((int)sin8[a] - 128) * sp / 128);
                    q->life = (uint8_t)(150 + gfx_rnd(100)); q->hue = (uint8_t)(p->hue + gfx_rnd(24)); q->rocket = 0;
                }
                p->life = 0;
            }
            continue;
        }
        p->vx = (int16_t)(p->vx * 245 / 256);
        p->vy = (int16_t)(p->vy * 245 / 256);
        p->life = p->life > 5 ? (uint8_t)(p->life - 5) : 0;
        if (px < 0 || px > GFX_W - 1 || py > GFX_H - 1) { p->life = 0; continue; }
        gfx_px(px, py, gfx_hsv(p->hue, p->life > 200 ? 90 : 200, (uint8_t)(p->life > 60 ? 255 : p->life * 4)));
    }
}

#if RIP_FITS
/* ---- water ripples --------------------------------------------------------------------------- */
static void rip_init(void)
{
    for (int y = 0; y < RIP_IH; y++) for (int x = 0; x < RIP_IW; x++) M.rip.a[y][x] = M.rip.b[y][x] = 0;
    M.rip.flip = 0; M.rip.next = 0;
}

static int rip_cell(const int16_t *row, int k)       /* cell k of a row of the full grid: 0 on the border */
{
    return row && k >= 1 && k <= RIP_IW ? row[k - 1] : 0;
}

static void rip_frame(uint32_t t)
{
    int16_t (*cur)[RIP_IW] = M.rip.flip ? M.rip.b : M.rip.a;
    int16_t (*old)[RIP_IW] = M.rip.flip ? M.rip.a : M.rip.b;
    if (t >= M.rip.next) {                               /* a drop, 2 cells or more from the edge */
        int x = 1 + (int)gfx_rnd(RIP_IW - 2), y = 1 + (int)gfx_rnd(RIP_IH - 2);
        cur[y][x] = 900; cur[y][x + 1] = cur[y + 1][x] = 600;
        M.rip.next = t + (250 + gfx_rnd(900)) * 1024 / (GFX_W * GFX_H);   /* more often on larger panels */
    }
    for (int y = 0; y < RIP_IH; y++) {
        const int16_t *u = y ? cur[y - 1] : 0, *d = y + 1 < RIP_IH ? cur[y + 1] : 0, *c = cur[y];
        for (int x = 0; x < RIP_IW; x++) {
            int up = u ? u[x] : 0, dn = d ? d[x] : 0;
            int l = x ? c[x - 1] : 0, r = x + 1 < RIP_IW ? c[x + 1] : 0;
            int v;                                       /* 2 px wide cells: weighted, so waves are as fast both ways */
            if (RIP_SX == 1) v = ((up + dn + l + r) >> 1) - old[y][x];
            else             v = ((6 * c[x] + l + r + 4 * (up + dn)) >> 3) - old[y][x];
            v -= v >> 5;
            old[y][x] = (int16_t)v;
        }
    }
    M.rip.flip ^= 1;
    for (int y = 0; y < GFX_H; y++) {
        const int16_t *row = y > 0 && y < GFX_H - 1 ? old[y - 1] : 0;
        for (int x = 0; x < GFX_W; x++) {
            int v;
            if (RIP_SX == 1) v = rip_cell(row, x);
            else {                                       /* between this cell and the next one on that side */
                int k = x >> 1;
                v = (3 * rip_cell(row, k) + rip_cell(row, (x & 1) ? k + 1 : k - 1)) >> 2;
            }
            int b = CLAMP8(50 + v);
            int w = b > 170 ? (b - 170) * 3 : 0;
            gfx_px(x, y, RGB(CLAMP8(w), CLAMP8(b / 3 + w), CLAMP8(b)));
        }
    }
}

#endif /* RIP_FITS */

/* ---- sparkles -------------------------------------------------------------------------------- */
static void sparkle_init(void) { gfx_fill(0); }

static void sparkle_frame(uint32_t t)
{
    (void)t;
    gfx_fade(228);
    for (int i = 0; i < (FX_AREA(3) > 0 ? FX_AREA(3) : 1); i++)
        gfx_px(gfx_rnd(GFX_W), gfx_rnd(GFX_H), gfx_hsv((uint8_t)gfx_rand(), (uint8_t)(120 + gfx_rnd(136)), 255));
}

/* ---- rainbow swirl --------------------------------------------------------------------------- */
static void swirl_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            uint8_t h = (uint8_t)(ang_tab[y][x] + dist_tab[y][x] * 3 + t / 8);
            unsigned v = sin8[(uint8_t)(dist_tab[y][x] * 3 - t / 5)];
            gfx_px(x, y, gfx_hsv(h, 240, (uint8_t)(70 + v * 185 / 255)));
        }
}

/* ---- tunnel ---------------------------------------------------------------------------------- */
/* On a wide panel the tunnel is a stadium: a round end at each side and a flat roof and floor between
   them (2 * TN_L px long), so its walls fill the width. Around the ends the texture follows the angle as
   on a square panel; along the roof and floor it runs on with x, TN_F steps each (a multiple of 32, so
   the checks meet up all the way round). */
#define TN_L (GFX_W > GFX_H ? (GFX_W - GFX_H) / 2 : 0)
#define TN_F ((163 * TN_L / GFX_H + 16) / 32 * 32)

static void tunnel_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int xs = x >= FX_CX ? (x - TN_L > FX_CX ? x - TN_L : FX_CX)              /* the polar tables, with */
                                : (x + TN_L < FX_CX - 1 ? x + TN_L : FX_CX - 1);     /*   the flat part cut out */
            unsigned a = ang_tab[y][xs], d = dist_tab[y][xs], u;
            if (x >= FX_CX + TN_L)      u = a <= 64 ? a : a + 2 * TN_F;               /* right end */
            else if (x < FX_CX - TN_L)  u = a + TN_F;                                 /* left end */
            else if (y >= FX_CY)        u = 64 + TN_F * (FX_CX + TN_L - x) / (2 * TN_L + (TN_L == 0));      /* floor */
            else                        u = 192 + TN_F + TN_F * (x - FX_CX + TN_L) / (2 * TN_L + (TN_L == 0)); /* roof */
            unsigned depth = 4096u / (d + 12u);
            u += t / 24;
            unsigned v = depth + t / 5;
            unsigned check = ((u >> 5) ^ (v >> 4)) & 1u;
            unsigned shade = d * 2u + 30u; if (shade > 255) shade = 255;
            gfx_px(x, y, gfx_hsv((uint8_t)(v / 2 + t / 60), 220, (uint8_t)(check ? shade : shade / 4)));
        }
}

/* ---- snake (cells of 2x2 px, plays itself) --------------------------------------------------- */
static int sn_apple_at(int x, int y, int skip)       /* the apple on that cell (but apple skip), or -1 */
{
    for (int i = 0; i < SN_APPLES; i++) if (i != skip && M.sn.ax[i] == x && M.sn.ay[i] == y) return i;
    return -1;
}

static void sn_apple(int i)                          /* move apple i to a free cell */
{
    for (int tries = 0; tries < 400; tries++) {
        uint8_t x = (uint8_t)gfx_rnd(SN_W), y = (uint8_t)gfx_rnd(SN_H);
        if (!M.sn.occ[y][x] && sn_apple_at(x, y, i) < 0) { M.sn.ax[i] = x; M.sn.ay[i] = y; return; }
    }
}

static void sn_init(void)
{
    for (int y = 0; y < SN_H; y++) for (int x = 0; x < SN_W; x++) M.sn.occ[y][x] = 0;
    M.sn.len = 3; M.sn.head = 2;
    for (int i = 0; i < 3; i++) {
        M.sn.bx[i] = (uint8_t)(SN_W / 2 - 2 + i); M.sn.by[i] = SN_H / 2; M.sn.occ[SN_H / 2][SN_W / 2 - 2 + i] = 1;
    }
    M.sn.dx = 1; M.sn.dy = 0; M.sn.last = 0; M.sn.dead = 0;
    for (int i = 0; i < SN_APPLES; i++) M.sn.ax[i] = M.sn.ay[i] = 255;
    for (int i = 0; i < SN_APPLES; i++) sn_apple(i);
}

static int sn_free(int x, int y) { return x >= 0 && x < SN_W && y >= 0 && y < SN_H && !M.sn.occ[y][x]; }

static void sn_step(uint32_t t)
{
    static const int8_t DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
    int hx = M.sn.bx[M.sn.head], hy = M.sn.by[M.sn.head];
    int best = -1, best_score = -100000;
    for (int k = 0; k < 4; k++) {
        if (DX[k] == -M.sn.dx && DY[k] == -M.sn.dy) continue;
        int nx = hx + DX[k], ny = hy + DY[k];
        if (!sn_free(nx, ny)) continue;
        int room = 0;
        for (int j = 0; j < 4; j++) room += sn_free(nx + DX[j], ny + DY[j]);
        int dist = 1 << 14;                             /* to the nearest apple */
        for (int i = 0; i < SN_APPLES; i++) {
            int d = (nx > M.sn.ax[i] ? nx - M.sn.ax[i] : M.sn.ax[i] - nx) + (ny > M.sn.ay[i] ? ny - M.sn.ay[i] : M.sn.ay[i] - ny);
            if (d < dist) dist = d;
        }
        int score = -dist * 4 + room * 3 + (int)gfx_rnd(3) - (room == 0 ? 1000 : 0);
        if (score > best_score) { best_score = score; best = k; }
    }
    if (best < 0) { M.sn.dead = t; return; }
    M.sn.dx = DX[best]; M.sn.dy = DY[best];
    int nx = hx + M.sn.dx, ny = hy + M.sn.dy;
    int eat = sn_apple_at(nx, ny, -1);
    if (eat < 0) {                                      /* drop the tail */
        uint16_t tail = (uint16_t)((M.sn.head + SN_N - (M.sn.len - 1)) % SN_N);
        M.sn.occ[M.sn.by[tail]][M.sn.bx[tail]] = 0;
    } else if (M.sn.len < SN_N - 6) {
        M.sn.len++;
    }
    M.sn.head = (uint16_t)((M.sn.head + 1) % SN_N);
    M.sn.bx[M.sn.head] = (uint8_t)nx; M.sn.by[M.sn.head] = (uint8_t)ny;
    M.sn.occ[ny][nx] = 1;
    if (eat >= 0) sn_apple(eat);
}

static void sn_frame(uint32_t t)
{
    if (M.sn.dead) {
        if (t - M.sn.dead > 1200) sn_init();
        gfx_fill(((t / 150) & 1) ? RGB(60, 0, 0) : 0);
        return;
    }
    if (t - M.sn.last >= 70) { M.sn.last = t; sn_step(t); }
    gfx_fill(RGB(0, 0, 6));
    for (uint16_t i = 0; i < M.sn.len; i++) {
        uint16_t idx = (uint16_t)((M.sn.head + SN_N - i) % SN_N);
        rgb_t c = i == 0 ? RGB(200, 255, 120) : gfx_hsv((uint8_t)(90 + i * 2), 230, (uint8_t)(255 - (i * 120) / (M.sn.len + 1)));
        gfx_rect(M.sn.bx[idx] * 2, M.sn.by[idx] * 2, 2, 2, c, 1);
    }
    for (int i = 0; i < SN_APPLES; i++)
        gfx_rect(M.sn.ax[i] * 2, M.sn.ay[i] * 2, 2, 2, ((t / 250) & 1) ? RGB(255, 30, 30) : RGB(160, 0, 0), 1);
}

/* ---- pong (AI vs AI) ------------------------------------------------------------------------- */
/* paddles at the left and right edges; vertical speeds scale with the height, the ball's speed across
   with the width (a little less than in proportion) */
static void pong_serve(int dir)
{
    M.pong.bx = FX_CX << 8; M.pong.by = (int32_t)(FX_SY(8) + gfx_rnd(GFX_H / 2)) << 8;
    M.pong.vx = dir * PG_VX(120); M.pong.vy = ((int32_t)gfx_rnd(160) - 80) * GFX_H / 32;
}

static void pong_init(void) { M.pong.p1 = M.pong.p2 = FX_CY << 8; M.pong.s1 = M.pong.s2 = 0; pong_serve(1); }

static void pong_paddle(int32_t *p, int towards)
{
    int32_t target = towards ? M.pong.by : (FX_CY << 8);
    int32_t d = target - *p, mx = FX_SY(85);
    *p += d > mx ? mx : d < -mx ? -mx : d;
    if (*p < ((PG_HALF + 1) << 8)) *p = (PG_HALF + 1) << 8;
    if (*p > ((GFX_H - 1 - PG_HALF) << 8)) *p = (GFX_H - 1 - PG_HALF) << 8;
}

static void pong_frame(uint32_t t)
{
    (void)t;
    pong_paddle(&M.pong.p1, M.pong.vx < 0);
    pong_paddle(&M.pong.p2, M.pong.vx > 0);
    M.pong.bx += M.pong.vx; M.pong.by += M.pong.vy;
    if (M.pong.by < 0)                   { M.pong.by = -M.pong.by; M.pong.vy = -M.pong.vy; }
    if (M.pong.by > ((GFX_H - 1) << 8)) { M.pong.by = ((2 * GFX_H - 2) << 8) - M.pong.by; M.pong.vy = -M.pong.vy; }
    int by = M.pong.by >> 8;
    if (M.pong.vx < 0 && M.pong.bx <= (2 << 8)) {
        int off = by - (M.pong.p1 >> 8);
        if (off >= -(PG_HALF + 1) && off <= PG_HALF + 1) { M.pong.vx = -M.pong.vx + PG_VX(4); M.pong.vy += off * FX_SY(22); }
        else { if (M.pong.s2 < 99) M.pong.s2++; pong_serve(1); }
    } else if (M.pong.vx > 0 && M.pong.bx >= ((GFX_W - 3) << 8)) {
        int off = by - (M.pong.p2 >> 8);
        if (off >= -(PG_HALF + 1) && off <= PG_HALF + 1) { M.pong.vx = -M.pong.vx - PG_VX(4); M.pong.vy += off * FX_SY(22); }
        else { if (M.pong.s1 < 99) M.pong.s1++; pong_serve(-1); }
    }
    if (M.pong.vx > PG_VX(260)) M.pong.vx = PG_VX(260);
    if (M.pong.vx < -PG_VX(260)) M.pong.vx = -PG_VX(260);
    gfx_fill(0);
    for (int y = 0; y < GFX_H; y += 4) gfx_px(FX_CX, y, RGB(40, 40, 40)), gfx_px(FX_CX, y + 1, RGB(40, 40, 40));
    gfx_7seg(FX_CX - PG_SCORE - 3, 1, 3, 5, 1, M.pong.s1 % 10, RGB(60, 60, 120));
    gfx_7seg(FX_CX + PG_SCORE, 1, 3, 5, 1, M.pong.s2 % 10, RGB(120, 60, 60));
    gfx_rect(0, (M.pong.p1 >> 8) - PG_HALF, 2, 2 * PG_HALF + 1, RGB(80, 140, 255), 1);
    gfx_rect(GFX_W - 2, (M.pong.p2 >> 8) - PG_HALF, 2, 2 * PG_HALF + 1, RGB(255, 110, 80), 1);
    gfx_px(M.pong.bx >> 8, by, RGB(255, 255, 255));
}

/* ---- bouncing balls -------------------------------------------------------------------------- */
static void balls_init(void)
{
    gfx_fill(0);
    for (int i = 0; i < NBALL; i++) {
        ball_t *b = &M.balls.b[i];
        b->x = (uint16_t)((4 + gfx_rnd(GFX_W - 8)) << 8); b->y = (int16_t)((4 + gfx_rnd(GFX_H - 8)) << 8);
        b->vx = (int16_t)((int)gfx_rnd(160) - 80); b->vy = (int16_t)((int)gfx_rnd(160) - 80);
        b->hue = (uint8_t)(i * 256 / NBALL);
    }
}

static void balls_frame(uint32_t t)
{
    (void)t;
    gfx_fade(175);
    for (int i = 0; i < NBALL; i++) {
        ball_t *b = &M.balls.b[i];
        b->x = (uint16_t)(b->x + b->vx); b->y = (int16_t)(b->y + b->vy);
        if (b->x < (1 << 8) || b->x > ((GFX_W - 2) << 8)) { b->vx = (int16_t)-b->vx; b->x = (uint16_t)(b->x + b->vx); }
        if (b->y < (1 << 8) || b->y > ((GFX_H - 2) << 8)) { b->vy = (int16_t)-b->vy; b->y = (int16_t)(b->y + b->vy); }
        int x = b->x >> 8, y = b->y >> 8;
        rgb_t c = gfx_hsv(b->hue++, 230, 255);
        gfx_px(x, y, c); gfx_px(x + 1, y, c); gfx_px(x - 1, y, c); gfx_px(x, y + 1, c); gfx_px(x, y - 1, c);
    }
}

/* ---- equalizer ------------------------------------------------------------------------------- */
/* 11 bars across the whole width (gaps grow on wide panels), as tall as the panel; colours follow the
   share of the height, so every size shows the same gradient */
#define EQ_GAP (GFX_W / 11 > 3 ? 1 + (GFX_W / 11 - 3) / 4 : 1)

void eq_draw(const uint8_t lvl[11], unsigned style, uint32_t t)
{
    gfx_fill(0);
    for (int i = 0; i < 11; i++) {
        int h = (lvl[i] > 15 ? 15 : lvl[i]) * (GFX_H - 2) / 15;          /* 0..30 px on 32 rows */
        int x0 = i * (GFX_W + EQ_GAP) / 11, x1 = (i + 1) * (GFX_W + EQ_GAP) / 11 - EQ_GAP;
        for (int j = 0; j < h; j++) {
            int k = j * 30 / (GFX_H - 2);                                 /* the row on 32 rows */
            rgb_t c;
            switch (style % 3) {
            case 0:  c = gfx_hsv((uint8_t)(96 - k * 3), 255, 255); break;            /* green -> red */
            case 1:  c = gfx_hsv((uint8_t)(i * 23 + t / 20), 230, 255); break;       /* rainbow bars */
            default: c = gfx_hsv((uint8_t)(160 + k * 3), 200, (uint8_t)(120 + k * 4)); break;
            }
            int y = style % 3 == 2 ? FX_CY - h / 2 + j : GFX_H - 1 - j;              /* mirrored or rising */
            for (int x = x0; x < x1; x++) gfx_px(x, y, c);
        }
    }
}

static void eq_init(void) { for (int i = 0; i < 11; i++) M.eq.lvl[i] = M.eq.target[i] = 0; M.eq.last = 0; }

static void eq_frame(uint32_t t)
{
    if (t - M.eq.last > 120) {
        M.eq.last = t;
        for (int i = 0; i < 11; i++) {
            int bass = i < 3 ? 5 : 0;
            M.eq.target[i] = (uint8_t)(gfx_rnd(11) + bass > 15 ? 15 : gfx_rnd(11) + bass);
        }
    }
    for (int i = 0; i < 11; i++) {
        if (M.eq.lvl[i] < M.eq.target[i]) M.eq.lvl[i]++;
        else if (M.eq.lvl[i] > M.eq.target[i]) M.eq.lvl[i]--;
    }
    eq_draw(M.eq.lvl, (t / 8000) % 3, t);
}

/* ------------------------------------------------------------------------------------------------ */
const effect_t effects[] = {
    { "plasma",    nop_init,     plasma_frame  },
#if FIRE_FITS                                                       /* else a gap: effect_ok() */
    { "fire",      fire_init,    fire_frame    },
#else
    { "fire",      0,            0             },
#endif
    { "matrix",    matrix_init,  matrix_frame  },
    { "starfield", stars_init,   stars_frame   },
#if LIFE_FITS
    { "life",      life_init,    life_frame    },
#else
    { "life",      0,            0             },
#endif
    { "fireworks", fw_init,      fw_frame      },
#if RIP_FITS
    { "ripples",   rip_init,     rip_frame     },
#else
    { "ripples",   0,            0             },
#endif
    { "sparkles",  sparkle_init, sparkle_frame },
    { "swirl",     nop_init,     swirl_frame   },
    { "tunnel",    nop_init,     tunnel_frame  },
    { "snake",     sn_init,      sn_frame      },
    { "pong",      pong_init,    pong_frame    },
    { "balls",     balls_init,   balls_frame   },
    { "equalizer", eq_init,      eq_frame      },
    /* fx_more.c */
    { "aurora",    fx_nop_init,  aurora_frame  },
    { "lava",      fx_nop_init,  lava_frame    },
    { "rain",      rain_init,    rain_frame    },
    { "dna",       fx_nop_init,  dna_frame     },
    { "warp",      warp_init,    warp_frame    },
    { "radar",     radar_init,   radar_frame   },
    /* fx_demo.c (20..33) */
    { "rotozoom",  fx_nop_init,  rotozoom_frame },
    { "twister",   fx_nop_init,  twister_frame  },
    { "copper",    fx_nop_init,  copper_frame   },
    { "shadebobs", bobs_init,    bobs_frame     },
    { "kaleido",   fx_nop_init,  kaleido_frame  },
    { "julia",     fx_nop_init,  julia_frame    },
    { "moire",     fx_nop_init,  moire_frame    },
    { "sunburst",  fx_nop_init,  sunburst_frame },
    { "spiro",     spiro_init,   spiro_frame    },
    { "cube",      cube_init,    cube_frame     },
    { "synthwave", fx_nop_init,  synth_frame    },
    { "terrain",   terrain_init, terrain_frame  },
    { "globe",     globe_init,   globe_frame    },
    { "tartan",    fx_nop_init,  tartan_frame   },
    /* fx_sim.c (34..46) */
    { "ocean",     fx_nop_init,  ocean_frame    },
#if SAND_FITS                                                       /* fx_sim.h */
    { "sand",      sand_init,    sand_frame     },
#else
    { "sand",      0,            0              },
#endif
#if ANTS_FITS
    { "ants",      ants_init,    ants_frame     },
#else
    { "ants",      0,            0              },
#endif
    { "flock",     flock_init,   flock_frame    },
    { "galaxy",    fx_nop_init,  galaxy_frame   },
    { "snow",      snow_init,    snow_frame     },
    { "aquarium",  aqua_init,    aqua_frame     },
    { "fireflies", ffly_init,    ffly_frame     },
#if MAZE_FITS
    { "maze",      maze_init,    maze_frame     },
#else
    { "maze",      0,            0              },
#endif
    { "sorting",   sort_init,    sort_frame     },
    { "pendulums", pend_init,    pend_frame     },
    { "bricks",    brk_init,     brk_frame      },
    { "meadow",    fx_nop_init,  meadow_frame   },
    /* fx_finals.c (47..54): fan-made THE FINALS logo animations */
    { "finals",         fin_intro_init, fin_intro_frame   },
    { "finals-live",    fin_live_init,  fin_live_frame    },
    { "finals-cash",    fin_cash_init,  fin_cash_frame    },
    { "finals-spin",    fin_spin_init,  fin_spin_frame    },
    { "finals-chrome",  fin_em_init,    fin_chrome_frame  },
    { "finals-crt",     fin_em_init,    fin_crt_frame     },
    { "finals-neon",    fin_em_init,    fin_neon_frame    },
    { "finals-shatter", fin_em_init,    fin_shatter_frame },
    /* fx_synth.c (55..64): synthwave */
    { "neon-mountains", fx_nop_init,    syn_mountains_frame },
    { "neon-drive",     fx_nop_init,    syn_drive_frame     },
    { "palm-beach",     fx_nop_init,    syn_beach_frame     },
    { "neon-city",      fx_nop_init,    syn_city_frame      },
    { "laser-tunnel",   fx_nop_init,    syn_tunnel_frame    },
    { "vector-mtns",    fx_nop_init,    syn_vector_frame    },
    { "vaporwave",      fx_nop_init,    syn_vapor_frame     },
    { "vhs",            fx_nop_init,    syn_vhs_frame       },
    { "laser-show",     fx_nop_init,    syn_laser_frame     },
    { "cassette",       fx_nop_init,    syn_cassette_frame  },
};
const unsigned effect_count = sizeof effects / sizeof effects[0];

int effect_ok(unsigned e) { return e < effect_count && effects[e].frame != 0; }

unsigned effect_next(unsigned e)
{
    for (unsigned k = 1; k <= effect_count; k++) {
        unsigned n = (e + k) % effect_count;
        if (effects[n].frame) return n;
    }
    return 0;
}
