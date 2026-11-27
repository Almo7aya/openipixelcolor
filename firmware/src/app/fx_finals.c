/* THE FINALS: eight fan-made animations of the game's logo (a pixel version of the wordmark and of the
 * emblem, the rounded three-legged "A" from tools/gen_emblem.py, in the brand colours red #D21F3C, white and
 * black): intro, live broadcast, cash-out, spin, chrome, CRT, neon and shatter.
 *
 * THE FINALS, its name and its emblem belong to Embark Studios. These animations are made by fans, not by
 * or with Embark Studios, and the project's licence doesn't cover the name or the emblem.
 *
 * Same rules as effects.c: integer maths only, all state in the shared scratch memory (one effect runs at a
 * time), frame(t) gets the time in ms and is called ~40x per second. Laid out for the drawing size: the
 * wordmark twice as big where there's room, on strips the emblem at the panel's height with the wordmark
 * beside it; on 32 x 32 every picture is the one it always was. */
#include "fx_finals.h"
#include "effects.h"
#include "emblem.h"
#include "fx_util.h"

#define RED    RGB(210, 31, 60)
#define WHITE  RGB(240, 240, 240)

typedef struct { int16_t x, y, vx, vy; uint8_t life, r, g, b; } spark_t;     /* logo units, SFR fraction bits */
typedef struct { int16_t x, y; uint8_t speed, phase; } coin_t;               /* x in px, y 8.8 */

#define NSPARK 280
#define NCOIN  FX_AREA(24)

typedef union {
    struct { uint32_t t0, last; uint8_t started, landed, exploded; spark_t s[NSPARK]; } in;
    struct { uint32_t t0; uint8_t started; } live;
    struct { uint32_t t0; uint8_t started; coin_t c[NCOIN]; } cash;
    struct { uint32_t t0; uint8_t started; } em;                             /* emblem effects */
    struct { uint32_t t0; uint8_t started; uint8_t row[GFX_W][3]; } spin;   /* t0, started: as em */
} fx_t;

_Static_assert(sizeof(fx_t) <= FX_SCRATCH_BYTES, "fx_finals state does not fit the shared effect memory");
#define X (*(fx_t *)fx_scratch())

static int iabs(int v) { return v < 0 ? -v : v; }

/* a pixel, or an s x s block */
static void blk(int x, int y, int s, rgb_t c) { if (s == 1) gfx_px(x, y, c); else gfx_rect(x, y, s, s, c, 1); }

/* the 3x5 font at s times its size */
static int tiny_s(int x, int y, const char *str, int s, rgb_t c)
{
    if (s == 1) return gfx_tiny_text(x, y, str, c);
    for (; *str; str++) {
        uint16_t g = gfx_tiny_glyph(*str);
        int lo = 3, hi = -1;
        for (int b = 0; b < 15; b++) if (g & (1u << (14 - b))) { if (b % 3 < lo) lo = b % 3; if (b % 3 > hi) hi = b % 3; }
        if (hi < lo) { x += 2 * s; continue; }
        for (int b = 0; b < 15; b++) if (g & (1u << (14 - b))) gfx_rect(x + (b % 3 - lo) * s, y + b / 3 * s, s, s, c, 1);
        x += (hi - lo + 2) * s;
    }
    return x;
}

/* ================================================================================================
   THE FINALS logo: "THE" (3x5 font, red) over a bold 7-row "FINALS" (white), red bar under it
   ================================================================================================ */
typedef struct { uint8_t w; const char *rows[7]; } glyph_t;
static const glyph_t FIN[6] = {
    { 4, { "####", "##..", "##..", "###.", "##..", "##..", "##.." } },
    { 2, { "##", "##", "##", "##", "##", "##", "##" } },
    { 6, { "##..##", "###.##", "###.##", "##.###", "##.###", "##..##", "##..##" } },
    { 5, { ".###.", "##.##", "##.##", "#####", "##.##", "##.##", "##.##" } },
    { 4, { "##..", "##..", "##..", "##..", "##..", "##..", "####" } },
    { 4, { ".###", "##..", "##..", ".##.", "..##", "..##", "###." } },
};
/* the wordmark at LS times its size: twice where it has the room (192 x 32), else as on 32 x 32 */
#define LS      (GFX_W >= 64 && GFX_H >= 32 ? 2 : 1)
#define LGAP    (GFX_H >= 18 * LS ? 2 : 1)                    /* rows (x LS) between THE, FINALS and the bar */
#define LX      ((GFX_W - 30 * LS) / 2 / LS * LS)            /* FINALS is 30 px wide: x 1..30 on 32 x 32 */
#define LY_THE  ((GFX_H - (14 + 2 * LGAP) * LS) / 2 / LS * LS)   /* 7 */
#define LY_FIN  (LY_THE + (5 + LGAP) * LS)                   /* 14 */
#define LY_BAR  (LY_FIN + (7 + LGAP) * LS)                   /* 23 */

static int fin_x(int i) { int x = 0; for (int k = 0; k < i; k++) x += FIN[k].w + 1; return x; }   /* in FINALS */

static void draw_letter(int i, int x, int y, int s, rgb_t c)
{
    for (int r = 0; r < 7; r++)
        for (int k = 0; k < FIN[i].w; k++)
            if (FIN[i].rows[r][k] == '#') blk(x + k * s, y + r * s, s, c);
}

static void draw_fin(int x, int y, int s, rgb_t c) { for (int i = 0; i < 6; i++) draw_letter(i, x + fin_x(i) * s, y, s, c); }
static void draw_finals(int dx, int y, rgb_t c)    { draw_fin(LX + dx, y, LS, c); }
static void draw_the(int dx, int y, rgb_t c)       { tiny_s(LX + 10 * LS + dx, y, "THE", LS, c); }

static void draw_logo(int dx, int dy, rgb_t white, rgb_t red, int bar_w)
{
    draw_the(dx, LY_THE + dy, red);
    draw_finals(dx, LY_FIN + dy, white);
    if (bar_w > 0) gfx_rect(FX_CX - bar_w / 2 * LS + dx, LY_BAR + dy, bar_w * LS, 2 * LS, red, 1);
}

