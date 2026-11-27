/* Screens the panel shows by itself, all drawn with code (no bitmaps). The logo: an open colour ring (the
 * colours of the panel) around a pixel "i", with one pixel escaping through the gap at the top right (open).
 * The ring is computed, so it can draw itself, fill up, shrink and grow. Two sizes: the big ring for the
 * logo and firmware updates, a small ring at the top with a word below it for everyday things.
 *   boot       the ring draws itself, the "i" rises and its dot drops in, the pixel escapes; the logo moves
 *              up and "open", "ipixel", "color" and the version step through the band below
 *   welcome    first start (nothing saved yet): the small logo, "open ipixel color" scrolling, and between
 *              two passes the "i" flips into the Bluetooth sign (connect to me)
 *   update     a firmware update arrives: the ring fills with colour clockwise from the gap, pixels stream
 *              in through the gap, big digits in the middle (dark while each block is written)
 *   connected  an app connected: the loose pixel flies back in, a light ring pulses out, Bluetooth sign
 *   saving     an animation is being stored: the small ring fills, an arrow drops in, the percentage; then
 *              a tick and "saved"
 * That is the layout of square panels (STACK). On strips the ring is as tall as the panel and the words go
 * beside it: the logo moves aside to the left (shrinking if the words need the room) and they step in
 * beside it (SIDE: 48 x 24, 96 x 16, 192 x 32); a strip too short for a word beside the ring (32 x 16) shows
 * the ring and the words in turn (NARROW): the logo steps out at the top as the first word comes in, and the
 * welcome name travels across with the ring, which stops in the middle for the Bluetooth sign. The update
 * digits sit beside the ring and the pixels stream in from the far end; the light ring pulses out to both ends.
 * Text is the 5x7 font (never smaller; twice the size beside the ring on long strips), words step in or
 * scroll, movement is eased. Integer maths only.
 * The design prototype is design/logos/logos.c (same drawing at 32 x 32, renders GIFs).
 */
#include "screens.h"
#include "tables.h"
#include "fwinfo.h"
#include "ota.h"
#include "fx_util.h"

/* ---- layouts by shape (see above) ----------------------------------------------------------------- */
#define BAND_W   30                                     /* the widest word ("ipixel", "saved") and a column */
#define STACK    (!FX_WIDE && GFX_H >= 24)
#define REST_B   (GFX_W - BAND_W - 2 < GFX_H ? GFX_W - BAND_W - 2 : GFX_H)   /* the ring's box at rest beside it */
#define SIDE     (!STACK && REST_B >= 16)
#define NARROW   (!STACK && !SIDE)

/* ---- small maths on 0..256 ---------------------------------------------------------------------- */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int prog(int t, int a, int d) { return t <= a ? 0 : t >= a + d ? 256 : (t - a) * 256 / d; }
static int ease_out(int p) { int q = 256 - p; return 256 - q * q / 256; }
static int ease_in(int p) { return p * p / 256; }
static int ease_io(int p) { return p < 128 ? ease_in(2 * p) / 2 : 128 + ease_out(2 * p - 256) / 2; }
static int back_out(int p) { int q = p - 256, q2 = q * q / 256, q3 = q2 * q / 256; return 256 + 692 * q3 / 256 + 436 * q2 / 256; }
static int sinx(int phase) { return (int)sin8[phase & 255] - 128; }
static int lerp(int a, int b, int p) { return a + (b - a) * p / 256; }

#define WHITE RGB(255, 255, 255)
#define INK   RGB(240, 244, 255)                        /* the "i": white with a breath of blue */
#define BLUE  RGB(76, 140, 255)
#define GREEN RGB(60, 255, 122)
#define GREY  RGB(150, 156, 168)
static rgb_t dim(rgb_t c, int k) { return gfx_scale(c, (uint8_t)clampi(k, 0, 255)); }
static rgb_t mix(rgb_t a, rgb_t b, int p)
{
    p = clampi(p, 0, 256);
    return RGB(lerp((int)((a >> 16) & 255u), (int)((b >> 16) & 255u), p), lerp((int)((a >> 8) & 255u), (int)((b >> 8) & 255u), p),
               lerp((int)(a & 255u), (int)(b & 255u), p));
}
static void fade_all(int k) { for (int y = 0; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) gfx_px(x, y, dim(gfx_get(x, y), k)); }

/* ---- text: the 5x7 font (twice the size beside the ring on long strips), a colour per letter; words
   stepping through a band ----------------------------------------------------------------------------- */
