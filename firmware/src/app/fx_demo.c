/* Demoscene-style effects: rotozoomer, twister, copper bars, shadebobs, kaleidoscope, Julia set, moire,
 * sunburst, spirograph, 3D cube, synthwave, voxel terrain, plasma globe, tartan.
 * Same rules as effects.c: integer maths only, all state in the shared scratch memory (one effect runs at a
 * time), frame(t) gets the time in ms and is called ~40x per second. Written for this project from the
 * well-known descriptions of these effects.
 * Drawn at the panel's size (GFX_W x GFX_H). The square motifs (kaleidoscope, Julia set, spirograph, cube,
 * globe) stand in a row of height-sized squares on a strip. */
#include "fx_demo.h"
#include "effects.h"
#include "fx_util.h"

/* square motifs on a strip: TILES squares of TILE x TILE px side by side, the first at TILE_X0 */
#if FX_WIDE
#define TILE    GFX_H
#define TILES   (GFX_W / GFX_H)
#else
#define TILE    FX_MIN
#define TILES   1
#endif
#define TILE_X0 ((GFX_W - TILES * TILE) / 2)
#define TILE_Y0 ((GFX_H - TILE) / 2)

/* the same square, sized so its centre falls on the panel centre's half pixel: its pixels can then look
   their distance and angle up in the middle of dist_tab / ang_tab */
#define PTILE   (TILE - ((GFX_W - TILE) & 1))
#define PCOL0   ((GFX_W - PTILE) / 2)                               /* its column 0 in the tables */

#define BOB_R2  (17 * FX_MIN / 32)                                  /* a shadebob's radius squared: 17 on 32 rows */
#define BOB_R   (2 + FX_MIN / 16)                                   /* ... and the box round it */
#define BOBS    (FX_AREA(4) * 17 / BOB_R2)                          /* about as much of the panel covered as on 32 x 32 */

typedef union {
    struct { uint8_t v[GFX_H][GFX_W]; } bob;                      /* shadebobs: heat per pixel */
    struct { uint32_t a[TILES]; uint8_t set[TILES]; } spiro;      /* spirograph, one per square */
    struct { uint32_t last; } cube;
    struct { int32_t u, v; uint32_t last; int16_t cam; } ter;     /* terrain camera, 1/16 world units */
    struct { uint8_t ang[TILES][5]; int8_t drift[TILES][5]; } globe;
    struct { uint8_t n; } jul;                                    /* Julia set: which rows this frame */
} fx_t;

_Static_assert(sizeof(fx_t) <= FX_SCRATCH_BYTES, "fx_demo state does not fit the shared effect memory");
#define X (*(fx_t *)fx_scratch())

#define isqrt fx_isqrt
#define mix   fx_mix

/* ---- rotozoomer: a chequered plane that turns and zooms ------------------------------------- */
void rotozoom_frame(uint32_t t)
{
    uint8_t a = (uint8_t)(t / 30);
    int zoom = (330 + SN(t / 23) * 160 / 128) * 48 / (FX_MIN + 16);   /* texels per pixel, 1/256: squares 5-12 px
                                                                         on 32 rows, a bit smaller on fewer */
    int ca = CS(a) * zoom / 128, sa = SN(a) * zoom / 128;
    int ou = (int)((t * 5u) & 0xFFFFFFu), ov = (int)((t * 3u) & 0xFFFFFFu);   /* wraps on a whole tile */
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int dx = x * 2 - (GFX_W - 1), dy = y * 2 - (GFX_H - 1);
            int u = (dx * ca - dy * sa) / 2 + ou, v = (dx * sa + dy * ca) / 2 + ov;
            int tu = u >> 11, tv = v >> 11, fu = (u >> 8) & 7, fv = (v >> 8) & 7;
            uint8_t hue = (uint8_t)(tu * 24 + tv * 40 + (int)(t / 30));
            int edge = fu == 0 || fv == 0;
            rgb_t c = ((tu ^ tv) & 1) ? gfx_hsv(hue, 210, edge ? 110 : 255) : gfx_hsv((uint8_t)(hue + 128), 255, edge ? 25 : 60);
            gfx_px(x, y, c);
        }
}

