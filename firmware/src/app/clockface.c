/* Time keeping (synced over BLE, runs on the 1 ms tick) and clock faces. */
#include "clockface.h"
#include "clockface2.h"
#include "clockface3.h"
#include "gfx.h"
#include "tables.h"
#include "effects.h"
#include "fx_util.h"

_Static_assert(CLOCK3_FIRST == 10 + CLOCK2_STYLES && CLOCK_STYLES == CLOCK3_FIRST + CLOCK3_STYLES,
               "clockface.h, clockface2.h and clockface3.h disagree on the number of faces");

static uint32_t base_sec = 12u * 3600u, base_ms;   /* unsynced clocks start at 12:00:00 */
static uint8_t  synced;
static uint16_t d_year = 2026;
static uint8_t  d_mon = 1, d_day = 1, d_dow = 4;

static const char *const DOW[7]  = { "MON","TUE","WED","THU","FRI","SAT","SUN" };

static unsigned mdays(unsigned y, unsigned m)
{
    static const uint8_t D[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    return (m == 2 && (y % 4u) == 0) ? 29u : D[m - 1];
}

void clock_set_time(uint8_t h, uint8_t m, uint8_t s, uint32_t now_ms)
{
    if (h > 23 || m > 59 || s > 59) return;
    base_sec = h * 3600u + m * 60u + s;
    base_ms = now_ms;
    synced = 1;
}

void clock_set_date(uint8_t yy, uint8_t mon, uint8_t day, uint8_t dow)
{
    if (mon < 1 || mon > 12 || day < 1 || day > 31) return;
    d_year = (uint16_t)(2000u + yy); d_mon = mon; d_day = day;
    if (dow >= 1 && dow <= 7) d_dow = dow;
}

void clock_now(uint32_t now_ms, clock_tm_t *tm)
{
    uint32_t total = base_sec + (now_ms - base_ms) / 1000u;
    uint32_t days = total / 86400u, sod = total % 86400u;
    tm->h = (uint8_t)(sod / 3600u); tm->m = (uint8_t)((sod / 60u) % 60u); tm->s = (uint8_t)(sod % 60u);
    unsigned y = d_year, mo = d_mon, d = d_day, w = d_dow;
    while (days--) {
        if (++d > mdays(y, mo)) { d = 1; if (++mo > 12) { mo = 1; y++; } }
        if (++w > 7) w = 1;
    }
    tm->year = (uint16_t)y; tm->mon = (uint8_t)mo; tm->day = (uint8_t)d; tm->dow = (uint8_t)w;
    tm->synced = synced;
}

static void two_digits(char *b, unsigned v) { b[0] = (char)('0' + v / 10u % 10u); b[1] = (char)('0' + v % 10u); b[2] = 0; }

static int lerp(int a, int b, int num, int den) { return a + (b - a) * num / den; }

static rgb_t lerp_rgb(rgb_t a, rgb_t b, int num, int den)
{
    return RGB(lerp((int)(a >> 16) & 255, (int)(b >> 16) & 255, num, den),
               lerp((int)(a >> 8) & 255, (int)(b >> 8) & 255, num, den),
               lerp((int)a & 255, (int)b & 255, num, den));
}

#define FLIP_MS  360

#if !FX_WIDE
/* ==== square panels: the faces as drawn for 32 x 32 ============================================= */
static void hand(int len, uint8_t ang, rgb_t c)
{
    int x = 15 + ((int)sin8[ang] - 128) * len / 127;
    int y = 15 - ((int)cos8(ang) - 128) * len / 127;
    gfx_line(15, 15, x, y, c);
}

static void digits_hhmm(int y, int w, int h, int th, int hh, int mm, uint32_t t, int colon, int white)
{
    static const int X[4] = { 1, 8, 18, 25 };
    int d[4] = { hh / 10, hh % 10, mm / 10, mm % 10 };
    for (int i = 0; i < 4; i++)
        gfx_7seg(X[i], y, w, h, th, d[i], white ? RGB(255, 255, 255) : gfx_hsv((uint8_t)(t / 40 + i * 20), 230, 255));
    if (colon) { gfx_rect(15, y + 2, 2, 2, RGB(230, 230, 230), 1); gfx_rect(15, y + h - 4, 2, 2, RGB(230, 230, 230), 1); }
}

/* ---- 5: flip cards ------------------------------------------------------------------------- */
#define CARD_Y   5                     /* card rows 5..25, hinge on row 15 */
static struct { int8_t shown[2], prev[2]; uint32_t t0[2]; } flip = { { -1, -1 }, { -1, -1 }, { 0, 0 } };

static void card_part(int cx, int v, int ya, int yb, uint8_t shade)   /* card + digits, rows [ya, yb) only */
{
    if (yb <= ya) return;
    gfx_clip(cx, ya, cx + 15, yb);
    gfx_rect(cx, CARD_Y, 15, 21, gfx_scale(RGB(34, 34, 40), shade), 1);
    rgb_t ink = gfx_scale(RGB(240, 236, 220), shade);
    gfx_7seg(cx + 1, CARD_Y + 3, 5, 15, 2, v / 10, ink);
    gfx_7seg(cx + 9, CARD_Y + 3, 5, 15, 2, v % 10, ink);
    gfx_noclip();
}

static void flip_card(int i, int cx, int v, uint32_t now)
{
    if (flip.shown[i] < 0) flip.shown[i] = flip.prev[i] = (int8_t)v;
    if (v != flip.shown[i]) { flip.prev[i] = flip.shown[i]; flip.shown[i] = (int8_t)v; flip.t0[i] = now; }
    uint32_t p = now - flip.t0[i];
    int nv = flip.shown[i], ov = flip.prev[i];
    if (p >= FLIP_MS || ov == nv) {
        card_part(cx, nv, CARD_Y, CARD_Y + 10, 255);
        card_part(cx, nv, CARD_Y + 11, CARD_Y + 21, 255);
    } else if (p < FLIP_MS / 2) {                    /* old top half folds down onto the hinge */
        int k = (int)p * 10 / (FLIP_MS / 2);
        card_part(cx, nv, CARD_Y, CARD_Y + 10, 170);
        card_part(cx, ov, CARD_Y + k, CARD_Y + 10, (uint8_t)(255 - k * 10));
        card_part(cx, ov, CARD_Y + 11, CARD_Y + 21, 255);
    } else {                                         /* new bottom half unfolds from the hinge */
        int k = ((int)p - FLIP_MS / 2) * 10 / (FLIP_MS / 2);
        card_part(cx, nv, CARD_Y, CARD_Y + 10, 255);
        card_part(cx, ov, CARD_Y + 11, CARD_Y + 21, 170);
        card_part(cx, nv, CARD_Y + 11, CARD_Y + 12 + k, (uint8_t)(150 + k * 10));
    }
    gfx_px(cx, CARD_Y, 0); gfx_px(cx + 14, CARD_Y, 0); gfx_px(cx, CARD_Y + 20, 0); gfx_px(cx + 14, CARD_Y + 20, 0);
    gfx_rect(cx, CARD_Y + 10, 15, 1, RGB(4, 4, 6), 1);                       /* hinge */
}

static void draw_flip(int hh, const clock_tm_t *tm, uint32_t now, int colon, int show_date)
{
    gfx_fill(0);
    flip_card(0, 0, hh, now);
    flip_card(1, 17, tm->m, now);
    rgb_t dot = colon ? RGB(200, 200, 190) : RGB(60, 60, 60);
    gfx_px(15, 11, dot); gfx_px(16, 11, dot); gfx_px(15, 19, dot); gfx_px(16, 19, dot);
    if (show_date) {
        char b[8] = { 0 };
        const char *dw = DOW[tm->dow - 1];
        b[0] = dw[0]; b[1] = dw[1]; b[2] = dw[2]; b[3] = ' ';
        two_digits(b + 4, tm->day);
        gfx_tiny_text((32 - gfx_tiny_width(b)) / 2, 27, b, RGB(150, 150, 160));
    } else {
        gfx_rect(1, 28, (tm->s * 30 + 30) / 60, 1, RGB(90, 90, 100), 1);
    }
}

/* ---- 6: nixie tubes ------------------------------------------------------------------------ */
static void nixie_tube(int x, int digit, uint32_t now, int i)
{
    gfx_rect(x, 3, 7, 26, RGB(18, 26, 34), 0);                                /* glass */
    gfx_px(x, 3, 0); gfx_px(x + 6, 3, 0);
    gfx_rect(x + 2, 2, 3, 1, RGB(40, 44, 50), 1);                             /* tip */
    for (int yy = 6; yy < 26; yy += 3) gfx_rect(x + 1, yy, 5, 1, RGB(6, 7, 8), 1);   /* mesh */
    gfx_7seg(x + 1, 7, 5, 17, 1, 8, RGB(26, 9, 2));                           /* unlit cathodes */
    gfx_7seg(x, 6, 7, 19, 3, digit, RGB(55, 18, 2));                          /* glow */
    uint8_t flick = (uint8_t)(225 + ((sin8[(uint8_t)(now / 3 + i * 71)] * sin8[(uint8_t)(now / 7 + i * 29)]) >> 11));
    gfx_7seg(x + 1, 7, 5, 17, 1, digit, gfx_scale(RGB(255, 125, 30), flick));
    gfx_rect(x, 29, 7, 2, RGB(30, 30, 34), 1);                                /* socket */
}

static void draw_nixie(int hh, const clock_tm_t *tm, uint32_t now, int colon)
{
    gfx_fill(0);
    nixie_tube(0, hh / 10, now, 0);
    nixie_tube(8, hh % 10, now, 1);
    nixie_tube(17, tm->m / 10, now, 2);
    nixie_tube(25, tm->m % 10, now, 3);
    rgb_t c = colon ? RGB(255, 110, 25) : RGB(40, 14, 3);
    gfx_px(15, 12, c); gfx_px(16, 12, c); gfx_px(15, 20, c); gfx_px(16, 20, c);
}

/* ---- 7: rings (hours outside, minutes, seconds inside) ------------------------------------- */
static void draw_rings(int hh, const clock_tm_t *tm, uint32_t now)
{
    uint32_t ms = (now - base_ms) % 1000u;
    unsigned fh = ((tm->h % 12u) * 60u + tm->m) * 256u / 720u;
    unsigned fm = (tm->m * 60u + tm->s) * 256u / 3600u;
    unsigned fs = (tm->s * 1000u + ms) * 256u / 60000u;
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            unsigned d = dist_tab[y][x], a = (uint8_t)(ang_tab[y][x] + 64);        /* 0 = 12 o'clock, clockwise */
            rgb_t c = 0;
            if (d >= 100 && d < 124)     c = a < fh ? gfx_hsv((uint8_t)(0 + a / 16), 230, (uint8_t)(120 + a * 135 / (fh + 1))) : RGB(28, 5, 6);
            else if (d >= 76 && d < 96)  c = a < fm ? gfx_hsv((uint8_t)(80 + a / 16), 230, (uint8_t)(120 + a * 135 / (fm + 1))) : RGB(4, 22, 8);
            else if (d >= 52 && d < 72)  c = a < fs ? gfx_hsv((uint8_t)(150 + a / 16), 220, (uint8_t)(110 + a * 145 / (fs + 1))) : RGB(4, 8, 26);
            gfx_px(x, y, c);
        }
    char b[3];
    two_digits(b, (unsigned)hh); gfx_tiny_text(13, 10, b, RGB(255, 200, 180));
    two_digits(b, tm->m);        gfx_tiny_text(13, 17, b, RGB(190, 255, 200));
}
#endif /* !FX_WIDE */

