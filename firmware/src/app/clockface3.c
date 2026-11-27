/* Clock faces 26..42: falling blocks, count the squares (TIX style), abacus, oscilloscope, clock of clocks,
 * station clock, cuckoo clock, VFD, flip-dot, terminal, odometer, candle, decimal time, radar, ticker,
 * melting clock, 3D digits. As in clockface2.c, their few bytes of state live in the upper half of the
 * effects' shared memory (a clock face and an effect never run at the same time), and a face starts fresh
 * whenever it is picked. The faces that build themselves up (blocks, clock of clocks, flip-dot, terminal,
 * odometer, cuckoo) wait a moment first, so the start can be seen.
 *
 * Every face is laid out for the drawing size; on 32 x 32 they are as they always were. On strips (FX_WIDE)
 * the digits run in one row as tall as the panel allows, with the date or the seconds beside them where there
 * is room (or the date under them); a face built round a dial or another square motif draws it as tall as the
 * panel in the middle, with the hours on its left and the minutes on its right, or the time on its left and the
 * date on its right. */
#include "clockface3.h"
#include "effects.h"
#include "fx_util.h"

typedef struct {
    int8_t   cur[12], old[12]; /* tracked values (mostly digits) and the ones before */
    uint32_t t[12];            /* when each one last changed */
    int8_t   from[4];          /* clock of clocks: the digits the hands turn away from */
    uint32_t ev;               /* when the face's own event starts: a turn of the clocks, typing, a cuckoo call */
    uint8_t  calls;            /* cuckoo calls in this event */
} c3_t;

_Static_assert(sizeof(c3_t) <= FX_SCRATCH_BYTES / 2, "clock face state does not fit");
#define C3 (*(c3_t *)((uint8_t *)fx_scratch() + FX_SCRATCH_BYTES / 2))

#define START_WAIT 900u                                                /* ms before a face builds itself up */
#define WIDE  FX_WIDE                                                  /* a strip: things side by side */
#define ROOMY (GFX_W >= 3 * GFX_H)                                     /* room for the date or the seconds beside the time */

static const char *const DOW[7] = { "MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN" };
static const char *const MON[12] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };
static const int DX4[4] = { 1, 8, 18, 25 };                           /* HH:MM digit columns on 32 x 32 */

static void two(char *b, unsigned v) { b[0] = (char)('0' + v / 10u % 10u); b[1] = (char)('0' + v % 10u); b[2] = 0; }
static void hhmm(char *b, int hh, int mm) { two(b, (unsigned)hh); b[2] = ':'; two(b + 3, (unsigned)mm); }
static const char *dow3(const clock_tm_t *tm) { return DOW[(tm->dow + 6) % 7]; }

static void date_str(const clock_tm_t *tm, char *b)                  /* "SUN 22" */
{
    const char *d = dow3(tm);
    b[0] = d[0]; b[1] = d[1]; b[2] = d[2]; b[3] = ' '; two(b + 4, tm->day);
}

static void mon_year(const clock_tm_t *tm, char *b)                  /* "NOV 2026" */
{
    const char *m = MON[(tm->mon + 11) % 12];
    b[0] = m[0]; b[1] = m[1]; b[2] = m[2]; b[3] = ' '; two(b + 4, tm->year / 100u); two(b + 6, tm->year % 100u);
}

static void tiny_c(int y, const char *s, rgb_t c) { gfx_tiny_text((GFX_W - gfx_tiny_width(s)) / 2, y, s, c); }

/* HH:MM columns: digits dw wide, gap between the two of a pair, colon between the pairs */
static void row4(int x0, int dw, int gap, int colon, int *dx)
{
    dx[0] = x0; dx[1] = x0 + dw + gap; dx[2] = dx[1] + dw + colon; dx[3] = dx[2] + dw + gap;
}

/* ---- text at any size: k = 0 the 3 x 5 font, 1 the 5 x 7 one, 2.. the 5 x 7 one k times as large ---- */
static int big_char(int x, int y, char ch, int k, rgb_t c)
{
    if (ch < 32 || ch > 126) ch = '?';
    if (ch == ' ') return 3 * k;
    const uint8_t *g = font5x7[ch - 32];
    int first = 0, last = 4;
    while (first < 4 && g[first] == 0) first++;
    while (last > first && g[last] == 0) last--;
    for (int col = first; col <= last; col++)
        for (int r = 0; r < 7; r++)
            if (g[col] & (1u << r)) gfx_rect(x + (col - first) * k, y + r * k, k, k, c, 1);
    return (last - first + 2) * k;
}

static int txt(int x, int y, const char *s, int k, rgb_t c)            /* returns the x after */
{
    if (k <= 0) return gfx_tiny_text(x, y, s, c);
    if (k == 1) return gfx_text(x, y, s, c);
    while (*s) x += big_char(x, y, *s++, k, c);
    return x;
}

static int txt_w(const char *s, int k) { return k <= 0 ? gfx_tiny_width(s) : gfx_text_width(s) * k; }
static int txt_h(int k) { return k <= 0 ? 5 : 7 * k; }

static int fit(const char *s, int w, int h)                           /* the largest size of s in a w x h box */
{
    int k = 0;
    while (txt_h(k + 1) <= h && txt_w(s, k + 1) <= w) k++;
    return k;
}

static void txt_box(int x, int y, int w, int h, const char *s, int k, rgb_t c, rgb_t sh)   /* centred; sh: shadow */
{
    int tx = x + (w - txt_w(s, k)) / 2, ty = y + (h - txt_h(k)) / 2;
    if (sh) txt(tx + 1, ty + 1, s, k, sh);
    txt(tx, ty, s, k, c);
}

static void txt_steady(int x, int y, int w, int h, const char *s, const char *tmpl, int k, rgb_t c)
{                                                                      /* placed as tmpl would be: no jumps with the seconds */
    txt(x + (w - txt_w(tmpl, k)) / 2, y + (h - txt_h(k)) / 2, s, k, c);
}

/* the date as large as it fits in the box (no larger than kmax): "SUN 22" over "NOV 2026" when two lines fit,
   else one line */
static void date_box(int x, int y, int w, int h, const clock_tm_t *tm, int kmax, rgb_t c, rgb_t sh)
{
    char a[16], b[12];
    date_str(tm, a);
    int k = fit(a, w - 2, h - 2);
    if (k > kmax) k = kmax;
    if (k >= 2 && txt_h(k) + 9 <= h) {
        mon_year(tm, b);
        int k2 = fit(b, w - 2, h - txt_h(k) - 3);
        if (k2 >= k) k2 = k - 1;
        int y0 = y + (h - txt_h(k) - 3 - txt_h(k2)) / 2;
        txt_box(x, y0, w, txt_h(k), a, k, c, sh);
        txt_box(x, y0 + txt_h(k) + 3, w, txt_h(k2), b, k2, c, sh);
        return;
    }
    if (k >= 1) {                                                      /* the month too, if it fits */
        a[6] = ' '; mon_year(tm, a + 7); a[10] = 0;
        if (txt_w(a, k) > w - 2) a[6] = 0;
    }
    txt_box(x, y, w, h, a, k, c, sh);
}

/* strips with a motif mw px wide in the middle: the hours on its left and the minutes on its right, or (lots of
   room, the date on) the time on its left and the date on its right. Narrow sides put the day (and the seconds)
   under the hours and minutes in the 3 x 5 font. secs: the seconds too, where there is room (in sc). */
static void sides(int mw, const clock_tm_t *tm, int hh, int show_date, int secs, rgb_t tc, rgb_t dc, rgb_t sc, rgb_t sh)
{
    int sw = (GFX_W - mw) / 2, x1 = GFX_W - sw;
    char b[8];
    if (ROOMY && show_date) {
        int sl = GFX_H >= 32 ? 9 : 6, th = GFX_H - sl, k = fit("88:88", sw - 2, GFX_H - 2);
        hhmm(b, hh, tm->m);
        if (secs && fit("88:88", sw - 2, th - 2) == k) k = fit("88:88", sw - 2, th - 2);   /* the seconds under it */
        else { secs = 0; th = GFX_H; }                                 /* only if the time stays as large */
        txt_box(0, 0, sw, th, b, k, tc, sh);
        if (secs) { two(b, tm->s); txt_box(0, th - 1, sw, sl, b, GFX_H >= 32, sc, sh); }
        date_box(x1, 0, sw, GFX_H, tm, k > 1 ? k : 1, dc, sh);
        return;
    }
    int under = !ROOMY && (show_date || secs), th = GFX_H - (under ? 7 : 0), k = fit("88", sw - 1, th - 2), y = GFX_H - 6;
    two(b, (unsigned)hh); txt_box(0, 0, sw, th, b, k, tc, sh);
    two(b, tm->m); txt_box(x1, 0, sw, th, b, k, tc, sh);
    if (!under) return;
    if (show_date && gfx_tiny_width(dow3(tm)) < sw) {
        txt_box(0, y, sw, 5, dow3(tm), 0, dc, sh);
        two(b, tm->day); txt_box(x1, y, sw, 5, b, 0, dc, sh);
        return;
    }
    if (show_date) { two(b, tm->day); txt_box(0, y, sw, 5, b, 0, dc, sh); }
    if (secs) { two(b, tm->s); txt_box(x1, y, sw, 5, b, 0, sc, sh); }
}

static int ease(int p)                                                /* 0..256 -> 0..256, eased in and out */
{
    if (p <= 0) return 0;
    if (p >= 256) return 256;
    return p * p * (768 - 2 * p) >> 16;
}

static int track(int i, int v, uint32_t now)                         /* 1 when value i changed */
{
    if (C3.cur[i] == v) return 0;
    C3.old[i] = C3.cur[i]; C3.cur[i] = (int8_t)v; C3.t[i] = now;
    return 1;
}

static void glyph57(int x, int y, char ch, int k, rgb_t c)            /* a 5 x 7 character, all 5 columns, k times */
{
    const uint8_t *g = font5x7[ch - 32];
    for (int col = 0; col < 5; col++)
        for (int r = 0; r < 7; r++)
            if (g[col] & (1u << r)) {
                if (k == 1) gfx_px(x + col, y + r, c);
                else gfx_rect(x + col * k, y + r * k, k, k, c, 1);
            }
}

/* a hand, bar or dot from (cx, cy) (1/16 px) at angle a (0 = up, clockwise): from r0 to r1 (1/16 px), half
   width hw (1/16 px), with a soft one pixel edge; r0 == r1 draws a dot */
static void aa_hand(int cx, int cy, int a, int r0, int r1, int hw, rgb_t c)
{
    int ux = SN(a), uy = -CS(a);
    int ax = cx + ux * r0 / 127, ay = cy + uy * r0 / 127, bx = cx + ux * r1 / 127, by = cy + uy * r1 / 127;
    int vx = bx - ax, vy = by - ay, len2 = vx * vx + vy * vy, m = hw + 16;
    int x0 = ((ax < bx ? ax : bx) - m) >> 4, x1 = ((ax > bx ? ax : bx) + m) >> 4;
    int y0 = ((ay < by ? ay : by) - m) >> 4, y1 = ((ay > by ? ay : by) + m) >> 4;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > GFX_W - 1) x1 = GFX_W - 1;
    if (y1 > GFX_H - 1) y1 = GFX_H - 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            int px = x * 16 + 8 - ax, py = y * 16 + 8 - ay, t = px * vx + py * vy;
            if (len2 && t > 0) {
                if (t >= len2) { px -= vx; py -= vy; }
                else { px -= vx * t / len2; py -= vy * t / len2; }
            }
            int k = (hw + 8 - (int)fx_isqrt((unsigned)(px * px + py * py))) * 16;
            if (k > 0) gfx_px(x, y, k >= 256 ? c : fx_mix(gfx_get(x, y), c, k));
        }
}

/* digits drawn as thin tubes with a glow round them (oscilloscope, VFD) */
static void glow_digit(int x0, int y0, int w, int h, int th, int d, rgb_t core, rgb_t glow)
{
    for (int py = -1; py <= h; py++)
        for (int px = -1; px <= w; px++) {
            if (gfx_7seg_hit(px, py, w, h, th, d)) continue;
            int n = gfx_7seg_hit(px + 1, py, w, h, th, d) + gfx_7seg_hit(px - 1, py, w, h, th, d) +
                    gfx_7seg_hit(px, py + 1, w, h, th, d) + gfx_7seg_hit(px, py - 1, w, h, th, d);
            if (n) gfx_px_add(x0 + px, y0 + py, gfx_scale(glow, (uint8_t)(n > 1 ? 255 : 160)));
        }
    gfx_7seg(x0, y0, w, h, th, d, core);
}

/* ---- 26: falling blocks: the digits are built from falling pieces of up to four blocks ------------ */
static const rgb_t BLK[7] = { RGB(0, 215, 230), RGB(240, 210, 0), RGB(165, 60, 230), RGB(40, 205, 60),
                              RGB(235, 45, 40), RGB(45, 95, 245), RGB(250, 140, 20) };