/* stage spotlights: two cones from below the panel (a pair for every ~64 columns), sweeping */
static void spotlights(uint32_t t, int level)
{
    const int np = GFX_W >= 96 ? (GFX_W + 32) / 64 : 1, rw = GFX_W / np, oy = GFX_H + 10;
    for (int k = 0; k < 2 * np; k++) {
        int side = k & 1, ox = (k >> 1) * rw + (side ? 26 : 5) * rw / 32;
        int sw = ((int)sin8[(uint8_t)(t / 13 + (unsigned)side * 100u + (unsigned)(k >> 1) * 37u)] - 128) * 32 / 127;
        uint8_t a = (uint8_t)((side ? -16 : 16) + sw);                   /* 0 = straight up */
        int dx = (int)sin8[a] - 128, dy = -((int)cos8(a) - 128);
        for (int y = 0; y < GFX_H; y++) {
            int vy = y - oy;
            /* the cone's columns on this row: |cross| < dot / 5 solved for x (dy < 0, |dx| < 5 |dy|), +-1 */
            int x0 = ox + vy * (dy + 5 * dx) / (5 * dy - dx) - 1, x1 = ox + vy * (5 * dx - dy) / (5 * dy + dx) + 1;
            if (x0 < 0) x0 = 0;
            if (x1 > GFX_W - 1) x1 = GFX_W - 1;
            for (int x = x0; x <= x1; x++) {
                int vx = x - ox;
                int dot = vx * dx + vy * dy;
                if (dot <= 0) continue;
                int cr = iabs(vx * dy - vy * dx), lim = dot / 5;
                if (cr >= lim) continue;
                int v = level * (lim - cr) / lim;
                gfx_px_add(x, y, RGB(v * 3 / 4, v * 3 / 4, v));
            }
        }
    }
}

/* row[x][ch] = row[x - d][ch], black where that is off the panel */
static void shift_row(uint8_t (*row)[3], int ch, int d)
{
    if (d > 0) for (int x = GFX_W - 1; x >= 0; x--) row[x][ch] = x - d >= 0 ? row[x - d][ch] : 0;
    else if (d < 0) for (int x = 0; x < GFX_W; x++) row[x][ch] = x - d < GFX_W ? row[x - d][ch] : 0;
}

/* broadcast glitch on the whole frame: shifted rows, colour split, noise. strength 0..8 */
static void glitch(uint32_t t, unsigned strength)
{
    fb_t *f = gfx_fb();
    uint32_t seed = (t / 50u + 1u) * 2654435761u;
    for (int y = 0; y < GFX_H; y++) {
        uint32_t h = (seed ^ (uint32_t)(y * 40503)) * 2246822519u;
        int off = (int)((h >> 28) % 5u) - 2;
        if (((h >> 20) & 7u) >= strength) off = 0;
        shift_row((*f)[y], 0, off - 1); shift_row((*f)[y], 1, off); shift_row((*f)[y], 2, off + 1);
    }
    for (unsigned i = 0; i < strength * (unsigned)(FX_AREA(2) > 0 ? FX_AREA(2) : 1); i++) {
        int y = (int)gfx_rnd(GFX_H), x = (int)gfx_rnd(GFX_W);
        gfx_px(x, y, RGB(200, 200, 200));
    }
}

/* sparks fly in logo units (LS px), fixed point: 8.8, or 9.7 where 8.8 would overflow (very wide panels) */
#define UW      (GFX_W / LS)
#define UH      (GFX_H / LS)
#define SFR     ((UW + 4) * 256 <= 32767 ? 8 : 7)
#define SV(v)   ((v) / (1 << (8 - SFR)))                     /* a speed in 1/256 units a frame */

static spark_t *spark_new(void)
{
    for (int i = 0; i < NSPARK; i++) if (!X.in.s[i].life) return &X.in.s[i];
    return 0;
}

static void spark_add(int x8, int y8, int vx, int vy, uint8_t life, rgb_t c)
{
    spark_t *s = spark_new();
    if (!s) return;
    s->x = (int16_t)x8; s->y = (int16_t)y8; s->vx = (int16_t)vx; s->vy = (int16_t)vy; s->life = life;
    s->r = (uint8_t)(c >> 16); s->g = (uint8_t)(c >> 8); s->b = (uint8_t)c;
}

static void sparks_step(int gravity, uint8_t decay)
{
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &X.in.s[i];
        if (!s->life) continue;
        s->x = (int16_t)(s->x + s->vx); s->y = (int16_t)(s->y + s->vy);
        s->vy = (int16_t)(s->vy + gravity);
        s->life = s->life > decay ? (uint8_t)(s->life - decay) : 0;
        int px = s->x >> SFR, py = s->y >> SFR;
        if (px < -2 || px > UW + 1 || py > UH + 1) { s->life = 0; continue; }
        uint8_t v = s->life > 127 ? 255 : (uint8_t)(s->life * 2);
        blk(px * LS, py * LS, LS, gfx_scale(RGB(s->r, s->g, s->b), v));
    }
}

/* ---- 1. intro: spotlights, letters slam in, shine, glitch, the logo blows apart (9 s loop) ---- */
#define DROP_AT(i) (1100u + (uint32_t)(i) * 150u)
#define DROP_MS    220u

void fin_intro_init(void)
{
    X.in.started = 0;
    for (int i = 0; i < NSPARK; i++) X.in.s[i].life = 0;
}