static int char2(int x, int y, char ch, rgb_t c)        /* the 5x7 font at twice the size; returns the advance */
{
    if (ch < 32 || ch > 126) ch = '?';
    if (ch == ' ') return 6;
    const uint8_t *g = font5x7[ch - 32];
    int a = 0, b = 4;
    while (a < 4 && !g[a]) a++;
    while (b > a && !g[b]) b--;
    for (int col = a; col <= b; col++)
        for (int r = 0; r < 7; r++) if (g[col] & (1u << r)) gfx_rect(x + 2 * (col - a), y + 2 * r, 2, 2, c, 1);
    return 2 * (b - a + 2);
}
static void text_cols(int x, int y, int sc, const char *s, const rgb_t *cols, int n)
{
    for (int i = 0; s[i]; i++) x += sc > 1 ? char2(x, y, s[i], cols[i % n]) : gfx_char(x, y, s[i], cols[i % n]);
}
/* words (scale sc) centred in columns x..x+w-1 on row y; they move `step` rows and show in rows top..bot-1 */
typedef struct { int x, w, y, step, top, bot, sc; } band_t;
static band_t band_beside(int x)                        /* the rest of the strip from column x */
{
    int sc = GFX_W - x >= 2 * BAND_W && GFX_H >= 16 ? 2 : 1, y = (GFX_H - 7 * sc) / 2;
    band_t b = { x, GFX_W - x, y, 8 * sc, y, y + 7 * sc, sc };
    return b;
}
static band_t word_band(void)                           /* where the boot words go */
{
    if (STACK) { band_t b = { 0, GFX_W, GFX_H - 8, 8, GFX_H - 8, GFX_H - 1, 1 }; return b; }
    if (SIDE) return band_beside(REST_B + 2);
    band_t b = { 0, GFX_W, (GFX_H - 7) / 2, GFX_H, 0, GFX_H, 1 };   /* the whole strip: the words follow the logo out */
    return b;
}
/* in from below over 300 ms at t_in; out at the top the same way at t_out (= the next word's t_in), so
   the two move together a step apart; t_out < 0: stays */
static void band_word(const band_t *b, const char *w, int t, int t_in, int t_out, const rgb_t *cols, int n)
{
    if (t < t_in || (t_out >= 0 && t >= t_out + 300)) return;
    int off = b->step - b->step * ease_out(prog(t, t_in, 300)) / 256;
    if (t_out >= 0 && t >= t_out) off = -b->step * ease_out(prog(t, t_out, 300)) / 256;
    gfx_clip(b->x, b->top, b->x + b->w, b->bot);
    text_cols(b->x + (b->w - b->sc * gfx_text_width(w)) / 2, b->y + off, b->sc, w, cols, n);
    gfx_noclip();
}
static void ring_hues(unsigned spin, rgb_t out[5])     /* five colours taken round the ring, for "color" */
{
    for (int i = 0; i < 5; i++) out[i] = gfx_hsv((uint8_t)((unsigned)i * 48u + spin), 220, 255);
}

/* big digits, 6 x 10 with a 2 px stroke (a row = 6 bits, bit 5 = left), 2 px apart, centred on cx; sc: size */
static const uint8_t DIGIT[10][10] = {
    { 0x1E, 0x3F, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3F, 0x1E }, { 0x0C, 0x1C, 0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x3F },
    { 0x1E, 0x3F, 0x33, 0x03, 0x07, 0x0E, 0x1C, 0x38, 0x3F, 0x3F }, { 0x1E, 0x3F, 0x33, 0x03, 0x0E, 0x0F, 0x03, 0x33, 0x3F, 0x1E },
    { 0x07, 0x0F, 0x1B, 0x33, 0x33, 0x3F, 0x3F, 0x03, 0x03, 0x03 }, { 0x3F, 0x3F, 0x30, 0x3E, 0x3F, 0x03, 0x03, 0x33, 0x3F, 0x1E },
    { 0x1E, 0x3F, 0x30, 0x3E, 0x3F, 0x33, 0x33, 0x33, 0x3F, 0x1E }, { 0x3F, 0x3F, 0x03, 0x07, 0x0E, 0x0C, 0x1C, 0x18, 0x18, 0x18 },
    { 0x1E, 0x3F, 0x33, 0x33, 0x1E, 0x3F, 0x33, 0x33, 0x3F, 0x1E }, { 0x1E, 0x3F, 0x33, 0x33, 0x3F, 0x1F, 0x03, 0x03, 0x3F, 0x1E },
};
static void digits(int cx, int y, unsigned value, rgb_t c, int sc)
{
    unsigned d[2], n = 0;
    if (value > 99u) value = 99u;
    if (value >= 10u) d[n++] = value / 10u;
    d[n++] = value % 10u;
    int x = cx - sc * (int)(n * 8u - 2u) / 2;
    for (unsigned i = 0; i < n; i++, x += 8 * sc)
        for (int r = 0; r < 10; r++)
            for (int k = 0; k < 6; k++) if (DIGIT[d[i]][r] & (0x20u >> k)) gfx_rect(x + k * sc, y + r * sc, sc, sc, c, 1);
}