static int split(uint16_t g, int8_t *pc)        /* a 3 x 5 glyph -> pieces of up to 4 touching blocks, bottom up */
{
    static const int8_t DR[4] = { 0, 0, -1, 1 }, DC[4] = { -1, 1, 0, 0 };
    int n = 0;
    for (int b = 0; b < 15; b++) pc[b] = -1;
    for (int r = 4; r >= 0; r--)
        for (int c = 0; c < 3; c++) {
            int b = r * 3 + c, got = 1;
            if (!(g & (1u << (14 - b))) || pc[b] >= 0) continue;
            pc[b] = (int8_t)n;
            for (int pass = 0; pass < 3 && got < 4; pass++)
                for (int k = 14; k >= 0 && got < 4; k--) {
                    if (pc[k] != n) continue;
                    for (int d = 0; d < 4 && got < 4; d++) {
                        int rr = k / 3 + DR[d], cc = k % 3 + DC[d], j = rr * 3 + cc;
                        if (rr < 0 || rr > 4 || cc < 0 || cc > 2 || pc[j] >= 0 || !(g & (1u << (14 - j)))) continue;
                        pc[j] = (int8_t)n; got++;
                    }
                }
            n++;
        }
    return n;
}

static void block(int x, int y, int bs, rgb_t c)                       /* bs x bs, lit from the top left */
{
    rgb_t hi = fx_mix(c, RGB(255, 255, 255), 100), lo = gfx_scale(c, 150);
    for (int j = 0; j < bs; j++)
        for (int i = 0; i < bs; i++) {
            int t = i == 0 || j == 0, b = i == bs - 1 || j == bs - 1;
            gfx_px(x + i, y + j, t && !b ? hi : b && !t ? lo : c);
        }
}

static int blk_gap(int bs) { return bs > 1 ? bs - 1 : 1; }

/* character ch (3 x 5 font, bs px blocks) built from pieces that fall into place after t0 (k staggers the
   characters); first the one it replaces (old; 0: none) flashes and clears. fast: the seconds, done in 0.5 s */
static void blocks_char(char ch, char old, uint32_t t0, int k, int x0, int y0, int bs, int fast, uint32_t now)
{
    int8_t pc[15];
    uint32_t el = now - t0, lead = START_WAIT;
    if (old) {
        lead = fast ? 0u : 420u;
        if (el < lead) {                                                /* the old character flashes and clears */
            int d = old - '0';
            split(gfx_tiny_glyph(old), pc);
            for (int b = 0; b < 15; b++)
                if (pc[b] >= 0) block(x0 + b % 3 * bs, y0 + b / 3 * bs, bs, ((el / 70u) & 1u) ? RGB(255, 255, 255) : BLK[(d * 3 + pc[b]) % 7]);
            return;
        }
    }
    int d = ch - '0', n = split(gfx_tiny_glyph(ch), pc);
    for (int p = 0; p < n; p++) {
        uint32_t st = lead + (uint32_t)p * (fast ? 70u : 330u) + (fast ? 0u : (uint32_t)k * 90u);
        if (el < st) break;
        int steps = (int)((el - st) / (fast ? 15u : 45u)), dy = steps < 9 ? steps - 9 : 0;
        int dx = steps < 4 ? ((fx_hash((uint32_t)(d * 16 + p * 3 + k)) & 1u) ? 1 : -1) : 0;   /* slides in */
        for (int b = 0; b < 15; b++)
            if (pc[b] == p) block(x0 + (b % 3 + dx) * bs, y0 + (b / 3 + dy) * bs, bs, BLK[(d * 3 + p) % 7]);
    }
}

static void blocks_slot(int i, int x0, int y0, int bs, int fast, uint32_t now)   /* tracked digit i */
{
    blocks_char((char)('0' + C3.cur[i]), C3.old[i] >= 0 ? (char)('0' + C3.old[i]) : 0, C3.t[i], i, x0, y0, bs, fast, now);
}

static int blocks_w(const char *s, int bs)
{
    int w = 0;
    for (; *s; s++) w += *s == ' ' ? 2 * bs : 3 * bs + blk_gap(bs);
    return w - blk_gap(bs);
}

static void face_blocks(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 }, dx[4];
    /* blocks of bs px (2 on 32 x 32; on strips as tall as the panel allows over the seconds bar). With lots of
       room the date (or the seconds) goes beside the time in smaller blocks (sb), otherwise the date under it */
    int bs = 2, sb = 1, y0 = show_date ? 4 : 9, dy = 20, bar = 1, side = 0, sw = 0;
    char b[8];
    date_str(tm, b);
    if (WIDE) {
        side = ROOMY;
        for (bs = (GFX_H - 1) / 5; ; bs--) {                            /* the time 16 bs - 2 wide, and what is beside it */
            sb = bs > 3 ? bs / 2 : blk_gap(bs);
            sw = !side ? 0 : show_date ? blocks_w(b, sb) : 6 * sb + blk_gap(sb);
            if (bs <= 1 || 16 * bs - 2 + (sw ? sw + 2 * bs : 0) <= GFX_W - 2) break;
        }
        if (!side && show_date) { bar = 5 * bs + 7 <= GFX_H; y0 = (GFX_H - bar - 5 * bs - 6) / 2; dy = y0 + 5 * bs + 1; }
        else y0 = (GFX_H - 1 - 5 * bs) / 2;
    }
    row4((GFX_W - 16 * bs + 2 - (sw ? sw + 2 * bs : 0)) / 2, 3 * bs, blk_gap(bs), 2 * bs, dx);
    gfx_fill(0);
    for (int i = 0; i < 4; i++) { track(i, v[i], now); blocks_slot(i, dx[i], y0, bs, 0, now); }
    if (ms < 500) {
        int cx = dx[1] + 3 * bs + bs / 2;
        block(cx, y0 + bs, bs, RGB(200, 200, 215)); block(cx, y0 + 3 * bs, bs, RGB(200, 200, 215));
    }
    int sx = dx[3] + 5 * bs;
    if (side && show_date) {                                           /* the date falls in too, a new one each day */
        track(4, tm->day, now);
        for (int k = 0, x = sx; b[k]; x += b[k] == ' ' ? 2 * sb : 3 * sb + blk_gap(sb), k++)
            if (b[k] != ' ') blocks_char(b[k], 0, C3.t[4], k, x, y0 + (5 * bs - 5 * sb) / 2, sb, 0, now);
    } else if (side) {                                                 /* the seconds, quickly */
        track(5, tm->s / 10, now); track(6, tm->s % 10, now);
        blocks_slot(5, sx, y0 + 5 * (bs - sb), sb, 1, now);
        blocks_slot(6, sx + 3 * sb + blk_gap(sb), y0 + 5 * (bs - sb), sb, 1, now);
    } else if (show_date) { date_str(tm, b); tiny_c(dy, b, RGB(150, 150, 185)); }
    if (bar)
        for (int x = 0; x < GFX_W; x++) gfx_px(x, GFX_H - 1, x < (tm->s * GFX_W + 30) / 60 ? RGB(70, 70, 115) : RGB(16, 16, 24));
}

/* ---- 27: count the squares (TIX style): as many lit squares as the digit, in a new pattern every 4 s ---- */
static void squares_field(int x0, int y0, int cols, int value, unsigned field, uint32_t now, rgb_t c, int cw, int ch)
{
    int n = cols * 3, fade = (int)(now % 4000u) * 256 / 300;
    uint32_t per = now / 4000u;
    uint8_t lit[9], was[9];
    if (fade > 256) fade = 256;
    for (int pass = 0; pass < 2; pass++) {                             /* this pattern, and the one before */
        uint8_t ord[9], *o = pass ? was : lit;
        for (int k = 0; k < n; k++) ord[k] = (uint8_t)k;
        for (int k = n - 1; k > 0; k--) {
            int j = (int)(fx_hash((per - (uint32_t)pass) * 64u + field * 9u + (uint32_t)k) % (uint32_t)(k + 1));
            uint8_t s = ord[k]; ord[k] = ord[j]; ord[j] = s;
        }
        for (int k = 0; k < n; k++) o[ord[k]] = (uint8_t)(k < value);
    }
    for (int k = 0; k < n; k++) {
        int b = lit[k] ? (was[k] ? 256 : fade) : (was[k] ? 256 - fade : 0);
        gfx_rect(x0 + (k % cols) * (cw + 1), y0 + (k / cols) * (ch + 1), cw, ch, fx_mix(gfx_scale(c, 24), c, b), 1);
    }
}

static void face_squares(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    static const int COLS[6] = { 1, 3, 2, 3, 2, 3 };
    static const rgb_t COL[6] = { RGB(235, 45, 40), RGB(40, 205, 70), RGB(50, 115, 255), RGB(235, 45, 40),
                                  RGB(40, 205, 70), RGB(50, 115, 255) };
    gfx_fill(0);
    if (!WIDE) {                                                       /* the hours over the minutes */
        int ox = (GFX_W - 32) / 2, oy = (GFX_H - 32) / 2;
        squares_field(ox + 8, oy + 1, 1, hh / 10, 0, now, COL[0], 4, 4);
        squares_field(ox + 16, oy + 1, 3, hh % 10, 1, now, COL[1], 4, 4);
        squares_field(ox + 3, oy + 17, 2, tm->m / 10, 2, now, COL[2], 4, 4);
        squares_field(ox + 16, oy + 17, 3, tm->m % 10, 3, now, COL[3], 4, 4);
        return;
    }
    /* strips: the fields side by side as on the TIX clock itself; with lots of room the date beside them, or
       (no date) the seconds in two more fields; otherwise the date under them where it fits */
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    int under = !ROOMY && show_date && GFX_H >= 24, nf = ROOMY && !show_date ? 6 : 4, n = nf == 6 ? 14 : 9;
    int dw = ROOMY && show_date ? txt_w("SUN 22", 1) + 2 : 0;          /* the least room for the date */
    int ch = (GFX_H - (under ? 7 : 0) - 1) / 3 - 1, cw = ch, g = 2;
    for (; cw > 1; cw--) {                                             /* cells as large as leave gaps of 2 or more */
        g = (GFX_W - (dw ? 2 + dw : 0) - n * (cw + 1) + nf) / (nf - 1 + (dw > 0));
        if (g >= 2) break;
    }
    if (g > cw * 2 / 3 + 1 && g > 2) g = cw * 2 / 3 + 1 > 2 ? cw * 2 / 3 + 1 : 2;
    int tw = n * (cw + 1) - nf + (nf - 1) * g;
    if (dw) { dw = GFX_W - tw - g; if (dw > GFX_H * 5 / 2) dw = GFX_H * 5 / 2; }   /* the date's box */
    int x = (GFX_W - tw - (dw ? dw + g : 0)) / 2;
    int y0 = (GFX_H - (under ? 7 : 0) - 3 * ch - 2) / 2;
    for (int f = 0; f < nf; f++) {
        squares_field(x, y0, COLS[f], v[f], (unsigned)f, now, COL[f], cw, ch);
        x += COLS[f] * (cw + 1) - 1 + g;
    }
    char b[8];
    if (dw) date_box(x, 0, dw, GFX_H, tm, 9, RGB(160, 160, 170), 0);
    else if (under) { date_str(tm, b); tiny_c(y0 + 3 * ch + 4, b, RGB(160, 160, 170)); }
}

/* ---- 28: abacus: a rod for every digit (HH MM SS); the bead above the beam is 5, each below is 1 ---- */
static void bead(int x, int y, int bh, rgb_t c)
{
    if (bh == 3) {
        gfx_rect(x - 1, y, 3, 1, fx_mix(c, RGB(255, 255, 255), 80), 1);
        gfx_rect(x - 2, y + 1, 5, 1, c, 1);
        gfx_rect(x - 1, y + 2, 3, 1, gfx_scale(c, 130), 1);
        return;
    }
    for (int r = 0; r < bh; r++) {
        int w = (r == bh - 1 || (bh > 3 && r == 0)) ? 3 : 5;
        gfx_rect(x - w / 2, y + r, w, 1, r == 0 ? fx_mix(c, RGB(255, 255, 255), 80) : r == bh - 1 ? gfx_scale(c, 130) : c, 1);
    }
}

static int slide(int a, int b, uint32_t el) { return el >= 300u ? b : a + (b - a) * ease((int)(el * 256u / 300u)) / 256; }

