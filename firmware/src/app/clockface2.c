/* Clock faces 10..25: words, Berlin clock, Fibonacci, morphing digits, hourglass, falling bricks, matrix
 * digits, fire digits, LCD watch, neon sign, dice, moon phase, orbit, progress, colour code, Roman numerals.
 * Their few bytes of state live in the upper half of the effects' shared memory (a clock face and an effect
 * never run at the same time); the matrix and fire faces run those effects, whose state is in the lower half.
 * Square panels get the 32 x 32 layouts; wide ones (2:1 and longer strips) a layout worked out from the size. */
#include "clockface2.h"
#include "effects.h"
#include "fx_util.h"

typedef struct { int8_t cur, old; uint32_t t0; } dig_t;              /* a digit and when it last changed */
typedef struct { dig_t d[6]; } cstate_t;

_Static_assert(sizeof(cstate_t) <= FX_SCRATCH_BYTES / 2, "clock face state does not fit");
#define ST (*(cstate_t *)((uint8_t *)fx_scratch() + FX_SCRATCH_BYTES / 2))

static const char *const DOWN[7] = { "MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN" };

static void track(int i, int v, uint32_t now)
{
    if (ST.d[i].cur != v) { ST.d[i].old = ST.d[i].cur; ST.d[i].cur = (int8_t)v; ST.d[i].t0 = now; }
}

static void two(char *b, unsigned v) { b[0] = (char)('0' + v / 10u % 10u); b[1] = (char)('0' + v % 10u); b[2] = 0; }

static void date_str(const clock_tm_t *tm, char *b)                  /* "SUN 22" */
{
    const char *d = DOWN[(tm->dow + 6) % 7];
    b[0] = d[0]; b[1] = d[1]; b[2] = d[2]; b[3] = ' '; two(b + 4, tm->day);
}

static int smooth(int p) { return p * p * (768 - 2 * p) >> 16; }     /* 0..256 -> 0..256, eased */

/* the 3 x 5 font, except W and M drawn 5 px wide (3 px wide they read as H); returns the width */
static const uint8_t WIDE_W[5] = { 0x11, 0x11, 0x15, 0x15, 0x0A }, WIDE_M[5] = { 0x11, 0x1B, 0x15, 0x11, 0x11 };

static int wtext(int x, int y, const char *s, rgb_t c, int draw)
{
    int x0 = x;
    for (; *s; s++) {
        const uint8_t *g = *s == 'W' ? WIDE_W : *s == 'M' ? WIDE_M : 0;
        if (g) {
            if (draw) for (int r = 0; r < 5; r++) for (int k = 0; k < 5; k++) if (g[r] & (16 >> k)) gfx_px(x + k, y + r, c);
            x += 6;
        } else {
            char one[2] = { *s, 0 };
            int w = gfx_tiny_width(one);
            if (draw) gfx_tiny_char(x, y, *s, c);
            x += (w ? w : 1) + 1;
        }
    }
    return x - x0 - 1;
}

static const char *const HOURW[12] = { "TWELVE", "ONE", "TWO", "THREE", "FOUR", "FIVE", "SIX", "SEVEN", "EIGHT", "NINE", "TEN", "ELEVEN" };


static const uint8_t FIB_V[5] = { 1, 1, 2, 3, 5 }, FIB_X[5] = { 2, 2, 0, 0, 3 }, FIB_Y[5] = { 0, 1, 0, 2, 0 };
static const uint16_t PIPS[10] = { 0x000, 0x010, 0x101, 0x111, 0x145, 0x155, 0x16D, 0x17D, 0x1EF, 0x1FF };

static unsigned month_days(unsigned y, unsigned m)
{
    static const uint8_t D[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return (m == 2 && (y % 4u) == 0) ? 29u : D[m - 1];
}

static int32_t days_from_civil(int y, unsigned m, unsigned d)          /* days since 1970-01-01 */
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (m > 2 ? m - 3 : m + 9) + 2u) / 5u + d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static uint8_t moon_phase(const clock_tm_t *tm)                       /* 0 new, 128 full */
{
    int32_t days = days_from_civil(tm->year, tm->mon, tm->day) - 10962;   /* since the new moon of 2000-01-06 */
    int32_t age = (days * 100 + tm->h * 100 / 24 + tm->m * 100 / 1440 - 76) % 2953;
    if (age < 0) age += 2953;
    return (uint8_t)(age * 256 / 2953);
}

static void progress_of(const clock_tm_t *tm, unsigned f[4])          /* day, week, month, year: 0..1000 */
{
    uint32_t sod = tm->h * 3600u + tm->m * 60u + tm->s, doy = 0;
    for (unsigned m = 1; m < tm->mon; m++) doy += month_days(tm->year, m);
    doy += tm->day - 1u;
    unsigned yd = (tm->year % 4u) == 0 ? 366u : 365u, md = month_days(tm->year, tm->mon);
    f[0] = sod * 10u / 864u;
    f[1] = ((tm->dow - 1u) * 86400u + sod) * 10u / 6048u;
    f[2] = ((tm->day - 1u) * 86400u + sod) / (md * 86u);
    f[3] = (doy * 86400u + sod) / (yd * 86u);
}

static void roman(unsigned n, char *b)
{
    static const uint16_t V[9] = { 100, 90, 50, 40, 10, 9, 5, 4, 1 };
    static const char *const S[9] = { "C", "XC", "L", "XL", "X", "IX", "V", "IV", "I" };
    if (!n) { b[0] = 'N'; b[1] = 0; return; }                          /* nulla: no zero in Roman numerals */
    for (int i = 0; i < 9; i++)
        while (n >= V[i]) { for (const char *s = S[i]; *s; s++) *b++ = *s; n -= V[i]; }
    *b = 0;
}

static int fib_sum(int m)
{
    int sum = 0;
    for (int k = 0; k < 5; k++) if (m & (1 << k)) sum += FIB_V[k];
    return sum;
}

static int fib_count(int target)                                      /* ways to make target from the squares */
{
    int cnt = 0;
    for (int m = 0; m < 32; m++) cnt += fib_sum(m) == target;
    return cnt;
}

static int fib_pick(int target, int sel)                              /* the sel-th of those ways */
{
    for (int m = 0; m < 32; m++) if (fib_sum(m) == target && sel-- == 0) return m;
    return 0;
}

static void fib_masks(const clock_tm_t *tm, int *hm, int *mm)          /* which squares are hours and minutes */
{
    int h = tm->h % 12;
    if (!h) h = 12;
    int hn = fib_count(h), mn = fib_count(tm->m / 5);
    *hm = fib_pick(h, hn ? tm->m % hn : 0); *mm = fib_pick(tm->m / 5, mn ? (tm->h + tm->m) % mn : 0);   /* a new pattern every minute */
}

static rgb_t fib_colour(int hm, int mm, int k)
{
    int ih = (hm >> k) & 1, im = (mm >> k) & 1;
    return ih && im ? RGB(50, 110, 255) : ih ? RGB(255, 50, 40) : im ? RGB(40, 210, 70) : RGB(28, 28, 32);
}

static void neon_digit(int x0, int y0, int w, int h, int d, rgb_t core, rgb_t glow)   /* thin tubes, glow around */
{
    for (int py = -1; py <= h; py++)
        for (int px = -1; px <= w; px++) {
            if (gfx_7seg_hit(px, py, w, h, 1, d)) continue;
            int n = gfx_7seg_hit(px + 1, py, w, h, 1, d) + gfx_7seg_hit(px - 1, py, w, h, 1, d) +
                    gfx_7seg_hit(px, py + 1, w, h, 1, d) + gfx_7seg_hit(px, py - 1, w, h, 1, d);
            if (n) gfx_px_add(x0 + px, y0 + py, gfx_scale(glow, (uint8_t)(n > 1 ? 255 : 170)));
        }
    gfx_7seg(x0, y0, w, h, 1, d, core);
}

/* The fire face runs the fire effect, whose heat grid ((GFX_H + 2) x GFX_W bytes) lives in the lower half of the
   shared memory; where it would reach into the clock half, the face draws flames of its own, from sines, with
   no state. The matrix rain needs 4 bytes a column. */
#define FIRE_FITS ((unsigned)((GFX_H + 2) * GFX_W) <= FX_SCRATCH_BYTES / 2)
_Static_assert(4u * GFX_W <= FX_SCRATCH_BYTES / 2, "the matrix rain's state reaches the clock half");

static void flames(uint32_t now)
{
    for (int x = 0; x < GFX_W; x++) {
        /* how high this column's tongue reaches (1/256 of the height), wandering; the heat it loses a step */
        int reach = 150 + (sin8[(uint8_t)(x * 21 + now / 13)] + sin8[(uint8_t)(x * 47 - now / 9)]) * 3 / 8;
        int loss = 255 * 256 / reach;
        for (int y = 0; y < GFX_H; y++) {
            int u = (GFX_H - 1 - y) * 256 / GFX_H;                             /* 0 at the bottom */
            int heat = 255 - (u * loss >> 8) + ((int)sin8[(uint8_t)(u * 2 - (int)(now / 3) + x * 11)] - 128) / 2;
            heat = heat < 0 ? 0 : heat > 255 ? 255 : heat;
            gfx_px(x, y, RGB(heat < 128 ? heat * 2 : 255, heat > 100 ? (heat - 100) * 255 / 155 : 0, heat > 210 ? (heat - 210) * 5 : 0));
        }
    }
}
static void neon_wall(void)
{
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int mortar = (y % 4 == 3) || ((x + ((y / 4) & 1) * 3) % 6 == 5);
            gfx_px(x, y, mortar ? RGB(6, 3, 6) : RGB(15, 7, 11));
        }
}

#if !FX_WIDE
/* ==== square panels: the faces as drawn for 32 x 32 ============================================= */
static const int DX4[4] = { 1, 8, 18, 25 };                           /* HH:MM digit columns */

static void tiny_c(int y, const char *s, rgb_t c) { gfx_tiny_text((32 - gfx_tiny_width(s)) / 2, y, s, c); }
static void text_c(int y, const char *s, rgb_t c) { gfx_text((32 - gfx_text_width(s)) / 2, y, s, c); }

static void hhmm(char *b, int hh, int mm)                             /* "18:42" */
{
    two(b, (unsigned)hh); b[2] = ':'; two(b + 3, (unsigned)mm);
}

static void wtext_c(int y, const char *s, rgb_t c) { wtext((32 - wtext(0, 0, s, c, 0)) / 2, y, s, c, 1); }