/* a 2 px thick tick through three points, drawn up to `len` pixels along its path */
static void tick(int x0, int y0, int x1, int y1, int x2, int y2, int len, rgb_t c)
{
    int px[2][3] = { { x0, x1, x2 }, { y0, y1, y2 } }, done = 0;
    for (int seg = 0; seg < 2; seg++) {
        int ax = px[0][seg], ay = px[1][seg], bx = px[0][seg + 1], by = px[1][seg + 1];
        int dx = bx > ax ? bx - ax : ax - bx, dy = by > ay ? ay - by : by - ay, sx = ax < bx ? 1 : -1, sy = ay < by ? 1 : -1, err = dx + dy;
        for (;;) {
            if (done++ >= len) return;
            gfx_px(ax, ay, c); gfx_px(ax, ay + 1, c);
            if (ax == bx && ay == by) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; ax += sx; }
            if (e2 <= dx) { err += dx; ay += sy; }
        }
    }
}

/* Bluetooth signs: 7 x 11 (bit 6 = left) and 5 x 7 (bit 4 = left); scale_y squashes them to the middle row */
static const uint8_t BT7[11] = { 0x08, 0x0C, 0x0A, 0x49, 0x2A, 0x1C, 0x2A, 0x49, 0x0A, 0x0C, 0x08 };
static const uint8_t BT5[7] = { 0x04, 0x06, 0x15, 0x0E, 0x15, 0x06, 0x04 };
static void rune(int cx, int cy, int big, int scale_y, rgb_t c)
{
    if (big) { for (int r = 0; r < 11; r++) for (int k = 0; k < 7; k++) if (BT7[r] & (0x40u >> k)) gfx_px(cx - 3 + k, cy + (r - 5) * scale_y / 256, c); }
    else     { for (int r = 0; r < 7; r++) for (int k = 0; k < 5; k++) if (BT5[r] & (0x10u >> k)) gfx_px(cx - 2 + k, cy + (r - 3) * scale_y / 256, c); }
}

/* =================================================================================================
 * The ring. Doubled coordinates (pixel centres are odd numbers), radii in 1/10 doubled px. Big (in a
 * 32 px box): outer 13.6 px, inner 8.3 px; small: 9.6 / 5.8 px. Gap at the top right (angles 210..238 of
 * 256, 0 = right, clockwise); hues go round the ring and turn with `spin`.
 * ================================================================================================= */
#define BIG_RO   272
#define BIG_RI   166
#define SMALL_RO 192
#define SMALL_RI 116
#define GAP_A    210u
#define GAP_B    238u
#define ARC      ((int)(256u - (GAP_B - GAP_A) - 1u))

static unsigned angle8(int dx, int dy)                  /* 1/256 turns, 0 = right, clockwise (y down) */
{
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (!ax && !ay) return 0;
    int mn = ax < ay ? ax : ay, mx = ax < ay ? ay : ax;
    int t = mn * 256 / mx;
    int a = (32 * t + 11 * t * (256 - t) / 256) / 256;
    if (ay > ax) a = 64 - a;
    if (dx < 0) a = 128 - a;
    if (dy < 0) a = 256 - a;
    return (unsigned)a & 255u;
}