static void face_abacus(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    static const int RX[6] = { 2, 7, 13, 18, 24, 29 };
    static const rgb_t COL[3] = { RGB(205, 55, 40), RGB(235, 165, 40), RGB(70, 150, 215) };
    const rgb_t wood = RGB(115, 65, 28);
    int v[6] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10, tm->s / 10, tm->s % 10 };
    /* the frame as tall as the panel (32 px wide): frame ft, beads bh tall that travel tu above the beam and
       tl below it. On strips the time is written beside it as well */
    const int ft = GFX_H / 16, bh = (3 * GFX_H + 24) / 32, bm = GFX_H >= 24 ? 2 : 1, tu = GFX_H >= 32 ? bh : (bh + 1) / 2;
    const int beam = ft + bh + tu, lo = beam + bm, tl = GFX_H - 1 - lo - 4 * bh, ox = WIDE ? 0 : (GFX_W - 32) / 2;
    gfx_fill(RGB(12, 9, 7));
    for (int i = 0; i < 6; i++) gfx_rect(ox + RX[i], ft, 1, GFX_H - ft - 1, RGB(60, 42, 26), 1);
    gfx_rect(ox, 0, 32, ft, wood, 1); gfx_rect(ox, beam, 32, bm, wood, 1); gfx_rect(ox, GFX_H - 1, 32, 1, wood, 1);
    for (int i = 0; i < 6; i++) {
        track(i, v[i], now);
        uint32_t el = now - C3.t[i];
        int o = C3.old[i];
        if (o < 0) { o = 0; el = el > START_WAIT ? el - START_WAIT : 0; }   /* first: from all beads at rest */
        bead(ox + RX[i], slide(o >= 5 ? ft + tu : ft, v[i] >= 5 ? ft + tu : ft, el), bh, COL[i / 2]);
        for (int j = 0; j < 4; j++)
            bead(ox + RX[i], slide(j < o % 5 ? lo + bh * j : lo + tl + bh * j, j < v[i] % 5 ? lo + bh * j : lo + tl + bh * j, el), bh, COL[i / 2]);
    }
    const rgb_t ink = RGB(235, 200, 150), dim = RGB(160, 115, 70);
    int rx = 33, rw = GFX_W - rx;
    char b[16];
    if (!WIDE || rw < 12) return;                                      /* no room beside it */
    if (rw < 30) {                                                     /* narrow: the hours over the minutes */
        int k = fit("88", rw, (GFX_H - 7) / 2), lh = txt_h(k) + 1;
        int y = (GFX_H - 2 * lh - 6) / 2;
        two(b, (unsigned)hh); txt_box(rx, y, rw, lh, b, k, ink, 0);
        two(b, tm->m); txt_box(rx, y + lh, rw, lh, b, k, ink, 0);
        two(b, show_date ? tm->day : tm->s); txt_box(rx, y + 2 * lh + 1, rw, 5, b, 0, dim, 0);
        return;
    }
    hhmm(b, hh, tm->m); b[5] = ':'; two(b + 6, tm->s);
    if (show_date) {                                                   /* the time over the date */
        int k = fit("88:88:88", rw - 4, GFX_H - (GFX_H >= 32 ? 12 : 8)), dk = k >= 2, gap = 2 + k / 2, h = txt_h(k) + gap + txt_h(dk), y = (GFX_H - h) / 2;
        txt_steady(rx, y, rw, txt_h(k), b, "88:88:88", k, ink);
        date_str(tm, b); b[6] = ' '; mon_year(tm, b + 7); b[10] = 0;
        if (txt_w(b, dk) > rw - 2) b[6] = 0;                           /* no room for the month */
        txt_box(rx, y + txt_h(k) + gap, rw, txt_h(dk), b, dk, dim, 0);
    } else txt_steady(rx, 0, rw, GFX_H, b, "88:88:88", fit("88:88:88", rw - 4, GFX_H - 2), ink);
}

/* ---- 29: oscilloscope: glowing green digits on the graticule, a trace drawn by a moving spot ------- */
static void face_scope(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 }, dx[4];
    /* tubes dw x dh: the trace (tx0..tx1, around row cy) under them, or beside them on long strips; the date
       on top, or beside the digits over the trace */
    int dw = 6, dh = 11, th = 1, cg = 4, y0 = show_date ? 7 : 3, cy = show_date ? 25 : 23, amp = show_date ? 4 : 6;
    int x0 = (GFX_W - 30) / 2, tx0 = 0, tx1 = GFX_W, dy = 0;
    char b[16];
    if (WIDE && ROOMY) {
        int dth = txt_h(GFX_H >= 32);                                  /* the date's height */
        dh = GFX_H * 3 / 4; dw = dh / 2 + 1; th = dh >= 20 ? 2 : 1; cg = dw / 2 + 2;
        y0 = (GFX_H - dh) / 2; x0 = GFX_H / 8 + 1;
        tx0 = x0 + 4 * dw + 2 + cg + GFX_H / 4; tx1 = GFX_W - 2;
        amp = show_date ? (GFX_H - dth - 4) / 2 : GFX_H / 2 - 3;
        cy = show_date ? dth + 3 + amp : GFX_H / 2;
    } else if (WIDE) {
        if (show_date && GFX_H < 24) { dh = GFX_H - 6; y0 = 0; dy = GFX_H - 5; amp = 0; }   /* no room for the trace */
        else if (show_date) { dh = GFX_H - 13; y0 = 6; cy = GFX_H - 4; amp = 3; }
        else { dh = GFX_H / 2 + 3; y0 = GFX_H < 24 ? 0 : 1; cy = GFX_H - 3; amp = GFX_H < 24 ? 2 : 3; }
        dw = dh / 2 + 1; cg = dw - 2; x0 = (GFX_W - 4 * dw - 2 - cg) / 2;
    }
    row4(x0, dw, 1, cg, dx);
    gfx_fill(RGB(0, 5, 2));
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++)
            if ((x % 8 == 7 && !(y & 1)) || (y % 8 == 7 && !(x & 1))) gfx_px(x, y, RGB(0, 26, 10));
    for (int i = 0; i < 4; i++) glow_digit(dx[i], y0, dw, dh, th, v[i], RGB(170, 255, 185), RGB(0, 80, 25));
    if (ms < 500) {
        int cx = dx[1] + dw + (cg - 2) / 2;
        gfx_rect(cx, y0 + (dh - 1) * 3 / 10, 2, th, RGB(170, 255, 185), 1);
        gfx_rect(cx, y0 + (dh - 1) * 7 / 10, 2, th, RGB(170, 255, 185), 1);
    }
    if (show_date) {
        date_str(tm, b);
        if (WIDE && ROOMY) {
            int k = GFX_H >= 32;
            b[6] = ' '; mon_year(tm, b + 7); b[10] = 0;
            if (txt_w(b, k) > tx1 - tx0 - 2) b[6] = 0;                 /* no room for the month */
            txt_box(tx0, 1, tx1 - tx0, txt_h(k), b, k, RGB(90, 220, 120), 0);
        } else tiny_c(dy, b, RGB(90, 220, 120));
    }
    if (!amp) return;
    int span = tx1 - tx0 + 12, prev = 0;
    int beam = (int)(now % 800u) * span / 800 - 6, k = 5 + tm->s % 6 * 2;   /* a new frequency every second */
    for (int x = tx0; x < tx1; x++) {
        int y = cy + SN((x - tx0) * k + (int)(now / 5u)) * amp / 128, age = beam - (x - tx0);
        if (age < 0) age += span;
        int bri = 255 - age * 6;
        rgb_t c = age < 2 ? RGB(220, 255, 230) : gfx_scale(RGB(90, 255, 130), (uint8_t)(bri < 30 ? 30 : bri));
        int ya = x > tx0 ? prev : y, lo = ya < y ? ya : y, hi = ya < y ? y : ya;
        for (int yy = lo; yy <= hi; yy++) gfx_px(x, yy, c);
        prev = y;
    }
}

/* ---- 30: clock of clocks: 24 small clocks whose hands draw the digits, all turning when one changes ---- */
enum { HU = 0, HR = 64, HD = 128, HL = 192, HN = 160 };               /* up, right, down, left, rest (7:30) */
static const uint8_t CC[10][6][2] = {                                  /* 2 x 3 clocks a digit, row by row */
    { { HR, HD }, { HL, HD }, { HU, HD }, { HU, HD }, { HU, HR }, { HU, HL } },   /* 0 */
    { { HN, HN }, { HD, HD }, { HN, HN }, { HU, HD }, { HN, HN }, { HU, HU } },   /* 1 */
    { { HR, HR }, { HL, HD }, { HR, HD }, { HU, HL }, { HU, HR }, { HL, HL } },   /* 2 */
    { { HR, HR }, { HL, HD }, { HR, HR }, { HU, HD }, { HR, HR }, { HU, HL } },   /* 3 */
    { { HD, HD }, { HD, HD }, { HU, HR }, { HU, HD }, { HN, HN }, { HU, HU } },   /* 4 */
    { { HR, HD }, { HL, HL }, { HU, HR }, { HL, HD }, { HR, HR }, { HU, HL } },   /* 5 */
    { { HR, HD }, { HL, HL }, { HU, HD }, { HL, HD }, { HU, HR }, { HU, HL } },   /* 6 */
    { { HR, HR }, { HL, HD }, { HN, HN }, { HU, HD }, { HN, HN }, { HU, HU } },   /* 7 */
    { { HR, HD }, { HL, HD }, { HU, HR }, { HU, HL }, { HU, HR }, { HU, HL } },   /* 8 */
    { { HR, HD }, { HL, HD }, { HU, HR }, { HU, HD }, { HR, HR }, { HU, HL } },   /* 9 */
};

/* one small clock (radius r, hands len px) turning from angles a0 to a1 (p = 0..256 of the way): one hand a
   turn and a bit clockwise, the other the other way */
static void small_clock(int cx, int cy, int r, int len, int p, const int *a0, const int *a1, rgb_t c)
{
    gfx_circle(cx, cy, r, RGB(28, 28, 36), 0);
    for (int hnd = 0; hnd < 2; hnd++) {
        int a;
        if (hnd == 0) a = a0[0] + ((((a1[0] - a0[0]) & 255) + 256) * p >> 8);
        else a = a0[1] - ((((a0[1] - a1[1]) & 255) + 256) * p >> 8);
        int sx = SN(a), sy = CS(a), ex = cx + (sx * len + (sx >= 0 ? 64 : -64)) / 128, ey = cy - (sy * len + (sy >= 0 ? 64 : -64)) / 128;
        gfx_line(cx, cy, ex, ey, c);
        if (r >= 4) {                                                  /* big clocks: thicker hands */
            if (sy * sy > sx * sx) gfx_line(cx + 1, cy, ex + 1, ey, c);
            else gfx_line(cx, cy + 1, ex, ey + 1, c);
        }
    }
}

static void face_clocks(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 }, any = 0;
    int8_t prev[4];
    for (int i = 0; i < 4; i++) { prev[i] = C3.cur[i]; any |= track(i, v[i], now); }
    if (any) {
        for (int i = 0; i < 4; i++) C3.from[i] = prev[i];
        C3.ev = now + (prev[0] < 0 ? START_WAIT : 0u);
    }
    int32_t el = (int32_t)(now - C3.ev);
    gfx_fill(0);
    if (!WIDE) {                                                       /* the hours over the minutes */
        int ox = (GFX_W - 32) / 2, oy = (GFX_H - 32) / 2;
        for (int i = 0; i < 4; i++)
            for (int k = 0; k < 6; k++) {
                int col = k & 1, cx = ox + 5 + (i & 1) * 12 + col * 5 + 2, cy = oy + (i >> 1) * 17 + (k >> 1) * 5 + 2;
                int32_t e = el - ((i & 1) * 2 + col) * 120;             /* a wave from left to right */
                int p = e <= 0 ? 0 : ease((int)(e >= 2200 ? 256 : e * 256 / 2200));
                int a1[2] = { CC[v[i]][k][0], CC[v[i]][k][1] };
                int a0[2] = { C3.from[i] < 0 ? HN : CC[C3.from[i]][k][0], C3.from[i] < 0 ? HN : CC[C3.from[i]][k][1] };
                small_clock(cx, cy, 2, 3, p, a0, a1, RGB(235, 235, 235));
            }
        return;
    }
    /* strips: one row of clocks p px apart, three high. With lots of room the whole width is a wall of clocks
       at rest (they turn too), the minutes one column away from the hours, and the date in a gap on the right;
       otherwise the eight columns of the digits fill the width and the date goes under them where it fits */
    int under = !ROOMY && show_date, p = (GFX_H - (under ? 4 : 0)) / 3, nd = 0;
    if (!ROOMY && p > GFX_W / 8) p = GFX_W / 8;
    for (; ROOMY && p > 3; p--) {                                      /* room for the digits, a gap and the date? */
        nd = show_date ? (txt_w("SUN 22", 1) + 4 + p - 1) / p : 0;
        if (9 + (nd ? 1 + nd : 0) <= GFX_W / p) break;
    }
    int r = (p - 1) / 2, len = p * 3 / 5, ncol = ROOMY ? GFX_W / p : 8, sep = ROOMY;
    int x0 = (GFX_W - ncol * p) / 2, y0 = under ? 0 : (GFX_H - 3 * p) / 2;
    int c0 = ROOMY ? (show_date ? (ncol - 10 - nd) / 2 : (ncol - 9) / 2) : 0;
    int dcol = show_date && ROOMY ? c0 + 10 : ncol;                    /* the date from this column on */
    for (int c = 0; c < ncol && c < dcol; c++) {
        int dc = c - c0, i = -1;                                       /* digit i, its column dc & 1 */
        if (dc >= 0 && dc < 4) i = dc / 2;
        else if (sep && dc >= 5 && dc < 9) { i = 2 + (dc - 5) / 2; dc -= 5; }
        else if (!sep && dc >= 4 && dc < 8) i = dc / 2;
        int32_t e = el - c * (ROOMY ? 60 : 120);                       /* a wave from left to right */
        int pr = e <= 0 ? 0 : ease((int)(e >= 2200 ? 256 : e * 256 / 2200));
        for (int row = 0; row < 3; row++) {
            int k = row * 2 + (dc & 1), rest[2] = { HN, HN };
            int cx = x0 + (p - 1) / 2 + c * p, cy = y0 + (p - 1) / 2 + row * p;
            if (i < 0) { small_clock(cx, cy, r, len, pr, rest, rest, RGB(66, 66, 78)); continue; }
            int a1[2] = { CC[v[i]][k][0], CC[v[i]][k][1] };
            int a0[2] = { C3.from[i] < 0 ? HN : CC[C3.from[i]][k][0], C3.from[i] < 0 ? HN : CC[C3.from[i]][k][1] };
            small_clock(cx, cy, r, len, pr, a0, a1, RGB(235, 235, 235));
        }
    }
    char b[8];
    if (dcol < ncol) date_box(x0 + dcol * p, 0, GFX_W - x0 - dcol * p, GFX_H, tm, 9, RGB(170, 170, 180), 0);
    else if (under) { date_str(tm, b); tiny_c(GFX_H - 5, b, RGB(170, 170, 180)); }
}

