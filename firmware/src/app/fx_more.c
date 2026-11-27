/* More effects: aurora, lava lamp, rain with lightning, DNA helix, warp speed, radar.
 * Same rules as effects.c: integer maths only, all state in the shared scratch memory (one effect runs
 * at a time), frame(t) gets the time in ms and is called ~40x per second. Drawn at the panel's size. */
#include "fx_more.h"
#include "effects.h"
#include "fx_util.h"
#include "gfx.h"
#include "tables.h"

typedef struct { int32_t x; int16_t y; uint8_t speed; } drop_t;       /* x: 1/256 px, past int16_t on wide panels */
typedef struct { int16_t x; uint8_t age; } splash_t;
typedef struct { uint16_t r; uint8_t ang, speed; } wstar_t;
typedef struct { int16_t x, y; uint8_t glow, life; } blip_t;

#define NDROP  FX_AREA(44)
#define NSPL   FX_AREA(16)
#define NWARP  FX_AREA(72)

/* lava: lamps of 5 blobs side by side, one per square of the panel's height; the blobs live on a lamp
   32 units tall (1/8 px: 256), whatever the height. Big panels work out the field on 2 x 2 px cells. */
#define LAVA_NL  ((GFX_W + GFX_H / 2) / GFX_H > 0 ? (GFX_W + GFX_H / 2) / GFX_H : 1)
#define LAVA_LW8 (GFX_W * 256 / GFX_H / LAVA_NL)                    /* a lamp's width, 1/8 unit */
#define LAVA_NB  (5 * LAVA_NL)
#define LAVA_S   (GFX_W * GFX_H > 4096 ? 2 : 1)
#define LAVA_GW  ((GFX_W + 1) / 2)
#define LAVA_GH  ((GFX_H + 1) / 2)

/* radar: dials as large as the short side, side by side; the polar tables are centred on the panel, so a
   dial's pixel (i, j) is looked up at (RD_TX + i, RD_TY + j) */
#define RD_D     FX_MIN
#define RD_N     (GFX_W / RD_D > 0 ? GFX_W / RD_D : 1)
#define RD_X0    ((GFX_W - RD_N * RD_D) / 2)
#define RD_Y0    ((GFX_H - RD_D) / 2)
#define RD_TX    ((GFX_W - RD_D) / 2)
#define RD_TY    ((GFX_H - RD_D) / 2)
#define RD_R8    (RD_D * 4 - 2)                                     /* the screen's radius, 1/8 px */
#define RD_RING  (RD_D >= 24 ? RD_D * 5 / 4 : RD_D * 2)             /* range rings, 1/8 px apart */
#define RD_CROSS (RD_D >= 24)                                       /* small screens: no cross lines */
#define RD_BLIPS (6 * RD_D / 32 > 2 ? 6 * RD_D / 32 : 2)             /* blips a screen */
#define NBLIP    (RD_BLIPS * RD_N)

typedef union {
    struct { drop_t d[NDROP]; splash_t sp[NSPL]; uint32_t next_bolt, bolt_t; int16_t bolt[GFX_H]; uint8_t inited; } rain;
    struct { wstar_t s[NWARP]; } warp;
    struct { blip_t b[NBLIP]; } radar;
    struct { int16_t bx[LAVA_NB], by[LAVA_NB]; uint16_t f[LAVA_S == 2 ? LAVA_GH : 1][LAVA_S == 2 ? LAVA_GW : 1]; } lava;
} fx_t;

_Static_assert(sizeof(fx_t) <= FX_SCRATCH_BYTES, "fx_more state does not fit the shared effect memory");
#define X (*(fx_t *)fx_scratch())

void fx_nop_init(void) { }

/* ---- aurora: two curtains of light over a starry sky ---------------------------------------- */
/* The curtains are worked out on a sky 32 rows tall (1/8 px) and squeezed to the panel's height; they
   run on across a wide panel. */