void fin_intro_frame(uint32_t now)
{
    if (!X.in.started) { X.in.started = 1; X.in.t0 = now; X.in.last = 0; X.in.landed = 0; X.in.exploded = 0; }
    uint32_t t = (now - X.in.t0) % 9000u;
    if (t < X.in.last) { X.in.landed = 0; X.in.exploded = 0; }
    X.in.last = t;

    if (t >= 6700) {                                         /* explosion and embers */
        if (!X.in.exploded) {
            X.in.exploded = 1;
            gfx_fill(0);
            draw_logo(0, 0, WHITE, RED, 30);
            fb_t *f = gfx_fb();
            for (int y = 0; y < UH; y++)                     /* a spark for every lit unit of the logo */
                for (int x = 0; x < UW; x++) {
                    const uint8_t *p = (*f)[y * LS][x * LS];
                    rgb_t c = RGB(p[0], p[1], p[2]);
                    if (!c) continue;
                    int vx = (x - FX_CX / LS) * 22 + (int)gfx_rnd(90) - 45, vy = (y - LY_THE / LS - 11) * 26 - 120 - (int)gfx_rnd(160);
                    spark_add(x << SFR, y << SFR, SV(vx), SV(vy), (uint8_t)(170 + gfx_rnd(85)), c);
                }
            gfx_fill(RGB(120, 14, 30));                      /* red flash */
            return;
        }
        gfx_fade(t < 8300 ? 150 : 110);
        sparks_step(SV(9), 3);
        return;
    }

    gfx_fill(0);
    int level = t < 900 ? (int)t * 120 / 900 : 55;
    spotlights(t, level);

    int shake = 0;
    for (int i = 0; i < 6; i++) {
        uint32_t land = DROP_AT(i) + DROP_MS;
        if (t >= land && t < land + 90) shake = ((t - land) / 30) & 1 ? LS : -LS;
        if (t >= land && !(X.in.landed & (1u << i))) {       /* dust and chips where it hits */
            X.in.landed |= (uint8_t)(1u << i);
            for (int k = 0; k < 7; k++) {
                int life = 120 + (int)gfx_rnd(80), vy = -90 - (int)gfx_rnd(180), vx = (int)gfx_rnd(160) - 80;
                int x = LX / LS + fin_x(i) + (int)gfx_rnd(FIN[i].w);
                spark_add(x << SFR, (LY_FIN / LS + 6) << SFR, SV(vx), SV(vy), (uint8_t)life, k & 1 ? RED : RGB(170, 170, 170));
            }
        }
    }

    if (t >= 900) {
        uint32_t a = t - 900;
        draw_the(0, LY_THE + shake, gfx_scale(RED, (uint8_t)(a >= 200 ? 255 : a * 255 / 200)));
    }
    rgb_t ink = t >= 2400 ? RGB(205, 205, 212) : WHITE;
    for (int i = 0; i < 6; i++) {
        uint32_t d = DROP_AT(i);
        if (t < d) continue;
        int y = LY_FIN;
        if (t < d + DROP_MS) {                               /* from above the panel */
            int p = (int)(t - d), h = LY_FIN + 4 * LS;
            y = LY_FIN - h + h * p * p / (int)(DROP_MS * DROP_MS);
        }
        draw_letter(i, LX + fin_x(i) * LS, y + shake, LS, ink);
    }
    if (t >= 2000) {
        int w = t >= 2400 ? 30 : (int)(t - 2000) * 30 / 400;
        uint8_t pulse = t >= 2400 ? (uint8_t)(170 + (sin8[(uint8_t)(t / 6)] * 85) / 255) : 255;
        gfx_rect(FX_CX - w / 2 * LS, LY_BAR + shake, w * LS, 2 * LS, gfx_scale(RED, pulse), 1);
    }
    if (t >= 2400 && t < 6000) {                             /* shine across the letters */
        int sp = (int)((t - 2400) % 1600u);
        if (sp < 900) {
            int pos = LX - 11 + sp * (30 * LS + 22) / 900;
            for (int y = LY_FIN; y < LY_FIN + 7 * LS; y++)
                for (int x = 0; x < GFX_W; x++) {
                    int band = x + (y - LY_FIN) - pos;
                    if (band < 0 || band >= 3 * LS) continue;
                    if (gfx_get(x, y) == ink) gfx_px(x, y, RGB(255, 255, 255)); else gfx_px_add(x, y, RGB(22, 22, 26));
                }
        }
        if (gfx_rnd(4) == 0) {                               /* glints */
            int x = LX - 1 + (int)gfx_rnd(30 * LS + 2), y = LY_FIN + shake + (int)gfx_rnd(7 * LS);
            if (gfx_get(x, y) == ink) gfx_px(x, y, RGB(255, 255, 255));
        }
    }
    sparks_step(SV(10), 4);
    if (t >= 6000) glitch(t, t < 6300 ? 3 : 7);
}

/* ---- 2. live broadcast: LIVE tag, scanline, ticker, glitch bursts ---------------------------- */
void fin_live_init(void) { X.live.started = 0; }

static void live_tag(int x, int y, uint32_t t)               /* the blinking dot and LIVE */
{
    gfx_rect(x, y + 1, 3, 3, (t / 600) & 1 ? RED : RGB(50, 8, 14), 1);
    gfx_tiny_text(x + 5, y, "LIVE", RGB(235, 235, 235));
}

void fin_live_frame(uint32_t now)
{
    if (!X.live.started) { X.live.started = 1; X.live.t0 = now; }
    uint32_t t = now - X.live.t0;
    const int ty = GFX_H - 7;                                /* the ticker: the bottom 7 rows */
    gfx_fill(0);
    for (int y = 0; y < ty; y++)                             /* moving diagonal stripes */
        for (int x = 0; x < GFX_W; x++)
            if (((x + y + (int)(t / 90)) & 7) == 0) gfx_px(x, y, RGB(16, 2, 5));
    int sl = (int)((t / 35) % (uint32_t)(ty + 23));
    if (sl < ty) gfx_rect(0, sl, GFX_W, 1, RGB(14, 14, 18), 1);

#if GFX_H >= 32 && LS == 1
    live_tag(1, 0, t);                                       /* the tag, THE over FINALS */
    tiny_s(FX_CX - 5, 8, "THE", 1, RED);
    draw_fin(FX_CX - 15, 15, 1, WHITE);
#else
    {   /* THE and FINALS on one line (FINALS alone where that doesn't fit), the tag above it or beside it */
        const int s = LS, iw = 44 * s, inl = GFX_W >= iw + 2, ww = inl ? iw : 30 * s, wh = 7 * s;
        const int above = ty >= wh + 8, beside = !above && GFX_W >= ww + 27;
        const int x0 = beside ? 24 : 0, top = above ? 6 : 0;
        const int wx = x0 + (GFX_W - x0 - ww) / 2, wy = top + (ty - top - wh) / 2;
        if (above) live_tag(1, 0, t);
        else if (beside) live_tag(2, (ty - 5) / 2, t);
        if (inl) { tiny_s(wx, wy, "THE", s, RED); draw_fin(wx + 14 * s, wy, s, WHITE); }
        else draw_fin(wx, wy, s, WHITE);
    }
#endif

    gfx_rect(0, ty, GFX_W, 7, RGB(150, 18, 40), 1);          /* ticker */
    static const char *const MSG = "LIVE FROM THE ARENA - THE FINALS - ";
    int w = gfx_tiny_width(MSG) + 2;
    for (int x = -(int)((t / 45) % (uint32_t)w); x < GFX_W; x += w) gfx_tiny_text(x, ty + 1, MSG, RGB(255, 255, 255));

    uint32_t g = t % 3300u;
    if (g < 180) glitch(t, g < 90 ? 6 : 3);
}