/* ---- 10: the time in words ------------------------------------------------------------------- */
static void face_words(const clock_tm_t *tm, uint32_t now)
{
    static const char *const MW[7] = { "", "FIVE", "TEN", "QUARTER", "TWENTY", "TWENTY", "HALF" };
    const rgb_t dim = RGB(90, 110, 165), mw = RGB(225, 235, 255), hw = RGB(255, 185, 70);
    const char *ln[4]; rgb_t lc[4]; int n = 0;
    int m5 = tm->m / 5, h = tm->h % 12;
    if (m5 > 6) h = (h + 1) % 12;
    gfx_fill(0);
    if (m5 == 0) { ln[n] = "IT IS"; lc[n++] = dim; ln[n] = HOURW[h]; lc[n++] = hw; ln[n] = "O'CLOCK"; lc[n++] = dim; }
    else {
        int k = m5 <= 6 ? m5 : 12 - m5;
        ln[n] = MW[k]; lc[n++] = mw;
        if (k == 5) { ln[n] = "FIVE"; lc[n++] = mw; }
        ln[n] = m5 <= 6 ? "PAST" : "TO"; lc[n++] = dim;
        ln[n] = HOURW[h]; lc[n++] = hw;
    }
    int y = (30 - (n * 7 - 2)) / 2;
    for (int i = 0; i < n; i++) wtext_c(y + i * 7, ln[i], lc[i]);
    int extra = tm->m % 5;                                             /* minutes past the five */
    for (int i = 0; i < extra; i++)
        gfx_px(16 - extra * 2 + i * 4 + 1, 30, gfx_scale(RGB(255, 185, 70), (uint8_t)(170 + SN(now / 6 + i * 40) / 2)));
}

/* ---- 11: Berlin clock (set theory clock): rows of lamps --------------------------------------- */
static void face_berlin(const clock_tm_t *tm)
{
    const rgb_t R = RGB(255, 40, 25), Y = RGB(255, 190, 0), r = RGB(30, 5, 3), y = RGB(32, 22, 0);
    gfx_fill(0);
    gfx_circle(16, 3, 2, (tm->s & 1) ? y : Y, 1);
    for (int i = 0; i < 4; i++) {
        gfx_rect(1 + i * 8, 8, 6, 4, i < tm->h / 5 ? R : r, 1);
        gfx_rect(1 + i * 8, 14, 6, 4, i < tm->h % 5 ? R : r, 1);
        gfx_rect(1 + i * 8, 26, 6, 4, i < tm->m % 5 ? Y : y, 1);
    }
    for (int i = 0; i < 11; i++) {
        int quarter = i % 3 == 2;
        gfx_rect(i * 3, 20, 2, 4, i < tm->m / 5 ? (quarter ? R : Y) : (quarter ? r : y), 1);
    }
}

/* ---- 12: Fibonacci clock: squares of 1 1 2 3 5; red = hours, green = minutes / 5, blue = both ---- */
static void face_fibonacci(const clock_tm_t *tm)
{
    int hm, mm;
    fib_masks(tm, &hm, &mm);
    gfx_fill(0);
    for (int k = 0; k < 5; k++)
        gfx_rect(FIB_X[k] * 4, 5 + FIB_Y[k] * 4, FIB_V[k] * 4 - 1, FIB_V[k] * 4 - 1, fib_colour(hm, mm, k), 1);
    for (int i = 0; i < 4; i++) gfx_rect(9 + i * 4, 27, 2, 2, i < tm->m % 5 ? RGB(230, 230, 230) : RGB(30, 30, 30), 1);
}

/* ---- 13: morphing digits: the pixels of a digit fly to make the next one ----------------------- */
static void morph_digit(int i, int x0, int y0, int w, int h, int th, uint32_t now, uint32_t dur, rgb_t col)
{
    dig_t *d = &ST.d[i];
    uint32_t el = now - d->t0;
    if (el >= dur || d->old == d->cur) { gfx_7seg(x0, y0, w, h, th, d->cur, col); return; }
    int8_t ox[80], oy[80], nx[80], ny[80];
    int no = 0, nn = 0;
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++) {
            if (d->old >= 0 && no < 80 && gfx_7seg_hit(px, py, w, h, th, d->old)) { ox[no] = (int8_t)px; oy[no++] = (int8_t)py; }
            if (nn < 80 && gfx_7seg_hit(px, py, w, h, th, d->cur)) { nx[nn] = (int8_t)px; ny[nn++] = (int8_t)py; }
        }
    int p = (int)(el * 256u / dur), e = smooth(p);
    for (int k = 0; k < no; k++) gfx_px(x0 + ox[k], y0 + oy[k], gfx_scale(col, (uint8_t)((256 - e) * 3 / 4)));
    rgb_t fly = fx_mix(col, RGB(255, 255, 255), SN(p / 2) > 0 ? SN(p / 2) * 2 : 0);
    for (int k = 0; k < nn; k++) {
        int sx = no ? ox[k * no / nn] : w / 2, sy = no ? oy[k * no / nn] : h / 2;
        int x = sx * 256 + (nx[k] - sx) * e, y = sy * 256 + (ny[k] - sy) * e;
        gfx_px(x0 + ((x + 128) >> 8), y0 + ((y + 128) >> 8), fly);
    }
}

static void face_morph(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    for (int i = 0; i < 6; i++) track(i, v[i], now);
    gfx_fill(0);
    for (int i = 0; i < 4; i++) morph_digit(i, DX4[i], 2, 6, 11, 2, now, 700, i < 2 ? RGB(60, 200, 255) : RGB(255, 90, 200));
    if (ms < 500) { gfx_rect(15, 4, 2, 2, RGB(200, 200, 220), 1); gfx_rect(15, 9, 2, 2, RGB(200, 200, 220), 1); }
    morph_digit(4, 10, 16, 5, 9, 1, now, 400, RGB(255, 210, 60));
    morph_digit(5, 17, 16, 5, 9, 1, now, 400, RGB(255, 210, 60));
    if (show_date) { char b[8]; date_str(tm, b); tiny_c(27, b, RGB(120, 140, 190)); }
}

/* ---- 14: hourglass: the sand of this hour runs down; hours and minutes beside it --------------- */
static void face_hourglass(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    const int cx = 10;
    const rgb_t wood = RGB(120, 70, 30), glass = RGB(45, 65, 100), sand = RGB(235, 180, 80);
    gfx_fill(0);
    gfx_rect(2, 1, 17, 2, wood, 1); gfx_rect(2, 29, 17, 2, wood, 1);
    int hw[32], capt = 0, capb = 0;
    for (int y = 3; y <= 28; y++) {
        hw[y] = y <= 15 ? 1 + (15 - y) * 6 / 12 : 1 + (y - 16) * 6 / 12;
        if (y <= 15) capt += 2 * hw[y] - 1; else capb += 2 * hw[y] - 1;
    }
    int down = tm->m * 60 + tm->s;                                      /* seconds of this hour run through */
    int gb = down * capb / 3600, gt = (3599 - down) * capt / 3600, surface = 29;
    for (int y = 28; y >= 16 && gb > 0; y--) {                         /* the pile below */
        int w = 2 * hw[y] - 1, k = gb < w ? gb : w;
        for (int i = 0; i < k; i++) gfx_px(cx - k / 2 + i, y, sand);
        gb -= k; surface = y;
    }
    for (int y = 15; y >= 3 && gt > 0; y--) {                          /* what is left above */
        int w = 2 * hw[y] - 1, k = gt < w ? gt : w;
        for (int i = 0; i < k; i++) gfx_px(cx - k / 2 + i, y, sand);
        gt -= k;
    }
    if (down < 3599)                                                   /* the falling stream */
        for (int y = 16; y < surface; y++) if (((y * 3 + (int)(now / 25)) & 3) != 0) gfx_px(cx, y, sand);
    for (int y = 3; y <= 28; y++) { gfx_px(cx - hw[y], y, glass); gfx_px(cx + hw[y], y, glass); }
    char b[4];
    two(b, (unsigned)hh); gfx_text(21, 5, b, RGB(230, 230, 240));
    two(b, tm->m); gfx_text(21, 14, b, RGB(235, 180, 80));
    if (show_date) { gfx_tiny_text(21, 24, DOWN[(tm->dow + 6) % 7], RGB(110, 130, 180)); }
}

/* ---- 15: falling bricks: a digit that changes falls away and is rebuilt brick by brick --------- */
static void brick(int x, int y, uint8_t hue)
{
    gfx_px(x, y, gfx_hsv(hue, 120, 255)); gfx_px(x + 1, y, gfx_hsv(hue, 160, 230));
    gfx_rect(x, y + 1, 2, 2, gfx_hsv(hue, 230, 210), 1);
}

static void brick_digit(int i, int x0, int y0, uint8_t hue, uint32_t now)
{
    dig_t *d = &ST.d[i];
    uint32_t el = now - d->t0;
    int lead = 0;
    if (d->old >= 0) {
        lead = 420;
        if (el < 450) {                                                 /* the old one falls away */
            uint16_t g = gfx_tiny_glyph((char)('0' + d->old));
            int fall = (int)(el * el / 2600u);
            for (int r = 0; r < 5; r++)
                for (int c = 0; c < 3; c++)
                    if (g & (1u << (14 - r * 3 - c))) brick(x0 + c * 2, y0 + r * 3 + fall, hue);
        }
    }
    if (d->cur < 0) return;
    uint16_t g = gfx_tiny_glyph((char)('0' + d->cur));
    int k = 0;
    for (int r = 4; r >= 0; r--)                                       /* bottom row first */
        for (int c = 0; c < 3; c++) {
            if (!(g & (1u << (14 - r * 3 - c)))) continue;
            uint32_t start = (uint32_t)(lead + k++ * 45);
            if (el < start) continue;
            uint32_t dt = el - start;
            int ty = y0 + r * 3, y = -3 + (int)(dt * dt / 1500u);
            brick(x0 + c * 2, y > ty ? ty : y, hue);
        }
}

static void face_bricks(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    static const uint8_t HUE[4] = { 0, 28, 140, 165 };
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    for (int i = 0; i < 4; i++) track(i, v[i], now);
    gfx_fill(0);
    for (int i = 0; i < 4; i++) brick_digit(i, DX4[i], 4, HUE[i], now);
    if (ms < 500) { gfx_rect(15, 8, 2, 2, RGB(200, 200, 200), 1); gfx_rect(15, 14, 2, 2, RGB(200, 200, 200), 1); }
    if (show_date) { char b[8]; date_str(tm, b); tiny_c(23, b, RGB(150, 150, 170)); }
    gfx_rect(1, 30, (tm->s * 30 + 30) / 60, 1, RGB(60, 60, 90), 1);
}

/* ---- 16 and 17: digits over matrix rain, digits made of fire ----------------------------------- */
static int digits_hit(int x, int y, const int *v, int y0, int w, int h, int th)
{
    for (int i = 0; i < 4; i++) if (gfx_7seg_hit(x - DX4[i], y - y0, w, h, th, v[i])) return 1;
    return 0;
}

static void face_matrix(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    effects[2].frame(now);
    for (int y = 7; y < 21; y++)                                       /* dark outline, then the digits */
        for (int x = 0; x < 32; x++) {
            if (digits_hit(x, y, v, 8, 6, 11, 2)) gfx_px(x, y, RGB(160, 255, 175));
            else if (digits_hit(x + 1, y, v, 8, 6, 11, 2) || digits_hit(x - 1, y, v, 8, 6, 11, 2) ||
                     digits_hit(x, y + 1, v, 8, 6, 11, 2) || digits_hit(x, y - 1, v, 8, 6, 11, 2)) gfx_px(x, y, 0);
        }
    if (ms < 500) { gfx_rect(15, 10, 2, 2, RGB(160, 255, 175), 1); gfx_rect(15, 15, 2, 2, RGB(160, 255, 175), 1); }
    if (show_date) { char b[8]; date_str(tm, b); gfx_rect(4, 24, 24, 7, 0, 1); tiny_c(25, b, RGB(90, 230, 110)); }
}