/* ---- 31: station clock: bars for the hours, the minute hand jumps, the red second hand goes round in
 *          58.5 s and waits at the top for the minute ------------------------------------------------ */
static void face_station(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    const rgb_t ink = RGB(25, 25, 28), red = RGB(205, 30, 25);
    /* the dial as tall as the panel, in the middle; its sizes are for 32 px (1/16 px), scaled by S / 32 */
    const int S = FX_MIN, cx = (GFX_W - 1) * 8, cy = (GFX_H - 1) * 8;
#define SC(v) ((v) * S / 32)
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int d = dist_tab[y][x];                                       /* 1/8 px from the centre */
            gfx_px(x, y, d < SC(118) ? RGB(236, 236, 230) : d < SC(127) ? RGB(70, 72, 78) : RGB(10, 10, 12));
        }
    for (int i = 0; i < 12; i++) aa_hand(cx, cy, (i * 256 + 6) / 12, SC(186), SC(226), SC(i % 3 ? 9 : 15), ink);
    track(0, tm->m, now);
    int ma = tm->m * 256 / 60 + (C3.old[0] >= 0 && now - C3.t[0] < 150u);   /* the jump overshoots a little */
    aa_hand(cx, cy, ((tm->h % 12) * 256 + tm->m * 256 / 60) / 12, SC(-40), SC(140), SC(15), ink);
    aa_hand(cx, cy, ma, SC(-48), SC(214), SC(11), ink);
    uint32_t sm = (uint32_t)tm->s * 1000u + ms;
    int sa = sm < 58500u ? (int)(sm * 256u / 58500u) : 0;
    aa_hand(cx, cy, sa, SC(-56), SC(150), SC(6), red);
    aa_hand(cx, cy, sa, SC(150), SC(150), SC(26), red);                 /* the disc */
    aa_hand(cx, cy, 0, 0, 0, SC(12), red);
#undef SC
    if (WIDE) sides(S, tm, hh, show_date, 1, RGB(236, 236, 230), RGB(150, 150, 155), RGB(235, 60, 50), 0);
}

/* ---- 32: cuckoo clock: the bird calls on the quarter hours (the hour's count on the hour), the
 *          pendulum swings, one weight sinks through the hour ------------------------------------------ */
static void cone(int x, int y, int big)                                /* a pine cone weight on its chain */
{
    gfx_px(x, y, RGB(95, 58, 26));
    if (!big) { gfx_px(x, y + 1, RGB(110, 68, 30)); return; }
    gfx_rect(x - 1, y + 1, 3, 2, RGB(110, 68, 30), 1);
    gfx_px(x, y + 1, RGB(150, 100, 50));
    gfx_px(x, y + 3, RGB(80, 48, 20));
}

static void face_cuckoo(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    if (track(0, tm->m, now)) {
        if (C3.old[0] < 0) { C3.ev = now + 1200u; C3.calls = 1; }
        else if (tm->m % 15 == 0) { C3.ev = now; C3.calls = (uint8_t)(tm->m ? 1 : (hh % 12 ? hh % 12 : 12)); }
    }
    /* the clock as tall as the panel, in the middle: drawn for 32 px, scaled by S / 32 */
    const int S = FX_MIN, ox = (GFX_W - S) / 2, big = S >= 24;
#define KX(v) (ox + (v) * S / 32)
#define KY(v) ((v) * S / 32)
#define KL(v) ((v) * S / 32 > 0 ? (v) * S / 32 : 1)
#define K16(v) ((v) * S / 32)
    const int hx = ox * 16 + K16(248);                                  /* hands: 1/16 px */
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) gfx_px(x, y, (x & 3) == 0 ? RGB(34, 22, 26) : RGB(44, 29, 33));
    int lc = tm->m * 4 / 59 * S / 32;                                  /* chains: 0..4 px */
    for (int y = KY(24); y < KY(24) + lc; y++) gfx_px(KX(10), y, (y & 1) ? RGB(150, 150, 150) : RGB(90, 90, 90));
    for (int y = KY(24); y < KY(28) - lc; y++) gfx_px(KX(21), y, (y & 1) ? RGB(150, 150, 150) : RGB(90, 90, 90));
    cone(KX(10), KY(24) + lc, big); cone(KX(21), KY(28) - lc, big);
    int sw = SN((int)((now % 2000u) * 256u / 2000u)) * 20 / 128;
    aa_hand(hx, K16(352), 128 + sw, K16(16), K16(120), K16(6) > 4 ? K16(6) : 4, RGB(170, 130, 50));   /* the pendulum */
    aa_hand(hx, K16(352), 128 + sw, K16(132), K16(132), K16(24), RGB(225, 180, 70));
    gfx_rect(KX(6), KY(7), KL(20), KL(17), RGB(140, 84, 40), 1);        /* the case */
    gfx_rect(KX(6), KY(7), KL(20), KL(17), RGB(95, 55, 25), 0);
    for (int y = 0; y < (7 * S + 16) / 32; y++) {                       /* the roof */
        int w = KL(1 + y * 32 / S * 2);
        gfx_rect(KX(16) - w, y, 2 * w, 1, RGB(85, 45, 20), 1);
        gfx_px(KX(16) - w, y, RGB(125, 72, 32)); gfx_px(KX(16) - 1 + w, y, RGB(125, 72, 32));
    }
    gfx_px(KX(15), 0, RGB(70, 150, 55)); gfx_px(KX(16), 0, RGB(70, 150, 55));
    gfx_px(KX(3), KY(6), RGB(70, 150, 55)); gfx_px(KX(28), KY(6), RGB(70, 150, 55));
    for (int y = KY(10); y <= KY(23) + 1; y++)                          /* the dial: radius 5, centre (15.5, 16.5) */
        for (int x = KX(9); x <= KX(22) + 1; x++) {
            int qx = (2 * (x - ox) + 1) * 32 / S - 1 - 31, qy = (2 * y + 1) * 32 / S - 1 - 33, q = qx * qx + qy * qy;
            if (q < 100) gfx_px(x, y, RGB(235, 225, 195));
            else if (q < 150) gfx_px(x, y, RGB(190, 150, 70));
        }
    for (int k = 0; k < 4; k++) aa_hand(hx, K16(264), k * 64, K16(66), K16(66), K16(7) > 4 ? K16(7) : 4, RGB(120, 90, 60));
    aa_hand(hx, K16(264), ((tm->h % 12) * 256 + tm->m * 256 / 60) / 12, K16(-8), K16(50), K16(10) > 6 ? K16(10) : 6, RGB(35, 25, 20));
    aa_hand(hx, K16(264), tm->m * 256 / 60, K16(-8), K16(74), K16(7) > 5 ? K16(7) : 5, RGB(35, 25, 20));
    if (WIDE) sides(S, tm, hh, show_date, 0, RGB(235, 215, 170), RGB(190, 150, 90), 0, RGB(20, 12, 14));
    int32_t el = (int32_t)(now - C3.ev);
    int out = el >= 0 && el / 900 < C3.calls && el % 900 >= 120 && el % 900 < 760;
    if (!big) {                                                        /* small: a door, the bird a dot or two */
        gfx_rect(KX(13), KY(8), KL(6), 2, out ? RGB(8, 5, 3) : RGB(105, 60, 27), 1);
        if (out) {
            gfx_px(KX(13) + 1, KY(8), RGB(205, 155, 60)); gfx_px(KX(13) + 1, KY(8) + 1, RGB(205, 155, 60));
            gfx_px(KX(13), KY(8) + (el % 900 < 440), RGB(250, 120, 20));
        }
        return;
    }
    const int d = KX(13), e = KY(8);                                    /* the door */
    if (!out) { gfx_rect(d, e, 6, 3, RGB(105, 60, 27), 1); gfx_rect(d, e, 6, 3, RGB(80, 45, 20), 0); return; }
    gfx_rect(d, e, 6, 3, RGB(8, 5, 3), 1);                              /* door open, the bird out */
    gfx_rect(d + 1, e, 4, 3, RGB(205, 155, 60), 1);
    gfx_rect(d + 3, e + 2, 3, 1, RGB(150, 100, 40), 1);
    gfx_px(d + 2, e + 1, RGB(10, 10, 10));
    gfx_px(d, e + 1, RGB(250, 120, 20)); gfx_px(d - 1, e + 1, RGB(250, 120, 20));
    if (el % 900 < 440) gfx_px(d - 1, e + 2, RGB(250, 120, 20));               /* beak open: cuckoo */
#undef KX
#undef KY
#undef KL
#undef K16
}

/* ---- 33: VFD: blue-green segments glowing in the dark glass, the unlit ones faintly there ---------- */
static void vfd_digit(int x, int y, int w, int h, int th, int d, rgb_t on, rgb_t glow, rgb_t ghost)
{
    gfx_7seg(x, y, w, h, th, 8, ghost);
    if (d >= 0 && d != 10) {
        if (th >= 2) glow_digit(x, y, w, h, th, d, on, glow);
        else gfx_7seg(x, y, w, h, th, d, on);
    }
}