/* ---- 3. cash-out: coins rain, the cash counter runs up, CASH OUT! -------------------------- */
static void coin_reset(coin_t *c, int anywhere)
{
    c->x = (int16_t)gfx_rnd(GFX_W - 2);
    c->y = (int16_t)(anywhere ? (int)gfx_rnd(GFX_H) << 8 : -((2 + (int)gfx_rnd(FX_SY(24))) << 8));
    c->speed = (uint8_t)(40 + gfx_rnd(50));
    c->phase = (uint8_t)gfx_rand();
}

void fin_cash_init(void)
{
    X.cash.started = 0;
    for (int i = 0; i < NCOIN; i++) coin_reset(&X.cash.c[i], 1);
}

/* the three parts at s times their size, each clearing a box round itself (the coins pass behind) */
static void cash_logo(int x, int y, int s, int gap)          /* FINALS (top left x, y), a red line under it */
{
    gfx_rect(x - s, y - s, 32 * s, (8 + gap) * s, 0, 1);
    draw_fin(x, y, s, WHITE);
    gfx_rect(x, y + (7 + gap) * s, 30 * s, s, RED, 1);
}

static void cash_counter(int x, int y, int s, uint32_t v, rgb_t c)   /* $ at x, then five digits */
{
    gfx_rect(x - s, y - s, 32 * s, 10 * s, 0, 1);
    tiny_s(x, y + s, "$", s, RGB(120, 230, 120));
    int digits[5] = { (int)(v / 10000u), (int)(v / 1000u % 10u), (int)(v / 100u % 10u), (int)(v / 10u % 10u), (int)(v % 10u) };
    int lead = 1;
    for (int i = 0; i < 5; i++) {
        if (digits[i] || i == 4) lead = 0;
        gfx_7seg(x + 5 * s + i * 5 * s, y, 4 * s, 7 * s, s, lead ? 10 : digits[i], c);
    }
}

static void cash_out(int x, int y, int s, rgb_t c)           /* centred in a 32 px box from x */
{
    gfx_rect(x, y - s, 32 * s, 7 * s, 0, 1);
    tiny_s(x + (32 - gfx_tiny_width("CASH OUT!")) * s / 2, y, "CASH OUT!", s, c);
}

void fin_cash_frame(uint32_t now)
{
    if (!X.cash.started) { X.cash.started = 1; X.cash.t0 = now; }
    uint32_t t = (now - X.cash.t0) % 6500u;
    int burst = t >= 4000;
    gfx_fill(0);
    for (int i = 0; i < NCOIN; i++) {                        /* spinning coins */
        coin_t *c = &X.cash.c[i];
        c->y = (int16_t)(c->y + c->speed * (burst ? 2 : 1));
        c->phase = (uint8_t)(c->phase + 9);
        if ((c->y >> 8) > GFX_H) coin_reset(c, 0);
        int x = c->x, y = c->y >> 8, w = iabs((int)cos8(c->phase) - 128) > 64 ? 3 : 1;
        if (w == 3) {
            gfx_rect(x, y, 3, 3, RGB(240, 165, 20), 1);
            gfx_px(x, y, RGB(90, 60, 8)); gfx_px(x + 2, y, RGB(90, 60, 8));
            gfx_px(x, y + 2, RGB(90, 60, 8)); gfx_px(x + 2, y + 2, RGB(90, 60, 8));
            gfx_px(x + 1, y + 1, RGB(255, 240, 140));
        } else {
            gfx_rect(x + 1, y, 1, 3, RGB(200, 140, 20), 1);
        }
    }
    uint32_t v = t < 4000 ? t * t / 170u : 99999u;           /* the counter */
    if (v > 99999u) v = 99999u;
    rgb_t cc = burst ? RGB(255, 215, 60) : RGB(130, 240, 130), oc = ((t / 200) & 1) ? RED : RGB(255, 255, 255);
    const int s = LS;
#if GFX_H >= 23 * LS
    {   /* stacked: the logo, the counter, CASH OUT! (2, 14, 25 on 32 x 32) */
        const int e = GFX_H - 23 * s, top = e * 2 / 9, lc = s + e * 2 / 9, ck = s + e * 3 / 9, x = (GFX_W - 32 * s) / 2 + s;
        cash_logo(x, top, s, 1);
        cash_counter(x, top + 9 * s + lc, s, v, cc);
        if (burst) cash_out(x - s, top + 16 * s + lc + ck, s, oc);
    }
#elif GFX_W >= 66 * LS && GFX_H >= 13 * LS
    {   /* side by side: the logo, then the counter over CASH OUT! */
        const int g = (GFX_H - 12 * s) / 3 > s ? (GFX_H - 12 * s) / 3 : s, cy = (GFX_H - 12 * s - g) / 2;
        const int x = (GFX_W - 66 * s) / 2 + s;
        cash_logo(x, (GFX_H - 9 * s) / 2, s, 1);
        cash_counter(x + 34 * s, cy, s, v, cc);
        if (burst) cash_out(x + 33 * s, cy + 7 * s + g, s, oc);
    }
#else
    {   /* the logo over the counter; CASH OUT! takes the logo's place */
        const int gap = GFX_H >= 17 * s ? 1 : 0, lh = (8 + gap) * s, f = GFX_H - lh - 7 * s, top = f / 3;
        const int x = (GFX_W - 32 * s) / 2 + s;
        if (burst) cash_out(x - s, top + (lh - 5 * s) / 2, s, oc); else cash_logo(x, top, s, gap);
        cash_counter(x, GFX_H - 7 * s - f / 3, s, v, cc);
    }
#endif
}

/* ================================================================================================
   THE FINALS emblem (the rounded three-legged "A", tools/gen_emblem.py) and the name: under it in a
   condensed 5-row font (32 x 32), or on strips with room the emblem at the panel's height and the
   wordmark (THE over FINALS) beside it
   ================================================================================================ */