static void face_fire(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    if (FIRE_FITS) effects[1].frame(now); else flames(now);
    fb_t *f = gfx_fb();
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            uint8_t *p = (*f)[y][x];
            int in = digits_hit(x, y, v, 13, 6, 17, 2) || (ms < 500 && x >= 15 && x <= 16 && (y == 17 || y == 18 || y == 24 || y == 25));
            if (in) { if (p[0] < 90) { p[0] = 90; p[1] = 14; p[2] = 0; } }
            else { p[0] = (uint8_t)(p[0] * 26 / 256); p[1] = (uint8_t)(p[1] * 20 / 256); p[2] = (uint8_t)(p[2] * 20 / 256); }
        }
    if (show_date) { char b[8]; date_str(tm, b); tiny_c(3, b, RGB(255, 140, 40)); }
}

/* ---- 18: LCD watch: dark segments on a lit screen, unlit segments faintly visible -------------- */
static void face_lcd(const clock_tm_t *tm, int hh, int fmt24, int show_date, unsigned ms)
{
    static const int LX[4] = { 1, 8, 18, 25 };
    const rgb_t bg = RGB(44, 54, 34), ghost = RGB(36, 45, 28), ink = RGB(4, 9, 4);
    gfx_fill(bg);
    gfx_rect(0, 0, 32, 32, RGB(12, 14, 10), 0);
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    if (!fmt24 && v[0] == 0) v[0] = 10;                                 /* 12 hour: no leading zero */
    for (int i = 0; i < 4; i++) { gfx_7seg(LX[i], 10, 6, 11, 2, 8, ghost); gfx_7seg(LX[i], 10, 6, 11, 2, v[i], ink); }
    gfx_rect(15, 12, 2, 2, ms < 500 ? ink : ghost, 1); gfx_rect(15, 17, 2, 2, ms < 500 ? ink : ghost, 1);
    gfx_7seg(19, 23, 4, 7, 1, 8, ghost); gfx_7seg(19, 23, 4, 7, 1, tm->s / 10, ink);
    gfx_7seg(25, 23, 4, 7, 1, 8, ghost); gfx_7seg(25, 23, 4, 7, 1, tm->s % 10, ink);
    if (show_date) {
        char b[3];
        gfx_tiny_text(2, 3, DOWN[(tm->dow + 6) % 7], ink);
        two(b, tm->day); gfx_tiny_text(30 - gfx_tiny_width(b), 3, b, ink);
    }
    if (!fmt24) gfx_tiny_text(3, 25, tm->h < 12 ? "AM" : "PM", ink);
}

/* ---- 19: neon sign: glowing tubes on a brick wall, the odd flicker ------------------------------ */
static void face_neon(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    neon_wall();
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    for (int i = 0; i < 4; i++) {
        int dim = (fx_hash(now / 90 + (uint32_t)i * 77u) & 63u) == 0;    /* a tube flickers now and then */
        rgb_t core = i < 2 ? RGB(255, 160, 225) : RGB(160, 250, 255), glow = i < 2 ? RGB(110, 0, 70) : RGB(0, 70, 95);
        if (dim) { core = gfx_scale(core, 90); glow = gfx_scale(glow, 90); }
        static const int NX[4] = { 2, 9, 18, 25 };                      /* 2 px apart, room for the glow */
        neon_digit(NX[i], 4, 5, 13, v[i], core, glow);
    }
    if (ms < 500) { gfx_px(15, 7, RGB(255, 160, 225)); gfx_px(16, 7, RGB(255, 160, 225)); gfx_px(15, 13, RGB(160, 250, 255)); gfx_px(16, 13, RGB(160, 250, 255)); }
    if (show_date) {
        char b[8]; date_str(tm, b);
        int x = (32 - gfx_tiny_width(b)) / 2;
        gfx_tiny_text(x, 23, b, RGB(255, 230, 120));
    } else {
        int len = (tm->s * 28 + 30) / 60;
        gfx_rect(2, 23, len, 1, RGB(210, 120, 255), 1);
        gfx_rect(2, 22, len, 1, RGB(50, 10, 70), 1); gfx_rect(2, 24, len, 1, RGB(50, 10, 70), 1);
    }
}

/* ---- 20: dice: the pips show the digits (7, 8 and 9 use the full 3 x 3 grid) -------------------- */
static void die(int x0, int y0, uint16_t pips, rgb_t body)
{
    gfx_rect(x0, y0, 14, 14, body, 1);
    gfx_px(x0, y0, 0); gfx_px(x0 + 13, y0, 0); gfx_px(x0, y0 + 13, 0); gfx_px(x0 + 13, y0 + 13, 0);
    for (int k = 0; k < 9; k++)
        if (pips & (1u << (8 - k))) gfx_rect(x0 + 2 + (k % 3) * 4, y0 + 2 + (k / 3) * 4, 2, 2, RGB(255, 255, 255), 1);
}

static void face_dice(const clock_tm_t *tm, int hh, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    gfx_fill(0);
    for (int i = 0; i < 4; i++) {
        track(i, v[i], now);
        uint32_t el = now - ST.d[i].t0;
        int x = (i & 1) ? 17 : 1, y = (i & 2) ? 17 : 1;
        uint16_t p = PIPS[v[i]];
        if (el < 650) {                                                 /* rolling */
            uint32_t h = fx_hash(now / 70 + (uint32_t)i * 31u);
            p = PIPS[1 + h % 6u];
            x += (int)(h >> 8 & 2) - 1; y += (int)(h >> 9 & 2) - 1;
        }
        die(x, y, p, i < 2 ? RGB(150, 25, 35) : RGB(25, 60, 170));
    }
    if (ms < 500) gfx_rect(15, 15, 2, 2, RGB(200, 200, 200), 1);
}

/* ---- 21: moon phase (from the date) over the time ------------------------------------------------ */
static void face_moon(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    static const int8_t CRATER[4][3] = { { -5, -4, 3 }, { 4, 5, 2 }, { 6, -7, 2 }, { -2, 8, 2 } };   /* half px */
    uint8_t ph = moon_phase(tm);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            uint32_t h = fx_hash((uint32_t)(y * 32 + x) * 5u);
            gfx_px(x, y, (h >> 27) == 0 ? gfx_scale(RGB(170, 170, 210), sin8[(uint8_t)(now / 12 + (h >> 8))] / 3) : 0);
        }
    for (int y = 3; y <= 19; y++)                                       /* radius 8, centre (15.5, 11) */
        for (int x = 7; x <= 24; x++) {
            int dx = x * 2 - 31, dy = (y - 11) * 2;
            if (dx * dx + dy * dy > 16 * 16) continue;
            int w = (int)fx_isqrt((unsigned)(16 * 16 - dy * dy)), xt = w * CS(ph) / 128;
            int lit = ph < 128 ? dx > xt : dx < -xt;
            rgb_t c = RGB(16, 18, 30);
            if (lit) {
                c = RGB(235, 230, 205);
                for (int k = 0; k < 4; k++) {
                    int cx = dx - CRATER[k][0] * 2, cy = dy - CRATER[k][1] * 2;
                    if (cx * cx + cy * cy <= CRATER[k][2] * CRATER[k][2] * 4) c = RGB(180, 175, 155);
                }
            }
            gfx_px(x, y, c);
        }
    char b[6];
    hhmm(b, hh, tm->m);
    text_c(23, b, RGB(200, 210, 255));
    if (show_date) {
        char d[3]; two(d, tm->day);
        gfx_tiny_text(1, 1, d, RGB(120, 130, 170));
        gfx_tiny_text(31 - gfx_tiny_width(DOWN[(tm->dow + 6) % 7]), 1, DOWN[(tm->dow + 6) % 7], RGB(120, 130, 170));
    }
}

/* ---- 22: orbit: the hour is a planet round the sun, the minute its moon, the second a comet ----- */
static void face_orbit(const clock_tm_t *tm, uint32_t now, unsigned ms)
{
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) gfx_px(x, y, (fx_hash((uint32_t)(y * 32 + x) * 3u) >> 27) == 0 ? RGB(25, 25, 40) : 0);
    for (int i = 0; i < 12; i++) {
        uint8_t a = (uint8_t)(i * 256 / 12);
        gfx_px(16 + SN(a) * 15 / 128, 16 - CS(a) * 15 / 128, i % 3 ? RGB(70, 70, 100) : RGB(170, 170, 220));
    }
    for (int a = 0; a < 256; a += 6) gfx_px_add(16 + SN(a) * 11 / 128, 16 - CS(a) * 11 / 128, RGB(20, 40, 70));   /* the planet's orbit */
    for (int y = 12; y <= 20; y++)                                     /* the sun's glow */
        for (int x = 12; x <= 20; x++) {
            int d2 = (x - 16) * (x - 16) + (y - 16) * (y - 16);
            if (d2 < 20) gfx_px_add(x, y, gfx_scale(RGB(255, 140, 20), (uint8_t)((20 - d2) * 6)));
        }
    for (int k = 0; k < 8; k++) {                                       /* the comet and its tail */
        uint32_t sm = (uint32_t)tm->s * 1000u + ms;
        uint8_t a = (uint8_t)((sm + 60000u - (uint32_t)k * 250u) % 60000u * 256u / 60000u);
        gfx_px_add(16 + SN(a) * 14 / 128, 16 - CS(a) * 14 / 128, gfx_scale(RGB(255, 90, 60), (uint8_t)(255 - k * 30)));
    }
    gfx_circle(16, 16, 2, RGB(255, 200, 40), 1);
    gfx_px(16, 16, RGB(255, 255, 220));
    uint8_t ha = (uint8_t)((tm->h % 12) * 256 / 12 + tm->m * 256 / 720);
    int px = 16 + SN(ha) * 11 / 128, py = 16 - CS(ha) * 11 / 128;
    gfx_circle(px, py, 1, RGB(60, 170, 255), 1);
    gfx_px(px, py, RGB(150, 220, 255));
    uint8_t ma = (uint8_t)(tm->m * 256 / 60 + tm->s * 256 / 3600);
    for (int a = 0; a < 256; a += 32) gfx_px_add(px + SN(a) * 4 / 128, py - CS(a) * 4 / 128, RGB(25, 25, 30));
    gfx_px(px + SN(ma) * 4 / 128, py - CS(ma) * 4 / 128, RGB(240, 240, 240));
    (void)now;
}