typedef struct { int cx2, cy2, ro, ri, edge; } ring_t;  /* centre (doubled), radii, the dimmer outer edge */
static ring_t ring_box(int cx2, int cy2, int box)       /* the big ring in a box x box square */
{
    ring_t r = { cx2, cy2, BIG_RO * box / 32, BIG_RI * box / 32, 26 * box / 32 };
    return r;
}
static ring_t ring_at(int p)        /* 0 = big in the middle, 256 = at rest (small at the top; at the left of a strip) */
{
    if (STACK) {
        int sb = (GFX_H - 8) * 4 / 3 < FX_MIN ? (GFX_H - 8) * 4 / 3 : FX_MIN;   /* the small ring's box, over the band */
        ring_t r = { GFX_W, lerp(GFX_H, GFX_H - 10, p), lerp(BIG_RO * FX_MIN / 32, SMALL_RO * sb / 32, p),
                     lerp(BIG_RI * FX_MIN / 32, SMALL_RI * sb / 32, p), 26 * FX_MIN / 32 };
        return r;
    }
    if (SIDE) return ring_box(lerp(GFX_W, REST_B, p), GFX_H, lerp(GFX_H, REST_B, p));
    return ring_box(GFX_W, GFX_H, FX_MIN);
}

/* how each part of the ring lights up (from = 0 right after the gap .. ARC-1 just before it):
   reveal  drawn up to there (0..256), the drawing tip white-hot
   filled  full colour up to there, then `pulse` up to `coming`, then dim (updates, saving)
   sweep   >= 0: a light running round (done), flash > 0: everything whitened */
typedef struct { int reveal, filled, coming, pulse, sweep, flash; } look_t;
static int ring_v(const look_t *l, int from)
{
    int tip = l->reveal * ARC / 256;
    if (from >= tip) return 0;
    if (l->reveal < 256 && from >= tip - 10) return 255 + 170 * (10 - (tip - from)) / 10;
    int v = from < l->filled ? 255 : from < l->coming ? l->pulse : 30;
    if (from < l->filled && from + 3 >= l->filled && l->filled < ARC) v = 365;          /* the leading edge shines */
    if (l->sweep >= 0) { int dd = l->sweep - from; if (dd >= 0 && dd < 24) v = 255 + 230 * (24 - dd) / 24; }
    return v + l->flash;
}
static void ring(ring_t g, unsigned spin, const look_t *l)
{
    int ro2 = g.ro * g.ro / 100, ri2 = g.ri * g.ri / 100, edge2 = (g.ro - g.edge) * (g.ro - g.edge) / 100;
    int cx = g.cx2 / 2, cy = g.cy2 / 2, rr = g.ro / 20 + 2;               /* only the ring's square */
    for (int y = cy - rr < 0 ? 0 : cy - rr; y < GFX_H && y <= cy + rr; y++)
        for (int x = cx - rr < 0 ? 0 : cx - rr; x < GFX_W && x <= cx + rr; x++) {
            int X = 2 * x + 1 - g.cx2, Y = 2 * y + 1 - g.cy2, d2 = X * X + Y * Y;
            if (d2 <= ri2 || d2 > ro2) continue;
            unsigned a = angle8(X, Y);
            if (a >= GAP_A && a <= GAP_B) continue;
            int v = ring_v(l, (int)((a - GAP_B - 1u) & 255u));
            if (v <= 0) continue;
            int w = v > 255 ? v - 255 : 0;                  /* above 255: whitened */
            rgb_t c = gfx_hsv((uint8_t)(a + spin), 255, (uint8_t)(d2 > edge2 ? (v > 255 ? 255 : v) * 3 / 4 : (v > 255 ? 255 : v)));
            gfx_px(x, y, w ? mix(c, WHITE, w) : c);
        }
}
static const look_t FULL = { 256, ARC, ARC, 0, -1, 0 };
static int hole_rows(ring_t g)                          /* rows of the hole below the centre line (5 in the small ring) */
{
    int ri2 = g.ri * g.ri / 100, h = 0;
    while ((2 * h + 3) * (2 * h + 3) + 1 <= ri2) h++;
    return h;
}

/* the "i", sized to the hole: big (13 rows), small (9) or tiny (8: the stem a row shorter, the dot a row
   lower); grow 0..256 raises the stem from its foot; dot_dy: the dot's offset (it drops in), -99 = no dot yet */