/* ---- twister: a square column twisting and swaying ------------------------------------------ */
/* on a strip the column lies on its side and runs the whole width: `along` the column, `across` it */
static void tw_px(int along, int across, rgb_t c)
{
    if (FX_WIDE) gfx_px(along, across, c); else gfx_px(across, along, c);
}

void twister_frame(uint32_t t)
{
    const int L = FX_WIDE ? GFX_W : GFX_H, C = FX_WIDE ? GFX_H : GFX_W;   /* length, room across */
    for (int y = 0; y < L; y++) {
        for (int x = 0; x < C; x++) tw_px(y, x, RGB(3, 1, 8 + (FX_WIDE ? x : y) * 32 / GFX_H / 3));
        int k = y * 32 / C;                                         /* twists as often for its thickness */
        uint8_t a = (uint8_t)(t / 14 + SN(k * 3 + t / 25) * 3 / 4);
        int cx = C / 2 * 16 + SN(k * 5 + t / 19) * 3 * C / 2 / 128;  /* 1/16 px */
        for (int i = 0; i < 4; i++) {
            int x1 = cx + SN(a + i * 64) * 9 * C / 2 / 128, x2 = cx + SN(a + (i + 1) * 64) * 9 * C / 2 / 128;
            if (x2 <= x1) continue;                                 /* this face looks away */
            int w = (x2 - x1) * 32 / C;
            rgb_t c = gfx_hsv((uint8_t)(i * 64 + t / 60), 200, (uint8_t)(50 + (w > 205 ? 205 : w)));
            int xa = (x1 + 8) >> 4, xb = (x2 + 8) >> 4;
            for (int x = xa; x < xb; x++) tw_px(y, x, x == xb - 1 && xb - xa > 1 ? gfx_scale(c, 150) : c);
        }
    }
}

/* ---- copper bars: shiny bars circling up and down, the back ones dimmer --------------------- */
void copper_frame(uint32_t t)
{
    static const uint8_t HUE[7] = { 0, 18, 38, 85, 130, 165, 205 };
    const int th = 30 * GFX_H / 32;                                 /* half a bar, 1/8 px */
    gfx_fill(0);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < 7; i++) {
            uint8_t a = (uint8_t)(t / 11 + i * 20);
            int front = CS(a) >= 0;
            if (front != pass) continue;
            int yc = FX_CY * 8 + SN(a) * 3 * GFX_H / 128;            /* 1/8 px */
            for (int y = 0; y < GFX_H; y++) {
                int d = y * 8 + 4 - yc;
                if (d < 0) d = -d;
                if (d >= th) continue;
                int v = (255 - d * 255 / th) * (front ? 255 : 140) / 255;
                for (int x = 0; x < GFX_W; x++) {
                    int sheen = 215 + SN(x * 9 + y * 4 + t / 7) * 40 / 128;
                    gfx_px(x, y, gfx_hsv(HUE[i], (uint8_t)(d < th * 7 / 30 ? 110 : 255), (uint8_t)(v * sheen / 255)));
                }
            }
        }
}

/* ---- shadebobs: glowing discs that heat up the screen where they pass ------------------------ */
void bobs_init(void)
{
    for (int y = 0; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) X.bob.v[y][x] = 0;
}