/* ---- 23: progress: how much of the day, week, month and year has gone ------------------------- */
static void face_progress(const clock_tm_t *tm, int hh, int show_date)
{
    static const char *const LB[4] = { "D", "W", "M", "Y" };
    static const rgb_t COL[4] = { RGB(255, 200, 60), RGB(90, 230, 110), RGB(80, 190, 255), RGB(230, 100, 255) };
    unsigned f[4];
    progress_of(tm, f);
    gfx_fill(0);
    char b[6];
    hhmm(b, hh, tm->m);
    gfx_tiny_text(1, 1, b, RGB(230, 230, 240));
    if (show_date) { char d[3]; two(d, tm->day); gfx_tiny_text(31 - gfx_tiny_width(d), 1, d, RGB(130, 140, 180)); }
    for (int i = 0; i < 4; i++) {
        unsigned v = f[i] > 1000u ? 1000u : f[i], fill = v * 25u, full = fill / 1000u;
        int y = 8 + i * 6;
        wtext(0, y, LB[i], gfx_scale(COL[i], 200), 1);
        gfx_rect(7, y + 1, 25, 3, gfx_scale(COL[i], 30), 1);
        gfx_rect(7, y + 1, (int)full, 3, COL[i], 1);
        if (full < 25) gfx_rect(7 + (int)full, y + 1, 1, 3, gfx_scale(COL[i], (uint8_t)(30 + (fill % 1000u) * 225u / 1000u)), 1);
    }
}

/* ---- 24: colour code: the time as a colour (hour = red, minute = green, second = blue) ---------- */
static void face_colour(const clock_tm_t *tm, int hh, int show_date)
{
    static const char HEX[] = "0123456789ABCDEF";
    unsigned r = tm->h * 255u / 23u, g = tm->m * 255u / 59u, b = tm->s * 255u / 59u;
    gfx_fill(RGB(r * 3 / 5, g * 3 / 5, b * 3 / 5));
    unsigned lum = (r * 3u + g * 6u + b) / 10u * 3u / 5u;
    rgb_t ink = lum > 105 ? RGB(10, 10, 10) : RGB(255, 255, 255);
    char t[6], h[7] = { HEX[r >> 4], HEX[r & 15], HEX[g >> 4], HEX[g & 15], HEX[b >> 4], HEX[b & 15], 0 };
    hhmm(t, hh, tm->m);
    text_c(6, t, ink);
    tiny_c(17, h, ink);
    if (show_date) { char d[8]; date_str(tm, d); tiny_c(25, d, ink); }
}

/* ---- 25: Roman numerals ------------------------------------------------------------------------- */
static void face_roman(const clock_tm_t *tm, int hh, int show_date)
{
    char b[12];
    gfx_fill(0);
    roman((unsigned)hh, b); text_c(3, b, RGB(255, 190, 60));
    gfx_rect(7, 12, 18, 1, RGB(90, 60, 15), 1); gfx_px(16, 12, RGB(255, 190, 60)); gfx_px(15, 12, RGB(255, 190, 60));
    roman(tm->m, b); tiny_c(15, b, RGB(235, 225, 210));
    roman(tm->s, b); tiny_c(21, b, RGB(120, 100, 80));
    if (show_date) {
        char d[12], m[8];
        roman(tm->day, d); roman(tm->mon, m);
        int w = gfx_tiny_width(d) + 3 + gfx_tiny_width(m), x = (32 - w) / 2;
        x = gfx_tiny_text(x, 27, d, RGB(150, 120, 70)) + 2;
        gfx_tiny_text(x, 27, m, RGB(150, 120, 70));
    }
}

/* ---- dispatch ----------------------------------------------------------------------------------- */
static void face(unsigned style, const clock_tm_t *tm, int hh, int fmt24, int show_date, uint32_t now, unsigned ms)
{
    switch (style) {
    case 0:  face_words(tm, now); break;
    case 1:  face_berlin(tm); break;
    case 2:  face_fibonacci(tm); break;
    case 3:  face_morph(tm, hh, show_date, now, ms); break;
    case 4:  face_hourglass(tm, hh, show_date, now); break;
    case 5:  face_bricks(tm, hh, show_date, now, ms); break;
    case 6:  face_matrix(tm, hh, show_date, now, ms); break;
    case 7:  face_fire(tm, hh, show_date, now, ms); break;
    case 8:  face_lcd(tm, hh, fmt24, show_date, ms); break;
    case 9:  face_neon(tm, hh, show_date, now, ms); break;
    case 10: face_dice(tm, hh, now, ms); break;
    case 11: face_moon(tm, hh, show_date, now); break;
    case 12: face_orbit(tm, now, ms); break;
    case 13: face_progress(tm, hh, show_date); break;
    case 14: face_colour(tm, hh, show_date); break;
    default: face_roman(tm, hh, show_date); break;
    }
}

#else /* FX_WIDE */
/* ==== wide panels (2:1 and longer strips): every face laid out from the drawing size ================== */

/* HH:MM in 7 segments: digits w x h, segments th thick, g px between the two of a pair, cg round the colon */
typedef struct { int x, y, w, h, th, g, cg; } tbox_t;

static int tb_x(const tbox_t *b, int i) { return b->x + i * b->w + (i > 0) * b->g + (i > 1) * b->cg + (i > 2) * b->g; }
static int tb_width(const tbox_t *b) { return 4 * b->w + 2 * b->g + b->cg; }