/* ---- 8: day/night sky - sun and moon move with the time ----------------------------------- */
static const struct { uint16_t min; rgb_t top, low; } SKY[] = {
    {    0, RGB(2, 3, 14),    RGB(6, 8, 28)    },
    {  300, RGB(3, 4, 18),    RGB(14, 10, 40)  },
    {  360, RGB(40, 40, 110), RGB(235, 105, 40) },
    {  450, RGB(60, 120, 220), RGB(165, 195, 235) },
    {  720, RGB(40, 110, 240), RGB(140, 200, 255) },
    { 1020, RGB(50, 110, 220), RGB(175, 180, 220) },
    { 1110, RGB(60, 40, 120), RGB(245, 95, 40)  },
    { 1200, RGB(10, 10, 45),  RGB(40, 20, 60)  },
    { 1320, RGB(2, 3, 14),    RGB(6, 8, 28)    },
    { 1440, RGB(2, 3, 14),    RGB(6, 8, 28)    },
};

#if !FX_WIDE
static void draw_sky(int hh, const clock_tm_t *tm, uint32_t now)
{
    int mod = tm->h * 60 + tm->m;
    unsigned k = 0;
    while (k + 2 < sizeof SKY / sizeof SKY[0] && SKY[k + 1].min <= mod) k++;
    int span = SKY[k + 1].min - SKY[k].min, pos = mod - SKY[k].min;
    rgb_t top = lerp_rgb(SKY[k].top, SKY[k + 1].top, pos, span);
    rgb_t low = lerp_rgb(SKY[k].low, SKY[k + 1].low, pos, span);
    for (int y = 0; y < 32; y++) gfx_rect(0, y, 32, 1, lerp_rgb(top, low, y > 25 ? 25 : y, 25), 1);

    unsigned light = ((top >> 16) & 255) + ((top >> 8) & 255) + (top & 255);
    if (light < 90) {                                                          /* stars */
        for (unsigned i = 0; i < 22; i++) {
            unsigned hsh = i * 2654435761u;
            int sx = (int)(hsh >> 27), sy = (int)((hsh >> 22) & 31) % 20;
            uint8_t tw = sin8[(uint8_t)(now / 9 + i * 37)];
            gfx_px_add(sx, sy, gfx_scale(RGB(200, 200, 230), (uint8_t)((90 - light) * tw / 90)));
        }
    }
    if (mod >= 360 && mod < 1110) {                                            /* sun, 6:00 - 18:30 */
        int f = (mod - 360) * 256 / 750;
        int sx = 3 + f * 26 / 256, sy = 25 - ((int)sin8[(uint8_t)(f / 2)] - 128) * 15 / 127;
        for (int dy = -4; dy <= 4; dy++)                                       /* halo */
            for (int dx = -4; dx <= 4; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 > 4 && d2 <= 18) gfx_px_add(sx + dx, sy + dy, RGB(70 - d2 * 3, 55 - d2 * 3, 20 - d2));
            }
        gfx_circle(sx, sy, 2, RGB(255, 225, 100), 1);
    } else {                                                                   /* moon, 18:30 - 6:00 */
        int f = ((mod - 1110 + 1440) % 1440) * 256 / 690;
        if (f > 255) f = 255;
        int sx = 3 + f * 26 / 256, sy = 25 - ((int)sin8[(uint8_t)(f / 2)] - 128) * 15 / 127;
        gfx_circle(sx, sy, 2, RGB(215, 215, 235), 1);
        gfx_circle(sx + 1, sy - 1, 1, lerp_rgb(top, low, sy < 0 ? 0 : sy, 25), 1);   /* crescent */
    }
    unsigned day = light > 300 ? 255 : 40 + light * 215 / 300;
    for (int x = 0; x < 32; x++) {                                             /* hills */
        int hy = 26 + ((int)sin8[(uint8_t)(x * 9)] - 128) * 2 / 127 + ((int)sin8[(uint8_t)(x * 23 + 40)] - 128) / 127;
        for (int y = hy; y < 32; y++) gfx_px(x, y, gfx_scale(RGB(20, 90, 30), (uint8_t)(day * (32 - y + 4) / 12 > 255 ? 255 : day * (32 - y + 4) / 12)));
    }
    char b[6];
    two_digits(b, (unsigned)hh); b[2] = ':'; two_digits(b + 3, tm->m);
    int tx = (32 - gfx_tiny_width(b)) / 2;
    gfx_tiny_text(tx + 1, 2, b, RGB(0, 0, 0));
    gfx_tiny_text(tx, 1, b, RGB(255, 255, 255));
}

/* ---- 9: pong clock - the hour player misses when the minute changes ------------------------ */
static struct { int16_t bx, by, vx, vy, lp, rp; int8_t miss; uint8_t last_h, last_m, init; } pc;