void aurora_frame(uint32_t t)
{
    for (int x = 0; x < GFX_W; x++) {
        int y1 = 8 + ((int)sin8[(uint8_t)(x * 7 + t / 25)] - 128) * 4 / 127 + ((int)sin8[(uint8_t)(x * 13 - t / 41)] - 128) * 3 / 127;
        int y2 = 15 + ((int)sin8[(uint8_t)(x * 5 - t / 33 + 90)] - 128) * 3 / 127;
        uint8_t hue = (uint8_t)(92 + ((int)sin8[(uint8_t)(x * 5 + t / 60)] - 128) * 30 / 127);
        int shim = 150 + sin8[(uint8_t)(x * 31 + t / 6)] * 105 / 255;
        int sky = (29 + ((int)sin8[(uint8_t)(x * 11)] - 128) / 90) * 8;                     /* skyline */
        for (int y = 0; y < GFX_H; y++) {
            int y8 = y * 256 / GFX_H;
            int d1 = y8 - y1 * 8, d2 = y8 - y2 * 8;
            int v1 = d1 < 0 ? 255 + d1 * 10 : 255 - d1 * 15 / 8;
            int v2 = d2 < 0 ? 180 + d2 * 70 / 8 : 180 - d2 * 18 / 8;
            if (v1 < 0) v1 = 0;
            if (v2 < 0) v2 = 0;
            rgb_t c = 0;
            if (v1) c = gfx_hsv((uint8_t)(hue + (d1 > 0 ? d1 / 2 : 0)), 230, (uint8_t)(v1 * shim / 255));
            if (v2) { rgb_t c2 = gfx_hsv((uint8_t)(hue + 70 + d2 * 3 / 8), 220, (uint8_t)(v2 * shim / 400));
                      c = RGB((((c >> 16) & 255) + ((c2 >> 16) & 255)) > 255 ? 255 : ((c >> 16) & 255) + ((c2 >> 16) & 255),
                              (((c >> 8) & 255) + ((c2 >> 8) & 255)) > 255 ? 255 : ((c >> 8) & 255) + ((c2 >> 8) & 255),
                              ((c & 255) + (c2 & 255)) > 255 ? 255 : (c & 255) + (c2 & 255)); }
            unsigned h = (unsigned)(x * 73 + y * 151) * 2654435761u;
            if (!c && (h >> 26) == 0) c = gfx_scale(RGB(180, 180, 220), sin8[(uint8_t)(t / 11 + (h >> 8))]);
            if (y8 >= sky) c = 0;
            gfx_px(x, y, c);
        }
    }
}

/* ---- lava lamp: five metaballs a lamp ---------------------------------------------------------- */
static const uint8_t LAVA_R2[5] = { 36, 30, 25, 42, 20 };

/* the field at (x8, y8) on the lamps (1/8 unit): this lamp's blobs and the next lamp's on each side
   (a bit weaker when there are neighbours, as they add to it) */
static int lava_field(int x8, int y8)
{
    int lane = x8 / LAVA_LW8, f = 0;
    int lo = lane > 0 ? lane - 1 : 0, hi = lane + 1 < LAVA_NL ? lane + 1 : LAVA_NL - 1;
    for (int i = lo * 5; i < hi * 5 + 5; i++) {
        int dx = x8 - X.lava.bx[i], dy = y8 - X.lava.by[i];
        f += LAVA_R2[(i % 5 + i / 5) % 5] * (LAVA_NL > 1 ? 3584 : 4096) / ((dx * dx + dy * dy) / 16 + 4);
    }
    return f;
}