enum { I_BIG, I_SMALL, I_TINY };
static int i_size(ring_t g) { return g.ri >= 142 ? I_BIG : g.ri >= 100 ? I_SMALL : I_TINY; }
static void letter_i(int cx, int cy, int size, int grow, int dot_dy, rgb_t c)
{
    if (grow <= 0) return;
    if (size == I_BIG) {
        int h = 10 * clampi(grow, 0, 256) / 256;
        gfx_rect(cx - 2, cy + 5, 4, 1, c, 1);
        if (h > 1) gfx_rect(cx - 1, cy + 5 - h, 2, h, c, 1);
        if (grow >= 256) gfx_rect(cx - 2, cy - 4, 3, 1, c, 1);
        if (dot_dy > -99) gfx_rect(cx - 1, cy - 7 + dot_dy, 2, 2, c, 1);
    } else {
        int t = size == I_TINY, h = (6 - t) * clampi(grow, 0, 256) / 256;
        gfx_rect(cx - 2, cy + 3, 4, 1, c, 1);
        if (h > 1) gfx_rect(cx - 1, cy + 3 - h, 2, h, c, 1);
        if (grow >= 256) gfx_rect(cx - 2, cy - 2 + t, 3, 1, c, 1);
        if (dot_dy > -99) gfx_rect(cx - 1, cy - 5 + t + dot_dy, 2, 1, c, 1);
    }
}
static void i_squashed(int cx, int cy, int size, int k)    /* k 0..256: squashed to its middle row (a flip) */
{
    if (k >= 256) { letter_i(cx, cy, size, 256, 0, INK); return; }
    int h = (size == I_BIG ? 6 : 4) * k / 256;
    gfx_clip(0, cy - h - 1, GFX_W, cy + h + 1);
    letter_i(cx, cy, size, 256, 0, INK);
    gfx_noclip();
}

/* the loose pixel (2 x 2, 1 x 1 by a small ring) on the 45-degree line through the gap; out 0..256: 0 = in
   the gap, 256 = well outside (beyond: further); trail > 0 copies behind it moving out, < 0 moving in */
static void loose_pixel(ring_t g, int out, int trail, unsigned spin, int k)
{
    int r16 = g.ro * 8 / 10, d0 = r16 * 70 / 100, d1 = r16 * 128 / 100, big = g.ro >= 180;
    rgb_t base = gfx_hsv((uint8_t)(224u + spin), 50, 255);
    for (int s = trail ? 2 : 0; s >= 0; s--) {
        int d16 = lerp(d0, d1, out) - s * trail;
        if (trail > 0 && d16 < d0 && s) continue;
        int off = d16 * 181 / 256;                          /* / sqrt 2 */
        rgb_t c = dim(base, s ? k * (3 - s) / 5 : k);
        if (big) gfx_rect(g.cx2 / 2 + (off + 8) / 16 - 1, g.cy2 / 2 - (off + 8) / 16 - 1, 2, 2, c, 1);
        else     gfx_px(g.cx2 / 2 + off / 16, g.cy2 / 2 - off / 16 - 1, c);
    }
}

/* ---- the screens -------------------------------------------------------------------------------- */
#define NAME "open ipixel color"
static void name_cols(unsigned spin, rgb_t cols[17])    /* "open ipixel " in ink, "color" round the ring */
{
    rgb_t hues[5];
    ring_hues(spin, hues);
    for (int i = 0; i < 17; i++) cols[i] = i < 12 ? INK : hues[i - 12];
}

void screens_logo(void)
{
    gfx_fill(0);
    ring_t g = ring_at(0);
    int tw = gfx_text_width(NAME);
    if (!STACK && FX_MIN + 3 + tw <= GFX_W) {           /* a long strip: the name beside the logo */
        int x = (GFX_W - FX_MIN - 3 - tw) / 2;
        rgb_t cols[17];
        name_cols(0, cols);
        g = ring_box(2 * x + FX_MIN, GFX_H, FX_MIN);
        text_cols(x + FX_MIN + 3, (GFX_H - 7) / 2, 1, NAME, cols, 17);
    }
    ring(g, 0, &FULL);
    letter_i(g.cx2 / 2, g.cy2 / 2, i_size(g), 256, 0, INK);
    loose_pixel(g, 256, 0, 0, 255);
}

void screens_boot(uint32_t ms)
{
    int t = (int)ms;
    gfx_fill(0);
    unsigned spin = ms / 6u;
    int shrink = ease_io(prog(t, 1350, 380));
    ring_t g = ring_at(shrink);
    if (NARROW) g.cy2 -= 2 * (GFX_H * ease_out(prog(t, 1700, 300)) / 256);   /* out at the top as "open" comes in */
    look_t l = FULL;
    l.reveal = ease_out(prog(t, 0, 650));
    ring(g, spin, &l);
    int dp = prog(t, 560, 320);
    letter_i(g.cx2 / 2, g.cy2 / 2, i_size(g), ease_out(prog(t, 330, 300)), dp ? -7 + 7 * back_out(dp) / 256 : -99, INK);
    if (t >= 880) {                                     /* a nudge back, then out through the gap */
        int out = t < 980 ? -20 * prog(t, 880, 100) / 256 : -20 + 276 * ease_out(prog(t, 980, 360)) / 256;
        loose_pixel(g, out, t < 1340 ? 22 : 0, spin, ease_out(prog(t, 880, 100)));
    }
    static const rgb_t ink[1] = { INK }, grey[1] = { GREY };
    rgb_t hues[5];
    ring_hues(spin, hues);
    band_t b = word_band();
    band_word(&b, "open", t, 1700, 2150, ink, 1);
    band_word(&b, "ipixel", t, 2150, 2600, ink, 1);
    band_word(&b, "color", t, 2600, 3050, hues, 5);
    band_word(&b, "v" FW_VERSION_STR, t, 3050, -1, grey, 1);
}