static void pong_serve(int dir)
{
    pc.bx = 16 << 4; pc.by = (int16_t)((10 + gfx_rnd(18)) << 4);
    pc.vx = (int16_t)(dir * (9 + (int)gfx_rnd(4)));
    pc.vy = (int16_t)((int)gfx_rnd(13) - 6);
    if (!pc.vy) pc.vy = 3;
    pc.miss = 0;
}

static void paddle_follow(int16_t *p, int target, int away)
{
    int want = away ? (target < (19 << 4) ? 29 << 4 : 9 << 4) : target;
    if (*p < want - 6) *p = (int16_t)(*p + 7); else if (*p > want + 6) *p = (int16_t)(*p - 7);
    if (*p < (9 << 4)) *p = 9 << 4;
    if (*p > (29 << 4)) *p = 29 << 4;
}

static void draw_pong(int hh, const clock_tm_t *tm)
{
    if (!pc.init) { pc.init = 1; pc.lp = pc.rp = 19 << 4; pc.last_h = tm->h; pc.last_m = tm->m; pong_serve(1); }
    if (tm->m != pc.last_m) { pc.last_m = tm->m; pc.miss = (tm->h != pc.last_h) ? 2 : 1; pc.last_h = tm->h; }
    pc.bx = (int16_t)(pc.bx + pc.vx); pc.by = (int16_t)(pc.by + pc.vy);
    if (pc.by < (7 << 4)) { pc.by = 7 << 4; pc.vy = (int16_t)-pc.vy; }
    if (pc.by > (31 << 4)) { pc.by = 31 << 4; pc.vy = (int16_t)-pc.vy; }
    paddle_follow(&pc.lp, pc.vx < 0 ? pc.by : 19 << 4, pc.miss == 1 && pc.vx < 0);
    paddle_follow(&pc.rp, pc.vx > 0 ? pc.by : 19 << 4, pc.miss == 2 && pc.vx > 0);
    int bx = pc.bx >> 4, by = pc.by >> 4;
    if (bx <= 2 && pc.vx < 0 && !(pc.miss == 1) && by >= (pc.lp >> 4) - 3 && by <= (pc.lp >> 4) + 3) {
        pc.vx = (int16_t)-pc.vx; pc.vy = (int16_t)(pc.vy + (by - (pc.lp >> 4)) * 2);
    }
    if (bx >= 29 && pc.vx > 0 && !(pc.miss == 2) && by >= (pc.rp >> 4) - 3 && by <= (pc.rp >> 4) + 3) {
        pc.vx = (int16_t)-pc.vx; pc.vy = (int16_t)(pc.vy + (by - (pc.rp >> 4)) * 2);
    }
    if (pc.vy > 12) pc.vy = 12;
    if (pc.vy < -12) pc.vy = -12;
    if (bx < -2) pong_serve(1);
    if (bx > 33) pong_serve(-1);

    gfx_fill(0);
    char b[3];
    two_digits(b, (unsigned)hh); gfx_tiny_text(6, 0, b, RGB(255, 255, 255));
    two_digits(b, tm->m);        gfx_tiny_text(19, 0, b, RGB(255, 255, 255));
    gfx_rect(0, 6, 32, 1, RGB(50, 50, 50), 1);
    for (int y = 8; y < 32; y += 3) gfx_rect(15, y, 2, 1, RGB(45, 45, 45), 1);
    gfx_rect(1, (pc.lp >> 4) - 2, 1, 5, RGB(255, 255, 255), 1);
    gfx_rect(30, (pc.rp >> 4) - 2, 1, 5, RGB(255, 255, 255), 1);
    gfx_px(bx, by, RGB(255, 255, 255));
}

static void face(unsigned style, const clock_tm_t *tm, int hh, uint32_t now, int colon, int show_date)
{
    clock_tm_t t = *tm;
    switch (style) {
    case 0: {                                                     /* digital + date */
        gfx_fill(0);
        digits_hhmm(2, 6, 11, 2, hh, t.m, now, colon, 0);
        gfx_rect(0, 15, (t.s * 32 + 30) / 60, 1, t.synced ? RGB(0, 90, 160) : RGB(150, 60, 0), 1);
        if (show_date) {
            char buf[6] = { (char)('0' + t.day / 10), (char)('0' + t.day % 10), '.',
                            (char)('0' + t.mon / 10), (char)('0' + t.mon % 10), 0 };
            gfx_text((32 - gfx_text_width(buf)) / 2, 17, buf, RGB(200, 200, 200));
            const char *dw = DOW[t.dow - 1];
            gfx_text((32 - gfx_text_width(dw)) / 2, 25, dw, RGB(0, 170, 200));
        }
        break; }
    case 1: {                                                     /* analog */
        gfx_fill(0);
        for (int i = 0; i < 12; i++) {
            uint8_t a = (uint8_t)(i * 256 / 12);
            int x = 15 + ((int)sin8[a] - 128) * 14 / 127, y = 15 - ((int)cos8(a) - 128) * 14 / 127;
            gfx_px(x, y, (i % 3) ? RGB(70, 70, 90) : RGB(220, 220, 255));
        }
        hand(8,  (uint8_t)((t.h % 12) * 256 / 12 + t.m * 256 / 720), RGB(255, 170, 60));
        hand(12, (uint8_t)(t.m * 256 / 60 + t.s * 256 / 3600), RGB(120, 220, 255));
        hand(14, (uint8_t)(t.s * 256 / 60), RGB(255, 40, 40));
        gfx_px(15, 15, RGB(255, 255, 255));
        break; }
    case 2: {                                                     /* binary (BCD) */
        gfx_fill(0);
        int v[6] = { hh / 10, hh % 10, t.m / 10, t.m % 10, t.s / 10, t.s % 10 };
        static const uint8_t HUE[3] = { 0, 90, 165 };
        for (int c = 0; c < 6; c++)
            for (int b = 0; b < 4; b++) {
                int on = (v[c] >> (3 - b)) & 1;
                rgb_t col = gfx_hsv(HUE[c / 2], 230, on ? 255 : 35);
                gfx_rect(1 + c * 5, 4 + b * 6, 4, 4, col, 1);
            }
        break; }
    case 3: {                                                     /* big stacked */
        gfx_fill(0);
        gfx_7seg(3, 1, 12, 13, 3, hh / 10, RGB(255, 120, 40));
        gfx_7seg(17, 1, 12, 13, 3, hh % 10, RGB(255, 120, 40));
        gfx_7seg(3, 18, 12, 13, 3, t.m / 10, RGB(60, 170, 255));
        gfx_7seg(17, 18, 12, 13, 3, t.m % 10, RGB(60, 170, 255));
        gfx_rect(31, 31 - (t.s * 32) / 60, 1, (t.s * 32) / 60 + 1, RGB(40, 80, 40), 1);
        break; }
    case 4:                                                       /* digits over plasma */
        effects[0].frame(now);
        gfx_fade(70);
        digits_hhmm(10, 6, 11, 2, hh, t.m, now, colon, 1);
        break;
    case 5:  draw_flip(hh, &t, now, colon, show_date); break;
    case 6:  draw_nixie(hh, &t, now, colon); break;
    case 7:  draw_rings(hh, &t, now); break;
    case 8:  draw_sky(hh, &t, now); break;
    default: draw_pong(hh, &t); break;
    }
}

#else /* FX_WIDE */
/* ==== wide panels (2:1 and longer strips): every face laid out from the drawing size ================== */

/* HH:MM in 7 segments: digits w x h, segments th thick, g px between the two of a pair, cg round the colon */
typedef struct { int x, y, w, h, th, g, cg; } tbox_t;

static int tb_x(const tbox_t *b, int i) { return b->x + i * b->w + (i > 0) * b->g + (i > 1) * b->cg + (i > 2) * b->g; }
static int tb_width(const tbox_t *b) { return 4 * b->w + 2 * b->g + b->cg; }