void lava_frame(uint32_t t)
{
    static const uint8_t SPX[5] = { 11, 17, 7, 23, 13 }, SPY[5] = { 19, 13, 23, 9, 29 }, PH[5] = { 0, 60, 120, 180, 220 };
    for (int i = 0; i < LAVA_NB; i++) {
        int k = i % 5, lane = i / 5, ph = PH[k] + lane * 77;               /* every lamp moves its own way */
        X.lava.bx[i] = (int16_t)(lane * LAVA_LW8 + LAVA_LW8 / 2 + ((int)sin8[(uint8_t)(t * SPX[k] / 700 + ph)] - 128) * 9 * 8 / 127);
        X.lava.by[i] = (int16_t)(16 * 8 + ((int)sin8[(uint8_t)(t * SPY[k] / 900 + ph * 3)] - 128) * 13 * 8 / 127);
    }
    uint8_t warm = (uint8_t)(244 + ((int)sin8[(uint8_t)(t / 160)] - 128) * 10 / 127);  /* magenta-red .. red */
#if LAVA_S == 2
    for (int cy = 0; cy < LAVA_GH; cy++)                                 /* the field at the cells' centres */
        for (int cx = 0; cx < LAVA_GW; cx++) {
            int f = lava_field((cx * 16 + 8) * 32 / GFX_H, (cy * 16 + 8) * 32 / GFX_H);
            X.lava.f[cy][cx] = (uint16_t)(f > 65535 ? 65535 : f);
        }
#endif
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
#if LAVA_S == 2
            int cx = x >> 1, cy = y >> 1;                                /* 3/4 this cell, 1/4 the next one */
            int nx = (x & 1) ? cx + 1 : cx - 1, ny = (y & 1) ? cy + 1 : cy - 1;
            if (nx < 0) nx = 0; else if (nx >= LAVA_GW) nx = LAVA_GW - 1;
            if (ny < 0) ny = 0; else if (ny >= LAVA_GH) ny = LAVA_GH - 1;
            int f = (9 * X.lava.f[cy][cx] + 3 * X.lava.f[cy][nx] + 3 * X.lava.f[ny][cx] + X.lava.f[ny][nx]) >> 4;
#else
            int f = lava_field((x * 8 + 4) * 32 / GFX_H, (y * 8 + 4) * 32 / GFX_H);
#endif
            int yy = y * 32 / GFX_H;                                     /* the row on a 32-row lamp */
            rgb_t c;
            if (f < 700)       c = RGB(22 + yy / 2, 0, 30 + yy);                                     /* liquid */
            else if (f < 1000) c = gfx_hsv(warm, 255, (uint8_t)(70 + (f - 700) / 3));             /* soft edge */
            else {                                                                                /* wax: red rim, yellow core */
                int k = f > 5000 ? 40 : (f - 1000) / 100;
                c = gfx_hsv((uint8_t)(warm + 12 + k), (uint8_t)(255 - k * 2), 255);
            }
            gfx_px(x, y, c);
        }
}

/* ---- rain with splashes and lightning ------------------------------------------------------- */
static void drop_reset(drop_t *d, int anywhere)
{
    d->x = (int32_t)gfx_rnd(GFX_W + 8) << 8;                 /* the wind blows them left */
    d->y = (int16_t)(anywhere ? (int)gfx_rnd(GFX_H) << 8 : -((int)gfx_rnd(GFX_H / 2) << 8));
    d->speed = (uint8_t)(130 + gfx_rnd(90));
}

void rain_init(void)
{
    for (int i = 0; i < NDROP; i++) drop_reset(&X.rain.d[i], 1);
    for (int i = 0; i < NSPL; i++) X.rain.sp[i].age = 255;
    X.rain.inited = 0;
}