static void face_vfd(const clock_tm_t *tm, int hh, int fmt24, int show_date, unsigned ms)
{
    static const int SX[6] = { 1, 6, 12, 17, 23, 28 };                /* DD.MM, then the seconds behind a blue filter */
    const rgb_t on = RGB(120, 255, 220), glow = RGB(0, 50, 44), ghost = RGB(9, 26, 24), blue = RGB(90, 170, 255);
    const rgb_t wire = RGB(14, 18, 20);
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 }, dx[4];
    int sv[6] = { tm->day / 10, tm->day % 10, tm->mon / 10, tm->mon % 10, tm->s / 10, tm->s % 10 };
    int am = !fmt24 && tm->h < 12, pm = !fmt24 && tm->h >= 12;
    gfx_fill(RGB(2, 5, 6));
    if (!fmt24 && v[0] == 0) v[0] = 10;                                 /* 12 hour: no leading zero */
    if (!WIDE) {
        for (int x = 0; x < GFX_W; x++) { gfx_px(x, 6, wire); gfx_px(x, 21, wire); }   /* filament wires */
        for (int i = 0; i < 4; i++) {
            gfx_7seg(DX4[i], 8, 6, 11, 2, 8, ghost);
            if (v[i] != 10) glow_digit(DX4[i], 8, 6, 11, 2, v[i], on, glow);
        }
        gfx_rect(15, 10, 2, 2, ms < 500 ? on : ghost, 1); gfx_rect(15, 15, 2, 2, ms < 500 ? on : ghost, 1);
        gfx_tiny_text(1, 0, "AM", am ? on : ghost);
        gfx_tiny_text(10, 0, "PM", pm ? on : ghost);
        if (show_date) gfx_tiny_text(31 - gfx_tiny_width(dow3(tm)), 0, dow3(tm), on);
        for (int i = 0; i < 6; i++) {
            gfx_7seg(SX[i], 24, 4, 7, 1, 8, ghost);
            if (i >= 4 || show_date) gfx_7seg(SX[i], 24, 4, 7, 1, sv[i], i >= 4 ? blue : on);
        }
        gfx_px(10, 30, show_date ? on : ghost);
        return;
    }
    if (!ROOMY) {
        /* a small strip: the big digits; a line of small ones (the date and the seconds, or what fits) under
           them, and the AM / PM signs above them (or on the line below) */
        int top = GFX_H >= 24, dh = top ? GFX_H - 13 : GFX_H - 5, dw = dh * 2 / 3 > 8 ? 8 : dh * 2 / 3;
        if (dw > (GFX_W - 2) / 5) dw = (GFX_W - 2) / 5;
        int y0 = top ? 6 : 0, ys = GFX_H - 5, ns = top ? 6 : 4, cg = dw - 2;
        row4((GFX_W - 4 * dw - 2 - cg) / 2, dw, 1, cg, dx);
        if (top) for (int x = 0; x < GFX_W; x++) { gfx_px(x, 5, wire); gfx_px(x, ys - 2, wire); }
        for (int i = 0; i < 4; i++) vfd_digit(dx[i], y0, dw, dh, 2, v[i], on, glow, ghost);
        int cx = dx[1] + dw + (cg - 2) / 2;
        gfx_rect(cx, y0 + dh / 4, 2, 2, ms < 500 ? on : ghost, 1); gfx_rect(cx, y0 + dh * 3 / 4 - 1, 2, 2, ms < 500 ? on : ghost, 1);
        if (top) {
            gfx_tiny_text(1, 0, "AM", am ? on : ghost); gfx_tiny_text(10, 0, "PM", pm ? on : ghost);
            if (show_date) gfx_tiny_text(GFX_W - 1 - gfx_tiny_width(dow3(tm)), 0, dow3(tm), on);
        } else gfx_tiny_text(1, ys, pm ? "PM" : "AM", am || pm ? on : ghost);
        int x = ns == 6 ? (GFX_W - 27) / 2 : GFX_W - 19;                       /* small 3 x 5 digits, 4 apart, 2 more between pairs */
        for (int i = 0; i < ns; i++) {
            int j = ns == 6 ? i : (show_date ? i : i + 2);             /* 4 of them: the date, or the seconds */
            int lit = j >= 4 || show_date;
            if (ns == 4 && !show_date && i < 2) lit = 0;
            gfx_7seg(x, ys, 3, 5, 1, 8, ghost);
            if (lit) gfx_7seg(x, ys, 3, 5, 1, sv[j], j >= 4 ? blue : on);
            if (i == 1) gfx_px(x + 4, ys + 4, show_date ? on : ghost);
            x += (i & 1) ? 6 : 4;
        }
        return;
    }
    /* a long strip, like the display of a radio: AM / PM, the big digits, the day over the date, the seconds */
    int big = GFX_H >= 32, lk = big, gap = big ? 8 : 4, dh = big ? GFX_H - 6 : GFX_H - 2, dw = dh / 2 + 1, th = big ? 3 : 2, cg = dw / 2 + 2;
    int sh = big ? 13 : 7, sw = big ? 7 : 4, sth = big ? 2 : 1, ssh, ssw;   /* small digits, the seconds */
    int lw = txt_w("PM", lk), datew = 4 * sw + 3 + 2 * 2 + 2, tw;
    for (;; dw--) {                                                    /* smaller digits if need be */
        if (dh > 2 * dw) dh = 2 * dw;
        cg = dw / 2 + 2; ssh = dh * 2 / 3; ssw = ssh / 2 + 1;
        tw = lw + 3 + 4 * dw + 2 + cg + gap + datew + gap + 2 * ssw + 2;
        if (tw <= GFX_W - 2 || dw <= 4) break;
    }
    if (sh > dh - 7) { sh = dh - 7 > 5 ? dh - 7 : 5; }               /* the day still fits over the date */
    int x = (GFX_W - tw) / 2, y0 = (GFX_H - dh) / 2;
    for (int xx = 0; xx < GFX_W; xx++) { gfx_px(xx, 0, wire); gfx_px(xx, GFX_H - 1, wire); }
    txt(x, y0 + dh / 2 - txt_h(lk) - 1, "AM", lk, am ? on : ghost);
    txt(x, y0 + dh / 2 + 2, "PM", lk, pm ? on : ghost);
    row4(x + lw + 3, dw, 1, cg, dx);
    for (int i = 0; i < 4; i++) vfd_digit(dx[i], y0, dw, dh, th, v[i], on, glow, ghost);
    int cx = dx[1] + dw + (cg - th) / 2;
    gfx_rect(cx, y0 + dh * 3 / 10, th, th, ms < 500 ? on : ghost, 1); gfx_rect(cx, y0 + dh * 7 / 10 - th + 1, th, th, ms < 500 ? on : ghost, 1);
    x = dx[3] + dw + gap;
    txt(x, y0, dow3(tm), dh - sh > txt_h(lk) ? lk : 0, show_date ? on : ghost);
    for (int i = 0; i < 4; i++) {
        int sx = x + i * (sw + 2) + (i >= 2 ? 3 : 0);
        gfx_7seg(sx, y0 + dh - sh, sw, sh, sth, 8, ghost);
        if (show_date) gfx_7seg(sx, y0 + dh - sh, sw, sh, sth, sv[i], on);
    }
    gfx_rect(x + 2 * sw + 3, y0 + dh - sth, sth, sth, show_date ? on : ghost, 1);
    x += datew + gap;
    for (int i = 0; i < 2; i++) {
        gfx_7seg(x + i * (ssw + 2), y0 + dh - ssh, ssw, ssh, th - 1, 8, ghost);
        gfx_7seg(x + i * (ssw + 2), y0 + dh - ssh, ssw, ssh, th - 1, sv[4 + i], blue);
    }
}

/* ---- 34: flip-dot: yellow discs that flip over, column by column, when the time changes ------------ */
static void flip_dot(int x, int y, int state)                         /* 0 dark side, 1 yellow side, 2 edge on */
{
    int px = x * 2, py = y * 2;
    if (state == 1) {
        gfx_px(px, py, RGB(255, 222, 60)); gfx_px(px + 1, py, RGB(236, 196, 38));
        gfx_px(px, py + 1, RGB(226, 186, 32)); gfx_px(px + 1, py + 1, RGB(120, 92, 10));
    } else if (state == 2) {
        gfx_px(px, py, RGB(150, 140, 90)); gfx_px(px, py + 1, RGB(100, 92, 60));
    } else gfx_px(px, py, RGB(40, 40, 36));
}

/* a character on the board: tracked value `slot` shown as a digit, or letter n of the day or the month;
   font 0 the 3 x 5 one, 1 the 5 x 7 one, k dots a font pixel */
typedef struct { int8_t slot, kind, n, font, k; uint8_t x, y; } fcell_t;
enum { FC_DIGIT, FC_DOW, FC_MON };

static char fcell_char(const fcell_t *c, int v)
{
    if (v < 0) return 0;
    return c->kind == FC_DOW ? DOW[v % 7][c->n] : c->kind == FC_MON ? MON[v % 12][c->n] : (char)('0' + v);
}

static int fcell_bit(const fcell_t *c, char ch, int cx, int cy)      /* is (cx, cy) of ch lit? */
{
    if (!ch) return 0;
    cx /= c->k; cy /= c->k;
    if (!c->font) return (gfx_tiny_glyph(ch) >> (14 - cy * 3 - cx)) & 1u;
    return (font5x7[ch - 32][cx] >> cy) & 1u;
}

static int fcell_add(fcell_t *c, int slot, int kind, int n, int font, int k, int x, int y)
{
    c->slot = (int8_t)slot; c->kind = (int8_t)kind; c->n = (int8_t)n; c->font = (int8_t)font; c->k = (int8_t)k;
    c->x = (uint8_t)x; c->y = (uint8_t)y;
    return (font ? 6 : 4) * k;                                          /* the advance */
}

static void face_flipdot(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    enum { DW = GFX_W / 2, DH = GFX_H / 2 };                           /* the board, in dots of 2 x 2 px */
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    int s1 = (tm->s + 1) * DW / 60, s0 = (tm->s ? tm->s : 60) * DW / 60;   /* lit dots of the seconds row */
    fcell_t cell[12];
    int nc = 0, srow = DH - 1;
    gfx_fill(RGB(6, 6, 5));
    for (int i = 0; i < 4; i++) track(i, v[i], now);
    if (!WIDE) {                                                       /* the hours over the minutes, 3 x 5 */
        for (int i = 0; i < 4; i++) fcell_add(&cell[nc++], i, FC_DIGIT, 0, 0, 1, (DW - 16) / 2 + 4 + (i & 1) * 4, (DH - 16) / 2 + 1 + (i >> 1) * 7);
        srow = DH - 2;
    } else {
        /* one row: 5 x 7 digits (twice as large on 16 dot rows) where they fit, else 3 x 5; with lots of room
           the date (or the seconds) beside them in the smaller font */
        int font = DH >= 9, k = DH >= 15 ? 2 : 1, gw, gp, pg, sf, sgh, sadv, tw, sidew, y0, x;
        for (;;) {                                                     /* smaller if it does not fit across */
            gw = (font ? 5 : 3) * k; gp = k; pg = k + 1 + (k > 1) * 2; tw = 4 * gw + 2 * gp + pg;
            if (tw <= DW || !font) break;
            if (k > 1) k--; else font = 0;
        }
        sf = k > 1 ? 1 : 0; sgh = sf ? 7 : 5; sadv = sf ? 6 : 4;
        sidew = !ROOMY ? 0 : show_date ? 5 * sadv + 1 : 2 * sadv - 1;
        if (tw + sidew + 2 + 2 * k > DW) sidew = 0;                    /* no room beside: just the time */
        x = (DW - tw - (sidew ? sidew + 2 + 2 * k : 0)) / 2;
        y0 = (srow - (font ? 7 : 5) * k) / 2;
        for (int i = 0; i < 4; i++) x += fcell_add(&cell[nc++], i, FC_DIGIT, 0, font, k, x, y0) + (i == 1 ? pg - gp : 0);
        x += 2 + 2 * k - gp;
        if (sidew && show_date) {                                      /* "SUN 22", and the month under it */
            int dy = sf ? 0 : y0;
            track(4, (tm->dow + 6) % 7, now); track(5, tm->day / 10, now); track(6, tm->day % 10, now);
            track(7, (tm->mon + 11) % 12, now);
            int x1 = x;
            for (int n = 0; n < 3; n++) x += fcell_add(&cell[nc++], 4, FC_DOW, n, sf, 1, x, dy);
            x += 2;
            for (int n = 0; n < 2; n++) x += fcell_add(&cell[nc++], 5 + n, FC_DIGIT, 0, sf, 1, x, dy);
            if (sf) for (int n = 0; n < 3; n++) x1 += fcell_add(&cell[nc++], 7, FC_MON, n, sf, 1, x1, dy + sgh + 1);
        } else if (sidew) {
            track(8, tm->s / 10, now); track(9, tm->s % 10, now);
            for (int n = 0; n < 2; n++) x += fcell_add(&cell[nc++], 8 + n, FC_DIGIT, 0, sf, 1, x, y0 + (font ? 7 : 5) * k - sgh);
        }
    }
    for (int y = 0; y < DH; y++)
        for (int x = 0; x < DW; x++) {
            int was = 0, is = 0;
            uint32_t at = now - ms + (uint32_t)(x * 480 / DW);
            if (y == srow) { was = x < s0; is = x < s1; }
            else
                for (int i = 0; i < nc; i++) {
                    const fcell_t *c = &cell[i];
                    int w = (c->font ? 5 : 3) * c->k, h = (c->font ? 7 : 5) * c->k;
                    if (x < c->x || x >= c->x + w || y < c->y || y >= c->y + h) continue;
                    was = fcell_bit(c, fcell_char(c, C3.old[c->slot]), x - c->x, y - c->y);
                    is = fcell_bit(c, fcell_char(c, C3.cur[c->slot]), x - c->x, y - c->y);
                    at = C3.t[c->slot] + (C3.old[c->slot] < 0 ? START_WAIT : 0u) + (uint32_t)(x * 560 / DW);   /* across in 0.56 s */
                }
            int st = is;
            if (was != is) {
                if ((int32_t)(now - at) < 0) st = was;
                else if (now - at < 90u) st = 2;
            }
            flip_dot(x, y, st);
        }
}

/* ---- 35: terminal: the time and date typed out at a prompt, every minute ---------------------------- */
static int typed(int x, int y, const char *s, int n, rgb_t c)         /* the first n characters; returns the x after */
{
    char b[12];
    int k = 0;
    for (; s[k] && k < n && k < 11; k++) b[k] = s[k];
    b[k] = 0;
    return gfx_tiny_text(x, y, b, c);
}