/* the largest digits (asp : 11 wide, at most 3 : 1 tall, segments about h / thd) for a w x h box, centred in it */
static void tb_fit(tbox_t *b, int x, int y, int w, int h, int asp, int thd)
{
    int th = (h + thd - 2) / thd, dw = 1, g = 1, cg = 3;
    for (; th > 0; th--) {
        g = th > 2 ? 2 : 1; cg = th + 2 * g;
        dw = (h * asp + 5) / 11;
        if (dw > (w - 2 * g - cg) / 4) dw = (w - 2 * g - cg) / 4;
        if (th == 1 || th * 3 <= dw + 1) break;
    }
    if (th < 1) th = 1;
    if (dw < 1) dw = 1;
    b->w = dw; b->h = h > dw * 3 ? dw * 3 : h; b->th = th; b->g = g; b->cg = cg;
    b->x = x + (w - tb_width(b)) / 2; b->y = y + (h - b->h) / 2;
}

static void tb_colon(const tbox_t *b, rgb_t c)
{
    int x = tb_x(b, 1) + b->w + (b->cg - b->th) / 2, o = (b->h * 2 + 5) / 11;
    gfx_rect(x, b->y + o, b->th, b->th, c, 1);
    gfx_rect(x, b->y + b->h - b->th - o, b->th, b->th, c, 1);
}

static int text_sc(int x, int y, const char *s, rgb_t c, int sc)   /* the 5 x 7 font, sc times as large */
{
    if (sc <= 1) return gfx_text(x, y, s, c);
    for (; *s; s++) {
        int ch = (*s < 32 || *s > 126) ? '?' : *s;
        if (ch == ' ') { x += 3 * sc; continue; }
        const uint8_t *g = font5x7[ch - 32];
        int first = 0, last = 4;
        while (first < 4 && !g[first]) first++;
        while (last > first && !g[last]) last--;
        for (int col = first; col <= last; col++)
            for (int row = 0; row < 7; row++)
                if (g[col] & (1u << row)) gfx_rect(x + (col - first) * sc, y + row * sc, sc, sc, c, 1);
        x += (last - first + 2) * sc;
    }
    return x;
}

/* the date in a w x h box, centred: a over b in the 5 x 7 font as large as fits, else both on one line, else
   the same in the 3 x 5 font, else without the month. draw = 0 only measures. Returns the width (0: nothing
   fits) and the height in *hh. */
static int date_put(int x, int y, int w, int h, const char *a, const char *b, rgb_t ca, rgb_t cb, int draw, int *hh)
{
    int wa = gfx_text_width(a), wb = gfx_text_width(b), wm = wa > wb ? wa : wb, sp = *b ? 4 : 0;
    for (int s = *b ? h / 15 : 0; s >= 1; s--)                                 /* two lines */
        if (wm * s <= w) {
            int yy = y + (h - 15 * s) / 2;
            if (draw) { text_sc(x + (w - wa * s) / 2, yy, a, ca, s); text_sc(x + (w - wb * s) / 2, yy + 8 * s, b, cb, s); }
            *hh = 15 * s;
            return wm * s;
        }
    for (int s = *b ? 0 : h / 15; s >= 2; s--)                                 /* no second line: a by itself, large */
        if (wa * s <= w) {
            if (draw) text_sc(x + (w - wa * s) / 2, y + (h - 7 * s) / 2, a, ca, s);
            *hh = 7 * s;
            return wa * s;
        }
    if (h >= 7 && wa + wb + sp <= w) {                                         /* one line */
        if (draw) gfx_text(gfx_text(x + (w - wa - wb - sp) / 2, y + (h - 7) / 2, a, ca) + 3, y + (h - 7) / 2, b, cb);
        *hh = 7;
        return wa + wb + sp;
    }
    wa = gfx_tiny_width(a); wb = gfx_tiny_width(b); wm = wa > wb ? wa : wb; sp = *b ? 3 : 0;
    if (*b && h >= 11 && wm <= w) {
        int yy = y + (h - 11) / 2;
        if (draw) { gfx_tiny_text(x + (w - wa) / 2, yy, a, ca); gfx_tiny_text(x + (w - wb) / 2, yy + 6, b, cb); }
        *hh = 11;
        return wm;
    }
    *hh = 5;
    if (h >= 5 && wa + wb + sp <= w) {
        if (draw) gfx_tiny_text(gfx_tiny_text(x + (w - wa - wb - sp) / 2, y + (h - 5) / 2, a, ca) + 2, y + (h - 5) / 2, b, cb);
        return wa + wb + sp;
    }
    if (b[0] && b[1] && b[2] == '.') {                                         /* "SUN 22" without the month */
        char day[3] = { b[0], b[1], 0 };
        int wd = gfx_tiny_width(day);
        if (h >= 5 && wa + wd + 3 <= w) {
            if (draw) gfx_tiny_text(gfx_tiny_text(x + (w - wa - wd - 3) / 2, y + (h - 5) / 2, a, ca) + 2, y + (h - 5) / 2, day, cb);
            return wa + wd + 3;
        }
    }
    return 0;
}

/* where HH:MM and the date go in a box: the date beside the digits, in the largest of its formats that leaves
   them largest, or one line under them. db = the date's box x, y, w, h (w = 0: no date); tres = rows kept free
   under the digits; asp, thd: the digits' shape (tb_fit) */
static void lay_td(tbox_t *t, int *db, int x, int y, int w, int h, int show_date, const char *a, const char *b,
                   int tres, int asp, int thd)
{
    db[2] = 0;
    tb_fit(t, x, y, w, h - tres, asp, thd);
    if (!show_date) return;
    tbox_t t0 = *t;
    int gap = h / 4 < 3 ? 3 : h / 4, best = -1, dh;
    for (int lim = GFX_W, wb; (wb = date_put(0, 0, lim, h, a, b, 0, 0, 0, &dh)) > 0; lim = wb - 1) {   /* beside */
        tbox_t t1;
        tb_fit(&t1, x, y, w - wb - gap, h - tres, asp, thd);
        if (t1.w * t1.h * 8 <= best * 9) continue;          /* a smaller date must buy larger digits */
        best = t1.w * t1.h;
        t1.x = x + (w - tb_width(&t1) - gap - wb) / 2; *t = t1;
        db[0] = t1.x + tb_width(&t1) + gap; db[1] = y; db[2] = wb; db[3] = h;
    }
    for (int lh = 7; lh >= 5; lh -= 2) {                                       /* one line under them */
        int hl;
        if (!date_put(0, 0, w, lh, a, b, 0, 0, 0, &hl)) continue;
        tbox_t t2;
        tb_fit(&t2, x, y, w, h - hl - (hl > 5 ? 2 : 1) - tres, asp, thd);
        if (t2.w * t2.h * 8 <= best * 9) continue;
        best = t2.w * t2.h;
        *t = t2;
        db[0] = x; db[1] = y + h - hl; db[2] = w; db[3] = hl;
    }
    if (best * 3 < t0.w * t0.h) { *t = t0; db[2] = 0; }                      /* the time comes first */
}
static void tb_digits(const tbox_t *t, int hh, int mm, rgb_t ch, rgb_t cm)
{
    int v[4] = { hh / 10, hh % 10, mm / 10, mm % 10 };
    for (int i = 0; i < 4; i++) gfx_7seg(tb_x(t, i), t->y, t->w, t->h, t->th, v[i], i < 2 ? ch : cm);
}

static void day_month(char *b, const clock_tm_t *tm)                   /* "22.11" */
{
    two_digits(b, tm->day); b[2] = '.'; two_digits(b + 3, tm->mon);
}

/* the digital time (and the date) as large as fits in columns x .. x + w - 1, beside the dial; when there is
   no room for both, the date wins (the dial shows the time) */