/* the largest digits (about 6 : 11, at most 3 : 1 tall) for a w x h box, centred in it */
static void tb_fit(tbox_t *b, int x, int y, int w, int h)
{
    int th = (h + 6) / 8, dw = 1, g = 1, cg = 3;
    for (; th > 0; th--) {
        g = th > 2 ? 2 : 1; cg = th + 2 * g;
        dw = (h * 6 + 5) / 11;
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

/* HH:MM (t) and, if secs, the seconds beside it two thirds as tall (s; s->w = 0 when they would make the time
   much smaller), as large as fits a w x h box, centred */
static void fit_ts(tbox_t *t, tbox_t *s, int x, int y, int w, int h, int secs)
{
    s->w = 0;
    tb_fit(t, x, y, w, h);
    if (!secs) return;
    tbox_t u = *t;
    int sw = 0;
    for (int k = 0; k < 2; k++) {
        s->h = u.h * 2 / 3; s->w = u.w * 2 / 3 > 2 ? u.w * 2 / 3 : 2; s->g = u.g;
        s->th = u.th > 1 && s->h >= 9 ? u.th - (u.th > 2) : 1;
        sw = 2 * s->w + s->g + u.cg;
        tb_fit(&u, x, y, w - sw, h);
    }
    if (u.w * 4 < t->w * 3) { s->w = 0; return; }
    s->h = u.h * 2 / 3;
    u.x = x + (w - tb_width(&u) - sw) / 2;
    s->x = u.x + tb_width(&u) + u.cg; s->y = u.y + u.h - s->h;
    *t = u;
}

/* where HH:MM (and the seconds) and the date go in a box: the date beside them, in the largest of its formats
   that leaves the digits largest, or one line under them (over them: top). db = the date's box x, y, w, h
   (w = 0: no date); tres = rows kept free under the digits */
static void lay_tsd(tbox_t *t, tbox_t *s, int *db, int x, int y, int w, int h, int secs, int show_date,
                    const char *a, const char *b, int tres, int top)
{
    db[2] = 0;
    fit_ts(t, s, x, y, w, h - tres, secs);
    if (!show_date) return;
    tbox_t t0 = *t, s0 = *s;
    int gap = h / 4 < 3 ? 3 : h / 4, best = -1, dh;
    for (int lim = GFX_W, wb; (wb = date_put(0, 0, lim, h, a, b, 0, 0, 0, &dh)) > 0; lim = wb - 1) {   /* beside */
        tbox_t t1, s1;
        fit_ts(&t1, &s1, x, y, w - wb - gap, h - tres, secs);
        if (t1.w * t1.h * 8 <= best * 9) continue;          /* a smaller date must buy larger digits */
        best = t1.w * t1.h;
        int tw = s1.w ? s1.x + 2 * s1.w + s1.g - t1.x : tb_width(&t1), nx = x + (w - tw - gap - wb) / 2;
        s1.x += nx - t1.x; t1.x = nx;
        *t = t1; *s = s1;
        db[0] = nx + tw + gap; db[1] = y; db[2] = wb; db[3] = h;
    }
    for (int lh = 7; lh >= 5; lh -= 2) {                                       /* one line under (over) them */
        int hl;
        if (!date_put(0, 0, w, lh, a, b, 0, 0, 0, &hl)) continue;
        int hu = hl + (hl > 5 ? 2 : 1);
        tbox_t t2, s2;
        fit_ts(&t2, &s2, x, y + (top ? hu : 0), w, h - hu - tres, secs);
        if (t2.w * t2.h * 8 <= best * 9) continue;
        best = t2.w * t2.h;
        *t = t2; *s = s2;
        db[0] = x; db[1] = top ? y : y + h - hl; db[2] = w; db[3] = hl;
    }
    if (best * 3 < t0.w * t0.h) { *t = t0; *s = s0; db[2] = 0; }             /* the time comes first */
}
static void lay_td(tbox_t *t, int *db, int x, int y, int w, int h, int show_date, const char *a, const char *b, int tres, int top)
{
    tbox_t s;
    lay_tsd(t, &s, db, x, y, w, h, 0, show_date, a, b, tres, top);
}

static void tb_digits(const tbox_t *t, int hh, int mm, rgb_t ch, rgb_t cm)
{
    int v[4] = { hh / 10, hh % 10, mm / 10, mm % 10 };
    for (int i = 0; i < 4; i++) gfx_7seg(tb_x(t, i), t->y, t->w, t->h, t->th, v[i], i < 2 ? ch : cm);
}

static void day_month(char *b, const clock_tm_t *tm)                   /* "22.11" */
{
    two(b, tm->day); b[2] = '.'; two(b + 3, tm->mon);
}

/* the time (and the date) as large as fits in columns x .. x + w - 1, beside a square motif; when there is no
   room for both, the date wins if the motif shows the time (motif_time) */
static void w_info(int x, int w, int hh, const clock_tm_t *tm, int show_date, int motif_time, int colon,
                   rgb_t ch, rgb_t cm, rgb_t cc, rgb_t cd)
{
    char dm[6], b[3];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    tbox_t t; int db[4], dh;
    lay_td(&t, db, x, 0, w, GFX_H, show_date, dw, dm, 0, 0);
    if (t.w >= 4 && t.h >= 9) {                                                /* a row of digits */
        tb_digits(&t, hh, tm->m, ch, cm);
        if (colon) tb_colon(&t, cc);
        if (db[2]) date_put(db[0], db[1], db[2], db[3], dw, dm, cd, gfx_scale(cd, 170), 1, &dh);
        return;
    }
    if (show_date && motif_time) {                                             /* the date alone */
        if (gfx_tiny_width(dm) > w) dm[2] = 0;                                 /* no room for the month */
        date_put(x, 0, w, GFX_H, dw, dm, cd, gfx_scale(cd, 170), 1, &dh);
        return;
    }
    if (show_date && GFX_H < 2 * 7 + 2 + 6) {                                  /* HH:MM small, the date under it */
        char tb[6];
        two(tb, (unsigned)hh); tb[2] = ':'; two(tb + 3, tm->m);
        int y = (GFX_H - 12) / 2, xx = x + (w - gfx_tiny_width(tb)) / 2;
        two(b, (unsigned)hh); xx = gfx_tiny_text(xx, y, b, ch);
        xx = gfx_tiny_text(xx, y, ":", cc);
        two(b, tm->m); gfx_tiny_text(xx, y, b, cm);
        if (gfx_tiny_width(dm) > w) dm[2] = 0;
        date_put(x, y + 7, w, 5, dm, "", cd, cd, 1, &dh);
        return;
    }
    int lh = GFX_H >= 17 ? 7 : 5, sh = show_date ? 6 : 0;                      /* hours over minutes */
    int y = (GFX_H - 2 * lh - 2 - sh) / 2;
    two(b, (unsigned)hh);
    if (lh == 7) gfx_text(x + (w - gfx_text_width(b)) / 2, y, b, ch); else gfx_tiny_text(x + (w - gfx_tiny_width(b)) / 2, y, b, ch);
    two(b, tm->m);
    if (lh == 7) gfx_text(x + (w - gfx_text_width(b)) / 2, y + lh + 2, b, cm); else gfx_tiny_text(x + (w - gfx_tiny_width(b)) / 2, y + lh + 2, b, cm);
    if (sh) {
        if (gfx_tiny_width(dm) > w) dm[2] = 0;
        date_put(x, y + 2 * lh + 3, w, 5, dm, "", cd, cd, 1, &dh);
    }
}

/* ---- 10: the time in words, in the largest letters the phrase fits ------------------------------ */
static int words_w(const char *s, int sc) { return sc ? gfx_text_width(s) * sc : wtext(0, 0, s, 0, 0); }

static void face_words(const clock_tm_t *tm, uint32_t now)
{
    static const char *const MW[7] = { "", "FIVE", "TEN", "QUARTER", "TWENTY", "TWENTY", "HALF" };
    const rgb_t dim = RGB(90, 110, 165), mw = RGB(225, 235, 255), hw = RGB(255, 185, 70);
    const char *ln[4]; rgb_t lc[4]; int n = 0;
    int m5 = tm->m / 5, h = tm->h % 12;
    if (m5 > 6) h = (h + 1) % 12;
    gfx_fill(0);
    if (m5 == 0) { ln[n] = "IT IS"; lc[n++] = dim; ln[n] = HOURW[h]; lc[n++] = hw; ln[n] = "O'CLOCK"; lc[n++] = dim; }
    else {
        int k = m5 <= 6 ? m5 : 12 - m5;
        ln[n] = MW[k]; lc[n++] = mw;
        if (k == 5) { ln[n] = "FIVE"; lc[n++] = mw; }
        ln[n] = m5 <= 6 ? "PAST" : "TO"; lc[n++] = dim;
        ln[n] = HOURW[h]; lc[n++] = hw;
    }
    /* the 5 x 7 font as large as the phrases fit in lines across the width, else the 3 x 5 one, lines closer
       together if that is what it takes */
    int sc = GFX_H / 7, gap = 0, sp = 0, fh = 5, nl = 1, li[4], lw[4] = { 0 };
    for (;; sc--) {
        int ok = 0;
        fh = sc ? 7 * sc : 5;
        for (gap = sc ? 2 * sc : 1; gap >= (sc ? sc : 0); gap--) {
            int cur = 0;
            sp = sc ? 4 * sc : gap ? 3 : 2;
            nl = 1; ok = 1;
            for (int i = 0; i < n; i++) {
                int wi = words_w(ln[i], sc);
                if (wi > GFX_W - 2) { ok = 0; break; }
                if (cur && cur + sp + wi > GFX_W - 2) { lw[nl - 1] = cur; nl++; cur = wi; } else cur += (cur ? sp : 0) + wi;
                li[i] = nl - 1;
            }
            lw[nl - 1] = cur;
            if (ok && nl * fh + (nl - 1) * gap <= GFX_H) break;
            ok = 0;
        }
        if (ok || !sc) break;
    }
    int tot = nl * fh + (nl - 1) * gap, below = tot + 2 <= GFX_H;            /* room for the minute dots under it */
    int y0 = ((below ? GFX_H - 2 : GFX_H) - tot) / 2, x = 0, last = -1;
    for (int i = 0; i < n; i++) {
        if (li[i] != last) { last = li[i]; x = (GFX_W - lw[last]) / 2; }
        int y = y0 + last * (fh + gap);
        if (sc) x = text_sc(x, y, ln[i], lc[i], sc) - sc + sp;
        else x += wtext(x, y, ln[i], lc[i], 1) + sp;
    }
    int extra = tm->m % 5;                                             /* minutes past the five */
    for (int i = 0; i < extra; i++) {
        rgb_t c = gfx_scale(RGB(255, 185, 70), (uint8_t)(170 + SN(now / 6 + i * 40) / 2));
        if (below) gfx_px(GFX_W / 2 - extra * 2 + i * 4 + 1, GFX_H - 1, c);
        else gfx_px(x - sp + 2 + i * 3, y0 + last * (fh + gap) + fh / 2, c);
    }
}

/* ---- 11: Berlin clock: the seconds lamp beside the four rows of lamps (on top when the width is short) ---- */
static void face_berlin(const clock_tm_t *tm)
{
    const rgb_t R = RGB(255, 40, 25), Y = RGB(255, 190, 0), r = RGB(30, 5, 3), y = RGB(32, 22, 0);
    int lr = GFX_H / 5, gap = GFX_H >= 24 ? 2 : 1, x0 = 2 * lr + 3, y0 = 0;
    if ((GFX_W - x0 - 10) / 11 < 2) { lr = 1; x0 = 0; y0 = 4; }                /* the 11 lamps need the width */
    int rh = (GFX_H - y0 - 3 * gap) / 4, rw = GFX_W - x0;
    y0 += (GFX_H - y0 - 4 * rh - 3 * gap) / 2;
    int w4 = (rw - 3 * 2) / 4, w11 = (rw - 10) / 11, o4 = x0 + (rw - 4 * w4 - 6) / 2, o11 = x0 + (rw - 11 * w11 - 10) / 2;
    gfx_fill(0);
    if (x0) gfx_circle(lr + 1, GFX_H / 2, lr, (tm->s & 1) ? y : Y, 1);
    else gfx_circle(GFX_W / 2, 1, 1, (tm->s & 1) ? y : Y, 1);
    for (int i = 0; i < 4; i++) {
        gfx_rect(o4 + i * (w4 + 2), y0, w4, rh, i < tm->h / 5 ? R : r, 1);
        gfx_rect(o4 + i * (w4 + 2), y0 + rh + gap, w4, rh, i < tm->h % 5 ? R : r, 1);
        gfx_rect(o4 + i * (w4 + 2), y0 + 3 * (rh + gap), w4, rh, i < tm->m % 5 ? Y : y, 1);
    }
    for (int i = 0; i < 11; i++) {
        int quarter = i % 3 == 2;
        gfx_rect(o11 + i * (w11 + 1), y0 + 2 * (rh + gap), w11, rh, i < tm->m / 5 ? (quarter ? R : Y) : (quarter ? r : y), 1);
    }
}

/* ---- 12: Fibonacci clock as tall as the panel, the extra minutes beside it; on long strips the time too ---- */
static void face_fibonacci(const clock_tm_t *tm, int hh, int show_date)
{
    int hm, mm;
    fib_masks(tm, &hm, &mm);
    int key = GFX_W >= 4 * GFX_H, u = GFX_H / 5;
    if (u * 8 + 5 > GFX_W) u = (GFX_W - 5) / 8;
    int fw = 8 * u + 4, x0 = key ? GFX_H / 4 : (GFX_W - fw) / 2, y0 = (GFX_H - 5 * u) / 2;
    gfx_fill(0);
    for (int k = 0; k < 5; k++)
        gfx_rect(x0 + FIB_X[k] * u, y0 + FIB_Y[k] * u, FIB_V[k] * u - 1, FIB_V[k] * u - 1, fib_colour(hm, mm, k), 1);
    int dp = GFX_H >= 24 ? 4 : 3, dy = (GFX_H - 4 * dp + 2) / 2;               /* the minutes past the five */
    for (int i = 0; i < 4; i++) gfx_rect(x0 + 8 * u + 2, dy + i * dp, 2, 2, i < tm->m % 5 ? RGB(230, 230, 230) : RGB(30, 30, 30), 1);
    if (key) {
        int x = x0 + fw + GFX_H / 2;
        w_info(x, GFX_W - x, hh, tm, show_date, 0, 1, RGB(255, 50, 40), RGB(40, 210, 70), RGB(50, 110, 255), RGB(150, 150, 170));
    }
}

/* ---- 13: morphing digits: HH:MM, the seconds beside, the date where it fits --------------------- */
#define MORPH_N ((FX_SCRATCH_BYTES / 2 - sizeof(cstate_t)) / 4)                /* points a digit can have */
#define MP ((int8_t *)((uint8_t *)fx_scratch() + FX_SCRATCH_BYTES / 2 + sizeof(cstate_t)))

static void morph_digit(int i, int x0, int y0, int w, int h, int th, uint32_t now, uint32_t dur, rgb_t col)
{
    dig_t *d = &ST.d[i];
    uint32_t el = now - d->t0;
    if (el >= dur || d->old == d->cur) { gfx_7seg(x0, y0, w, h, th, d->cur, col); return; }
    int8_t *ox = MP, *oy = MP + MORPH_N, *nx = MP + 2 * MORPH_N, *ny = MP + 3 * MORPH_N;
    int no = 0, nn = 0;
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++) {
            if (d->old >= 0 && no < (int)MORPH_N && gfx_7seg_hit(px, py, w, h, th, d->old)) { ox[no] = (int8_t)px; oy[no++] = (int8_t)py; }
            if (nn < (int)MORPH_N && gfx_7seg_hit(px, py, w, h, th, d->cur)) { nx[nn] = (int8_t)px; ny[nn++] = (int8_t)py; }
        }
    int p = (int)(el * 256u / dur), e = smooth(p);
    for (int k = 0; k < no; k++) gfx_px(x0 + ox[k], y0 + oy[k], gfx_scale(col, (uint8_t)((256 - e) * 3 / 4)));
    rgb_t fly = fx_mix(col, RGB(255, 255, 255), SN(p / 2) > 0 ? SN(p / 2) * 2 : 0);
    for (int k = 0; k < nn; k++) {
        int sx = no ? ox[k * no / nn] : w / 2, sy = no ? oy[k * no / nn] : h / 2;
        int x = sx * 256 + (nx[k] - sx) * e, y = sy * 256 + (ny[k] - sy) * e;
        gfx_px(x0 + ((x + 128) >> 8), y0 + ((y + 128) >> 8), fly);
    }
}

static void face_morph(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    for (int i = 0; i < 6; i++) track(i, v[i], now);
    char dm[6];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    tbox_t t, s; int db[4], dh;
    lay_tsd(&t, &s, db, 0, 0, GFX_W, GFX_H, 1, show_date, dw, dm, 0, 0);
    gfx_fill(0);
    for (int i = 0; i < 4; i++) morph_digit(i, tb_x(&t, i), t.y, t.w, t.h, t.th, now, 700, i < 2 ? RGB(60, 200, 255) : RGB(255, 90, 200));
    if (ms < 500) tb_colon(&t, RGB(200, 200, 220));
    if (s.w) {
        morph_digit(4, s.x, s.y, s.w, s.h, s.th, now, 400, RGB(255, 210, 60));
        morph_digit(5, s.x + s.w + s.g, s.y, s.w, s.h, s.th, now, 400, RGB(255, 210, 60));
    }
    if (db[2]) date_put(db[0], db[1], db[2], db[3], dw, dm, RGB(120, 140, 190), RGB(90, 105, 150), 1, &dh);
}

/* ---- 14: hourglass as tall as the panel, the time beside it ------------------------------------- */
static void face_hourglass(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    const rgb_t wood = RGB(120, 70, 30), glass = RGB(45, 65, 100), sand = RGB(235, 180, 80);
    int top = GFX_H >= 24, wb = GFX_H >= 24 ? 2 : 1, gt = top + wb, gbot = GFX_H - 1 - top - wb;
    int mid = (gt + gbot) / 2, hwm = GFX_H * 6 / 32, cx = hwm + 4;
    gfx_fill(0);
    gfx_rect(cx - hwm - 2, top, 2 * hwm + 5, wb, wood, 1); gfx_rect(cx - hwm - 2, gbot + 1, 2 * hwm + 5, wb, wood, 1);
    int hw[GFX_H], capt = 0, capb = 0;
    for (int y = gt; y <= gbot; y++) {
        hw[y] = y <= mid ? 1 + (mid - y) * hwm / (mid - gt) : 1 + (y - mid - 1) * hwm / (gbot - mid - 1);
        if (y <= mid) capt += 2 * hw[y] - 1; else capb += 2 * hw[y] - 1;
    }
    int down = tm->m * 60 + tm->s;                                      /* seconds of this hour run through */
    int gb = down * capb / 3600, gtop = (3599 - down) * capt / 3600, surface = gbot + 1;
    for (int y = gbot; y > mid && gb > 0; y--) {                       /* the pile below */
        int w = 2 * hw[y] - 1, k = gb < w ? gb : w;
        for (int i = 0; i < k; i++) gfx_px(cx - k / 2 + i, y, sand);
        gb -= k; surface = y;
    }
    for (int y = mid; y >= gt && gtop > 0; y--) {                      /* what is left above */
        int w = 2 * hw[y] - 1, k = gtop < w ? gtop : w;
        for (int i = 0; i < k; i++) gfx_px(cx - k / 2 + i, y, sand);
        gtop -= k;
    }
    if (down < 3599)                                                   /* the falling stream */
        for (int y = mid + 1; y < surface; y++) if (((y * 3 + (int)(now / 25)) & 3) != 0) gfx_px(cx, y, sand);
    for (int y = gt; y <= gbot; y++) { gfx_px(cx - hw[y], y, glass); gfx_px(cx + hw[y], y, glass); }
    int x = cx + hwm + 5;
    w_info(x, GFX_W - x, hh, tm, show_date, 0, 1, RGB(230, 230, 240), RGB(235, 180, 80), RGB(120, 70, 30), RGB(110, 130, 180));
}

/* ---- 15: falling bricks: digits of bricks as tall as fit, HH MM (and SS on long strips) ---------- */
static struct { int bw, bh; } bk;

static void brick(int x, int y, uint8_t hue)
{
    gfx_rect(x, y, (bk.bw + 1) / 2, 1, gfx_hsv(hue, 120, 255), 1); gfx_rect(x + (bk.bw + 1) / 2, y, bk.bw / 2, 1, gfx_hsv(hue, 160, 230), 1);
    gfx_rect(x, y + 1, bk.bw, bk.bh - 1, gfx_hsv(hue, 230, 210), 1);
}

static void brick_digit(int i, int x0, int y0, uint8_t hue, uint32_t now)
{
    dig_t *d = &ST.d[i];
    uint32_t el = now - d->t0;
    int lead = 0;
    if (d->old >= 0) {
        lead = 420;
        if (el < 450) {                                                 /* the old one falls away */
            uint16_t g = gfx_tiny_glyph((char)('0' + d->old));
            int fall = (int)(el * el / 2600u);
            for (int r = 0; r < 5; r++)
                for (int c = 0; c < 3; c++)
                    if (g & (1u << (14 - r * 3 - c))) brick(x0 + c * bk.bw, y0 + r * bk.bh + fall, hue);
        }
    }
    if (d->cur < 0) return;
    uint16_t g = gfx_tiny_glyph((char)('0' + d->cur));
    int k = 0;
    for (int r = 4; r >= 0; r--)                                       /* bottom row first */
        for (int c = 0; c < 3; c++) {
            if (!(g & (1u << (14 - r * 3 - c)))) continue;
            uint32_t start = (uint32_t)(lead + k++ * 45);
            if (el < start) continue;
            uint32_t dt = el - start;
            int ty = y0 + r * bk.bh, y = -bk.bh + (int)(dt * dt / 1500u);
            brick(x0 + c * bk.bw, y > ty ? ty : y, hue);
        }
}

static void face_bricks(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    static const uint8_t HUE[4] = { 0, 28, 140, 165 };
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    char dm[6];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    int dh, wd = show_date ? date_put(0, 0, GFX_W, GFX_H, dw, dm, 0, 0, 0, &dh) + GFX_H / 4 : 0;
    int n = 4, under = 0, rows = GFX_H - 1;                                    /* rows for the bricks */
    for (;;) {                                /* bricks as tall as fit, up to half as wide again as tall */
        bk.bh = rows / 5; bk.bw = bk.bh * 3 / 2;
        int room = (GFX_W - wd - (bk.bh + 3) - 2) / 4;                         /* a digit is 3 bricks */
        if (bk.bw * 3 > room) bk.bw = room / 3;
        if (bk.bw >= (bk.bh + 1) / 2 && bk.bw >= 2) break;
        if (wd) { wd = 0; under = 1; rows = GFX_H - 6; continue; }
        if (bk.bw < 1) bk.bw = 1;
        break;
    }
    int dwid = 3 * bk.bw, cg = bk.bh + 3, tot = n * dwid + n / 2 + (n / 2 - 1) * cg;
    int x = (GFX_W - tot - wd) / 2, y0 = under ? 0 : (rows - 5 * bk.bh) / 2;
    for (int i = 0; i < n; i++) track(i, v[i], now);
    gfx_fill(0);
    for (int i = 0; i < n; i++) {
        if (i && !(i & 1)) {                                                   /* a colon between the pairs */
            if (ms < 500) {
                int cs = bk.bw > 2 ? 2 : 1;
                gfx_rect(x + (cg - cs) / 2, y0 + bk.bh * 3 / 2, cs, cs, RGB(200, 200, 200), 1);
                gfx_rect(x + (cg - cs) / 2, y0 + bk.bh * 7 / 2 - cs, cs, cs, RGB(200, 200, 200), 1);
            }
            x += cg;
        }
        brick_digit(i, x, y0, HUE[i], now);
        x += dwid + (i & 1 ? 0 : 1);
    }
    if (under) {
        char b[8]; date_str(tm, b);
        gfx_tiny_text((GFX_W - gfx_tiny_width(b)) / 2, GFX_H - 5, b, RGB(150, 150, 170));
    } else if (wd) {
        date_put(x + GFX_H / 4, 0, wd - GFX_H / 4, GFX_H, dw, dm, RGB(150, 150, 170), RGB(110, 110, 140), 1, &dh);
    }
    if (!under) gfx_rect(0, GFX_H - 1, (tm->s * GFX_W + 30) / 60, 1, RGB(60, 60, 90), 1);
}

/* ---- 16 and 17: digits over matrix rain, digits made of fire ----------------------------------- */
static int digits_hit(int x, int y, const int *v, const tbox_t *t)          /* cheap: one digit at most */
{
    if (y < t->y || y >= t->y + t->h) return 0;
    for (int i = 0; i < 4; i++) {
        int dx = x - tb_x(t, i);
        if (dx < 0) return 0;
        if (dx < t->w) return gfx_7seg_hit(dx, y - t->y, t->w, t->h, t->th, v[i]);
    }
    return 0;
}

static void face_matrix(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    char dm[6];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    tbox_t t; int db[4], dh;
    lay_td(&t, db, 0, 0, GFX_W, GFX_H, show_date, dw, dm, 0, 0);
    effects[2].frame(now);
    int x1 = t.x + tb_width(&t);
    for (int y = t.y - 1; y <= t.y + t.h; y++)                                 /* dark outline, then the digits */
        for (int x = t.x - 1; x <= x1; x++) {
            if (digits_hit(x, y, v, &t)) gfx_px(x, y, RGB(160, 255, 175));
            else if (digits_hit(x + 1, y, v, &t) || digits_hit(x - 1, y, v, &t) ||
                     digits_hit(x, y + 1, v, &t) || digits_hit(x, y - 1, v, &t)) gfx_px(x, y, 0);
        }
    if (ms < 500) tb_colon(&t, RGB(160, 255, 175));
    if (db[2]) {
        int dwid = date_put(db[0], db[1], db[2], db[3], dw, dm, 0, 0, 0, &dh);
        gfx_rect(db[0] + (db[2] - dwid) / 2 - 1, db[1] + (db[3] - dh) / 2 - 1, dwid + 2, dh + 2, 0, 1);
        date_put(db[0], db[1], db[2], db[3], dw, dm, RGB(90, 230, 110), RGB(60, 170, 80), 1, &dh);
    }
}

static void face_fire(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    char dm[6];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    tbox_t t; int db[4], dh;
    lay_td(&t, db, 0, 0, GFX_W, GFX_H, show_date, dw, dm, 0, 1);              /* the date over the flames */
    t.y = GFX_H - t.h;                                                         /* the digits stand in the fire */
    if (FIRE_FITS) effects[1].frame(now); else flames(now);
    fb_t *f = gfx_fb();
    int cx = tb_x(&t, 1) + t.w + (t.cg - t.th) / 2, o = (t.h * 2 + 5) / 11;   /* the colon */
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            uint8_t *p = (*f)[y][x];
            int in = digits_hit(x, y, v, &t) ||
                     (ms < 500 && x >= cx && x < cx + t.th && ((y >= t.y + o && y < t.y + o + t.th) || (y >= t.y + t.h - t.th - o && y < t.y + t.h - o)));
            if (in) { if (p[0] < 90) { p[0] = 90; p[1] = 14; p[2] = 0; } }
            else { p[0] = (uint8_t)(p[0] * 26 / 256); p[1] = (uint8_t)(p[1] * 20 / 256); p[2] = (uint8_t)(p[2] * 20 / 256); }
        }
    if (db[2]) date_put(db[0], db[1], db[2], db[3], dw, dm, RGB(255, 140, 40), RGB(200, 90, 20), 1, &dh);
}