void bobs_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) { uint8_t *p = &X.bob.v[y][x]; *p = *p > 3 ? (uint8_t)(*p - 3) : 0; }
    for (int i = 0; i < BOBS; i++) {
        /* on a strip each bob wanders round its own spot along it, some a little faster than others; on a low
           panel round smaller loops, faster, so they don't sit on one spot */
        int f = FX_WIDE ? i % 5 : 0, home = FX_WIDE ? GFX_H / 2 + (2 * i + 1) * (GFX_W - GFX_H) / (2 * BOBS) : FX_CX;
        int ax = FX_WIDE ? FX_CY - 4 + (GFX_W - GFX_H) / (4 * BOBS) : FX_CX - 4;
        int bx = home + SN(t / ((17 + f) * FX_MIN / 32) + i * 50) * ax / 128;
        int by = FX_CY + SN(t / ((23 + f) * FX_MIN / 32) + i * 80 + 64) * (FX_CY - 4) / 128;
        for (int dy = -BOB_R; dy <= BOB_R; dy++)
            for (int dx = -BOB_R; dx <= BOB_R; dx++) {
                if (dx * dx + dy * dy > BOB_R2 || (unsigned)(bx + dx) > GFX_W - 1 || (unsigned)(by + dy) > GFX_H - 1) continue;
                uint8_t *p = &X.bob.v[by + dy][bx + dx];
                *p = *p > 243 ? 255 : (uint8_t)(*p + 12);
            }
    }
    uint8_t shift = (uint8_t)(t / 90);
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            unsigned v = X.bob.v[y][x];
            gfx_px(x, y, gfx_hsv((uint8_t)(170 + v * 125 / 255 + shift), (uint8_t)(v > 200 ? 255 - (v - 200) * 3 : 255),
                                 (uint8_t)(v < 128 ? v * 2 : 255)));
        }
}

/* ---- kaleidoscope: a plasma folded into eight mirrored wedges ------------------------------- */
void kaleido_frame(uint32_t t)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int tx = x;
            if (FX_WIDE) {                                          /* a row of them, every other one mirrored */
                int m = fx_wrap(x - GFX_W / 2, 2 * PTILE);          /* so they meet without a seam */
                tx = PCOL0 + (m < PTILE ? m : 2 * PTILE - 1 - m);
            }
            uint8_t a = (uint8_t)(ang_tab[y][tx] + t / 40);
            int r = dist_tab[y][tx];
            int seg = a & 31;
            if (a & 32) seg = 31 - seg;
            int v = SN(seg * 6 + t / 9) + SN(r * 2 - (int)(t / 6)) + SN(seg * 3 + r + t / 13) + SN(r * seg / 8 - (int)(t / 11));
            gfx_px(x, y, gfx_hsv((uint8_t)(v / 4 + t / 30 + r / 2), 230, (uint8_t)(70 + (v + 512) * 185 / 1024)));
        }
}

/* ---- Julia set: the fractal for a point c going round a circle ------------------------------- */
void julia_frame(uint32_t t)
{
    /* c walks just outside the edge of the Mandelbrot set's main body (e^ia / 2 - e^2ia / 4): every
       Julia set along it is full of detail. A strip shows a row of them, each a step further round. */
    int scale = (380 + SN(t / 90) * 60 / 128) * 32 / FX_MIN;       /* plane units per pixel */
    /* up to 32 rounds a pixel: a big panel works out every few rows a frame, the others keep theirs */
    int step = (GFX_W * GFX_H + 2047) / 2048, row0 = 0;
    if (step > 1) row0 = X.jul.n++ % step;
    const int TW = FX_WIDE ? TILE : GFX_W, n0 = FX_WIDE && TILE_X0 > 0 ? -1 : 0;   /* partial ones at the ends */
    for (int k = n0; k < TILES - n0; k++) {
        uint8_t a = (uint8_t)(t / 70 + (unsigned)(k * 256 / TILES));
        int cr = (CS(a) * 2048 - CS(2 * a) * 1024) / 128 * 104 / 100, ci = (SN(a) * 2048 - SN(2 * a) * 1024) / 128 * 104 / 100;
        int x0 = (FX_WIDE ? TILE_X0 : 0) + k * TW;
        for (int y = row0; y < GFX_H; y += step)
            for (int x = 0; x < TW; x++) {
                if ((unsigned)(x0 + x) >= GFX_W) continue;
                int zr = (x * 2 - (TW - 1)) * scale / 2, zi = (y * 2 - (GFX_H - 1)) * scale / 2, n = 0;
                for (; n < 32; n++) {
                    int r2 = (zr * zr) >> 12, i2 = (zi * zi) >> 12;
                    if (r2 + i2 > (4 << 12)) break;
                    zi = ((zr * zi) >> 11) + ci;
                    zr = r2 - i2 + cr;
                }
                /* dark far away, bright along the edge of the set, black inside */
                gfx_px(x0 + x, y, n == 32 ? RGB(0, 0, 0) : gfx_hsv((uint8_t)(n * 14 + t / 25), 230, (uint8_t)(n * 22 > 255 ? 255 : n * 22)));
            }
    }
}