static void w_info(int x, int w, int hh, const clock_tm_t *tm, int show_date, int colon, rgb_t ch, rgb_t cm, rgb_t cc, rgb_t cd)
{
    char dm[6], b[3];
    day_month(dm, tm);
    const char *dw = DOW[tm->dow - 1];
    tbox_t t; int db[4], dh;
    lay_td(&t, db, x, 0, w, GFX_H, show_date, dw, dm, 0, 6, 8);
    if (t.w >= 4 && t.h >= 9) {                                                /* a row of digits */
        tb_digits(&t, hh, tm->m, ch, cm);
        if (colon) tb_colon(&t, cc);
        if (db[2]) date_put(db[0], db[1], db[2], db[3], dw, dm, cd, gfx_scale(cd, 170), 1, &dh);
    } else if (show_date) {                                                    /* the date alone */
        if (gfx_tiny_width(dm) > w) dm[2] = 0;                                 /* no room for the month */
        date_put(x, 0, w, GFX_H, dw, dm, cd, gfx_scale(cd, 170), 1, &dh);
    } else {                                                                   /* hours over minutes */
        int lh = GFX_H >= 17 ? 7 : 5, y = (GFX_H - 2 * lh - 2) / 2;
        two_digits(b, (unsigned)hh);
        if (lh == 7) gfx_text(x + (w - gfx_text_width(b)) / 2, y, b, ch); else gfx_tiny_text(x + (w - gfx_tiny_width(b)) / 2, y, b, ch);
        two_digits(b, tm->m);
        if (lh == 7) gfx_text(x + (w - gfx_text_width(b)) / 2, y + lh + 2, b, cm); else gfx_tiny_text(x + (w - gfx_tiny_width(b)) / 2, y + lh + 2, b, cm);
    }
}
/* ---- 0: digital + date ------------------------------------------------------------------------- */
static void w_digital(int hh, const clock_tm_t *tm, uint32_t now, int colon, int show_date)
{
    char a[6];
    day_month(a, tm);
    const char *b = DOW[tm->dow - 1];
    tbox_t t; int db[4], dh;
    gfx_fill(0);
    lay_td(&t, db, 0, 0, GFX_W, GFX_H, show_date, a, b, 2, 6, 8);
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    for (int i = 0; i < 4; i++) gfx_7seg(tb_x(&t, i), t.y, t.w, t.h, t.th, v[i], gfx_hsv((uint8_t)(now / 40 + i * 20), 230, 255));
    if (colon) tb_colon(&t, RGB(230, 230, 230));
    int by = db[2] && db[1] > 0 ? db[1] - 2 : GFX_H - 1;                       /* the seconds, under the digits */
    gfx_rect(0, by, (tm->s * GFX_W + 30) / 60, 1, tm->synced ? RGB(0, 90, 160) : RGB(150, 60, 0), 1);
    if (db[2]) date_put(db[0], db[1], db[2], db[3], a, b, RGB(200, 200, 200), RGB(0, 170, 200), 1, &dh);
}

/* ---- 1: analog: the dial as tall as the panel, the time and date beside it ---------------------- */
static void w_hand(int cx, int cy, int len, uint8_t ang, rgb_t c)
{
    gfx_line(cx, cy, cx + SN(ang) * len / 127, cy - CS(ang) * len / 127, c);
}

static void w_analog(int hh, const clock_tm_t *tm, int colon, int show_date)
{
    int r = (GFX_H - 2) / 2, cx = r + 1, cy = r;
    gfx_fill(0);
    for (int i = 0; i < 12; i++) {
        uint8_t a = (uint8_t)(i * 256 / 12);
        gfx_px(cx + SN(a) * r / 127, cy - CS(a) * r / 127, (i % 3) ? RGB(70, 70, 90) : RGB(220, 220, 255));
    }
    w_hand(cx, cy, r * 8 / 14, (uint8_t)((tm->h % 12) * 256 / 12 + tm->m * 256 / 720), RGB(255, 170, 60));
    w_hand(cx, cy, r * 12 / 14, (uint8_t)(tm->m * 256 / 60 + tm->s * 256 / 3600), RGB(120, 220, 255));
    w_hand(cx, cy, r, (uint8_t)(tm->s * 256 / 60), RGB(255, 40, 40));
    gfx_px(cx, cy, RGB(255, 255, 255));
    int x = 2 * r + 3 + GFX_H / 8;
    w_info(x, GFX_W - x, hh, tm, show_date, colon, RGB(255, 170, 60), RGB(120, 220, 255), RGB(255, 40, 40), RGB(150, 150, 200));
}

/* ---- 2: binary (BCD): the columns spread over the panel; on long strips the digits beside them ---- */
static void w_binary(int hh, const clock_tm_t *tm, int show_date)
{
    static const uint8_t HUE[3] = { 0, 90, 165 };
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    int vg = GFX_H >= 24 ? 2 : 1, ch = (GFX_H - 3 * vg) / 4, y0 = (GFX_H - 4 * ch - 3 * vg) / 2;
    int key = GFX_W >= 4 * GFX_H;                                              /* room for the digits too */
    int bw = key ? GFX_W / 2 : GFX_W;                                          /* the lamps' share */
    int pitch = bw / 7, cw = pitch - vg - (pitch > 2 * ch + 2 ? pitch - 2 * ch - 2 : 0);
    int gp = (bw - 6 * pitch) / 3, x0 = gp / 2;
    gfx_fill(0);
    for (int c = 0; c < 6; c++)
        for (int b = 0; b < 4; b++) {
            int on = (v[c] >> (3 - b)) & 1;
            gfx_rect(x0 + c * pitch + (c / 2) * gp + (pitch - cw) / 2, y0 + b * (ch + vg), cw, ch,
                     gfx_hsv(HUE[c / 2], 230, on ? 255 : 35), 1);
        }
    if (!key) return;
    char s[3];                                         /* HH MM SS in their colours, in the largest font that fits */
    int x = bw + GFX_H / 4, avail = GFX_W - x - 1, sc = GFX_H / 15, n = 3, dh;
    while (sc > 0 && 3 * gfx_text_width("00") * sc + 2 * 4 * sc > avail) sc--;
    if (!sc && 3 * 7 + 2 * 3 > avail) n = 2;                                   /* the 3 x 5 font, else HH MM */
    int lh = sc ? 7 * sc : 5, w = sc ? n * gfx_text_width("00") * sc + (n - 1) * 4 * sc : n * 7 + (n - 1) * 3;
    int y = show_date ? (GFX_H - lh - 2 - 5 * (sc ? sc : 1)) / 2 : (GFX_H - lh) / 2;
    if (y < 0) y = 0;
    int xx = x + (GFX_W - x - w) / 2;
    for (int i = 0; i < n; i++) {
        two_digits(s, (unsigned)v[2 * i] * 10u + (unsigned)v[2 * i + 1]);
        if (sc) xx = text_sc(xx, y, s, gfx_hsv(HUE[i], 200, 255), sc) + 3 * sc;
        else xx = gfx_tiny_text(xx, y, s, gfx_hsv(HUE[i], 200, 255)) + 2;
    }
    if (show_date) {
        char dm[6];
        day_month(dm, tm);
        date_put(x, y + lh + 2, GFX_W - x, GFX_H - y - lh - 2, DOW[tm->dow - 1], dm, RGB(150, 150, 170), RGB(110, 110, 130), 1, &dh);
    }
}

/* ---- 3: big digits: hours and minutes side by side, as tall and bold as fits ------------------- */
static void w_big(int hh, const clock_tm_t *tm, int show_date)
{
    char a[6];
    day_month(a, tm);
    tbox_t t; int db[4], dh;
    gfx_fill(0);
    lay_td(&t, db, 0, 0, GFX_W - 2, GFX_H, show_date, DOW[tm->dow - 1], a, 0, 10, 5);
    tb_digits(&t, hh, tm->m, RGB(255, 120, 40), RGB(60, 170, 255));
    gfx_rect(GFX_W - 1, GFX_H - 1 - (tm->s * GFX_H) / 60, 1, (tm->s * GFX_H) / 60 + 1, RGB(40, 80, 40), 1);
    if (db[2]) date_put(db[0], db[1], db[2], db[3], DOW[tm->dow - 1], a, RGB(255, 120, 40), RGB(60, 170, 255), 1, &dh);
}

/* ---- 4: digits over plasma --------------------------------------------------------------------- */
static void w_plasma(int hh, const clock_tm_t *tm, uint32_t now, int colon, int show_date)
{
    char a[6];
    day_month(a, tm);
    tbox_t t; int db[4], dh;
    effects[0].frame(now);
    gfx_fade(70);
    lay_td(&t, db, 0, 0, GFX_W, GFX_H, show_date && GFX_W >= 4 * GFX_H, DOW[tm->dow - 1], a, 0, 6, 8);
    tb_digits(&t, hh, tm->m, RGB(255, 255, 255), RGB(255, 255, 255));
    if (colon) tb_colon(&t, RGB(230, 230, 230));
    if (db[2]) date_put(db[0], db[1], db[2], db[3], DOW[tm->dow - 1], a, RGB(255, 255, 255), RGB(200, 200, 200), 1, &dh);
}