static void face_term(const clock_tm_t *tm, int hh, int fmt24, int show_date, uint32_t now)
{
    const rgb_t txt_c = RGB(90, 255, 120), dim = RGB(40, 150, 70);
    if (track(0, tm->m, now)) C3.ev = now + (C3.old[0] < 0 ? START_WAIT : 0u);
    int32_t el = (int32_t)(now - C3.ev);
    /* where things go: the TIME prompt (p1), its answer (a1, size k1), the AM / PM sign (am), the DATE prompt
       (p2) and its answer (a2, size k2). On strips with lots of room the DATE pane is beside the TIME one;
       with fewer rows the date's answer takes the place of its prompt (and on 16 rows that of the TIME one) */
    int p1x = 1, p1y = 1, a1x = 1, a1y = 8, k1 = 1, amx = 24, amy = 1, p2x = 1, p2y = 17, a2x = 1, a2y = 24, k2 = 0, pane = 0;
    if (WIDE && ROOMY) {
        pane = GFX_W / 2;
        k1 = (GFX_H - 10) / 7 > 1 ? (GFX_H - 10) / 7 : 1;
        while (k1 > 1 && txt_w("88:88", k1) + 4 + (fmt24 ? 0 : txt_w("PM", 1) + 3) > pane) k1--;   /* within its pane */
        p1x = a1x = 1 + GFX_H / 32; p1y = 1 + GFX_H / 32; a1y = p1y + 7;
        amx = a1x + txt_w("88:88", k1) + 3; amy = a1y + txt_h(k1) - txt_h(k1 > 1);
        p2x = a2x = pane + 2 + GFX_H / 32; p2y = p1y; a2y = a1y;
        k2 = fit("SUN 22", GFX_W - a2x - 6, txt_h(k1));
    } else if (WIDE) {
        amx = a1x + txt_w("88:88", 1) + 3; amy = a1y + 2;
        if (GFX_H < 24) { p2y = a2y = p1y; amx = GFX_W - 8; amy = p1y; }
        else a2y = p2y;
    }
    int cx = p1x, cy = p1y, busy = 0, a2 = 0;
    gfx_fill(RGB(0, 7, 2));
    if (pane) for (int y = 0; y < GFX_H; y += 2) gfx_px(pane, y, RGB(20, 70, 35));
    if (el >= 0) {
        int n = (int)(el / 110) + 1;
        int p1 = !WIDE || ROOMY || GFX_H >= 24 || el < 1200;          /* the TIME prompt (16 rows: until the DATE one) */
        if (p1) { cx = typed(p1x, p1y, "$ TIME", n, dim); busy = n < 6; }
        if (el >= 910) {                                                /* the answer */
            char t[6];
            hhmm(t, hh, tm->m);
            txt(a1x, a1y, t, k1, txt_c);
            if (!fmt24) txt(amx, amy, tm->h < 12 ? "AM" : "PM", WIDE && ROOMY ? (k1 > 1) : 0, dim);
        }
        if (el >= 1200) {
            int sleep = pane && !show_date;                            /* a pane to spare: it sleeps till the next minute */
            int len = show_date ? 6 : sleep ? 10 : 1, k = (int)((el - 1200) / 110) + 1;
            a2 = (show_date || sleep) && el >= 1450 + len * 110;
            if (!a2 || a2y != p2y) { cx = typed(p2x, p2y, show_date ? "$ DATE" : sleep ? "$ SLEEP 60" : "$", k, dim); cy = p2y; busy = k < len; }
            if (a2 && sleep) {                                          /* its progress: the seconds */
                char s[3];
                two(s, tm->s);
                int bw = GFX_W - a2x - txt_w("88", k2) - 6, bh = txt_h(k2);
                gfx_rect(a2x, a2y, bw, bh, dim, 0);
                gfx_rect(a2x + 2, a2y + 2, tm->s * (bw - 4) / 59, bh - 4, txt_c, 1);
                txt(a2x + bw + 3, a2y, s, k2, txt_c);
            } else if (a2) {
                char d[16];
                date_str(tm, d);
                if (!k2 && WIDE) { d[6] = ' '; mon_year(tm, d + 7); d[10] = 0; }
                if (txt_w(d, k2) > (pane ? GFX_W - a2x : GFX_W - a2x - (!fmt24 && a2y == amy ? 8 : 0)) - 4) d[6] = 0;
                cx = txt(a2x, a2y, d, k2, txt_c) + 1; cy = a2y + txt_h(k2) - 5;
                if (pane && a2y + txt_h(k2) + 9 <= GFX_H) {             /* room for the month and year under it */
                    mon_year(tm, d); txt(a2x, a2y + txt_h(k2) + 2, d, 1, txt_c);
                }
            }
        }
    }
    if (busy || ((now / 400u) & 1u)) gfx_rect(cx, cy, 3, 5, txt_c, 1);
    fb_t *f = gfx_fb();                                                 /* scan lines */
    for (int y = 1; y < GFX_H; y += 2)
        for (int x = 0; x < GFX_W; x++)
            for (int c = 0; c < 3; c++) (*f)[y][x][c] = (uint8_t)((*f)[y][x][c] * 3 / 4);
}

/* ---- 36: odometer: number drums that roll on to the next digit ----------------------------------- */
static void drum(int x, int y, int w, int h, int pitch, int big, int vq, rgb_t bg, rgb_t ink)   /* big: 0 3 x 5, 1 5 x 7, 2.. larger */
{
    int base = vq >> 8, frac = vq & 255, top = y + (h - txt_h(big)) / 2;
    gfx_rect(x, y, w, h, bg, 1);
    gfx_clip(x, y, x + w, y + h);
    for (int j = -1; j <= 1; j++) {
        char ch = (char)('0' + ((base + j) % 10 + 10) % 10);
        int gy = top + j * pitch - frac * pitch / 256;
        if (big) glyph57(x + (w - 5 * big) / 2, gy, ch, big, ink);
        else gfx_tiny_char(x + (w - 3) / 2, gy, ch, ink);
    }
    gfx_noclip();
    for (int r = 0; r < h; r++) {                                      /* the drum's curve: darker away from the middle */
        int e = (2 * r - (h - 1)) * 16 / (h - 1), k = 255 - e * e * 170 / 256;
        for (int c = 0; c < w; c++) gfx_px(x + c, y + r, gfx_scale(gfx_get(x + c, y + r), (uint8_t)k));
    }
}

static int roll(int i, uint32_t now)                                  /* drum i's position, 1/256 digit */
{
    int cur = C3.cur[i], old = C3.old[i];
    uint32_t wait = 0;
    if (old < 0) { old = (cur + 7) % 10; wait = START_WAIT + (uint32_t)(i < 8 ? i : i - 4) * 140u; }   /* first: roll in */
    int steps = (cur - old + 10) % 10, dur = 260 * steps + 120;
    int32_t el = (int32_t)(now - C3.t[i] - wait);
    if (el <= 0) return old * 256;
    if (el >= dur) return cur * 256;
    return old * 256 + steps * ease(el * 256 / dur);
}

/* a row of n drums (w x h, font big) for the tracked values from slot i0, ig apart in a pair, gap between
   pairs; returns the x after the last */
static int drums(int x, int y, int n, int i0, int w, int h, int big, int ig, int gap, rgb_t bg, rgb_t ink, uint32_t now)
{
    for (int i = 0; i < n; i++) {
        drum(x, y, w, h, big ? txt_h(big) + 3 * big : 7, big, roll(i0 + i, now), bg, ink);
        x += w + ((i & 1) ? gap : ig);
    }
    return x - ((n & 1) ? ig : gap);
}

static void face_odometer(const clock_tm_t *tm, int hh, int show_date, uint32_t now, unsigned ms)
{
    static const int MX[4] = { 1, 8, 17, 24 }, DX[4] = { 4, 10, 18, 24 };
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    int dv[4] = { tm->day / 10, tm->day % 10, tm->mon / 10, tm->mon % 10 };
    const rgb_t dark = RGB(22, 22, 24), metal = RGB(64, 64, 72), ink = RGB(240, 240, 230), dink = RGB(235, 205, 120);
    const rgb_t dot = RGB(170, 170, 180), red = RGB(150, 22, 22), rink = RGB(250, 245, 235);
    gfx_fill(RGB(16, 16, 20));
    for (int i = 0; i < 4; i++) track(i, v[i], now);
    if (!WIDE) {
        gfx_rect(0, 3, 32, 17, metal, 1); gfx_rect(0, 21, 32, 11, metal, 1);
        for (int i = 0; i < 4; i++) drum(MX[i], 5, 7, 13, 10, 1, roll(i, now), dark, ink);
        if (ms < 500) { gfx_rect(15, 9, 2, 2, dot, 1); gfx_rect(15, 14, 2, 2, dot, 1); }
        if (show_date) {
            for (int i = 0; i < 4; i++) { track(4 + i, dv[i], now); drum(DX[i], 22, 5, 9, 7, 0, roll(4 + i, now), dark, dink); }
            gfx_px(16, 29, dot);
        } else
            for (int i = 0; i < 2; i++) {
                track(4 + i, i ? tm->s % 10 : tm->s / 10, now);
                drum(11 + i * 6, 22, 5, 9, 7, 0, roll(4 + i, now), red, rink);
            }
        return;
    }
    for (int i = 0; i < 4; i++) track(4 + i, dv[i], now);
    track(8, tm->s / 10, now); track(9, tm->s % 10, now);
    int beside = ROOMY && GFX_W >= 64;                                 /* room for the date beside the time */
    if (!beside && show_date && GFX_H < 24) {                           /* 16 rows: the time over the date, small */
        gfx_rect(0, 0, GFX_W, GFX_H, metal, 1);
        int x0 = (GFX_W - 25) / 2, y = (GFX_H - 15) / 2;
        drums(x0, y, 4, 0, 5, 7, 0, 1, 3, dark, ink, now);
        drums(x0, y + 8, 4, 4, 5, 7, 0, 1, 3, dark, dink, now);
        if (ms < 500) { gfx_px(x0 + 12, y + 2, dot); gfx_px(x0 + 12, y + 4, dot); }
        gfx_px(x0 + 12, y + 14, dot);
        return;
    }
    /* one band as tall as the panel: big drums for the time with the red seconds beside them where they fit,
       and (lots of room) the date in small drums between; otherwise the date in a band of its own under them */
    int k = GFX_H >= 32 ? 3 : 1, bw, bh, sk, sw, shh, cg, dg, tw, dw, ssw;
    for (;; k--) {                                                     /* smaller drums if they do not fit */
        bw = 5 * k + 2; bh = txt_h(k) + 2 * k + 4 < GFX_H - 3 ? txt_h(k) + 2 * k + 4 : GFX_H - 3; sk = k - 1; sw = sk ? 5 * sk + 2 : 5; shh = txt_h(sk) + (sk ? 6 : 4);
        cg = 1 + 2 * k; dg = 3 + sk; tw = 4 * bw + cg; dw = beside && show_date ? 6 + 4 * sw + 2 + dg : 0; ssw = 2 * sw + 1;
        if (k <= 1 || tw + dw + 4 + ssw + 2 <= GFX_W) break;
    }
    int secs = GFX_W >= tw + dw + 4 + ssw + 2, band = show_date && !beside ? GFX_H - 8 : GFX_H, y0 = (band - bh) / 2;
    int xt = (GFX_W - tw - dw - (secs ? 4 + ssw : 0)) / 2, x;
    gfx_rect(0, 0, GFX_W, band, metal, 1);
    x = drums(xt, y0, 4, 0, bw, bh, k, 0, cg, dark, ink, now);
    if (ms < 500) {
        int cx = xt + 2 * bw + (cg - k - 1 + 1) / 2;
        gfx_rect(cx, y0 + bh * 4 / 13, k + 1, k + 1, dot, 1); gfx_rect(cx, y0 + bh * 9 / 13 - k + 1, k + 1, k + 1, dot, 1);
    }
    if (dw) {                                                          /* DD.MM */
        int dy = (band - shh) / 2;
        x += 6;
        gfx_rect(x + 2 * sw + 1 + (dg - 1 - sk) / 2, dy + shh - 2 - sk, 1 + sk, 1 + sk, dot, 1);
        x = drums(x, dy, 4, 4, sw, shh, sk, 1, dg, dark, dink, now);
    }
    if (secs) drums(x + 4, (band - shh) / 2, 2, 8, sw, shh, sk, 1, 0, red, rink, now);
    if (show_date && !beside) {                                         /* the date in a band of its own */
        gfx_rect(0, band + 1, GFX_W, GFX_H - band - 1, metal, 1);
        int x0 = (GFX_W - 25) / 2;
        drums(x0, band + 1, 4, 4, 5, 7, 0, 1, 3, dark, dink, now);
        gfx_px(x0 + 12, band + 6, dot);
    }
}

