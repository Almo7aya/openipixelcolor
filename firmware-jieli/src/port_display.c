/* The LED panel of the 48 x 24 JieLi board (firmware/src/drv/display.h).
 *
 * Wiring (docs/OTHER-PANELS.md): red, green and blue data on PC0-PC2, shift clock PA5, latch PA2, output
 * enable PA3 (high = dark), row address A-E on PA6-PA10. One data line per colour for the whole panel; each of
 * the 24 rows has its own address (rows 16-23 at 24-31).
 *
 * A timer interrupt shows one row of one bit plane at a time: dark, set the row address, shift the 48 pixels
 * of the row (the rightmost first), latch, light it for the plane's time. Five bit planes (the top five bits
 * of each colour) with on-times of 100, 200, 400, 800 and 1600 ticks of the 24 MHz clock, all 24 rows of a
 * plane before the next: about 3 ms for a whole picture. Brightness shortens each on-time; the rest of the
 * slot is dark (a second interrupt). The handler and everything it reads live in RAM, so it keeps running
 * while the flash is being written.
 *
 * The app draws at 32 x 32 (BOARD_W x BOARD_H): display_show() turns that picture as set, scales it to
 * 24 x 24 (each 4 x 4 pixels averaged into 3 x 3) and puts it in the middle of the panel. */
#include <string.h>
#include "system/includes.h"
#include "asm/power_interface.h"
#include "drv/display.h"
#include "app/board.h"
#include "oipc.h"

#define W  OIPC_PANEL_W
#define H  OIPC_PANEL_H
#define FIT 24u                                     /* the 32 x 32 picture is shown this big */
#define FIT_X ((W - FIT) / 2u)
#define FIT_Y ((H - FIT) / 2u)

#define PIN_LAT   (1u << 2)                         /* port A bits */
#define PIN_OE    (1u << 3)
#define PIN_CLK   (1u << 5)
#define ADDR_SHIFT 6u
#define ADDR_MASK (0x1Fu << ADDR_SHIFT)

#define TMR_RUN   (1u << 0)                         /* count */
#define TMR_OSC   (1u << 3)                         /* 24 MHz crystal clock */
#define TMR_CLR   (1u << 14)                        /* clear pending */

#define PLANE_FIRST 3u
#define PLANE_LAST  7u

extern const uint8_t gamma_lut[256];               /* firmware/src/drv/gamma_lut.c, gamma 2.2 */
static const uint16_t BRIGHT_ON[16] = {56, 63, 71, 80, 90, 102, 115, 130, 147, 166, 208, 261, 327, 409, 512, 640};   /* of 640 */

/* used by the interrupt handler (code in RAM, data in RAM: nothing it touches is in the flash) */
static uint8_t fbuf[2][H][W * 3];                  /* panel pictures, R G B per pixel */
static volatile uint8_t showing;                    /* which picture the handler shows */
static volatile uint8_t pending;                    /* the other one is ready: take it at the next picture */
static volatile uint8_t row, plane = PLANE_FIRST, dark_phase, stopped;
static volatile uint16_t dark_ticks;               /* the dark rest of the slot being lit */
static volatile uint32_t rows_scanned;
static uint16_t on_ticks[8], off_ticks[8];

static uint8_t g_orientation = BOARD_ORIENT_DEFAULT;
static uint8_t g_gamma = 1;
static uint8_t g_level = 13;

#define NOP4() __asm__ volatile("nop\n nop\n nop\n nop")
#define WAIT() do { NOP4(); NOP4(); NOP4(); NOP4(); NOP4(); } while (0)   /* about 0.2 us at 96 MHz */

AT_VOLATILE_RAM_CODE ___interrupt static void led_isr(void)
{
    JL_TIMER0->CON |= TMR_CLR;
    JL_TIMER0->CON &= ~TMR_RUN;
    if (stopped) { JL_PORTA->OUT |= PIN_OE; return; }

    if (dark_phase) {                               /* the rest of the slot: dark */
        JL_PORTA->OUT |= PIN_OE;
        dark_phase = 0;
        JL_TIMER0->CNT = 0;
        JL_TIMER0->PRD = dark_ticks;
        JL_TIMER0->CON |= TMR_RUN;
        return;
    }

    unsigned r = row, p = plane;
    JL_PORTA->OUT |= PIN_OE;                        /* dark while shifting */
    unsigned addr = r < 16u ? r : r + 8u;
    uint32_t a = (JL_PORTA->OUT & ~(ADDR_MASK | PIN_CLK | PIN_LAT)) | (addr << ADDR_SHIFT);
    JL_PORTA->OUT = a;
    uint32_t clk_hi = a | PIN_CLK;

    const uint8_t *px = &fbuf[showing][r][(W - 1) * 3];
    for (unsigned c = 0; c < W; c++, px -= 3) {
        JL_PORTC->OUT = ((px[0] >> p) & 1u) | (((px[1] >> p) & 1u) << 1) | (((px[2] >> p) & 1u) << 2);
        NOP4();
        JL_PORTA->OUT = clk_hi;
        WAIT();
        JL_PORTA->OUT = a;
    }
    JL_PORTA->OUT = a | PIN_LAT;
    WAIT();
    JL_PORTA->OUT = a;
    WAIT();

    JL_TIMER0->CNT = 0;
    JL_TIMER0->PRD = on_ticks[p];
    dark_ticks = off_ticks[p];
    dark_phase = dark_ticks != 0;

    rows_scanned++;
    if (++r >= H) {
        r = 0;
        p = p >= PLANE_LAST ? PLANE_FIRST : p + 1u;
        if (p == PLANE_FIRST && pending) { showing ^= 1u; pending = 0; }
    }
    row = (uint8_t)r;
    plane = (uint8_t)p;

    JL_PORTA->OUT = a & ~PIN_OE;                    /* light the row */
    JL_TIMER0->CON |= TMR_RUN;
}
/* ---------------------------------------------------------------------------------------------------- */