/* ---- 5: flip cards: hours and minutes, and the seconds where there is room ---------------------- */
static struct { int8_t shown[3], prev[3]; uint32_t t0[3]; } flip = { { -1, -1, -1 }, { -1, -1, -1 }, { 0, 0, 0 } };
static struct { int cy, ch, cw, m, dw, dh, th; } fc;                          /* the cards' geometry */

static void card_part(int cx, int v, int ya, int yb, uint8_t shade)          /* card + digits, rows [ya, yb) only */
{
    if (yb <= ya) return;
    gfx_clip(cx, ya, cx + fc.cw, yb);
    gfx_rect(cx, fc.cy, fc.cw, fc.ch, gfx_scale(RGB(34, 34, 40), shade), 1);
    rgb_t ink = gfx_scale(RGB(240, 236, 220), shade);
    gfx_7seg(cx + 1, fc.cy + fc.m, fc.dw, fc.dh, fc.th, v / 10, ink);
    gfx_7seg(cx + fc.dw + 4, fc.cy + fc.m, fc.dw, fc.dh, fc.th, v % 10, ink);
    gfx_noclip();
}

/* the hinge: on the middle segment's last row (just under it when 1 px thick), so it never hides it */
static int flip_hinge(void) { return fc.cy + fc.m + (fc.dh - fc.th) / 2 + (fc.th > 1 ? fc.th - 1 : 1); }

static void flip_card(int i, int cx, int v, uint32_t now)
{
    int hy = flip_hinge(), end = fc.cy + fc.ch;
    int top = hy - fc.cy, bot = end - hy - 1;
    if (flip.shown[i] < 0) flip.shown[i] = flip.prev[i] = (int8_t)v;
    if (v != flip.shown[i]) { flip.prev[i] = flip.shown[i]; flip.shown[i] = (int8_t)v; flip.t0[i] = now; }
    uint32_t p = now - flip.t0[i];
    int nv = flip.shown[i], ov = flip.prev[i];
    if (p >= FLIP_MS || ov == nv) {
        card_part(cx, nv, fc.cy, hy, 255);
        card_part(cx, nv, hy + 1, end, 255);
    } else if (p < FLIP_MS / 2) {                    /* old top half folds down onto the hinge */
        int k = (int)p * top / (FLIP_MS / 2);
        card_part(cx, nv, fc.cy, hy, 170);
        card_part(cx, ov, fc.cy + k, hy, (uint8_t)(255 - k * 100 / top));
        card_part(cx, ov, hy + 1, end, 255);
    } else {                                         /* new bottom half unfolds from the hinge */
        int k = ((int)p - FLIP_MS / 2) * bot / (FLIP_MS / 2);
        card_part(cx, nv, fc.cy, hy, 255);
        card_part(cx, ov, hy + 1, end, 170);
        card_part(cx, nv, hy + 1, hy + 2 + k, (uint8_t)(150 + k * 100 / bot));
    }
    gfx_px(cx, fc.cy, 0); gfx_px(cx + fc.cw - 1, fc.cy, 0); gfx_px(cx, end - 1, 0); gfx_px(cx + fc.cw - 1, end - 1, 0);
    gfx_rect(cx, hy, fc.cw, 1, RGB(4, 4, 6), 1);                             /* hinge */
}

static void flip_size(int ch, int room)                                     /* cards ch tall, at most room wide */
{
    fc.ch = ch; fc.m = ch >= 18 ? 3 : ch >= 12 ? 2 : 1;
    fc.dh = ch - 2 * fc.m; fc.th = fc.dh >= 24 ? 3 : fc.dh >= 12 ? 2 : 1;
    fc.dw = (fc.dh * 6 + 5) / 11;
    if (2 * fc.dw + 5 > room) fc.dw = (room - 5) / 2;
    fc.cw = 2 * fc.dw + 5;
}

static void w_flip(int hh, const clock_tm_t *tm, uint32_t now, int colon, int show_date)
{
    char a[6], b[8];
    day_month(a, tm);
    const char *dw = DOW[tm->dow - 1];
    int dh, wd = show_date ? date_put(0, 0, GFX_W, GFX_H, dw, a, 0, 0, 0, &dh) + GFX_H / 4 : 0;
    int n = 3, under = 0;
    flip_size(GFX_H, (GFX_W - wd - 4) / 3);                                    /* hh mm ss, the date beside */
    if (fc.dw * 11 < fc.dh * 4) {                                              /* no room: hh mm */
        n = 2; under = show_date; wd = 0;
        flip_size(GFX_H - (under ? 6 : 3), (GFX_W - 2) / 2);
    }
    int tot = n * fc.cw + (n - 1) * 2, x0 = (GFX_W - tot - wd) / 2;
    fc.cy = 0;
    gfx_fill(0);
    int v[3] = { hh, tm->m, tm->s };
    rgb_t dot = colon ? RGB(200, 200, 190) : RGB(60, 60, 60);
    int o = fc.ch / 5 > 1 ? fc.ch / 5 : 2, hy = flip_hinge();
    for (int i = 0; i < n; i++) {
        int cx = x0 + i * (fc.cw + 2);
        flip_card(i, cx, v[i], now);
        if (i) { gfx_rect(cx - 2, hy - o, 2, 1, dot, 1); gfx_rect(cx - 2, hy + o, 2, 1, dot, 1); }
    }
    if (under) {
        b[0] = dw[0]; b[1] = dw[1]; b[2] = dw[2]; b[3] = ' ';
        two_digits(b + 4, tm->day);
        gfx_tiny_text((GFX_W - gfx_tiny_width(b)) / 2, GFX_H - 5, b, RGB(150, 150, 160));
    } else if (wd) {
        date_put(x0 + tot + GFX_H / 4, 0, wd - GFX_H / 4, GFX_H, dw, a, RGB(240, 236, 220), RGB(150, 150, 160), 1, &dh);
    } else if (n == 2) {
        gfx_rect(x0 + 1, GFX_H - 1, (tm->s * (tot - 2) + 30) / 60, 1, RGB(90, 90, 100), 1);
    }
}

/* ---- 6: nixie tubes: HH MM, and SS where there is room ------------------------------------------ */
static struct { int gy, gh, cy, dw, dh, tw; } nx;

static void nixie_tube(int x, int digit, uint32_t now, int i)
{
    gfx_rect(x, nx.gy, nx.tw, nx.gh, RGB(18, 26, 34), 0);                     /* glass */
    gfx_px(x, nx.gy, 0); gfx_px(x + nx.tw - 1, nx.gy, 0);
    if (nx.gy) {
        gfx_rect(x + 2, nx.gy - 1, nx.tw - 4, 1, RGB(40, 44, 50), 1);          /* tip */
        gfx_rect(x, nx.gy + nx.gh, nx.tw, 2, RGB(30, 30, 34), 1);              /* socket */
    }
    for (int yy = nx.gy + 3; yy < nx.gy + nx.gh - 3; yy += 3) gfx_rect(x + 1, yy, nx.tw - 2, 1, RGB(6, 7, 8), 1);   /* mesh */
    gfx_7seg(x + 1, nx.cy, nx.dw, nx.dh, 1, 8, RGB(26, 9, 2));                /* unlit cathodes */
    gfx_7seg(x, nx.cy - 1, nx.dw + 2, nx.dh + 2, 3, digit, RGB(55, 18, 2));   /* glow */
    uint8_t flick = (uint8_t)(225 + ((sin8[(uint8_t)(now / 3 + i * 71)] * sin8[(uint8_t)(now / 7 + i * 29)]) >> 11));
    gfx_7seg(x + 1, nx.cy, nx.dw, nx.dh, 1, digit, gfx_scale(RGB(255, 125, 30), flick));
}