void rain_frame(uint32_t t)
{
    if (!X.rain.inited) { X.rain.inited = 1; X.rain.next_bolt = t + 1500; X.rain.bolt_t = 0; }
    if (t >= X.rain.next_bolt) {                             /* new lightning bolt */
        X.rain.bolt_t = t;
        X.rain.next_bolt = t + 2500 + gfx_rnd(5000);
        int x = 6 + (int)gfx_rnd(GFX_W - 12);
        for (int y = 0; y < GFX_H; y++) { x += (int)gfx_rnd(3) - 1; if (gfx_rnd(5) == 0) x += (int)gfx_rnd(3) - 1; X.rain.bolt[y] = (int16_t)x; }
    }
    uint32_t bt = t - X.rain.bolt_t;
    int flash = 0;
    if (X.rain.bolt_t && bt < 60) flash = 200; else if (X.rain.bolt_t && bt >= 110 && bt < 160) flash = 140;
    else if (X.rain.bolt_t && bt < 600) flash = (int)(600 - bt) / 12;

    for (int y = 0; y < GFX_H; y++) {                        /* sky and clouds, laid out on 32 rows */
        int yy = y * 32 / GFX_H;
        int base = 6 + yy / 3;
        for (int x = 0; x < GFX_W; x++) {
            int cl = yy < 7 ? ((int)sin8[(uint8_t)(x * 9 + t / 70)] + (int)sin8[(uint8_t)(x * 17 - t / 50 + yy * 30)]) / 16 - yy * 3 : 0;
            if (cl < 0) cl = 0;
            int r = base / 2 + cl + flash * 3 / 5, g = base / 2 + cl + flash * 3 / 5, b = base + 8 + cl + flash * 4 / 5;
            gfx_px(x, y, RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b));
        }
    }
    if (X.rain.bolt_t && (bt < 60 || (bt >= 110 && bt < 160)))
        for (int y = FX_SY(3); y < GFX_H - 1; y++) { gfx_px(X.rain.bolt[y], y, RGB(255, 255, 255)); gfx_px_add(X.rain.bolt[y] + 1, y, RGB(90, 70, 160)); }

    for (int i = 0; i < NDROP; i++) {                        /* drops, slanted by the wind */
        drop_t *d = &X.rain.d[i];
        d->y = (int16_t)(d->y + d->speed);
        d->x = d->x - d->speed / 4;
        int x = (int)(d->x >> 8), y = d->y >> 8;
        if (y >= GFX_H - 2) {
            for (int k = 0; k < NSPL; k++) if (X.rain.sp[k].age == 255) { X.rain.sp[k].x = (int16_t)x; X.rain.sp[k].age = 0; break; }
            drop_reset(d, 0);
            continue;
        }
        gfx_px(x, y, RGB(140, 170, 230));
        gfx_px_add(x + 1, y - 1, RGB(50, 65, 100));
        gfx_px_add(x + 2, y - 2, RGB(25, 30, 50));
    }
    gfx_rect(0, GFX_H - 1, GFX_W, 1, RGB(10, 14, 30 + flash / 3), 1);  /* puddle */
    for (int k = 0; k < NSPL; k++) {
        splash_t *s = &X.rain.sp[k];
        if (s->age == 255) continue;
        int a = s->age++;
        if (a > 5) { s->age = 255; continue; }
        gfx_px(s->x - 1 - a / 2, GFX_H - 2 - (a < 3 ? 1 : 0), RGB(90, 120, 180));
        gfx_px(s->x + 1 + a / 2, GFX_H - 2 - (a < 3 ? 1 : 0), RGB(90, 120, 180));
    }
}

/* ---- DNA double helix ------------------------------------------------------------------------ */
/* It runs along the panel's long side: down a square panel, across a wide one. */
#define DNA_ACROSS (GFX_W > GFX_H)
#define DNA_LEN    (DNA_ACROSS ? GFX_W : GFX_H)
#define DNA_SIDE   (DNA_ACROSS ? GFX_H : GFX_W)

static void dna_px(int u, int v, rgb_t c)               /* u along the helix, v across it */
{
    if (DNA_ACROSS) gfx_px(u, v, c); else gfx_px(v, u, c);
}