#define EM_SIDE_FITS(w, h)  (FX_WIDE && GFX_H >= (h) && GFX_W >= (w) + 39 * LS + 2)   /* (the spin's box too) */
#define EM_STACK_FITS(w, h) (GFX_H >= (h) + 5 && GFX_W >= (w) + 2)
#if EM_SIDE_FITS(EMBLEM_HUGE_W, EMBLEM_HUGE_H + 2)
#define EM_SIDE 1
#define EM_W    EMBLEM_HUGE_W
#define EM_H    EMBLEM_HUGE_H
#define EM_ROWS emblem_huge
#elif EM_SIDE_FITS(EMBLEM_BIG_W, EMBLEM_BIG_H)
#define EM_SIDE 1
#define EM_W    EMBLEM_BIG_W
#define EM_H    EMBLEM_BIG_H
#define EM_ROWS emblem_big
#elif EM_SIDE_FITS(EMBLEM_MID_W, EMBLEM_MID_H)
#define EM_SIDE 1
#define EM_W    EMBLEM_MID_W
#define EM_H    EMBLEM_MID_H
#define EM_ROWS emblem_mid
#elif EM_STACK_FITS(EMBLEM_HUGE_W, EMBLEM_HUGE_H)
#define EM_SIDE 0
#define EM_W    EMBLEM_HUGE_W
#define EM_H    EMBLEM_HUGE_H
#define EM_ROWS emblem_huge
#elif EM_STACK_FITS(EMBLEM_BIG_W, EMBLEM_BIG_H)
#define EM_SIDE 0
#define EM_W    EMBLEM_BIG_W
#define EM_H    EMBLEM_BIG_H
#define EM_ROWS emblem_big
#elif EM_STACK_FITS(EMBLEM_MID_W, EMBLEM_MID_H)
#define EM_SIDE 0
#define EM_W    EMBLEM_MID_W
#define EM_H    EMBLEM_MID_H
#define EM_ROWS emblem_mid
#else
#define EM_SIDE 0
#define EM_W    EMBLEM_SMALL_W
#define EM_H    EMBLEM_SMALL_H
#define EM_ROWS emblem_small
#endif
#define EM_WORDS ((EM_W + 31) / 32)

#if EM_SIDE
#define WGAP    (GFX_H >= 14 * LS + 2 ? 2 : 1)               /* rows (x LS) between THE and FINALS */
#define EOX     ((GFX_W - EM_W - 35 * LS) / 2)               /* the emblem, a gap, the wordmark */
#define EOY     ((GFX_H - EM_H) / 2)
#define WX      (EOX + EM_W + 5 * LS)
#define WY      ((GFX_H - (12 + WGAP) * LS) / 2)
#define EM_LETTERS 9
#else
#define EOX     ((GFX_W - EM_W) / 2)                         /* the emblem: x 2..29 on 32 x 32 */
#define EFREE   (GFX_H - EM_H - 5)                           /* rows to spare: 10 */
#define EGAP    (EFREE >= 4 ? EFREE * 2 / 5 : EFREE / 2)     /* between the emblem and the name: 4 */
#define EOY     ((EFREE - EGAP) * 2 / 3)                     /* 4 */
#define TX      ((GFX_W - 32) / 2)                           /* the condensed name, 32 px wide: 0 */
#define TY      (EOY + EM_H + EGAP)                          /* 25 */
#define EM_LETTERS 10
#endif

static int emb(int x, int y)                                 /* 1 inside the emblem */
{
    if ((unsigned)x >= EM_W || (unsigned)y >= EM_H) return 0;
    unsigned b = (unsigned)(EM_W - 1 - x);
    return (int)((EM_ROWS[y * EM_WORDS + EM_WORDS - 1 - (int)(b / 32u)] >> (b % 32u)) & 1u);
}
#define EMB(x, y) emb((x), (y))

static rgb_t mix(rgb_t a, rgb_t b, unsigned f, unsigned n)   /* a -> b, f/n */
{
    unsigned ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    unsigned br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return RGB((ar * (n - f) + br * f) / n, (ag * (n - f) + bg * f) / n, (ab * (n - f) + bb * f) / n);
}

/* chrome like the 3D logo: violet -> lavender -> white -> pink -> violet, drifting slowly */
static rgb_t chrome(int x, int y, uint32_t t)
{
    static const rgb_t STOP[6] = { RGB(70, 45, 175), RGB(150, 140, 255), RGB(235, 230, 255),
                                   RGB(235, 105, 185), RGB(115, 75, 220), RGB(70, 45, 175) };
    unsigned g = (unsigned)(x * 9 + y * 13 + 3200 + (int)(t / 45)) % 320u;
    return mix(STOP[g / 64u], STOP[g / 64u + 1], g % 64u, 64);
}

enum { EM_CHROME, EM_WHITE };

/* the emblem with its top-left at (EOX, oy); glow 0..255 = blue neon around it */
static void draw_emblem(int oy, int style, uint32_t t, uint8_t level, uint8_t glow)
{
    for (int y = -2; y < EM_H + 2; y++)
        for (int x = -2; x < EM_W + 2; x++) {
            if (!EMB(x, y)) {
                if (!glow) continue;
                int near1 = 0, near2 = 0;
                for (int dy = -2; dy <= 2 && !near1; dy++)          /* (near1 decides: no need to look on) */
                    for (int dx = -2; dx <= 2 && !near1; dx++)
                        if (EMB(x + dx, y + dy)) { if (dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) near1 = 1; else near2 = 1; }
                if (near1)      gfx_px_add(EOX + x, oy + y, gfx_scale(RGB(40, 80, 255), glow));
                else if (near2) gfx_px_add(EOX + x, oy + y, gfx_scale(RGB(8, 16, 80), glow));
                continue;
            }
            rgb_t c = style == EM_WHITE ? RGB(240, 240, 250) : chrome(x, y, t);
            if (style == EM_CHROME && (!EMB(x - 1, y) || !EMB(x, y - 1))) c = mix(c, RGB(210, 220, 255), 3, 5);   /* rim light */
            gfx_px(EOX + x, oy + y, gfx_scale(c, level));
        }
}