static void set_times(void)
{
    static const uint16_t slot[8] = {0, 0, 0, 100, 200, 400, 800, 1600};
    for (unsigned p = PLANE_FIRST; p <= PLANE_LAST; p++) {
        uint32_t on = (uint32_t)slot[p] * BRIGHT_ON[g_level] / 640u;
        if (on < 4u) on = 4u;
        on_ticks[p] = (uint16_t)on;
        off_ticks[p] = (uint16_t)(slot[p] - on);
    }
}

static void out_pin(unsigned io, int value)
{
    gpio_set_pull_up(io, 0);
    gpio_set_pull_down(io, 0);
    gpio_set_die(io, 1);
    gpio_direction_output(io, value);
}

void display_init(void)
{
    static const uint8_t pins[] = { IO_PORTA_02, IO_PORTA_05, IO_PORTA_06, IO_PORTA_07, IO_PORTA_08,
                                    IO_PORTA_09, IO_PORTA_10, IO_PORTC_00, IO_PORTC_01, IO_PORTC_02 };
    out_pin(IO_PORTA_03, 1);                        /* output enable first: dark */
    for (unsigned i = 0; i < sizeof pins; i++) out_pin(pins[i], 0);
    memset(fbuf, 0, sizeof fbuf);
    showing = 0; pending = 0; row = 0; plane = PLANE_FIRST; dark_phase = 0; stopped = 0;
    set_times();

    JL_TIMER0->CON = TMR_CLR;
    JL_TIMER0->CNT = 0;
    JL_TIMER0->PRD = 2400;                          /* first interrupt after 0.1 ms */
    request_irq(IRQ_TIME0_IDX, 6, led_isr, 0);
    JL_TIMER0->CON = TMR_RUN | TMR_OSC;
}

void display_set_brightness(unsigned level)
{
    g_level = (uint8_t)(level > 15u ? 15u : level);
    set_times();
}

void display_set_orientation(unsigned o) { g_orientation = (uint8_t)(o & 3u); }
void display_set_gamma(int on)           { g_gamma = on ? 1u : 0u; }

/* the app's pixel (x, y) after turning the picture */
static inline const uint8_t *src_px(const uint8_t fb[32][32][3], unsigned x, unsigned y)
{
    switch (g_orientation) {
    case 0:  return fb[y][x];
    case 1:  return fb[31u - x][y];
    case 2:  return fb[31u - y][31u - x];
    default: return fb[x][31u - y];
    }
}

/* 4 source pixels -> 3: (3a + b) / 4, (b + c) / 2, (c + 3d) / 4 */
static inline unsigned fit3(unsigned k, unsigned a, unsigned b, unsigned c, unsigned d)
{
    switch (k) {
    case 0:  return (3u * a + b + 2u) >> 2;
    case 1:  return (b + c + 1u) >> 1;
    default: return (c + 3u * d + 2u) >> 2;
    }
}

int display_show(const uint8_t fb[32][32][3])
{
    if (pending) return 0;                          /* the last picture hasn't been taken yet */
    static uint8_t half[32][FIT][3];                /* scaled across, not yet down */
    for (unsigned y = 0; y < 32u; y++)
        for (unsigned ox = 0; ox < FIT; ox++) {
            unsigned g = ox / 3u * 4u, k = ox % 3u;
            const uint8_t *a = src_px(fb, g, y), *b = src_px(fb, g + 1u, y), *c = src_px(fb, g + 2u, y),
                          *d = src_px(fb, g + 3u, y);
            for (unsigned ch = 0; ch < 3u; ch++) half[y][ox][ch] = (uint8_t)fit3(k, a[ch], b[ch], c[ch], d[ch]);
        }
    uint8_t (*dst)[W * 3] = fbuf[showing ^ 1u];
    memset(dst, 0, sizeof fbuf[0]);
    for (unsigned oy = 0; oy < FIT; oy++) {
        unsigned g = oy / 3u * 4u, k = oy % 3u;
        uint8_t *out = &dst[FIT_Y + oy][FIT_X * 3u];
        for (unsigned ox = 0; ox < FIT; ox++)
            for (unsigned ch = 0; ch < 3u; ch++) {
                unsigned v = fit3(k, half[g][ox][ch], half[g + 1u][ox][ch], half[g + 2u][ox][ch], half[g + 3u][ox][ch]);
                *out++ = g_gamma ? gamma_lut[v] : (uint8_t)v;
            }
    }
    pending = 1;
    return 1;
}

void display_show_wait(const uint8_t fb[32][32][3])
{
    for (unsigned i = 0; i < 1000u && !display_show(fb); i++) os_time_dly(1);
}

void display_blank(void)
{
    memset(fbuf, 0, sizeof fbuf);
}

void display_suspend(void)
{
    stopped = 1;
    JL_PORTA->OUT |= PIN_OE;
}

uint32_t display_rows_scanned(void) { return rows_scanned; }