/* ---- 37: candle: an hour candle burns down, a mark for every ten minutes; it is new on the hour ----- */
static void face_candle(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    /* the candle body bw px wide from column bx, on its holder at the bottom; its top burns down from row
       base - len to row base. 32 x 32: at column 20 beside the time; strips: in the middle */
    const int bw = GFX_H >= 24 ? 6 : 4, hold = GFX_H >= 24 ? 2 : 1, fh0 = GFX_H >= 24 ? 5 : 3;
    const int bx = WIDE ? FX_CX - bw / 2 : 20, wx = bx + bw / 2 - 1, bot = GFX_H - hold - 2 + (hold == 1), base = bot - 3;
    const int len = base - fh0 - 2;
    int left = 3599 - (tm->m * 60 + tm->s), top = base - left * len / 3599;   /* seconds of the hour still to burn */
    uint32_t fl = fx_hash(now / 90u);
    int flick = (int)(fl & 15u), sway = SN((int)(now / 7u)) / 90;
    int fx = wx * 16 + 8 + sway * 8, fy = (top - 4) * 16;
    for (int y = 0; y < GFX_H; y++)                                    /* the dark, lit by the flame */
        for (int x = 0; x < GFX_W; x++) {
            int dx = x * 16 + 8 - fx, dy = y * 16 + 8 - fy, g = 0;
            if (dx > -800 && dx < 800) g = 2400 / ((dx * dx + dy * dy) / 256 + 20);   /* beyond: 0 anyway */
            g = g * (200 + flick * 3) / 256;
            if (g > 120) g = 120;
            gfx_px(x, y, RGB(8 + g, 4 + g * 45 / 100, 2 + g / 8));
        }
    for (int y = top; y <= bot; y++) {
        gfx_px(bx, y, RGB(250, 242, 220));
        gfx_rect(bx + 1, y, bw - 2, 1, RGB(232, 220, 192), 1);
        gfx_px(bx + bw - 1, y, RGB(188, 172, 142));
    }
    gfx_rect(bx, top, bw, 1, RGB(255, 248, 228), 1);
    for (int k = 1; k <= 5; k++) {                                      /* the marks still to burn */
        int y = base - (3599 - k * 600) * len / 3599;
        if (y > top + 1) gfx_rect(bx, y, bw / 3, 1, RGB(200, 45, 35), 1);
    }
    gfx_px(wx, top - 1, RGB(50, 35, 25));                               /* the wick and the flame */
    int fh = fh0 + (int)((fl >> 4) & 1u);
    for (int r = 0; r < fh; r++) {
        int y = top - 2 - r, w = r == 0 ? 1 : r < fh0 - 1 ? 3 : 1, x0 = wx - w / 2 + (r >= fh0 - 2 ? sway : 0);
        for (int k = 0; k < w; k++) {
            rgb_t c = r == 0 ? RGB(90, 110, 255) : r == fh - 1 ? RGB(230, 100, 20)
                    : (w == 3 && k != 1) ? RGB(245, 120, 25) : r < fh0 - 2 ? RGB(255, 248, 210) : RGB(255, 200, 70);
            gfx_px(x0 + k, y, c);
        }
    }
    if (hold == 2) { gfx_rect(bx - 4, GFX_H - 3, bw + 8, 1, RGB(205, 155, 60), 1); gfx_rect(bx - 5, GFX_H - 2, bw + 10, 1, RGB(150, 105, 40), 1); }
    else gfx_rect(bx - 3, GFX_H - 1, bw + 6, 1, RGB(170, 125, 50), 1);
    rgb_t ink = gfx_scale(RGB(255, 196, 120), (uint8_t)(215 + flick * 2));
    if (WIDE) { sides(bw + 4, tm, hh, show_date, 0, ink, gfx_scale(ink, 170), 0, 0); return; }
    char b[3];
    two(b, (unsigned)hh); gfx_text(2, 4, b, ink);
    two(b, tm->m); gfx_text(2, 14, b, ink);
    if (show_date) gfx_tiny_text(2, 25, dow3(tm), gfx_scale(ink, 170));
}

/* ---- 38: decimal time (France, 1794): 10 hours of 100 minutes of 100 seconds a day ---------------- */
static void face_decimal(const clock_tm_t *tm, int hh, int show_date, unsigned ms)
{
    uint32_t dms = ((uint32_t)tm->h * 3600u + tm->m * 60u + tm->s) * 1000u + ms;
    uint32_t dec = dms / 864u;                                           /* decimal seconds into the day, 0..99999 */
    char b[8] = { (char)('0' + dec / 10000u), ':', (char)('0' + dec / 1000u % 10u), (char)('0' + dec / 100u % 10u), ':',
                  (char)('0' + dec / 10u % 10u), (char)('0' + dec % 10u), 0 };
    char t[16];
    const rgb_t gold = RGB(255, 200, 90), grey = RGB(110, 120, 160);
    hhmm(t, hh, tm->m);
    gfx_fill(0);
    if (!WIDE) {
        for (int y = 0; y < 22; y++)                                   /* the dial: centre (15.5, 10.5) */
            for (int x = 0; x < 32; x++) {
                int q = (2 * x - 31) * (2 * x - 31) + (2 * y - 21) * (2 * y - 21);
                if (q < 19 * 19) gfx_px(x, y, RGB(22, 26, 52));
                else if (q < 21 * 21) gfx_px(x, y, RGB(200, 160, 60));
            }
        for (int k = 0; k < 10; k++) aa_hand(248, 168, (k * 256 + 5) / 10, 120, 120, k ? 6 : 9, RGB(230, 190, 90));
        aa_hand(248, 168, (int)(dec * 256u / 100000u), -16, 76, 12, RGB(240, 190, 80));
        aa_hand(248, 168, (int)(dec % 10000u * 256u / 10000u), -24, 112, 8, RGB(235, 235, 245));
        aa_hand(248, 168, (int)(dec % 100u * 256u / 100u), 0, 116, 4, RGB(220, 50, 40));
        tiny_c(22, b, gold);
        tiny_c(27, t, grey);
        return;
    }
    /* strips: the dial as tall as the panel; with lots of room in the middle, the decimal time on its left and
       the usual time (and the date) on its right, else on the left with the two times beside it */
    int D = ROOMY ? GFX_H : GFX_H - 1, ox = ROOMY ? (GFX_W - D) / 2 : 0, R = D * 8 - 4, cx = ox * 16 + D * 8, cy = D * 8;
    for (int y = 0; y < GFX_H; y++)
        for (int x = ox; x < ox + D; x++) {
            int dx = x * 16 + 8 - cx, dy = y * 16 + 8 - cy, q = dx * dx + dy * dy;
            if (q < (R - 16) * (R - 16)) gfx_px(x, y, RGB(22, 26, 52));
            else if (q < R * R) gfx_px(x, y, RGB(200, 160, 60));
        }
#define DS(v) ((v) * R / 168)
    for (int k = 0; k < 10; k++) aa_hand(cx, cy, (k * 256 + 5) / 10, DS(120), DS(120), DS(k ? 6 : 9) > 4 ? DS(k ? 6 : 9) : 4, RGB(230, 190, 90));
    aa_hand(cx, cy, (int)(dec * 256u / 100000u), DS(-16), DS(76), DS(12), RGB(240, 190, 80));
    aa_hand(cx, cy, (int)(dec % 10000u * 256u / 10000u), DS(-24), DS(112), DS(8) > 5 ? DS(8) : 5, RGB(235, 235, 245));
    aa_hand(cx, cy, (int)(dec % 100u * 256u / 100u), 0, DS(116), DS(4) > 3 ? DS(4) : 3, RGB(220, 50, 40));
#undef DS
    if (ROOMY) {
        int sw = ox, x1 = ox + D;
        int kd = fit("8:88:88", sw - 4, GFX_H - 2);                     /* the decimal time, the usual one no larger */
        txt_steady(0, 0, sw, GFX_H, b, "8:88:88", kd, gold);
        if (show_date) {
            int k = fit("88:88", sw - 2, GFX_H - 9) < kd ? fit("88:88", sw - 2, GFX_H - 9) : kd, dk = k >= 2, h = txt_h(k) + 3 + txt_h(dk), y = (GFX_H - h) / 2;
            txt_box(x1, y, GFX_W - x1, txt_h(k), t, k, grey, 0);
            date_str(tm, t);
            if (dk) { t[6] = ' '; mon_year(tm, t + 7); t[10] = 0; if (txt_w(t, dk) > sw - 4) t[6] = 0; }
            txt_box(x1, y + txt_h(k) + 3, GFX_W - x1, txt_h(dk), t, dk, grey, 0);
        } else txt_box(x1, 0, GFX_W - x1, GFX_H, t, fit("88:88", sw - 2, GFX_H - 2) < kd ? fit("88:88", sw - 2, GFX_H - 2) : kd, grey, 0);
        return;
    }
    int x1 = D, w = GFX_W - x1;
    if (gfx_tiny_width(b) > w) b[4] = 0;                               /* no room for the decimal seconds */
    int k = fit("88:88", w, (GFX_H - 8) / 2 + 2), h = 5 + 2 + txt_h(k), y = (GFX_H - h) / 2;
    txt_steady(x1, y, w, 5, b, b[4] ? "8:88:88" : "8:88", 0, gold);
    txt_box(x1, y + 7, w, txt_h(k), t, k, grey, 0);
}

/* ---- 39: radar: the sweep lights up the hour (near) and the minute (far) ------------------------- */
static void blip(int a, int r, int hw, int sw, rgb_t c)
{
    int since = (sw - a) & 255;                                        /* how long ago the sweep passed it */
    aa_hand((GFX_W - 1) * 8, (GFX_H - 1) * 8, a, r, r, hw, gfx_scale(c, (uint8_t)(255 - since * 190 / 256)));
}

static void face_radar(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    /* the scope as tall as the panel, in the middle; its sizes are for 32 px (1/8 px), scaled by S / 32 */
    const int S = FX_MIN;
#define RS(v) ((v) * S / 32)
    int sw = (int)((now % 4000u) * 256u / 4000u);
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            int d = dist_tab[y][x], a = (ang_tab[y][x] + 64) & 255, behind = (sw - a) & 255;
            if (d > RS(124)) { gfx_px(x, y, 0); continue; }
            rgb_t c = RGB(0, 16, 6);
            if ((d > RS(36) && d < RS(44)) || (d > RS(76) && d < RS(84)) || d > RS(116)) c = RGB(0, 55, 22);
            else if ((x == FX_CX - 1 || x == FX_CX || y == FX_CY - 1 || y == FX_CY) && ((x + y) & 1)) c = RGB(0, 40, 16);
            if (behind < 72) c = fx_mix(c, RGB(60, 255, 120), (72 - behind) * 200 / 72);
            gfx_px(x, y, c);
        }
    blip(((tm->h % 12) * 256 + tm->m * 256 / 60) / 12, 2 * RS(48), RS(26), sw, RGB(255, 235, 140));
    blip(tm->m * 256 / 60 + tm->s * 256 / 3600, 2 * RS(88), RS(18), sw, RGB(200, 255, 210));
#undef RS
    char b[3];
    const rgb_t ink = RGB(120, 255, 150);
    if (WIDE) { sides(S, tm, hh, show_date, 1, ink, gfx_scale(ink, 170), gfx_scale(ink, 150), 0); return; }
    two(b, (unsigned)hh); gfx_tiny_text(0, 0, b, ink);
    two(b, tm->m); gfx_tiny_text(GFX_W - gfx_tiny_width(b), 0, b, ink);
    two(b, tm->s); gfx_tiny_text(GFX_W - gfx_tiny_width(b), GFX_H - 5, b, gfx_scale(ink, 150));
    if (show_date) { two(b, tm->day); gfx_tiny_text(0, GFX_H - 5, b, gfx_scale(ink, 150)); }
}