#if !EM_SIDE
/* "THE FINALS" in a condensed 5-row font, 32 px wide (the logo's tall narrow lettering) */
typedef struct { uint8_t w; const char *rows[5]; } glyph5_t;
static const glyph5_t COND[10] = {
    { 3, { "###", ".#.", ".#.", ".#.", ".#." } },  /* T */
    { 3, { "#.#", "#.#", "###", "#.#", "#.#" } },  /* H */
    { 2, { "##", "#.", "##", "#.", "##" } },       /* E */
    { 1, { ".", ".", ".", ".", "." } },            /* space */
    { 2, { "##", "#.", "##", "#.", "#." } },       /* F */
    { 1, { "#", "#", "#", "#", "#" } },            /* I */
    { 3, { "##.", "#.#", "#.#", "#.#", "#.#" } },  /* N */
    { 3, { ".#.", "#.#", "###", "#.#", "#.#" } },  /* A */
    { 2, { "#.", "#.", "#.", "#.", "##" } },       /* L */
    { 3, { ".##", "#..", ".#.", "..#", "##." } },  /* S */
};
#endif

/* the name in colour c, dx px to the side (colour fringes): its first n letters (typing in) */
static void em_name(int dx, rgb_t c, unsigned n)
{
#if EM_SIDE
    for (unsigned i = 0; i < n && i < 3; i++) {
        char s[2] = { "THE"[i], 0 };
        tiny_s(WX + 10 * LS + 4 * LS * (int)i + dx, WY, s, LS, c);
    }
    for (unsigned i = 3; i < n && i < 9; i++) draw_letter((int)i - 3, WX + fin_x((int)i - 3) * LS + dx, WY + (5 + WGAP) * LS, LS, c);
#else
    int x = TX + dx;
    for (unsigned i = 0; i < n && i < 10; i++) {
        for (int r = 0; r < 5; r++)
            for (int k = 0; k < COND[i].w; k++)
                if (COND[i].rows[r][k] == '#') gfx_px(x + k, TY + r, c);
        x += COND[i].w + 1;
    }
#endif
}

static void starry_bg(uint32_t t)                            /* a glow behind the emblem: (16, 14) */
{
    const int gx = EOX + EM_W / 2, gy = EOY + EM_H * 10 / 17;
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int v = 14 - iabs(y - gy) / 2 - iabs(x - gx) / 3;
            rgb_t c = RGB(3, 4, 10 + (v > 0 ? v : 0));
            unsigned h = (unsigned)(x * 73 + y * 151) * 2654435761u;
            if ((h >> 26) == 0) c = gfx_scale(RGB(170, 170, 230), (uint8_t)(sin8[(uint8_t)(t / 9 + (h >> 8))] / 2));
            gfx_px(x, y, c);
        }
}

static void sheen(int oy, uint32_t t, uint32_t period)      /* white band sliding over the emblem */
{
    int p = (int)(t % period);
    if (p >= 900) return;
    int pos = -12 + p * (EM_W + EM_H + 11) / 900;
    for (int y = 0; y < EM_H; y++)
        for (int x = 0; x < EM_W; x++) {
            int b = x + y - pos;
            if (EMB(x, y) && b >= 0 && b < 3) gfx_px(EOX + x, oy + y, b == 1 ? RGB(255, 255, 255) : RGB(225, 225, 255));
        }
}

static void flare(int x, int y, uint8_t v)                   /* 4-point star */
{
    rgb_t c = gfx_scale(RGB(255, 255, 255), v), d = gfx_scale(RGB(140, 160, 255), v);
    gfx_px(x, y, c);
    gfx_px_add(x - 1, y, d); gfx_px_add(x + 1, y, d); gfx_px_add(x, y - 1, d); gfx_px_add(x, y + 1, d);
    gfx_px_add(x - 2, y, gfx_scale(d, 110)); gfx_px_add(x + 2, y, gfx_scale(d, 110));
}

void fin_em_init(void) { X.em.started = 0; }

static uint32_t em_time(uint32_t now)
{
    if (!X.em.started) { X.em.started = 1; X.em.t0 = now; }
    return now - X.em.t0;
}

/* ---- 5. chrome: the 3D logo on a starfield - chrome drift, sheen, neon glow, flares ---------- */
void fin_chrome_frame(uint32_t now)
{
    uint32_t t = em_time(now);
    starry_bg(t);
    uint8_t glow = (uint8_t)(150 + (sin8[(uint8_t)(t / 9)] * 105) / 255);
    draw_emblem(EOY, EM_CHROME, t, 255, glow);
    sheen(EOY, t, 3500);
    em_name(0, RGB(215, 215, 235), EM_LETTERS);
    uint32_t f = t % 5200u;                                  /* at the apex, then low on the right leg */
    if (f < 500) flare(EOX + EM_W / 2, EOY, (uint8_t)(f < 250 ? f : 500 - f));
    else if (f >= 2600 && f < 3000) flare(EOX + EM_W * 25 / 28, EOY + EM_H * 15 / 17, (uint8_t)(f < 2800 ? (f - 2600) : 3000 - f));
}

/* ---- 6. CRT ident: power on, white logo with red/blue fringes, scanlines, roll, power off ---- */
static void crt_logo(uint8_t level)
{
    const int oy = EOY > 0 ? EOY - 1 : 0;
    for (int y = 0; y < EM_H; y++)                           /* colour fringes first, white core on top */
        for (int x = 0; x < EM_W; x++)
            if (EMB(x, y)) { gfx_px_add(EOX + x - 1, oy + y, gfx_scale(RGB(140, 0, 30), level));
                             gfx_px_add(EOX + x + 1, oy + y, gfx_scale(RGB(0, 40, 170), level)); }
    em_name(-1, gfx_scale(RGB(140, 0, 30), level), EM_LETTERS);
    em_name(1, gfx_scale(RGB(0, 40, 170), level), EM_LETTERS);
    draw_emblem(oy, EM_WHITE, 0, level, 0);
    em_name(0, gfx_scale(RGB(240, 240, 250), level), EM_LETTERS);
}