/* The name scrolls in from the right edge through the band (STACK: below the ring; SIDE: beside it, going
   in behind the ring), then the "i" flips into the Bluetooth sign and back. NARROW: the ring and the name
   travel across together, the next ring comes in and stops in the middle for the sign. One loop:
   screens_welcome_loop() (tools/sim/sim.c renders one). */
#define WELCOME_MS_PX  32u                              /* a font pixel (two px at twice the size) */
#define WELCOME_BT_MS  1400
static band_t welcome_band(void)
{
    int y = (GFX_H - 7) / 2;
    if (SIDE) return band_beside(REST_B + 2);
    if (STACK) return word_band();
    band_t b = { 0, GFX_W, y, 8, y, y + 7, 1 };
    return b;
}
static int welcome_scroll(const band_t *b)              /* ms from in at the right edge to out at the left */
{
    return (b->sc * gfx_text_width(NAME) + GFX_W) * (int)WELCOME_MS_PX / b->sc;
}
uint32_t screens_welcome_loop(void)
{
    band_t b = welcome_band();
    return (uint32_t)(welcome_scroll(&b) + WELCOME_BT_MS);
}
static void welcome_ring(ring_t g, unsigned spin, int b, int bob)   /* b < 0: the "i", else ms into the flip */
{
    int cx = g.cx2 / 2, cy = g.cy2 / 2, sz = i_size(g), big = g.ri >= 120;
    ring(g, spin, &FULL);
    if (b < 0) letter_i(cx, cy, sz, 256, 0, INK);
    else if (b < 120) i_squashed(cx, cy, sz, 256 - 206 * prog(b, 0, 120) / 256);
    else if (b < WELCOME_BT_MS - 240) rune(cx, cy, big, b < 240 ? 50 + 206 * prog(b, 120, 120) / 256 : 256, BLUE);
    else if (b < WELCOME_BT_MS - 120) rune(cx, cy, big, 256 - 206 * prog(b, WELCOME_BT_MS - 240, 120) / 256, BLUE);
    else i_squashed(cx, cy, sz, 50 + 206 * prog(b, WELCOME_BT_MS - 120, 120) / 256);
    loose_pixel(g, bob, 0, spin, 255);
}
void screens_welcome(uint32_t now)
{
    gfx_fill(0);
    unsigned spin = now / 22u;
    band_t nb = welcome_band();
    int tw = gfx_text_width(NAME), scroll = welcome_scroll(&nb);
    int lt = (int)(now % (uint32_t)(scroll + WELCOME_BT_MS)), b = lt < scroll ? -1 : lt - scroll;
    int bob = 150 + 100 * sinx((int)(now % 1800u * 256u / 1800u)) / 128, o = b < 0 ? lt * nb.sc / (int)WELCOME_MS_PX : 0;
    if (NARROW) {
        int x = (GFX_W - FX_MIN) / 2 - o;               /* the ring's left edge; the next ring a loop behind */
        for (int k = 0; k < 2; k++)
            if (x + k * (tw + GFX_W) < GFX_W) welcome_ring(ring_box(2 * (x + k * (tw + GFX_W)) + FX_MIN, GFX_H, FX_MIN), spin, b, bob);
    } else {
        welcome_ring(ring_at(256), spin, b, bob);
    }
    if (b < 0) {
        rgb_t cols[17];
        name_cols(spin, cols);
        gfx_clip(nb.x, nb.top, GFX_W, nb.bot);
        text_cols(GFX_W - o, nb.y, nb.sc, NAME, cols, 17);
        gfx_noclip();
    }
}