/* ---- 40: ticker: the time above, the date and seconds running past below ------------------------- */
static void face_ticker(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    char t[6], line[40];
    int n = 0;
    hhmm(t, hh, tm->m);
    if (show_date) {
        const char *d = dow3(tm), *mo = MON[(tm->mon + 11) % 12];
        for (int k = 0; k < 3; k++) line[n++] = d[k];
        line[n++] = ' '; two(line + n, tm->day); n += 2; line[n++] = ' ';
        for (int k = 0; k < 3; k++) line[n++] = mo[k];
        line[n++] = ' '; two(line + n, tm->year / 100u); two(line + n + 2, tm->year % 100u); n += 4;
        line[n++] = ' '; line[n++] = ' ';
    }
    for (int k = 0; k < 5; k++) line[n++] = t[k];
    line[n++] = ':'; two(line + n, tm->s); n += 2;
    line[n++] = ' '; line[n++] = ' '; line[n++] = ' '; line[n] = 0;
    const rgb_t edge = RGB(70, 22, 0), bg = RGB(30, 8, 0), ink = RGB(255, 70, 30);
    /* the time at size tk at (tx, ty); the band of running text from bx0 to the right edge, rows by0..by1
       (lines above and below it), its text k times the 5 x 7 font at row ly; the seconds bar at row sy */
    int tk = 1, tx = (GFX_W - gfx_text_width(t)) / 2, ty = 3, bx0 = 0, by0 = 14, by1 = 25, k = 1, ly = 16, sy = 28, sw = 30;
    if (WIDE && ROOMY) {
        int tw = txt_w("88:88", fit("88:88", GFX_W / 2, GFX_H - 2)) + 6;
        tk = fit("88:88", tw - 6, GFX_H - 2); tx = (tw - txt_w(t, tk)) / 2; ty = (GFX_H - txt_h(tk)) / 2; bx0 = tw;
        k = GFX_H >= 32 ? 2 : 1; by0 = (GFX_H - txt_h(k) - 4) / 2; by1 = by0 + txt_h(k) + 4; ly = by0 + 2;
        sy = GFX_H >= 32 ? GFX_H - 3 : -1; sw = GFX_W - bx0 - 2;
    } else if (WIDE) {
        ty = GFX_H >= 24 ? 1 : 0; by0 = ty + 9; by1 = by0 + (GFX_H >= 24 ? 10 : GFX_H - by0); ly = by0 + (GFX_H >= 24 ? 2 : 1);
        sy = GFX_H >= 24 ? GFX_H - 2 : -1; sw = GFX_W - 2;
    }
    gfx_fill(RGB(8, 3, 0));
    txt(tx, ty, t, tk, RGB(255, 170, 40));
    gfx_rect(bx0, by0 - 1, GFX_W - bx0, 1, edge, 1);
    if (by1 < GFX_H) gfx_rect(bx0, by1, GFX_W - bx0, 1, edge, 1);
    gfx_rect(bx0, by0, GFX_W - bx0, by1 - by0, bg, 1);
    int w = txt_w(line, k), off = (int)(now / 40u % (uint32_t)w);
    gfx_clip(bx0, by0, GFX_W, by1);
    txt(bx0 - off, ly, line, k, ink);
    txt(bx0 + w - off, ly, line, k, ink);
    gfx_noclip();
    if (sy >= 0) gfx_rect(bx0 + 1, sy, (tm->s * sw + 30) / 60, GFX_H >= 32 ? 2 : 1, RGB(120, 50, 10), 1);
}

/* ---- 41: melting clock: a watch draped over a branch, its lower half running down ----------------- */
static int seg_d2(int px, int py, int vx, int vy)                    /* squared distance from p to the segment 0..v */
{
    int t = px * vx + py * vy, l2 = vx * vx + vy * vy;
    if (t > 0 && l2) {
        if (t >= l2) { px -= vx; py -= vy; }
        else { px -= vx * t / l2; py -= vy * t / l2; }
    }
    return px * px + py * py;
}

static void face_melt(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    const int cx = 248, cy = 160, R = 150;                              /* the watch, unmelted: 1/16 px of 32 */
    /* drawn for 32 px and scaled by S / 32, in the middle of a strip with the landscape on either side */
    const int S = FX_MIN, ox = (GFX_W - S) / 2, th = S < 32 ? 32 / S : 1;   /* hands and marks a little bolder when small */
    int ha = ((tm->h % 12) * 256 + tm->m * 256 / 60) / 12, ma = tm->m * 256 / 60, sa = tm->s * 256 / 60;
    int hx = SN(ha) * 80 / 127, hy = -CS(ha) * 80 / 127, mx = SN(ma) * 122 / 127, my = -CS(ma) * 122 / 127;
    int sx = SN(sa) * 126 / 127, sy = -CS(sa) * 126 / 127, mk[12][2];
    for (int k = 0; k < 12; k++) { mk[k][0] = SN(k * 256 / 12) * 114 / 127; mk[k][1] = -CS(k * 256 / 12) * 114 / 127; }
    for (int y = 0; y < GFX_H; y++) {
        int Y = (y * 16 + 8) * 32 / S, yd = (Y - 8) / 16;                /* the sky, the ground: by the row */
        rgb_t land = yd < 22 ? fx_mix(RGB(70, 110, 170), RGB(245, 200, 120), yd * 256 / 22) : fx_mix(RGB(125, 88, 46), RGB(70, 48, 26), (yd - 22) * 256 / 10);
        for (int x = 0; x < GFX_W; x++) {
            int X = ((x - ox) * 16 + 8) * 32 / S, U = X, V = Y;
            rgb_t c = land;
            if (x < ox || x >= ox + S) { gfx_px(x, y, c); continue; }   /* only the landscape out there */
            if (Y > 176) {                                              /* below the fold it hangs and stretches */
                int xd = (X - 8) / 16, b = 240 - (xd > 20 ? xd - 20 : 20 - xd) * 16;
                if (b < 0) b = 0;
                int s = 256 + b + SN((int)(now / 30u) + xd * 9) * 14 / 128;
                V = 176 + (Y - 176) * 256 / s;
                U = X + (Y - 176) * b / 1000;
            }
            int dx = U - cx, dy = V - cy, d2 = dx * dx + dy * dy;
            if (d2 < (R + 12) * (R + 12)) {
                if (d2 >= (R - 14) * (R - 14)) c = RGB(215, 175, 75);          /* the gold case */
                else {
                    c = RGB(242, 234, 205);
                    for (int k = 0; k < 12; k++)
                        if ((dx - mk[k][0]) * (dx - mk[k][0]) + (dy - mk[k][1]) * (dy - mk[k][1]) < 12 * 12 * th * th) c = RGB(90, 80, 70);
                    if (seg_d2(dx, dy, hx, hy) < 20 * 20 * th * th || seg_d2(dx, dy, mx, my) < 14 * 14 * th * th) c = RGB(30, 25, 25);
                    if (th == 1 && seg_d2(dx, dy, sx, sy) < 7 * 7) c = RGB(200, 40, 30);   /* small: no room for it */
                }
            }
            gfx_px(x, y, c);
        }
    }
    gfx_line(ox + 0, 12 * S / 32, ox + 6 * S / 32, 11 * S / 32, RGB(70, 45, 25));   /* the branch */
    gfx_line(ox + 0, 13 * S / 32, ox + 6 * S / 32, 12 * S / 32, RGB(55, 35, 20));
    uint32_t dp = now % 2500u;                                         /* now and then a drop falls */
    if (dp < 700u) gfx_px(ox + 20 * S / 32, 28 * S / 32 + (int)(dp * dp / 120000u) * S / 32, RGB(235, 215, 160));
    if (WIDE) sides(S - S / 8, tm, hh, show_date, 0, RGB(250, 238, 210), RGB(250, 238, 210), 0, RGB(45, 28, 18));
}

/* ---- 42: 3D digits: thick digits with depth, a light sweeping over them ---------------------------- */
static const rgb_t TOP3[2] = { RGB(255, 150, 60), RGB(90, 210, 255) }, LOW3[2] = { RGB(230, 40, 90), RGB(70, 80, 235) };

static void digit3d(int x, int y, int w, int h, int th, int dep, int d, int r, int band)
{
    for (int k = dep; k >= 1; k--) gfx_7seg(x + k, y + k, w, h, th, d, gfx_scale(LOW3[r], (uint8_t)(dep > 1 ? 120 - (k - 1) * 50 / (dep - 1) : 120)));
    int bw = h * 3 / 13 > 3 ? h * 3 / 13 : 3;                         /* the light's half width */
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++) {
            if (!gfx_7seg_hit(px, py, w, h, th, d)) continue;
            rgb_t c = fx_mix(TOP3[r], LOW3[r], py * 256 / (h - 1));
            int dd = x + px + y + py - band;
            if (dd > -bw && dd < bw) c = fx_mix(c, RGB(255, 255, 255), (bw - (dd < 0 ? -dd : dd)) * 210 / bw);
            gfx_px(x + px, y + py, c);
        }
}

static void face_3d(const clock_tm_t *tm, int hh, int show_date, uint32_t now)
{
    static const int X[4] = { 3, 17, 3, 17 }, Y[4] = { 1, 1, 17, 17 };
    int v[4] = { hh / 10, hh % 10, tm->m / 10, tm->m % 10 };
    int band = (int)(now % 2600u) * (GFX_W + GFX_H + 6) / 2600 - 20;
    gfx_fill(RGB(5, 5, 12));
    if (!WIDE) {
        int ox = (GFX_W - 32) / 2, oy = (GFX_H - 32) / 2;
        for (int i = 0; i < 4; i++) digit3d(ox + X[i], oy + Y[i], 10, 13, 3, 2, v[i], i >> 1, band);
        return;
    }
    /* strips: one row as tall as the panel allows; with lots of room the date (or smaller seconds) beside it */
    int dep = GFX_H >= 32 ? 3 : (ROOMY || GFX_H >= 24) ? 2 : 1, h = GFX_H - 1 - dep - (GFX_H >= 32);
    int g = dep + 1, cg = g + 1 + (ROOMY ? GFX_H / 8 : 0), w = h * 10 / 13, rem, need = 0, kd = 0, th, dx[4];
    int sh = h / 2 + 2, sw = sh * 10 / 13, sth = sh / 4 > 2 ? sh / 4 : 2, sdep = dep > 1 ? dep - 1 : 1;
    char b[8];
    date_str(tm, b);
    if (ROOMY) need = show_date ? txt_w(b, 1) : 2 * (sw + sdep) + 2;
    for (;; w--) {                                                     /* as wide as leaves room beside */
        rem = GFX_W - (4 * w + 2 * g + cg + dep) - (need ? cg : 0);
        if (rem >= need || w <= 4) break;
    }
    if (ROOMY && show_date) { kd = fit(b, rem - 2, GFX_H - 2); need = txt_w(b, kd); }
    th = h * 3 / 13 < w / 3 ? h * 3 / 13 : w / 3;
    if (th < 2) th = 2;
    row4((GFX_W - 4 * w - 2 * g - cg - dep - (need ? need + cg : 0)) / 2, w, g, cg, dx);
    int y0 = (GFX_H - h - dep) / 2;
    for (int i = 0; i < 4; i++) digit3d(dx[i], y0, w, h, th, dep, v[i], i >> 1, band);
    int x = dx[3] + w + dep + cg;
    if (ROOMY && show_date) txt(x, (GFX_H - txt_h(kd)) / 2, b, kd, RGB(190, 150, 230));
    else if (ROOMY)
        for (int i = 0; i < 2; i++) digit3d(x + i * (sw + sdep + 2), y0 + h - sh, sw, sh, sth, sdep, i ? tm->s % 10 : tm->s / 10, 1, band);
}

/* ---- dispatch ----------------------------------------------------------------------------------- */
static uint8_t  last_style = 255;
static uint32_t last_now;

void clock3_draw(unsigned style, const clock_tm_t *tm, int hh, int fmt24, int show_date, uint32_t now, unsigned ms)
{
    style %= CLOCK3_STYLES;
    if (style != last_style || now - last_now > 250u) {               /* (re)started: fresh state */
        for (int i = 0; i < 12; i++) { C3.cur[i] = -1; C3.old[i] = -1; C3.t[i] = now; }
        for (int i = 0; i < 4; i++) C3.from[i] = -1;
        C3.ev = now; C3.calls = 0;
    }
    last_style = (uint8_t)style; last_now = now;
    switch (style) {
    case 0:  face_blocks(tm, hh, show_date, now, ms); break;
    case 1:  face_squares(tm, hh, show_date, now); break;
    case 2:  face_abacus(tm, hh, show_date, now); break;
    case 3:  face_scope(tm, hh, show_date, now, ms); break;
    case 4:  face_clocks(tm, hh, show_date, now); break;
    case 5:  face_station(tm, hh, show_date, now, ms); break;
    case 6:  face_cuckoo(tm, hh, show_date, now); break;
    case 7:  face_vfd(tm, hh, fmt24, show_date, ms); break;
    case 8:  face_flipdot(tm, hh, show_date, now, ms); break;
    case 9:  face_term(tm, hh, fmt24, show_date, now); break;
    case 10: face_odometer(tm, hh, show_date, now, ms); break;
    case 11: face_candle(tm, hh, show_date, now); break;
    case 12: face_decimal(tm, hh, show_date, ms); break;
    case 13: face_radar(tm, hh, show_date, now); break;
    case 14: face_ticker(tm, hh, show_date, now); break;
    case 15: face_melt(tm, hh, show_date, now); break;
    default: face_3d(tm, hh, show_date, now); break;
    }
}