/* ---- 18: LCD watch: HH:MM, the seconds beside, AM / PM over them, the date where it fits --------- */
static void face_lcd(const clock_tm_t *tm, int hh, int fmt24, int show_date, unsigned ms)
{
    const rgb_t bg = RGB(44, 54, 34), ghost = RGB(36, 45, 28), ink = RGB(4, 9, 4);
    char d[3];
    two(d, tm->day);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    tbox_t t, s; int db[4], dh;
    lay_tsd(&t, &s, db, 1, 1, GFX_W - 2, GFX_H - 2, 1, show_date, dw, d, 0, 0);
    gfx_fill(bg);
    gfx_rect(0, 0, GFX_W, GFX_H, RGB(12, 14, 10), 0);
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    if (!fmt24 && v[0] == 0) v[0] = 10;                                 /* 12 hour: no leading zero */
    for (int i = 0; i < 4; i++) { gfx_7seg(tb_x(&t, i), t.y, t.w, t.h, t.th, 8, ghost); gfx_7seg(tb_x(&t, i), t.y, t.w, t.h, t.th, v[i], ink); }
    tb_colon(&t, ms < 500 ? ink : ghost);
    if (s.w)
        for (int k = 0; k < 2; k++) {
            gfx_7seg(s.x + k * (s.w + s.g), s.y, s.w, s.h, s.th, 8, ghost);
            gfx_7seg(s.x + k * (s.w + s.g), s.y, s.w, s.h, s.th, k ? tm->s % 10 : tm->s / 10, ink);
        }
    if (!fmt24) {                                                       /* AM / PM over the seconds */
        const char *ap = tm->h < 12 ? "AM" : "PM";
        int ax = tb_x(&t, 3) + t.w + 2;
        if (s.w && s.y - t.y >= 8 && gfx_text_width(ap) <= 2 * s.w + s.g) gfx_text(s.x, t.y, ap, ink);
        else if (s.w && s.y - t.y >= 5) gfx_tiny_text(s.x, t.y, ap, ink);
        else if (!s.w && (!db[2] || db[0] > ax + gfx_tiny_width(ap)) && ax + gfx_tiny_width(ap) < GFX_W - 1) gfx_tiny_text(ax, t.y, ap, ink);
    }
    if (db[2]) date_put(db[0], db[1], db[2], db[3], dw, d, ink, ink, 1, &dh);
}