/* ---- moire: two sets of rings over each other ------------------------------------------------ */
void moire_frame(uint32_t t)
{
    /* the centres wander over the whole panel, 1/4 px (more slowly across a long strip) */
    int x1 = FX_CX * 4 + SN(t / (21 * GFX_W / 32)) * (FX_CX - 2) * 4 / 128, y1 = FX_CY * 4 + SN(t / 27 + 64) * (FX_CY - 2) * 4 / 128;
    int x2 = FX_CX * 4 + SN(t / (19 * GFX_W / 32) + 128) * (FX_CX - 2) * 4 / 128, y2 = FX_CY * 4 + SN(t / 31 + 32) * (FX_CY - 2) * 4 / 128;
    uint8_t hue = (uint8_t)(t / 50);
    for (int y = 0; y < GFX_H; y++) {
        int ay = y * 4 + 2 - y1, by = y * 4 + 2 - y2;
        int r1 = 0, r2 = 0;
        for (int x = 0; x < GFX_W; x++) {
            int ax = x * 4 + 2 - x1, bx = x * 4 + 2 - x2;
            unsigned d1 = (unsigned)(ax * ax + ay * ay), d2 = (unsigned)(bx * bx + by * by);
            if (x == 0) { r1 = (int)isqrt(d1); r2 = (int)isqrt(d2); }
            /* the distances (whole 1/4 px) change by at most 4 from one pixel to the next: follow them
               instead of a square root per pixel */
            while ((unsigned)((r1 + 1) * (r1 + 1)) <= d1) r1++;
            while ((unsigned)(r1 * r1) > d1) r1--;
            while ((unsigned)((r2 + 1) * (r2 + 1)) <= d2) r2++;
            while ((unsigned)(r2 * r2) > d2) r2--;
            int v = SN(r1 * 11 - (int)(t / 8)) + SN(r2 * 11 - (int)(t / 8));   /* rings ~6 px apart, added */
            gfx_px(x, y, v >= 0 ? gfx_hsv(hue, 220, (uint8_t)(v > 254 ? 255 : v)) : gfx_hsv((uint8_t)(hue + 110), 230, (uint8_t)(-v > 254 ? 255 : -v)));
        }
    }
}

/* ---- sunburst: turning rays round a glowing sun ---------------------------------------------- */
void sunburst_frame(uint32_t t)
{
    uint8_t h = (uint8_t)(t / 70);
    const int R = 64 * FX_MIN / 32, core = 36 * FX_MIN / 32;       /* the sun and its white core, 1/8 px */
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int a = ang_tab[y][x], r = dist_tab[y][x];
            int ray = SN(a * 10 + r * 64 / GFX_W - (int)(t / 7));   /* 10 rays, slightly curved (as much on a strip) */
            rgb_t c = ray > 0 ? gfx_hsv(h, 240, (uint8_t)(120 + ray)) : gfx_hsv((uint8_t)(h + 22), 255, (uint8_t)(60 + ray / 3 + 40));
            if (r < R) {                                            /* the sun: white core, warm glow */
                int k = r < core ? 256 : (R - r) * 256 / (R - core);
                c = mix(c, r < core ? RGB(255, 250, 220) : gfx_hsv((uint8_t)(h + 10), 160, 255), k);
            }
            gfx_px(x, y, c);
        }
}

/* ---- spirograph: hypotrochoids drawn with a fading pen --------------------------------------- */
static const struct { uint8_t p, q, a, b; } SPIRO[6] = {
    { 7, 3, 9, 6 }, { 5, 2, 8, 7 }, { 11, 4, 10, 5 }, { 3, 1, 10, 5 }, { 13, 5, 9, 6 }, { 9, 4, 8, 7 },
};