/* pixels flying in through the gap (updates): along the 45-degree line */
static const int8_t SIDE_OFF[4] = { -20, 6, 22, -6 };      /* across the stream, 1/16 px */
static void stream_in(ring_t g, uint32_t now, unsigned spin)
{
    int cx = g.cx2 / 2, cy = g.cy2 / 2, s32 = g.ro * 32 / BIG_RO;
    for (unsigned k = 0; k < 4u; k++) {
        int p = (int)((now + k * 290u) % 1160u), d16 = (352 - p * 208 / 1160) * s32 / 32;
        for (int tr = 0; tr < 2; tr++) {
            int dd = d16 + tr * 28 * s32 / 32;
            if (dd > 352 * s32 / 32) continue;
            int along = dd * 181 / 256, side = SIDE_OFF[k] * 181 / 256;
            int px = cx + (along + side + 8) / 16 - 1, py = cy - (along - side + 8) / 16;
            rgb_t c = gfx_hsv((uint8_t)(224u + spin + k * 20u), tr ? 200 : 80, 255);
            gfx_px(px, py, tr ? dim(c, 90) : c);
        }
    }
}
/* on a strip: from beyond its right end along the top, narrowing into the gap; more of them on longer
   strips, each with a streak of where it was the last frames */
static void stream_along(ring_t g, uint32_t now, unsigned spin)
{
    int cx = g.cx2 / 2, cy = g.cy2 / 2, o = (g.ro + g.ri) * 181 / 256 / 40, gx = cx + o, gy = cy - o - 1;   /* mid ring */
    unsigned n = 4u + (unsigned)(GFX_W - gx) / 24u;
    for (unsigned k = 0; k < n; k++)
        for (int tr = 3; tr >= 0; tr--) {
            int p = (int)((now + 1160u * 4u - (unsigned)tr * 25u + k * 1160u / n) % 1160u), q = p * 256 / 1160;
            if (p < tr * 25) continue;                  /* no streak back across the strip */
            int px = lerp(GFX_W + 1, gx, q), py = lerp(gy - 2, gy, q) + SIDE_OFF[k % 4u] * (256 - q) / 256 / 10;
            rgb_t c = gfx_hsv((uint8_t)(224u + spin + k * 20u), tr ? 200 : 80, 255);
            gfx_px(px, py, tr ? dim(c, 120 - tr * 30) : c);
        }
}

void screens_update(fb_t *fb, uint32_t now, uint32_t done, uint32_t total)
{
    gfx_target(fb);
    gfx_fill(0);
    if (done > total) done = total;
    uint32_t next = done + OTA_CHUNK > total ? total : done + OTA_CHUNK;
    unsigned spin = now / 16u;
    int sc = GFX_H >= 26 ? 2 : 1;                       /* strips: the digits beside the ring */
    int ub = GFX_W - 16 * sc < FX_MIN ? GFX_W - 16 * sc : FX_MIN, beside = !STACK && ub >= 16;
    ring_t g = beside ? ring_box(ub, GFX_H, ub) : ring_at(0);
    int cx = g.cx2 / 2, cy = g.cy2 / 2, s32 = g.ro * 32 / BIG_RO;
    look_t l = FULL;
    l.filled = total ? (int)(done * (uint32_t)ARC / total) : 0;     /* images are < 1 MiB: no overflow */
    l.coming = total ? (int)(next * (uint32_t)ARC / total) : 0;
    l.pulse = 80 + 150 * (sinx((int)(now % 760u * 256u / 760u)) + 128) / 255;
    ring(g, spin, &l);
    uint32_t pct = total ? done * 100u / total : 0u;
    if (pct >= 100u) { tick(cx - 6 * s32 / 32, cy, cx - 2 * s32 / 32, cy + 4 * s32 / 32, cx + 6 * s32 / 32, cy - 4 * s32 / 32, 99, GREEN); return; }
    if (beside) stream_along(g, now, spin);
    else stream_in(g, now, spin);
    if (beside) digits(ub + 2 + 7 * sc, (GFX_H - 10 * sc + 1) / 2, pct, WHITE, sc);
    else if (g.ri >= 150) digits(cx, cy - 5, pct, WHITE, 1);   /* in the hole when it is big enough */
}