void dna_frame(uint32_t t)
{
    static const rgb_t PAIR[4][2] = {
        { RGB(255, 70, 70),  RGB(70, 220, 90) },
        { RGB(70, 140, 255), RGB(255, 210, 60) },
        { RGB(70, 220, 90),  RGB(255, 70, 70) },
        { RGB(255, 210, 60), RGB(70, 140, 255) },
    };
    gfx_fill(0);
    for (int u = 0; u < DNA_LEN; u++) {
        uint8_t a = (uint8_t)(u * 11 + t / 7);
        int s = (int)sin8[a] - 128, c = (int)cos8(a) - 128;
        int v1 = DNA_SIDE / 2 + s * (DNA_SIDE * 10 / 32) / 127, v2 = DNA_SIDE / 2 - s * (DNA_SIDE * 10 / 32) / 127;
        uint8_t b1 = (uint8_t)(150 + c * 105 / 127), b2 = (uint8_t)(150 - c * 105 / 127);
        if (((u + (int)(t / 120)) & 3) == 0) {               /* base pair rung */
            const rgb_t *pp = PAIR[((u + (int)(t / 120)) >> 2) & 3];
            int lo = v1 < v2 ? v1 : v2, hi = v1 < v2 ? v2 : v1, mid = (lo + hi) / 2;
            for (int v = lo + 1; v < hi; v++) dna_px(u, v, gfx_scale(v <= mid ? pp[0] : pp[1], 130));
        }
        rgb_t s1 = gfx_scale(RGB(80, 200, 255), b1), s2 = gfx_scale(RGB(255, 80, 200), b2);
        if (c >= 0) { dna_px(u, v2, s2); dna_px(u, v1, s1); }          /* front strand drawn last */
        else        { dna_px(u, v1, s1); dna_px(u, v2, s2); }
    }
}

/* ---- warp speed: streaks rush out of the centre, with jumps --------------------------------- */
/* On a square panel the streaks fly out evenly all round; on others each one heads for a random pixel,
   so they spread over the whole width, and leaves when it is off the panel. */
#define WARP_RMAX (FX_MAX / 2 + FX_MIN / 4)                  /* past the corners */

static void warp_reset(wstar_t *s, int anywhere)
{
    if (GFX_W == GFX_H) s->ang = (uint8_t)gfx_rand();
    else { int y = (int)gfx_rnd(GFX_H), x = (int)gfx_rnd(GFX_W); s->ang = ang_tab[y][x]; }
    s->r = (uint16_t)(anywhere ? gfx_rnd((FX_MAX / 2) << 8) : gfx_rnd(3 << 8));
    s->speed = (uint8_t)(6 + gfx_rnd(10));
}

void warp_init(void) { for (int i = 0; i < NWARP; i++) warp_reset(&X.warp.s[i], 1); }

void warp_frame(uint32_t t)
{
    unsigned phase = t % 7000u;
    unsigned boost = phase < 4500 ? 16 : phase < 5500 ? 16 + (phase - 4500) / 12 : 100 - (phase - 5500) * 84 / 1500;
    gfx_fade(phase >= 4500 && phase < 6000 ? 200 : 120);
    for (int i = 0; i < NWARP; i++) {
        wstar_t *s = &X.warp.s[i];
        unsigned r0 = s->r;
        unsigned step = ((r0 >> 3) + 40) * s->speed * boost / 256;
        s->r = (uint16_t)(r0 + step);
        if ((s->r >> 8) > WARP_RMAX) { warp_reset(s, 0); continue; }
        int cs = (int)cos8(s->ang) - 128, sn = (int)sin8[s->ang] - 128;
        int xa = FX_CX + cs * (int)(r0 >> 8) / 127, ya = FX_CY + sn * (int)(r0 >> 8) / 127;
        if (GFX_W != GFX_H && (xa < 0 || xa >= GFX_W || ya < 0 || ya >= GFX_H)) { warp_reset(s, 0); continue; }
        int xb = FX_CX + cs * (int)(s->r >> 8) / 127, yb = FX_CY + sn * (int)(s->r >> 8) / 127;
        unsigned v = 60 + (s->r >> 8) * 9;
        gfx_line(xa, ya, xb, yb, gfx_scale(RGB(170, 200, 255), (uint8_t)(v > 255 ? 255 : v)));
        gfx_px(xb, yb, RGB(255, 255, 255));
    }
    gfx_px_add(FX_CX - 1, FX_CY - 1, RGB(40, 60, 120)); gfx_px_add(FX_CX, FX_CY, RGB(40, 60, 120));
}