void fin_crt_frame(uint32_t now)
{
    uint32_t t = em_time(now) % 8000u;
    gfx_fill(0);
    if (t < 450) {                                           /* power on: a line, then the picture opens */
        if (t < 200) { int w = (int)t * FX_CX / 200; gfx_rect(FX_CX - w, FX_CY - 1, 2 * w, 2, RGB(255, 255, 255), 1); }
        else {
            crt_logo(255);
            int k = 1 + (int)(t - 200) * (FX_CY - 1) / 250;
            for (int y = 0; y < GFX_H; y++) if (y < FX_CY - k || y >= FX_CY + k) gfx_rect(0, y, GFX_W, 1, 0, 1);
            gfx_rect(0, FX_CY - 1, GFX_W, 2, RGB(200, 200, 220), 1);
        }
        return;
    }
    if (t >= 7500) {                                         /* power off: collapse to a line, then a dot */
        if (t < 7750) { int w = GFX_W - (int)(t - 7500) * (GFX_W - 2) / 250; gfx_rect(FX_CX - w / 2, FX_CY - 1, w, 2, RGB(255, 255, 255), 1); }
        else {
            uint8_t v = (uint8_t)(255 - (t - 7750) * 255 / 250);
            gfx_px(FX_CX - 1, FX_CY - 1, gfx_scale(RGB(255, 255, 255), v)); gfx_px(FX_CX, FX_CY, gfx_scale(RGB(160, 160, 255), v));
        }
        return;
    }
    uint8_t flick = (uint8_t)(215 + gfx_rnd(41));
    crt_logo(flick);
    fb_t *f = gfx_fb();
    int roll = (int)((t / 22) % (uint32_t)(GFX_H + 16));
    uint32_t j = t % 1700u;
    for (int y = 0; y < GFX_H; y++) {
        int d = iabs(y - roll);
        unsigned k = (y & 1) ? 150 : 256;                    /* scanlines */
        if (d < 3) k += (unsigned)(3 - d) * 30;              /* rolling bright bar */
        for (int x = 0; x < GFX_W; x++)
            for (int c = 0; c < 3; c++) { unsigned v = (*f)[y][x][c] * k / 256u; (*f)[y][x][c] = (uint8_t)(v > 255 ? 255 : v); }
        if (j < 120 && y >= FX_SY(8) && y < FX_SY(13)) {     /* tracking error: a band slips sideways */
            for (int x = GFX_W - 1; x >= 2; x--) for (int c = 0; c < 3; c++) (*f)[y][x][c] = (*f)[y][x - 2][c];
            gfx_rect(0, y, 2, 1, 0, 1);
        }
    }
    if (t >= 6900) glitch(t, 7);
}

/* ---- 7. neon: the outline is traced, the emblem fills up, flash, the text types in ---------- */
static int emb_edge(int x, int y) { return EMB(x, y) && (!EMB(x - 1, y) || !EMB(x + 1, y) || !EMB(x, y - 1) || !EMB(x, y + 1)); }

/* the trace goes round (ACX, ACY), the panel's centre on 32 x 32: the angle table looked up that far off
   (as far as the table reaches) */
#define ACX_    (EOX + EM_W / 2)
#define ACY_    (EOY + EM_H * 12 / 17)
#define ACX     (ACX_ < FX_CX - (GFX_W - EOX - EM_W) ? FX_CX - (GFX_W - EOX - EM_W) : ACX_ > FX_CX + EOX ? FX_CX + EOX : ACX_)
#define ACY     (ACY_ < FX_CY - (GFX_H - EOY - EM_H) ? FX_CY - (GFX_H - EOY - EM_H) : ACY_ > FX_CY + EOY ? FX_CY + EOY : ACY_)

void fin_neon_frame(uint32_t now)
{
    uint32_t t = em_time(now) % 7200u;
    const int oy = EOY;
    gfx_fill(RGB(2, 2, 8));
    uint8_t level = t < 6400 ? 255 : (uint8_t)((7200 - t) * 255 / 800);
    unsigned prog = t < 2000 ? t * 256u / 2000u : 256u;      /* outline drawn clockwise from bottom left */
    int fill = t < 2000 ? EM_H : t < 3400 ? EM_H - (int)(t - 2000) * EM_H / 1400 : 0;
    for (int y = 0; y < EM_H; y++)
        for (int x = 0; x < EM_W; x++) {
            if (!EMB(x, y)) continue;
            int sx = EOX + x, sy = oy + y;
            unsigned key = (uint8_t)(ang_tab[sy + FX_CY - ACY][sx + FX_CX - ACX] - 96);
            if (emb_edge(x, y)) {
                if (key < prog) {
                    rgb_t c = (prog < 256 && key + 8 > prog) ? RGB(255, 255, 255) : RGB(60, 210, 255);
                    gfx_px(sx, sy, gfx_scale(c, level));
                    gfx_px_add(sx, sy - 1, gfx_scale(RGB(10, 40, 90), level));
                }
            } else if (y >= fill) {
                rgb_t c = chrome(x, y, t);
                if (t >= 3400 && t < 3700) c = mix(RGB(255, 255, 255), c, t - 3400, 300);   /* flash */
                gfx_px(sx, sy, gfx_scale(c, level));
            }
        }
    if (t >= 3700) {
        unsigned shown = t >= 4500 ? (unsigned)EM_LETTERS : (t - 3700) * (unsigned)EM_LETTERS / 800u;  /* type in */
        em_name(0, gfx_scale(RGB(60, 210, 255), level), shown);
        if (gfx_rnd(3) == 0) {
            int x2 = (int)gfx_rnd(EM_W), y2 = (int)gfx_rnd(EM_H);
            if (emb_edge(x2, y2)) flare(EOX + x2, oy + y2, level);
        }
    }
}

/* ---- 8. shatter: the emblem breaks into pieces that fly off, then fly back together --------- */
static void shatter_draw(int oy, uint32_t tau, uint32_t t)  /* tau = ms since the break */
{
    int i = 0;
    for (int y = 0; y < EM_H; y++)
        for (int x = 0; x < EM_W; x++) {
            if (!EMB(x, y)) continue;
            uint32_t h = (uint32_t)(++i) * 2654435761u;
            int vx = (int)((h >> 8) & 255u) - 128 + (x - EM_W / 2) * 10, vy = -40 - (int)((h >> 16) & 127u) + (y - EM_H * 8 / 17) * 8;
            int dx = vx * (int)tau / 4000, dy = vy * (int)tau / 4000 + 35 * (int)(tau * tau / 1000u) / 1000;
            rgb_t c = chrome(x, y, t);
            if (tau) c = gfx_scale(c, (uint8_t)(tau > 1500 ? 90 : 255 - tau * 110 / 1500));
            gfx_px(EOX + x + dx, oy + y + dy, c);
        }
}