void spiro_init(void)
{
    for (int k = 0; k < TILES; k++) { X.spiro.a[k] = 0; X.spiro.set[k] = (uint8_t)k; }   /* each square its own */
    gfx_fill(0);
}

static void spiro_at(unsigned s, uint32_t a, int cx, int cy, int *x, int *y)   /* a: 1/4 of a sine-table step */
{
    uint8_t t1 = (uint8_t)(a >> 2), t2 = (uint8_t)((a * SPIRO[s].p / SPIRO[s].q) >> 2);
    *x = cx + (SPIRO[s].a * CS(t1) + SPIRO[s].b * CS(t2)) * TILE / 4096;
    *y = cy + (SPIRO[s].a * SN(t1) - SPIRO[s].b * SN(t2)) * TILE / 4096;
}

static void fade_cols(int x0, int x1, uint8_t keep)                 /* gfx_fade, for some columns only */
{
    fb_t *f = gfx_fb();
    for (int y = 0; y < GFX_H; y++)
        for (int x = x0; x < x1; x++)
            for (int c = 0; c < 3; c++) (*f)[y][x][c] = (uint8_t)(((*f)[y][x][c] * keep) >> 8);
}

void spiro_frame(uint32_t t)
{
    for (int k = 0; k < TILES; k++) {
        unsigned s = X.spiro.set[k] % 6u, turns = SPIRO[s].q;
        uint32_t done = X.spiro.a[k];
        int x0 = TILES > 1 ? TILE_X0 + k * TILE : 0;
        fade_cols(x0, TILES > 1 ? x0 + TILE : GFX_W, done > turns * 1024u ? 200 : 252);   /* drawn: let it fade, then the next */
        if (done > turns * 1024u + 400u) { X.spiro.set[k]++; X.spiro.a[k] = 0; continue; }
        int cx = TILES > 1 ? x0 + TILE / 2 : FX_CX;
        for (int i = 0; i < 6; i++) {
            int xa, ya, xb, yb;
            spiro_at(s, X.spiro.a[k], cx, FX_CY, &xa, &ya);
            X.spiro.a[k] += 3;
            spiro_at(s, X.spiro.a[k], cx, FX_CY, &xb, &yb);
            if (X.spiro.a[k] <= turns * 1024u) gfx_line(xa, ya, xb, yb, gfx_hsv((uint8_t)(X.spiro.a[k] / 12 + t / 40 + (unsigned)k * 40u), 220, 255));
        }
    }
}

/* ---- 3D cube: a wireframe cube turning in space ---------------------------------------------- */
void cube_init(void) { gfx_fill(0); }

static void cube_draw(int cx, int k, uint32_t t)                    /* the k-th cube centred on column cx */
{
    static const int8_t V[8][3] = { {-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1} };
    static const uint8_t E[12][2] = { {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7} };
    uint8_t ax = (uint8_t)(t / 23 + (unsigned)k * 50u), ay = (uint8_t)(t / 17 + (unsigned)k * 90u), az = (uint8_t)(t / 31 + (unsigned)k * 30u);
    int sx[8], sy[8], sz[8];
    for (int i = 0; i < 8; i++) {
        int x = V[i][0] * 60, y = V[i][1] * 60, z = V[i][2] * 60, n;
        n = (y * CS(ax) - z * SN(ax)) / 128; z = (y * SN(ax) + z * CS(ax)) / 128; y = n;
        n = (x * CS(ay) + z * SN(ay)) / 128; z = (-x * SN(ay) + z * CS(ay)) / 128; x = n;
        n = (x * CS(az) - y * SN(az)) / 128; y = (x * SN(az) + y * CS(az)) / 128; x = n;
        int zz = z + 260;
        sx[i] = cx + x * 30 * FX_MIN / 32 / zz; sy[i] = FX_CY + y * 30 * FX_MIN / 32 / zz; sz[i] = z;
    }
    for (int e = 0; e < 12; e++) {
        int a = E[e][0], b = E[e][1], depth = (sz[a] + sz[b]) / 2;      /* -104..104: near is negative */
        uint8_t v = (uint8_t)(150 - depth * 100 / 110);
        gfx_line(sx[a], sy[a], sx[b], sy[b], gfx_hsv((uint8_t)(e * 21 + t / 30 + (unsigned)k * 40u), 200, v));
    }
    for (int i = 0; i < 8; i++) if (sz[i] < 0) gfx_px(sx[i], sy[i], RGB(255, 255, 255));
}