/* ---- radar: sweep with afterglow, range rings, blips ---------------------------------------- */
/* one screen as tall as the panel; wide panels get a row of them, each sweeping its own way */
static void blip_reset(blip_t *b, int dial)
{
    int r = (4 + (int)gfx_rnd(11)) * RD_D / 32;
    uint8_t a = (uint8_t)gfx_rand();
    b->x = (int16_t)(RD_X0 + dial * RD_D + RD_D / 2 + ((int)cos8(a) - 128) * r / 127);
    b->y = (int16_t)(RD_Y0 + RD_D / 2 + ((int)sin8[a] - 128) * r / 127);
    b->glow = 0;
    b->life = (uint8_t)(3 + gfx_rnd(5));                     /* sweeps until it moves elsewhere */
}

void radar_init(void) { for (int i = 0; i < NBLIP; i++) blip_reset(&X.radar.b[i], i / RD_BLIPS); }

void radar_frame(uint32_t t)
{
    uint8_t sweep = (uint8_t)(t / 9);
    if (RD_N * RD_D < GFX_W || RD_D < GFX_H) gfx_fill(0);   /* the margins around the screens */
    for (int k = 0; k < RD_N; k++) {
        uint8_t sw = (uint8_t)(sweep + k * 101);
        for (int j = 0; j < RD_D; j++)
            for (int i = 0; i < RD_D; i++) {
                int x = RD_X0 + k * RD_D + i, y = RD_Y0 + j;
                unsigned d = dist_tab[RD_TY + j][RD_TX + i];
                if (d > RD_R8) { gfx_px(x, y, 0); continue; }
                unsigned ago = (uint8_t)(sw - ang_tab[RD_TY + j][RD_TX + i]);
                int g = ago < 70 ? 200 - (int)ago * 200 / 70 : 0;
                if (ago < 2) g = 255;
                int ring = (d % RD_RING) < 4u || d > RD_R8 - 6;
                int cross = RD_CROSS && (i == RD_D / 2 - 1 || i == RD_D / 2 || j == RD_D / 2 - 1 || j == RD_D / 2);
                int base = ring ? 45 : cross ? 22 : 6;
                int gg = g + base > 255 ? 255 : g + base;
                gfx_px(x, y, RGB(ago < 2 ? 120 : 0, gg, ago < 2 ? 100 : g / 6));
            }
    }
    for (int n = 0; n < NBLIP; n++) {
        blip_t *b = &X.radar.b[n];
        int k = n / RD_BLIPS;
        int i = b->x - (RD_X0 + k * RD_D), j = b->y - RD_Y0;      /* on its screen */
        i = i < 0 ? 0 : i >= RD_D ? RD_D - 1 : i;
        j = j < 0 ? 0 : j >= RD_D ? RD_D - 1 : j;
        unsigned ago = (uint8_t)((uint8_t)(sweep + k * 101) - ang_tab[RD_TY + j][RD_TX + i]);
        if (ago < 4 && b->glow < 200) {
            b->glow = 255;
            if (b->life-- == 0) blip_reset(b, k);
        }
        if (b->glow) {
            gfx_px(b->x, b->y, RGB(b->glow, 255, b->glow));
            gfx_px_add(b->x + 1, b->y, RGB(0, b->glow / 3, 0)); gfx_px_add(b->x - 1, b->y, RGB(0, b->glow / 3, 0));
            gfx_px_add(b->x, b->y + 1, RGB(0, b->glow / 3, 0)); gfx_px_add(b->x, b->y - 1, RGB(0, b->glow / 3, 0));
            b->glow = b->glow > 4 ? (uint8_t)(b->glow - 4) : 0;
        }
    }
}