void fin_shatter_frame(uint32_t now)
{
    uint32_t t = em_time(now) % 6800u;
#if EM_SIDE
    const int oy = EOY;
#else
    const int oy = (GFX_H - EM_H) / 2;                       /* the emblem alone, in the middle: 7 */
#endif
    starry_bg(t);
#if EM_SIDE
    em_name(0, RGB(215, 215, 235), EM_LETTERS);              /* the name stays */
#endif
    if (t < 1200) { draw_emblem(oy, EM_CHROME, t, 255, 200); sheen(oy, t, 1200); return; }
    if (t < 1450) {                                          /* cracks + shake */
        int s = ((t / 40) & 1) ? 1 : -1;
        draw_emblem(oy + s, EM_CHROME, t, 255, 200);
        for (int k = 0; k < 4; k++) {
            int x = EOX + EM_W / 2, y = oy + EM_H * 8 / 17;
            uint8_t a = (uint8_t)(k * 64 + 20);
            for (int n = 0; n < 9 * EM_H / 17; n++) {
                x += ((int)cos8((uint8_t)(a + (n & 1 ? 20 : -20))) - 128) / 70;
                y += ((int)sin8[(uint8_t)(a + (n & 1 ? 20 : -20))] - 128) / 70;
                gfx_px(x, y + s, RGB(255, 255, 255));
            }
        }
        return;
    }
    if (t < 3050) { shatter_draw(oy, t - 1450, t); return; }             /* fly apart */
    if (t < 3350) return;                                                 /* gone */
    if (t < 4750) { shatter_draw(oy, (4750 - t) * 1600 / 1400, t); return; }   /* fly back */
    draw_emblem(oy, EM_CHROME, t, 255, 230);
    if (t < 4950) {                                                       /* snap flash */
        for (int y = 0; y < EM_H; y++)
            for (int x = 0; x < EM_W; x++)
                if (EMB(x, y)) gfx_px_add(EOX + x, oy + y, gfx_scale(RGB(200, 200, 200), (uint8_t)((4950 - t) * 255 / 200)));
    }
    sheen(oy, t - 4950, 1700);
}

/* ---- 4. spin: the logo turns around its vertical axis, front chrome, back white-on-red ------- */
/* the box that turns: the emblem and its name (the whole 32 x 32 panel), rows SPY0..SPY1-1 for the card */
#if EM_SIDE
#define SPX     (EOX - 2 * LS)
#define SPW     (EM_W + 39 * LS)
#define SPTOP   (EOY < WY ? EOY : WY)
#define SPBOT   (EOY + EM_H > WY + (12 + WGAP) * LS ? EOY + EM_H : WY + (12 + WGAP) * LS)
#define SPY0    (SPTOP > 1 ? SPTOP - 1 : 0)
#define SPY1    (SPBOT + 1 < GFX_H ? SPBOT + 1 : GFX_H)
#else
#define SPX_    (TX < EOX ? TX : EOX)
#define SPX     (SPX_ > 0 ? SPX_ : 0)                        /* 0 */
#define SPW_    (EM_W > 32 ? EM_W : 32)
#define SPW     (SPX + SPW_ < GFX_W ? SPW_ : GFX_W - SPX)    /* 32 */
#define SPY0    (EOY > 2 ? EOY - 2 : 0)                      /* 2 */
#define SPY1    (TY + 6 < GFX_H ? TY + 6 : GFX_H)           /* 31 */
#endif

void fin_spin_init(void) { X.spin.started = 0; }

void fin_spin_frame(uint32_t now)
{
    uint32_t t = em_time(now) % 5000u;
    unsigned a;                                              /* 0 = front, 128 = back (in 1/256 turns) */
    if (t < 1500)      a = 0;
    else if (t < 2500) { unsigned p = (t - 1500) * 256u / 1000u; a = (p * p * (768u - 2u * p)) >> 17; }   /* 0..128 eased */
    else if (t < 4000) a = 128;
    else               { unsigned p = (t - 4000) * 256u / 1000u; a = 128 + ((p * p * (768u - 2u * p)) >> 17); }
    int c = (int)cos8((uint8_t)a) - 128;                     /* -127..127 */
    int back = c < 0, cc = iabs(c);
    uint8_t light = (uint8_t)(110 + cc * 145 / 127);

    gfx_fill(0);
    if (cc < 6) { gfx_rect(SPX + SPW / 2 - 1, SPY0 + 3, 2, SPY1 - SPY0 - 7, RGB(120, 120, 130), 1); return; }   /* edge-on */
    draw_emblem(EOY, EM_CHROME, 0, 255, 0);                  /* the logo, standing still, then squeezed */
    em_name(0, RGB(225, 225, 240), EM_LETTERS);
    fb_t *f = gfx_fb();
    for (int y = 0; y < GFX_H; y++) {
        for (int x = SPX; x < SPX + SPW; x++) for (int k = 0; k < 3; k++) X.spin.row[x][k] = (*f)[y][x][k];
        for (int x = SPX; x < SPX + SPW; x++) {
            int num = (SPW - 1) * cc + (2 * (x - SPX) - (SPW - 1)) * 127;
            rgb_t col = 0;
            if (num >= 0 && num / (2 * cc) <= SPW - 1) {
                const uint8_t *p = X.spin.row[SPX + num / (2 * cc)];
                int lit = p[0] | p[1] | p[2];
                if (!back) col = RGB(p[0], p[1], p[2]);
                else if (y >= SPY0 && y < SPY1) col = lit ? WHITE : RGB(150, 18, 40);
            }
            gfx_px(x, y, col ? gfx_scale(col, light) : 0);
        }
    }
    if ((t < 1500 || (t >= 2500 && t < 4000)) && gfx_rnd(3) == 0) {   /* glints while it rests */
        int x = SPX + (int)gfx_rnd(SPW), y = EOY + EM_H * 10 / 17 + (int)gfx_rnd(EM_H * 7 / 17);
        if (gfx_get(x, y)) gfx_px(x, y, RGB(255, 255, 255));
    }
}