static void w_nixie(int hh, const clock_tm_t *tm, uint32_t now, int colon, int show_date)
{
    char a[6];
    day_month(a, tm);
    const char *dw = DOW[tm->dow - 1];
    nx.gy = GFX_H >= 24 ? GFX_H * 3 / 32 : 0;
    nx.gh = GFX_H - (nx.gy ? nx.gy + 3 : 0);
    int cm = nx.gh >= 20 ? 4 : 2, dh, n = 6;
    nx.cy = nx.gy + cm; nx.dh = nx.gh - 2 * cm - (nx.gh >= 20);
    int wd = show_date ? date_put(0, 0, GFX_W, GFX_H, dw, a, 0, 0, 0, &dh) + GFX_H / 4 : 0;
    for (;; n = 4, wd = 0) {                                                   /* tubes, pair gap 1, colons 2 */
        int room = (GFX_W - wd - n / 2 - (n / 2 - 1) * 2) / n - 2;
        nx.dw = (nx.dh * 6 + 5) / 11;
        if (nx.dw > room) nx.dw = room;
        if (n == 4 || nx.dw * 11 >= nx.dh * 4) break;
    }
    nx.tw = nx.dw + 2;
    int tot = n * nx.tw + n / 2 + (n / 2 - 1) * 2, x = (GFX_W - tot - wd) / 2;
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    rgb_t c = colon ? RGB(255, 110, 25) : RGB(40, 14, 3);
    gfx_fill(0);
    for (int i = 0; i < n; i++) {
        if (i && !(i & 1)) {                                                   /* the colon between pairs */
            gfx_rect(x, nx.cy + nx.dh / 3, 2, 1, c, 1); gfx_rect(x, nx.cy + nx.dh * 3 / 4, 2, 1, c, 1);
            x += 2;
        }
        nixie_tube(x, v[i], now, i);
        x += nx.tw + (i & 1 ? 0 : 1);
    }
    if (wd) date_put(x + GFX_H / 4, 0, wd - GFX_H / 4, GFX_H, dw, a, RGB(255, 125, 30), RGB(150, 60, 15), 1, &dh);
}

/* ---- 7: rings: on wide panels the hour, minute and second rings stand side by side, each with its number */
static unsigned clock_angle(int dx, int dy)                    /* 0 = 12 o'clock, clockwise (y down), 256 a turn */
{
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (!ax && !ay) return 0;
    int lo = ax < ay ? ax : ay, hi = ax < ay ? ay : ax;
    int a = (32 * lo * hi + 11 * lo * (hi - lo)) / (hi * hi);                  /* atan(lo / hi), 0..32 */
    if (ay >= ax) a = dy < 0 ? (dx >= 0 ? a : 256 - a) : (dx >= 0 ? 128 - a : 128 + a);
    else          a = dx > 0 ? (dy <= 0 ? 64 - a : 64 + a) : (dy > 0 ? 192 - a : 192 + a);
    return (unsigned)a & 255u;
}

static void w_ring(int bx, int sz, unsigned f, uint8_t hue, uint8_t sat, unsigned v0, rgb_t off, unsigned val, rgb_t tc)
{
    int ro = sz * 4 - 4, ri = ro - sz, y0 = (GFX_H - sz) / 2;                 /* radii in 1/8 px */
    for (int y = 0; y < sz; y++)
        for (int x = 0; x < sz; x++) {
            int dx = x * 8 + 4 - sz * 4, dy = y * 8 + 4 - sz * 4, d2 = dx * dx + dy * dy;
            if (d2 < ri * ri || d2 >= ro * ro) continue;
            unsigned a = clock_angle(dx, dy);
            gfx_px(bx + x, y0 + y, a < f ? gfx_hsv((uint8_t)(hue + a / 16), sat, (uint8_t)(v0 + a * (255 - v0) / (f + 1))) : off);
        }
    char b[3];
    two_digits(b, val);
    if (sz >= 30) { gfx_7seg(bx + sz / 2 - 7, y0 + (sz - 11) / 2, 6, 11, 2, (int)val / 10, tc); gfx_7seg(bx + sz / 2 + 1, y0 + (sz - 11) / 2, 6, 11, 2, (int)val % 10, tc); }
    else if (sz >= 24) gfx_text(bx + (sz - gfx_text_width(b)) / 2, y0 + (sz - 7) / 2, b, tc);
    else gfx_tiny_text(bx + (sz - gfx_tiny_width(b)) / 2, y0 + (sz - 5) / 2, b, tc);
}

static void w_rings(int hh, const clock_tm_t *tm, uint32_t now, int show_date)
{
    uint32_t ms = (now - base_ms) % 1000u;
    unsigned fh = ((tm->h % 12u) * 60u + tm->m) * 256u / 720u;
    unsigned fm = (tm->m * 60u + tm->s) * 256u / 3600u;
    unsigned fs = (tm->s * 1000u + ms) * 256u / 60000u;
    char a[6];
    day_month(a, tm);
    int sz = GFX_H, n = GFX_W / sz >= 3 ? 3 : 2, dh;
    int wd = show_date ? date_put(0, 0, GFX_W, GFX_H, DOW[tm->dow - 1], a, 0, 0, 0, &dh) : 0;
    if (n * sz + wd + sz / 4 > GFX_W) wd = 0;
    int k = n + (wd > 0), gap = (GFX_W - n * sz - wd) / (k + 1);
    if (gap > sz / 2) gap = sz / 2;
    int x = (GFX_W - n * sz - wd - (k - 1) * gap) / 2;
    gfx_fill(0);
    w_ring(x, sz, fh, 0, 230, 120, RGB(28, 5, 6), (unsigned)hh, RGB(255, 200, 180));
    x += sz + gap;
    w_ring(x, sz, fm, 80, 230, 120, RGB(4, 22, 8), tm->m, RGB(190, 255, 200));
    x += sz + gap;
    if (n == 3) { w_ring(x, sz, fs, 150, 220, 110, RGB(4, 8, 26), tm->s, RGB(190, 200, 255)); x += sz + gap; }
    if (wd) date_put(x, 0, wd, GFX_H, DOW[tm->dow - 1], a, RGB(255, 200, 180), RGB(190, 255, 200), 1, &dh);
}

/* ---- 8: day/night sky over the whole width ----------------------------------------------------- */
static void w_sky(int hh, const clock_tm_t *tm, uint32_t now, int show_date)
{
    int mod = tm->h * 60 + tm->m, hz = GFX_H * 25 / 32;                        /* hz: where the sky is lightest */
    unsigned k = 0;
    while (k + 2 < sizeof SKY / sizeof SKY[0] && SKY[k + 1].min <= mod) k++;
    int span = SKY[k + 1].min - SKY[k].min, pos = mod - SKY[k].min;
    rgb_t top = lerp_rgb(SKY[k].top, SKY[k + 1].top, pos, span);
    rgb_t low = lerp_rgb(SKY[k].low, SKY[k + 1].low, pos, span);
    for (int y = 0; y < GFX_H; y++) gfx_rect(0, y, GFX_W, 1, lerp_rgb(top, low, y > hz ? hz : y, hz), 1);

    unsigned light = ((top >> 16) & 255) + ((top >> 8) & 255) + (top & 255);
    if (light < 90) {                                                          /* stars */
        for (unsigned i = 0; i < (unsigned)FX_AREA(22); i++) {
            unsigned hsh = i * 2654435761u;
            int sx = (int)((hsh >> 12) % GFX_W), sy = (int)((hsh >> 22) % (unsigned)(GFX_H * 20 / 32));
            uint8_t tw = sin8[(uint8_t)(now / 9 + i * 37)];
            gfx_px_add(sx, sy, gfx_scale(RGB(200, 200, 230), (uint8_t)((90 - light) * tw / 90)));
        }
    }
    int amp = GFX_H * 15 / 32;
    if (mod >= 360 && mod < 1110) {                                            /* sun, 6:00 - 18:30 */
        int f = (mod - 360) * 256 / 750;
        int sx = 3 + f * (GFX_W - 6) / 256, sy = hz - SN(f / 2) * amp / 127;
        for (int dy = -4; dy <= 4; dy++)                                       /* halo */
            for (int dx = -4; dx <= 4; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 > 4 && d2 <= 18) gfx_px_add(sx + dx, sy + dy, RGB(70 - d2 * 3, 55 - d2 * 3, 20 - d2));
            }
        gfx_circle(sx, sy, 2, RGB(255, 225, 100), 1);
    } else {                                                                   /* moon, 18:30 - 6:00 */
        int f = ((mod - 1110 + 1440) % 1440) * 256 / 690;
        if (f > 255) f = 255;
        int sx = 3 + f * (GFX_W - 6) / 256, sy = hz - SN(f / 2) * amp / 127;
        gfx_circle(sx, sy, 2, RGB(215, 215, 235), 1);
        gfx_circle(sx + 1, sy - 1, 1, lerp_rgb(top, low, sy < 0 ? 0 : sy, hz), 1);   /* crescent */
    }
    unsigned day = light > 300 ? 255 : 40 + light * 215 / 300;
    for (int x = 0; x < GFX_W; x++) {                                          /* hills */
        int hy = GFX_H * 26 / 32 + SN(x * 9) * 2 * GFX_H / 32 / 127 + SN(x * 23 + 40) * GFX_H / 32 / 127;
        for (int y = hy; y < GFX_H; y++) {
            unsigned v = day * (unsigned)(GFX_H - y + 4) / 12;
            gfx_px(x, y, gfx_scale(RGB(20, 90, 30), (uint8_t)(v > 255 ? 255 : v)));
        }
    }
    char b[6], d[8];
    two_digits(b, (unsigned)hh); b[2] = ':'; two_digits(b + 3, tm->m);
    const char *dw = DOW[tm->dow - 1];
    d[0] = dw[0]; d[1] = dw[1]; d[2] = dw[2]; d[3] = ' '; two_digits(d + 4, tm->day);
    int sc = GFX_H >= 30 ? 2 : 1, tw = gfx_text_width(b) * sc, gap = 4 * sc;
    int dwid = show_date ? gfx_text_width(d) : 0;
    if (tw + gap + dwid > GFX_W - 4) dwid = 0;
    int tx = (GFX_W - tw - (dwid ? gap + dwid : 0)) / 2;
    text_sc(tx + 1, 2, b, RGB(0, 0, 0), sc);
    text_sc(tx, 1, b, RGB(255, 255, 255), sc);
    if (dwid) {
        int dy = 1 + (7 * sc - 7);
        gfx_text(tx + tw + gap + 1, dy + 1, d, RGB(0, 0, 0));
        gfx_text(tx + tw + gap, dy, d, RGB(255, 230, 170));
    }
}