void cube_frame(uint32_t t)
{
    gfx_fade(120);
    if (!FX_WIDE) { cube_draw(FX_CX, 0, t); return; }
    /* a strip: a row of cubes, one a square, gliding along and round */
    int drift = (int)(t / 90u % (uint32_t)GFX_W);
    for (int k = 0; k < TILES; k++) {
        int cx = fx_wrap(k * GFX_W / TILES + TILE / 2 - drift, GFX_W);
        cube_draw(cx, k, t);
        if (cx < TILE) cube_draw(cx + GFX_W, k, t);                 /* half out at one end: in at the other */
        if (cx >= GFX_W - TILE) cube_draw(cx - GFX_W, k, t);
    }
}

/* ---- synthwave: a striped sun setting behind a neon grid ------------------------------------- */
/* gfx_line, but done once it has left the panel at the side (the floor lines only run outwards) */
static void floor_line(int x0, int y0, int x1, int y1, rgb_t c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        if (sx > 0 ? x0 >= GFX_W : x0 < 0) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void synth_frame(uint32_t t)
{
    const int hz = 17 * GFX_H / 32, G = GFX_H - 1 - hz;           /* the horizon row, rows of floor below it */
    const int cy2 = 25 * GFX_H / 32, R2 = 18 * GFX_H / 32;         /* the sun: centre row and radius, 1/2 px */
    const int top = (cy2 - R2) / 2;
    for (int y = 0; y < hz; y++) {                                  /* sky */
        rgb_t c = mix(RGB(14, 0, 34), RGB(120, 20, 90), y * 256 / (hz - 1));
        for (int x = 0; x < GFX_W; x++) {
            unsigned h = (unsigned)(x * 97 + y * 57) * 2654435761u;
            gfx_px(x, y, (y < 9 * GFX_H / 32 && (h >> 27) == 0) ? gfx_scale(RGB(200, 200, 255), sin8[(uint8_t)(t / 9 + (h >> 8))]) : c);
        }
    }
    for (int y = top; y < hz; y++)                                  /* sun with gaps sliding down */
        for (int x = FX_CX - R2 / 2 - 1; x <= FX_CX + R2 / 2; x++) {
            int dx = x * 2 - (GFX_W - 1), dy = y * 2 - cy2;
            if (dx * dx + dy * dy > R2 * R2) continue;
            if (y > cy2 / 2 - 3 * GFX_H / 32 && ((y * 4 + (int)(t / 60)) % 12) < 4 - (hz - 1 - y) / 4) continue;
            gfx_px(x, y, mix(RGB(255, 230, 80), RGB(255, 40, 140), (y - top) * 256 / (hz - top)));
        }
    for (int y = hz; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) gfx_px(x, y, RGB(12, 0, 22 + (y - hz)));
    gfx_rect(0, hz, GFX_W, 1, RGB(255, 60, 200), 1);                /* horizon */
    int off = (int)(t / 5) % 32;
    for (int k = 0; k < 12; k++) {                                   /* lines across, coming closer */
        int z = k * 32 + 32 - off;
        if (z <= 0) continue;
        int y = hz + 256 * G / 14 / z;
        if (y > GFX_H - 1) continue;
        gfx_rect(0, y, GFX_W, 1, gfx_scale(RGB(255, 40, 220), (uint8_t)(y < hz + 3 ? 110 : 90 + (y - hz) * 11 * 14 / G)), 1);
    }
    for (int i = -GFX_W / 4; i <= GFX_W / 4; i++)                    /* lines to the horizon */
        floor_line(FX_CX + i * 2, hz + 1, FX_CX + i * (GFX_H - hz), GFX_H - 1, RGB(150, 30, 200));
}

/* ---- terrain: flying over hills, lakes and snowy peaks (voxel landscape) --------------------- */
static int ter_h(int u, int v)                                       /* world units: 1/16 tile; 0..255 */
{
    int h = 120 + (SN(u * 3 >> 4) * 50 + SN((v * 2 >> 4) + 40) * 44 + SN((u + v) * 5 >> 4) * 22 + SN((u * 7 - v * 4) >> 4) * 12) / 128;
    return h < 90 ? 90 : h;                                          /* water */
}

void terrain_init(void) { X.ter.u = 0; X.ter.v = 0; X.ter.last = 0; X.ter.cam = 0; }

void terrain_frame(uint32_t t)
{
    uint32_t dt = X.ter.last ? t - X.ter.last : 25;
    if (dt > 100) dt = 100;
    X.ter.last = t;
    uint8_t yaw = (uint8_t)(SN(t / 160) / 3);
    int du = SN(yaw), dv = CS(yaw);                                  /* heading, 1/128 */
    X.ter.u += du * (int)dt / 25; X.ter.v += dv * (int)dt / 25;      /* ~ 8 world units a frame */
    int cu = X.ter.u >> 4, cv = X.ter.v >> 4;
    int ground = ter_h(cu, cv), ahead = ter_h(cu + du * 16 / 4, cv + dv * 16 / 4);   /* climb over what's coming */
    int want = (ground > ahead ? ground : ahead) + 32;
    if (want < 150 + SN(t / 70) * 12 / 128) want = 150 + SN(t / 70) * 12 / 128;
    X.ter.cam = (int16_t)(X.ter.cam ? X.ter.cam + (want - X.ter.cam) / 8 : want);
    int cam = X.ter.cam;
    const int hz = 9 * GFX_H / 32, haze = 14 * GFX_H / 32;           /* horizon row, where the sky turns pink */
    for (int x = 0; x < GFX_W; x++) {
        /* ray direction, 1/128; a strip looks wider round, with pixels as wide as they are tall */
        int ru = du + CS(yaw) * (x - FX_CX) * 32 / (18 * GFX_H), rv = dv - SN(yaw) * (x - FX_CX) * 32 / (18 * GFX_H);
        int top = GFX_H;
        for (int y = 0; y < GFX_H; y++) gfx_px(x, y, mix(RGB(40, 90, 200), RGB(200, 150, 190), y >= haze ? 256 : y * 256 / haze));
        for (int z = 2; z < 64 && top > 0; z += 1 + z / 12) {
            int h = ter_h(cu + ru * z / 4, cv + rv * z / 4);         /* ~ 2000 world units deep */
            int sy = hz + (cam - h) * GFX_H / 8 / z;
            if (sy >= top) continue;
            rgb_t c = h <= 90 ? gfx_hsv(150, 220, (uint8_t)(150 + SN(z * 40 + t / 6) / 4))
                    : h < 100 ? RGB(200, 180, 110)
                    : h < 160 ? gfx_hsv((uint8_t)(70 + (h - 100) / 8), 220, (uint8_t)(90 + (h - 100)))
                    : h < 200 ? RGB(110 + (h - 160), 95 + (h - 160) / 2, 80)
                    : RGB(235, 240, 255);
            c = mix(c, RGB(200, 150, 190), z * 256 / 70);             /* haze far away */
            for (int y = sy < 0 ? 0 : sy; y < top; y++) gfx_px(x, y, c);
            top = sy < 0 ? 0 : sy;
        }
    }
}

/* ---- plasma globe: lightning from the core to the glass -------------------------------------- */
/* on a strip a row of globes, one a square, each with its own five arcs */
void globe_init(void)
{
    for (int g = 0; g < TILES; g++)
        for (int i = 0; i < 5; i++) { X.globe.ang[g][i] = (uint8_t)(i * 51 + gfx_rnd(30)); X.globe.drift[g][i] = (int8_t)((int)gfx_rnd(5) - 2); }
    gfx_fill(0);
}

void globe_frame(uint32_t t)
{
    const int lo = 112 * PTILE / 32, hi = 124 * PTILE / 32 + 6 - 6 * PTILE / 32;   /* the glass, 1/8 px from the centre */
    gfx_fade(90);
    for (int y = 0; y < GFX_H; y++)                                  /* the glass */
        for (int x = 0; x < GFX_W; x++) {
            int tx = x;
            if (FX_WIDE) {
                int u = x - TILE_X0;
                if (u < 0 || u >= TILES * PTILE) continue;
                tx = PCOL0 + u % PTILE;
            }
            int d = dist_tab[y][tx];
            if (d > lo && d < hi) gfx_px_add(x, y, RGB(14, 4, 26));
        }
    const int reach = 14 * TILE / 32;                                 /* arcs this long, in px */
    for (int g = 0; g < TILES; g++) {
        int cx = FX_WIDE ? TILE_X0 + g * PTILE + PTILE / 2 : FX_CX, cy = FX_CY;
        for (int i = 0; i < 5; i++) {
            if (gfx_rnd(20) == 0) X.globe.drift[g][i] = (int8_t)((int)gfx_rnd(5) - 2);
            X.globe.ang[g][i] = (uint8_t)(X.globe.ang[g][i] + X.globe.drift[g][i]);
            int a = X.globe.ang[g][i] * 4, px = cx * 4, py = cy * 4;  /* 1/4 px */
            for (int r = 2; r <= reach; r++) {
                a += (int)gfx_rnd(41) - 20;
                int target = X.globe.ang[g][i] * 4;                   /* pulled back toward its direction */
                a += (target - a) / 4;
                uint8_t aa = (uint8_t)(a >> 2);
                int nx = cx * 4 + CS(aa) * r * 4 / 128, ny = cy * 4 + SN(aa) * r * 4 / 128, r32 = r * 32 / TILE;
                gfx_line(px >> 2, py >> 2, nx >> 2, ny >> 2, gfx_hsv((uint8_t)(200 + r32 * 3), (uint8_t)(120 + r32 * 8), (uint8_t)(255 - r32 * 6)));
                px = nx; py = ny;
            }
            gfx_px_add(px >> 2, py >> 2, RGB(180, 120, 255));        /* where it touches the glass */
        }
        int pulse = 200 + SN(t / 3) / 3;
        gfx_circle(cx, cy, 2 * TILE / 32, gfx_scale(RGB(255, 150, 255), (uint8_t)pulse), 1);
        gfx_px(cx, cy, RGB(255, 255, 255)); gfx_px(cx - 1, cy - 1, RGB(255, 230, 255));
    }
}

/* ---- tartan: woven plaid drifting slowly ----------------------------------------------------- */
static const rgb_t SETT[3][4] = {
    { RGB(150, 10, 20),  RGB(10, 20, 70),  RGB(10, 70, 30),  RGB(220, 200, 60) },
    { RGB(10, 50, 110),  RGB(10, 80, 50),  RGB(5, 5, 20),    RGB(160, 160, 170) },
    { RGB(90, 20, 110),  RGB(200, 200, 210), RGB(10, 90, 100), RGB(40, 10, 60) },
};
static const uint8_t SW[8] = { 0, 0, 0, 0, 1, 1, 3, 2 };            /* stripe of each 2-px step (+mirror) */

static rgb_t sett_at(const rgb_t *p, int i)
{
    i &= 31;
    if (i >= 16) i = 31 - i;                                         /* the sett mirrors */
    return p[SW[i / 2]];
}

void tartan_frame(uint32_t t)
{
    const rgb_t *p = SETT[(t / 15000) % 3];
    int s = (int)(t / 150);
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int warp = ((x + y + s) >> 1) & 1;                       /* 2/2 twill: diagonal weave */
            rgb_t c = warp ? sett_at(p, x + s) : sett_at(p, y + s / 2);
            gfx_px(x, y, gfx_scale(c, (uint8_t)(((x + y) & 1) ? 255 : 205)));
        }
}