/* ---- 19: neon sign: glowing tubes on a brick wall, the odd flicker ------------------------------ */
static void face_neon(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    char dm[6];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    tbox_t t; int db[4], dh;
    lay_td(&t, db, 1, 1, GFX_W - 2, GFX_H - 2, show_date, dw, dm, show_date ? 0 : 3, 0);
    if (t.g < 2) { t.g = 2; t.w--; t.x += 1; }                                  /* room for the glow */
    neon_wall();
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    for (int i = 0; i < 4; i++) {
        int dim = (fx_hash(now / 90 + (uint32_t)i * 77u) & 63u) == 0;    /* a tube flickers now and then */
        rgb_t core = i < 2 ? RGB(255, 160, 225) : RGB(160, 250, 255), glow = i < 2 ? RGB(110, 0, 70) : RGB(0, 70, 95);
        if (dim) { core = gfx_scale(core, 90); glow = gfx_scale(glow, 90); }
        neon_digit(tb_x(&t, i), t.y, t.w, t.h, v[i], core, glow);
    }
    if (ms < 500) {
        int x = tb_x(&t, 1) + t.w + (t.cg - 2) / 2, o = (t.h * 2 + 5) / 11;
        gfx_rect(x, t.y + o, 2, 1, RGB(255, 160, 225), 1); gfx_rect(x, t.y + t.h - 1 - o, 2, 1, RGB(160, 250, 255), 1);
    }
    if (db[2]) date_put(db[0], db[1], db[2], db[3], dw, dm, RGB(255, 230, 120), RGB(255, 180, 90), 1, &dh);
    else {
        int x = tb_x(&t, 0), len = (tm->s * (tb_width(&t)) + 30) / 60, y = t.y + t.h + 2;
        gfx_rect(x, y, len, 1, RGB(210, 120, 255), 1);
        gfx_rect(x, y - 1, len, 1, RGB(50, 10, 70), 1);
        if (y + 1 < GFX_H) gfx_rect(x, y + 1, len, 1, RGB(50, 10, 70), 1);
    }
}

/* ---- 20: dice in a row: HH MM, and SS where there is room --------------------------------------- */
static void die(int x0, int y0, int s, uint16_t pips, rgb_t body)
{
    int p = (s + 3) / 7, q = (s - p) / 3, m = (s - 2 * q - p) / 2;
    gfx_rect(x0, y0, s, s, body, 1);
    gfx_px(x0, y0, 0); gfx_px(x0 + s - 1, y0, 0); gfx_px(x0, y0 + s - 1, 0); gfx_px(x0 + s - 1, y0 + s - 1, 0);
    for (int k = 0; k < 9; k++)
        if (pips & (1u << (8 - k))) gfx_rect(x0 + m + (k % 3) * q, y0 + m + (k / 3) * q, p, p, RGB(255, 255, 255), 1);
}

static void face_dice(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    char dm[6];
    day_month(dm, tm);
    const char *dw = DOWN[(tm->dow + 6) % 7];
    int dh, wd = show_date ? date_put(0, 0, GFX_W, GFX_H, dw, dm, 0, 0, 0, &dh) + GFX_H / 4 : 0;
    int n = 6, s = 0, under = 0, pg = 1, mg = 2;
    for (;;) {
        s = GFX_H - (under ? 8 : 2);
        pg = s >= 14 ? 2 : 1; mg = s >= 14 ? 4 : 2;
        int room = (GFX_W - wd - (n / 2) * pg - (n / 2 - 1) * mg) / n;
        if (s > room) s = room;
        if (s >= GFX_H * 3 / 4 || (n == 4 && !wd)) break;
        if (n == 6) { n = 4; continue; }
        wd = 0; under = show_date;
    }
    int tot = n * s + (n / 2) * pg + (n / 2 - 1) * mg, x = (GFX_W - tot - wd) / 2;
    int y0 = under ? (GFX_H - 7 - s) / 2 : (GFX_H - s) / 2;
    gfx_fill(0);
    for (int i = 0; i < n; i++) {
        if (i && !(i & 1)) {
            if (ms < 500) gfx_rect(x + (mg - 2) / 2, y0 + s / 2 - 1, 2, 2, RGB(200, 200, 200), 1);
            x += mg;
        }
        track(i, v[i], now);
        uint32_t el = now - ST.d[i].t0;
        int dx = 0, dy = 0;
        uint16_t p = PIPS[v[i]];
        if (el < 650) {                                                 /* rolling */
            uint32_t h = fx_hash(now / 70 + (uint32_t)i * 31u);
            p = PIPS[1 + h % 6u];
            dx = (int)(h >> 8 & 2) - 1; dy = (int)(h >> 9 & 2) - 1;
        }
        die(x + dx, y0 + dy, s, p, i < 2 ? RGB(150, 25, 35) : i < 4 ? RGB(25, 60, 170) : RGB(30, 120, 50));
        x += s + (i & 1 ? 0 : pg);
    }
    if (under) {
        int dy = y0 + s + 2;
        date_put(0, dy, GFX_W, GFX_H - dy, dw, dm, RGB(200, 200, 200), RGB(150, 150, 160), 1, &dh);
    } else if (wd) {
        date_put(x + GFX_H / 4, 0, wd - GFX_H / 4, GFX_H, dw, dm, RGB(200, 200, 200), RGB(150, 150, 160), 1, &dh);
    }
}

/* ---- 21: moon phase: the moon as tall as the panel, the time beside it -------------------------- */
static void face_moon(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    static const int8_t CRATER[4][3] = { { -5, -4, 3 }, { 4, 5, 2 }, { 6, -7, 2 }, { -2, 8, 2 } };   /* half px, radius 8 */
    uint8_t ph = moon_phase(tm);
    int r = (GFX_H - 2) / 2;
    if (show_date && GFX_H < 22 && GFX_W - 2 * r - 5 < 18) r = (GFX_W - 23) / 2 < 4 ? 4 : (GFX_W - 23) / 2;   /* room for HH:MM and the date */
    int r2 = 2 * r, cx2 = 2 * r + 3, cy2 = GFX_H - 1;                          /* in half px */
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            uint32_t h = fx_hash((uint32_t)(y * GFX_W + x) * 5u);
            gfx_px(x, y, (h >> 27) == 0 ? gfx_scale(RGB(170, 170, 210), sin8[(uint8_t)(now / 12 + (h >> 8))] / 3) : 0);
        }
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x <= 2 * r + 3; x++) {
            int dx = x * 2 - cx2, dy = y * 2 - cy2;
            if (dx * dx + dy * dy > r2 * r2) continue;
            int w = (int)fx_isqrt((unsigned)(r2 * r2 - dy * dy)), xt = w * CS(ph) / 128;
            int lit = ph < 128 ? dx > xt : dx < -xt;
            rgb_t c = RGB(16, 18, 30);
            if (lit) {
                c = RGB(235, 230, 205);
                for (int k = 0; k < 4; k++) {
                    int ccx = dx - CRATER[k][0] * r2 / 8, ccy = dy - CRATER[k][1] * r2 / 8, cr = CRATER[k][2] * r2 / 8;
                    if (ccx * ccx + ccy * ccy <= cr * cr) c = RGB(180, 175, 155);
                }
            }
            gfx_px(x, y, c);
        }
    int x = 2 * r + 5 + (r == (GFX_H - 2) / 2 ? GFX_H / 8 : 0);
    w_info(x, GFX_W - x, hh, tm, show_date, 0, 1, RGB(200, 210, 255), RGB(200, 210, 255), RGB(120, 130, 170), RGB(120, 130, 170));
}

/* ---- 22: orbit as tall as the panel, the time beside it ----------------------------------------- */
static void face_orbit(const clock_tm_t *tm, int hh, int show_date, unsigned ms)
{
    int R = GFX_H / 2 - 1, cx = R + 1, cy = GFX_H / 2;                          /* R = 15 on 32 rows */
    int rp = R * 11 / 15, rc = R * 14 / 15, rm = R >= 12 ? 4 : 2, rs = R >= 12 ? 2 : 1;
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) gfx_px(x, y, (fx_hash((uint32_t)(y * GFX_W + x) * 3u) >> 27) == 0 ? RGB(25, 25, 40) : 0);
    for (int i = 0; i < 12; i++) {
        uint8_t a = (uint8_t)(i * 256 / 12);
        gfx_px(cx + SN(a) * R / 128, cy - CS(a) * R / 128, i % 3 ? RGB(70, 70, 100) : RGB(170, 170, 220));
    }
    for (int a = 0; a < 256; a += 6) gfx_px_add(cx + SN(a) * rp / 128, cy - CS(a) * rp / 128, RGB(20, 40, 70));   /* the planet's orbit */
    int g = rs * rs * 5;
    for (int y = cy - 4; y <= cy + 4; y++)                                     /* the sun's glow */
        for (int x = cx - 4; x <= cx + 4; x++) {
            int d2 = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            if (d2 < g) gfx_px_add(x, y, gfx_scale(RGB(255, 140, 20), (uint8_t)((g - d2) * 120 / g)));
        }
    for (int k = 0; k < 8; k++) {                                              /* the comet and its tail */
        uint32_t sm = (uint32_t)tm->s * 1000u + ms;
        uint8_t a = (uint8_t)((sm + 60000u - (uint32_t)k * 250u) % 60000u * 256u / 60000u);
        gfx_px_add(cx + SN(a) * rc / 128, cy - CS(a) * rc / 128, gfx_scale(RGB(255, 90, 60), (uint8_t)(255 - k * 30)));
    }
    gfx_circle(cx, cy, rs, RGB(255, 200, 40), 1);
    gfx_px(cx, cy, RGB(255, 255, 220));
    uint8_t ha = (uint8_t)((tm->h % 12) * 256 / 12 + tm->m * 256 / 720);
    int px = cx + SN(ha) * rp / 128, py = cy - CS(ha) * rp / 128;
    gfx_circle(px, py, 1, RGB(60, 170, 255), 1);
    gfx_px(px, py, RGB(150, 220, 255));
    uint8_t ma = (uint8_t)(tm->m * 256 / 60 + tm->s * 256 / 3600);
    for (int a = 0; a < 256; a += 32) gfx_px_add(px + SN(a) * rm / 128, py - CS(a) * rm / 128, RGB(25, 25, 30));
    gfx_px(px + SN(ma) * rm / 128, py - CS(ma) * rm / 128, RGB(240, 240, 240));
    int x = 2 * R + 3 + GFX_H / 8;
    w_info(x, GFX_W - x, hh, tm, show_date, 1, ms < 500, RGB(60, 170, 255), RGB(240, 240, 240), RGB(255, 200, 40), RGB(170, 170, 220));
}