/* ---- 9: pong clock over the whole width; the scores sit in the court ------------------------------ */
static struct { int16_t bx, by, vx, vy, lp, rp; int8_t miss; uint8_t last_h, last_m, init; } pc;
#define PONG_SPEED ((GFX_W + 64) / 32)                                         /* in 1/3: faster across wide courts */

static void pong_serve(int dir)
{
    pc.bx = (int16_t)((GFX_W / 2) << 4); pc.by = (int16_t)((3 + (int)gfx_rnd((uint32_t)GFX_H - 6)) << 4);
    pc.vx = (int16_t)(dir * (9 + (int)gfx_rnd(4)) * PONG_SPEED / 3);
    pc.vy = (int16_t)((int)gfx_rnd(13) - 6);
    if (!pc.vy) pc.vy = 3;
    pc.miss = 0;
}

static void paddle_follow(int16_t *p, int target, int away)
{
    int lo = 2 << 4, hi = (GFX_H - 3) << 4;
    int want = away ? (target < (GFX_H / 2) << 4 ? hi : lo) : target;
    if (*p < want - 6) *p = (int16_t)(*p + 7); else if (*p > want + 6) *p = (int16_t)(*p - 7);
    if (*p < lo) *p = (int16_t)lo;
    if (*p > hi) *p = (int16_t)hi;
}

static void w_pong(int hh, const clock_tm_t *tm)
{
    int mid = (GFX_H / 2) << 4;
    if (!pc.init) { pc.init = 1; pc.lp = pc.rp = (int16_t)mid; pc.last_h = tm->h; pc.last_m = tm->m; pong_serve(1); }
    if (tm->m != pc.last_m) { pc.last_m = tm->m; pc.miss = (tm->h != pc.last_h) ? 2 : 1; pc.last_h = tm->h; }
    pc.bx = (int16_t)(pc.bx + pc.vx); pc.by = (int16_t)(pc.by + pc.vy);
    if (pc.by < 0) { pc.by = 0; pc.vy = (int16_t)-pc.vy; }
    if (pc.by > (GFX_H - 1) << 4) { pc.by = (int16_t)((GFX_H - 1) << 4); pc.vy = (int16_t)-pc.vy; }
    paddle_follow(&pc.lp, pc.vx < 0 ? pc.by : mid, pc.miss == 1 && pc.vx < 0);
    paddle_follow(&pc.rp, pc.vx > 0 ? pc.by : mid, pc.miss == 2 && pc.vx > 0);
    int bx = pc.bx >> 4, by = pc.by >> 4;
    if (bx <= 2 && pc.vx < 0 && !(pc.miss == 1) && by >= (pc.lp >> 4) - 3 && by <= (pc.lp >> 4) + 3) {
        pc.vx = (int16_t)-pc.vx; pc.vy = (int16_t)(pc.vy + (by - (pc.lp >> 4)) * 2);
    }
    if (bx >= GFX_W - 3 && pc.vx > 0 && !(pc.miss == 2) && by >= (pc.rp >> 4) - 3 && by <= (pc.rp >> 4) + 3) {
        pc.vx = (int16_t)-pc.vx; pc.vy = (int16_t)(pc.vy + (by - (pc.rp >> 4)) * 2);
    }
    if (pc.vy > 12) pc.vy = 12;
    if (pc.vy < -12) pc.vy = -12;
    if (bx < -2) pong_serve(1);
    if (bx > GFX_W + 1) pong_serve(-1);

    gfx_fill(0);
    for (int y = 0; y < GFX_H; y += 3) gfx_rect(GFX_W / 2 - 1, y, 2, 1, RGB(45, 45, 45), 1);   /* the net */
    char b[3];
    int sc = GFX_H >= 30 ? 2 : 1, w;
    for (int i = 0; i < 2; i++) {                                              /* the scores: hours, minutes */
        two_digits(b, i ? tm->m : (unsigned)hh);
        int cx = GFX_W / 4 + i * GFX_W / 2;
        if (GFX_H >= 24) { w = gfx_text_width(b) * sc; text_sc(cx - w / 2, 1, b, RGB(200, 200, 200), sc); }
        else             { w = gfx_tiny_width(b); gfx_tiny_text(cx - w / 2, 1, b, RGB(200, 200, 200)); }
    }
    gfx_rect(1, (pc.lp >> 4) - 2, 1, 5, RGB(255, 255, 255), 1);
    gfx_rect(GFX_W - 2, (pc.rp >> 4) - 2, 1, 5, RGB(255, 255, 255), 1);
    gfx_px(bx, by, RGB(255, 255, 255));
}

static void face(unsigned style, const clock_tm_t *tm, int hh, uint32_t now, int colon, int show_date)
{
    switch (style) {
    case 0:  w_digital(hh, tm, now, colon, show_date); break;
    case 1:  w_analog(hh, tm, colon, show_date); break;
    case 2:  w_binary(hh, tm, show_date); break;
    case 3:  w_big(hh, tm, show_date); break;
    case 4:  w_plasma(hh, tm, now, colon, show_date); break;
    case 5:  w_flip(hh, tm, now, colon, show_date); break;
    case 6:  w_nixie(hh, tm, now, colon, show_date); break;
    case 7:  w_rings(hh, tm, now, show_date); break;
    case 8:  w_sky(hh, tm, now, show_date); break;
    default: w_pong(hh, tm); break;
    }
}
#endif /* FX_WIDE */

void clock_draw(unsigned style, uint32_t now, int fmt24, int show_date)
{
    clock_tm_t tm;
    clock_now(now, &tm);
    int hh = tm.h;
    if (!fmt24) { hh %= 12; if (!hh) hh = 12; }
    unsigned ms = (now - base_ms) % 1000u;
    int colon = ms < 500u;

    style %= CLOCK_STYLES;
    if (style < 10) face(style, &tm, hh, now, colon, show_date);
    else if (style < CLOCK3_FIRST) clock2_draw(style - 10u, &tm, hh, fmt24, show_date, now, ms);
    else clock3_draw(style - CLOCK3_FIRST, &tm, hh, fmt24, show_date, now, ms);
}