void screens_connected(uint32_t ms)
{
    int t = (int)ms, hit = 360;
    gfx_fill(0);
    unsigned spin = ms / 6u;
    ring_t g = ring_at(0);
    int cx = g.cx2 / 2, cy = g.cy2 / 2;
    look_t l = FULL;
    if (t >= hit && t < hit + 320) l.flash = 200 * (256 - prog(t, hit, 320)) / 256;
    ring(g, spin, &l);
    if (t < hit) {                                      /* the loose pixel flies back in through the gap */
        letter_i(cx, cy, i_size(g), 256, 0, INK);
        loose_pixel(g, 256 - 560 * ease_in(prog(t, 40, hit - 40)) / 256, -26, spin, 255);
    } else {                    /* a light ring pulsing out to the ends of the panel (longer on a long one), 1/2 px */
        int d = 360 * (FX_MAX + 28) / 60, r = lerp(10, FX_MAX + 28, ease_out(prog(t, hit, d))), k = 255 - 255 * prog(t, hit, d) / 256;
        if (k > 0)
            for (int y = 0; y < GFX_H; y++) for (int x = 0; x < GFX_W; x++) {
                int X = 2 * x + 1 - g.cx2, Y = 2 * y + 1 - g.cy2, d2 = X * X + Y * Y;
                if (d2 >= (r - 3) * (r - 3) && d2 <= r * r) gfx_px(x, y, mix(gfx_get(x, y), WHITE, k));
            }
        rune(cx, cy, g.ri >= 120, clampi(back_out(prog(t, hit, 200)), 0, 280), BLUE);
    }
    if (t > 1150) fade_all(255 - 255 * prog(t, 1150, 250) / 256);
}

static void arrow_down(int cx, int y, rgb_t c)         /* 5 wide, 6 tall */
{
    gfx_rect(cx, y, 1, 3, c, 1);
    gfx_rect(cx - 2, y + 3, 5, 1, c, 1);
    gfx_rect(cx - 1, y + 4, 3, 1, c, 1);
    gfx_px(cx, y + 5, c);
}

void screens_saving(uint32_t now, uint32_t done, uint32_t total, int done_ms)
{
    gfx_fill(0);
    unsigned spin = now / 16u;
    ring_t g = ring_at(256);
    band_t b = word_band();
    if (NARROW) {                                       /* the ring at the left, the number beside it */
        g = ring_box(FX_MIN, GFX_H, FX_MIN);
        b = band_beside(FX_MIN + 1);
    }
    int cx = g.cx2 / 2, cy = g.cy2 / 2, hr = hole_rows(g);
    uint32_t pct = total ? (done > total ? 100u : done * 100u / total) : 0u;   /* total <= 640 KiB: no overflow */
    look_t l = FULL;
    l.filled = (int)pct * ARC / 100;
    l.coming = clampi((int)pct + 18, 0, 100) * ARC / 100;
    l.pulse = 80 + 150 * (sinx((int)(now % 760u * 256u / 760u)) + 128) / 255;
    if (done_ms >= 0) { l.filled = l.coming = ARC; l.sweep = done_ms < 340 ? ARC * done_ms / 300 : -1; }
    ring(g, spin, &l);
    static const rgb_t ink[1] = { INK }, green[1] = { GREEN };
    char s[5] = "100%";
    int pc = b.sc * gfx_text_width(s) <= b.w;           /* a narrow band: the number alone */
    if (!pc) s[3] = 0;
    if (done_ms < 0) {
        int p = (int)(now % 640u), y = cy - hr - 3 + (2 * hr - 1) * ease_in(p * 256 / 640) / 256;   /* drops through the hole */
        int k = p < 120 ? 255 * p / 120 : p > 520 ? 255 * (640 - p) / 120 : 255;
        gfx_clip(cx - hr - 1, cy - hr, cx + hr + 1, cy + hr + 1);
        arrow_down(cx, y, dim(INK, k));
        gfx_noclip();
        unsigned n = 0;
        if (pct >= 10u) s[n++] = (char)('0' + pct / 10u % 10u);
        if (pct >= 100u) { s[0] = '1'; s[1] = '0'; n = 2; }
        s[n++] = (char)('0' + pct % 10u);
        if (pc) s[n++] = '%';
        s[n] = 0;
        band_word(&b, s, 1000, 0, -1, ink, 1);
    } else {
        int k = g.ri >= 150 ? 2 : 1;                    /* the tick fills the hole */
        if (done_ms >= 200) tick(cx - 3 * k, cy, cx - k, cy + 2 * k, cx + 3 * k, cy - 2 * k, (done_ms - 200) / 25, GREEN);
        band_word(&b, s, done_ms, -300, 200, ink, 1);
        band_word(&b, b.sc * gfx_text_width("saved") <= b.w ? "saved" : "ok", done_ms, 200, -1, green, 1);
    }
}