/* ---- 23: progress bars for the day, week, month and year, the time beside or over them ---------- */
static void face_progress(const clock_tm_t *tm, int hh, int show_date)
{
    static const char *const LB[4] = { "D", "W", "M", "Y" };
    static const rgb_t COL[4] = { RGB(255, 200, 60), RGB(90, 230, 110), RGB(80, 190, 255), RGB(230, 100, 255) };
    unsigned f[4];
    progress_of(tm, f);
    char b[6], dm[6];
    two(b, (unsigned)hh); b[2] = ':'; two(b + 3, tm->m);
    day_month(dm, tm);
    if (GFX_W < 4 * GFX_H) dm[2] = 0;                                          /* short of width: the day only */
    gfx_fill(0);
    int bx = 0, by = 0;
    if (GFX_W >= 4 * GFX_H) {                                                                /* the time and date on the left */
        int sc = GFX_H >= 30 ? 2 : 1, tw = gfx_text_width(b) * sc, lh = 7 * sc + (show_date ? 2 + 5 * sc : 0);
        int y = (GFX_H - lh) / 2;
        text_sc(GFX_H / 4, y, b, RGB(230, 230, 240), sc);
        if (show_date) {
            char d[8]; date_str(tm, d);
            if (sc > 1) gfx_text(GFX_H / 4 + (tw - gfx_text_width(d)) / 2, y + 7 * sc + 2, d, RGB(130, 140, 180));
            else gfx_tiny_text(GFX_H / 4 + (tw - gfx_tiny_width(d)) / 2, y + 9, d, RGB(130, 140, 180));
        }
        bx = GFX_H / 2 + tw;
    } else {                                                                   /* a line over them */
        int big = GFX_H >= 24;
        if (big) gfx_text(1, 0, b, RGB(230, 230, 240)); else gfx_tiny_text(1, 0, b, RGB(230, 230, 240));
        if (show_date) {
            if (big) gfx_text(GFX_W - 1 - gfx_text_width(dm), 0, dm, RGB(130, 140, 180));
            else gfx_tiny_text(GFX_W - 1 - gfx_tiny_width(dm), 0, dm, RGB(130, 140, 180));
        }
        by = big ? 9 : 6;
    }
    int cols = (GFX_H - by) / 4 >= 6 ? 1 : 2, rws = 4 / cols;                  /* bars: 4 rows, or 2 x 2 */
    int cw = (GFX_W - bx - (cols - 1) * 3) / cols, rh = (GFX_H - by) / rws;
    for (int i = 0; i < 4; i++) {
        int x = bx + (i % cols) * (cw + 3), y = by + (i / cols) * rh;
        int bh = rh - 2 > 4 ? 4 : rh - 2 < 1 ? 1 : rh - 2, ly = y + (rh - 5) / 2, yb = y + (rh - bh) / 2;
        int lw = wtext(x, ly, LB[i], gfx_scale(COL[i], 200), 1) + 2;
        int len = cw - lw;
        unsigned v = f[i] > 1000u ? 1000u : f[i], fill = v * (unsigned)len, full = fill / 1000u;
        gfx_rect(x + lw, yb, len, bh, gfx_scale(COL[i], 30), 1);
        gfx_rect(x + lw, yb, (int)full, bh, COL[i], 1);
        if ((int)full < len) gfx_rect(x + lw + (int)full, yb, 1, bh, gfx_scale(COL[i], (uint8_t)(30 + (fill % 1000u) * 225u / 1000u)), 1);
    }
}

/* ---- 24: colour code: the time as a colour; the digits, the code and the date in it ---------------- */
static void face_colour(const clock_tm_t *tm, int hh, int show_date)
{
    static const char HEX[] = "0123456789ABCDEF";
    unsigned r = tm->h * 255u / 23u, g = tm->m * 255u / 59u, b = tm->s * 255u / 59u;
    gfx_fill(RGB(r * 3 / 5, g * 3 / 5, b * 3 / 5));
    unsigned lum = (r * 3u + g * 6u + b) / 10u * 3u / 5u;
    rgb_t ink = lum > 105 ? RGB(10, 10, 10) : RGB(255, 255, 255);
    char h[7] = { HEX[r >> 4], HEX[r & 15], HEX[g >> 4], HEX[g & 15], HEX[b >> 4], HEX[b & 15], 0 }, d[8];
    date_str(tm, d);
    if (!show_date) d[0] = 0;
    const char *b2 = d;                                                        /* the code (and date) as the "date" */
    tbox_t t; int db[4], dh;
    lay_td(&t, db, 0, 0, GFX_W, GFX_H, 1, h, b2, 0, 0);
    if (!db[2]) { b2 = ""; lay_td(&t, db, 0, 0, GFX_W, GFX_H, 1, h, b2, 0, 0); }   /* no room for the date */
    tb_digits(&t, hh, tm->m, ink, ink);
    tb_colon(&t, ink);
    if (db[2]) date_put(db[0], db[1], db[2], db[3], h, b2, ink, ink, 1, &dh);
}

/* ---- 25: Roman numerals: hours and minutes large, the seconds and the date under them ------------ */
static void face_roman(const clock_tm_t *tm, int hh, int show_date)
{
    const rgb_t gold = RGB(255, 190, 60), cream = RGB(235, 225, 210), brown = RGB(120, 100, 80), dcol = RGB(150, 120, 70);
    char hb[12], mb[12], sb[12], d[12], m[8];
    roman((unsigned)hh, hb); roman(tm->m, mb); roman(tm->s, sb); roman(tm->day, d); roman(tm->mon, m);
    gfx_fill(0);
    /* hours and minutes on one line, as large as the longest (XVIII XXXVIII) fits, else over each other */
    int sep = 7, sc = (GFX_H - 8) / 7, worst = gfx_text_width("XVIII") + sep + gfx_text_width("XXXVIII");
    while (sc > 0 && worst * sc > GFX_W - 2) sc--;
    int big = GFX_H >= 24, ly, lh;                                             /* the line under them */
    if (sc) {
        int wh = gfx_text_width(hb) * sc, wm = gfx_text_width(mb) * sc;
        lh = 7 * sc;
        int y = (GFX_H - lh - 2 - (big ? 7 : 5)) / 2, x = (GFX_W - wh - wm - sep * sc) / 2;
        if (y < 0) y = 0;
        text_sc(x, y, hb, gold, sc);
        gfx_rect(x + wh + (sep * sc - sc) / 2, y + 3 * sc, sc, sc, RGB(90, 60, 15), 1);
        text_sc(x + wh + sep * sc, y, mb, cream, sc);
        ly = y + lh + 2;
    } else {                                                                   /* hours over minutes */
        int y = big ? 1 : 0;
        gfx_text((GFX_W - gfx_text_width(hb)) / 2, y, hb, gold);
        if (big) gfx_text((GFX_W - gfx_text_width(mb)) / 2, y + 9, mb, cream);
        else gfx_tiny_text((GFX_W - gfx_tiny_width(mb)) / 2, y + 9, mb, cream);
        ly = y + (big ? 18 : 15);
        big = 0;
    }
    /* the seconds, then the date (day, month), in what is left */
    int fh = big ? 7 : 5;
    if (ly + fh > GFX_H) return;
    int ws = big ? gfx_text_width(sb) : gfx_tiny_width(sb);
    int wd = big ? gfx_text_width(d) + 4 + gfx_text_width(m) : gfx_tiny_width(d) + 3 + gfx_tiny_width(m);
    int gap = big ? 8 : 5, dated = show_date && ws + gap + wd <= GFX_W;
    int x = (GFX_W - ws - (dated ? gap + wd : 0)) / 2;
    if (big) {
        x = gfx_text(x, ly, sb, brown) - 1 + gap;
        if (dated) gfx_text(gfx_text(x, ly, d, dcol) + 3, ly, m, dcol);
    } else {
        x = gfx_tiny_text(x, ly, sb, brown) - 1 + gap;
        if (dated) gfx_tiny_text(gfx_tiny_text(x, ly, d, dcol) + 2, ly, m, dcol);
    }
}
/* ---- dispatch ----------------------------------------------------------------------------------- */
static void face(unsigned style, const clock_tm_t *tm, int hh, int fmt24, int show_date, uint32_t now, unsigned ms)
{
    switch (style) {
    case 0:  face_words(tm, now); break;
    case 1:  face_berlin(tm); break;
    case 2:  face_fibonacci(tm, hh, show_date); break;
    case 3:  face_morph(tm, hh, show_date, now, ms); break;
    case 4:  face_hourglass(tm, hh, show_date, now); break;
    case 5:  face_bricks(tm, hh, show_date, now, ms); break;
    case 6:  face_matrix(tm, hh, show_date, now, ms); break;
    case 7:  face_fire(tm, hh, show_date, now, ms); break;
    case 8:  face_lcd(tm, hh, fmt24, show_date, ms); break;
    case 9:  face_neon(tm, hh, show_date, now, ms); break;
    case 10: face_dice(tm, hh, show_date, now, ms); break;
    case 11: face_moon(tm, hh, show_date, now); break;
    case 12: face_orbit(tm, hh, show_date, ms); break;
    case 13: face_progress(tm, hh, show_date); break;
    case 14: face_colour(tm, hh, show_date); break;
    default: face_roman(tm, hh, show_date); break;
    }
}
#endif /* FX_WIDE */

static uint8_t  last_style = 255;
static uint32_t last_now;

void clock2_draw(unsigned style, const clock_tm_t *tm, int hh, int fmt24, int show_date, uint32_t now, unsigned ms)
{
    style %= CLOCK2_STYLES;
    if (style != last_style || now - last_now > 250u) {               /* (re)started: fresh state */
        for (int i = 0; i < 6; i++) { ST.d[i].cur = -1; ST.d[i].old = -1; ST.d[i].t0 = now; }
        if (style == 6) effects[2].init();
        if (style == 7 && FIRE_FITS) effects[1].init();
    }
    last_style = (uint8_t)style; last_now = now;
    face(style, tm, hh, fmt24, show_date, now, ms);
}
