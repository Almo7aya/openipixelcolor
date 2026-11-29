/* The LED panel of the JieLi boards (firmware/src/drv/display.h).
 *
 * The panels all take their data the same way (docs/OTHER-PANELS.md): colour data on port C, a shift clock,
 * latch PA2, output enable PA3 (high = dark), a row address on port A. They differ in:
 *  - 48 x 24: one data line per colour (PC0-2), clock PA5, address A-E on PA6-10 (rows 16-23 at 24-31);
 *  - 32 x 16, 96 x 16: the same, 16 rows;
 *  - 64 x 32, 192 x 32: two data lines per colour (PC0-2 the top 16 rows, PC3-5 the bottom 16), 16
 *    addresses. The vendor firmware drives them one of two ways, chosen by PB7 at start: held low, the
 *    parallel port (PAP) sends the bytes with its write strobe on PA12 as the clock and the address is on
 *    PA5-8; else the CPU clocks PA5 and the address is on PA6-10.
 *
 * display_show() turns each picture (turned as set, gamma) into what goes on port C: a byte for every column
 * of every row of every bit plane, in shift order (the rightmost column first). A timer interrupt shows one
 * row of one plane at a time, the rows of a plane before the next plane: five planes (the top five bits of
 * each colour) lit for 100, 200, 400, 800 and 1600 ticks of the 24 MHz clock. Brightness shortens each
 * on-time; the rest of the slot is dark (a second interrupt). With the CPU as clock a row is shifted in
 * while the panel is dark; the parallel port sends the next row while the current one is lit. The handler
 * and everything it reads live in RAM, so it keeps running while the flash is being written. */
#include <string.h>
#include "system/includes.h"
#include "asm/power_interface.h"
#include "drv/display.h"
#include "app/board.h"
#include "oipc.h"
#define PAP_BOARD (BOARD_FAMILY == 24 || BOARD_FAMILY == 29)   /* two data lines per colour, maybe the PAP */
#if PAP_BOARD
#include "asm/pap.h"
#endif

#define W  BOARD_PANEL_W
#define H  BOARD_PANEL_H
#if PAP_BOARD
#define DUAL 1u                                     /* rows y and y + 16 at once */
#else
#define DUAL 0u
#endif
#define SCAN (DUAL ? H / 2u : H)                    /* row addresses */

_Static_assert(W == BOARD_W && H == BOARD_H, "the JieLi boards draw at the panel's size");

#define PIN_LAT   (1u << 2)                         /* port A bits */
#define PIN_OE    (1u << 3)
#define PIN_CLK   (1u << 5)

#define TMR_RUN   (1u << 0)                         /* count */
#define TMR_OSC   (1u << 3)                         /* 24 MHz crystal clock */
#define TMR_CLR   (1u << 14)                        /* clear pending */

#define PLANES    5u
#define PLANE0    3u                                /* the first plane is bit 3 */
#define BUF_BYTES (PLANES * SCAN * W)
#define NBUF      (BUF_BYTES <= 8192u ? 2u : 1u)    /* the big panel draws into the one being shown */

extern const uint8_t gamma_lut[256];               /* firmware/src/drv/gamma_lut.c, gamma 2.2 */
static const uint16_t BRIGHT_ON[16] = {56, 63, 71, 80, 90, 102, 115, 130, 147, 166, 208, 261, 327, 409, 512, 640};   /* of 640 */
static const uint16_t SLOT[PLANES] = {100, 200, 400, 800, 1600};

/* used by the interrupt handler (code in RAM, data in RAM: nothing it touches is in the flash) */
static uint8_t pbuf[NBUF][PLANES][SCAN][W] __attribute__((aligned(4)));
static uint32_t addr_bits[SCAN], addr_mask;        /* each row's address on port A */
static volatile uint8_t showing;                    /* which picture the handler shows */
static volatile uint8_t pending;                    /* the other one is ready: take it at the next picture */
static volatile uint8_t row, plane, dark_phase, stopped;
static volatile uint16_t dark_ticks;               /* the dark rest of the slot being lit */
static volatile uint32_t rows_scanned;
static uint16_t on_ticks[PLANES], off_ticks[PLANES];
static uint8_t use_pap, pap_sent;                   /* 192 x 32: the parallel port clocks; a row went out */

static uint8_t g_orientation = BOARD_ORIENT_DEFAULT;
static uint8_t g_gamma = 1;
static uint8_t g_level = 13;

#define NOP4() __asm__ volatile("nop\n nop\n nop\n nop")
#define NOP8() do { NOP4(); NOP4(); } while (0)
#define WAIT() do { NOP4(); NOP4(); NOP4(); NOP4(); NOP4(); } while (0)   /* about 0.2 us at 96 MHz */
/* Shifting a column in. The vendor firmware runs the CPU at 24 MHz and leaves 8 cycles between setting the
 * data and raising the clock, about 0.33 us, and 20 with the clock high. 4 cycles at 96 MHz (up to 109)
 * left the data only a few tens of ns at the pins, which a flexible panel's long lines don't seem to
 * manage: on the 32 x 16 the pictures that are the same along a row (white, colour bars, a column) came
 * out right and the others garbled. Each write is read back first, so the wait starts once it has
 * reached the pin. A row of 32 now takes about 25 us. */
#define SETUP() do { NOP8(); NOP8(); NOP8(); NOP8(); } while (0)   /* about 0.33 us at 96 MHz */
#define HIGH()  do { NOP8(); NOP8(); NOP8(); } while (0)           /* about 0.25 us */
#define PIN_WRITE(port, v) do { (port)->OUT = (v); (void)(port)->OUT; } while (0)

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
    JL_PORTA->OUT |= PIN_OE;                        /* dark while changing rows */
    uint32_t a = (JL_PORTA->OUT & ~(addr_mask | PIN_CLK | PIN_LAT)) | addr_bits[r];
#if PAP_BOARD
    if (use_pap) {                                  /* this row went out while the last one was lit */
        for (unsigned n = 0; pap_sent && n < 20000u && !(JL_PAP->CON & (1u << 7)); n++) { }   /* ~45 us */
        JL_PAP->CON |= 1u << 6;
        a = (JL_PORTA->OUT & ~(addr_mask | PIN_LAT)) | addr_bits[r];
        JL_PORTA->OUT = a;
    } else
#endif
    {
        PIN_WRITE(JL_PORTA, a);
        uint32_t clk_hi = a | PIN_CLK;
        const uint8_t *px = pbuf[showing][p][r];
        for (unsigned c = 0; c < W; c++) {
            PIN_WRITE(JL_PORTC, px[c]);
            SETUP();
            PIN_WRITE(JL_PORTA, clk_hi);
            HIGH();
            PIN_WRITE(JL_PORTA, a);
        }
        SETUP();
    }
    PIN_WRITE(JL_PORTA, a | PIN_LAT);
    HIGH();
    PIN_WRITE(JL_PORTA, a);
    WAIT();

    JL_TIMER0->CNT = 0;
    JL_TIMER0->PRD = on_ticks[p];
    dark_ticks = off_ticks[p];
    dark_phase = dark_ticks != 0;

    rows_scanned++;
    if (++r >= SCAN) {
        r = 0;
        if (++p >= PLANES) {
            p = 0;
            if (pending) { showing ^= 1u; pending = 0; }
        }
    }
    row = (uint8_t)r;
    plane = (uint8_t)p;

    JL_PORTA->OUT = a & ~PIN_OE;                    /* light the row */
    JL_TIMER0->CON |= TMR_RUN;
#if PAP_BOARD
    if (use_pap) {                                  /* send the next row while this one is lit */
        JL_PAP->ADR = (uint32_t)pbuf[showing][p][r];
        JL_PAP->CNT = W;
        pap_sent = 1;
    }
#endif
}
/* ---------------------------------------------------------------------------------------------------- */

static void set_times(void)
{
    for (unsigned p = 0; p < PLANES; p++) {
        uint32_t on = (uint32_t)SLOT[p] * BRIGHT_ON[g_level] / 640u;
        if (on < 4u) on = 4u;
        on_ticks[p] = (uint16_t)on;
        off_ticks[p] = (uint16_t)(SLOT[p] - on);
    }
}

static void out_pin(unsigned io, int value)
{
    gpio_set_pull_up(io, 0);
    gpio_set_pull_down(io, 0);
    gpio_set_die(io, 1);
    gpio_direction_output(io, value);
}

#if PAP_BOARD
/* PB7 held low (by the board) most of 20 reads: the parallel-port wiring, as the vendor firmware decides */
static int pap_wired(void)
{
    gpio_set_pull_up(IO_PORTB_07, 1);
    gpio_set_pull_down(IO_PORTB_07, 0);
    gpio_set_die(IO_PORTB_07, 1);
    gpio_direction_input(IO_PORTB_07);
    unsigned low = 0;
    for (unsigned i = 0; i < 20u; i++) {
        for (volatile unsigned d = 0; d < 2000u; d++) { }
        if (!gpio_read(IO_PORTB_07)) low++;
    }
    return low > 17u;
}
#endif

void display_init(void)
{
    out_pin(IO_PORTA_03, 1);                        /* output enable first: dark */
    out_pin(IO_PORTA_02, 0);
    unsigned shift = 6u, bits = 5u;
#if PAP_BOARD
    use_pap = (uint8_t)pap_wired();
    if (use_pap) {
        shift = 5u; bits = 4u;
        hw_pap_init(0);                             /* PC0-5 (D2-D7), PA9-10 (D0-1), write strobe PA12 */
        JL_PAP->CON &= ~(1u << 1);                  /* out */
    }
#endif
    static const uint8_t ports[] = { IO_PORTA_05, IO_PORTA_06, IO_PORTA_07, IO_PORTA_08, IO_PORTA_09, IO_PORTA_10,
                                     IO_PORTC_00, IO_PORTC_01, IO_PORTC_02, IO_PORTC_03, IO_PORTC_04, IO_PORTC_05 };
    for (unsigned i = 0; i < sizeof ports; i++) {
        unsigned io = ports[i];
        if (!DUAL && io > IO_PORTC_02) continue;    /* PC3-5 aren't the panel's on one-line boards */
        if (use_pap && (io >= IO_PORTA_09)) continue;   /* the parallel port's */
        out_pin(io, 0);
    }
    addr_mask = ((1u << bits) - 1u) << shift;
    for (unsigned r = 0; r < SCAN; r++) {
        unsigned addr = (BOARD_FAMILY == 23 && r >= 16u) ? r + 8u : r;   /* 48 x 24: rows 16-23 at 24-31 */
        addr_bits[r] = (uint32_t)addr << shift;
    }
    memset(pbuf, 0, sizeof pbuf);
    showing = 0; pending = 0; row = 0; plane = 0; dark_phase = 0; stopped = 0; pap_sent = 0;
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

/* a panel that isn't square can only be turned half way round: 1 and 3 act as 0 and 2 */
void display_set_orientation(unsigned o) { g_orientation = (uint8_t)(o & 3u); }
void display_set_gamma(int on)           { g_gamma = on ? 1u : 0u; }

/* the app's pixel at panel position (x, y), after turning the picture */
static inline const uint8_t *src_px(const uint8_t fb[H][W][3], unsigned x, unsigned y)
{
#if W == H
    switch (g_orientation) {
    case 0:  return fb[y][x];
    case 1:  return fb[W - 1u - x][y];
    case 2:  return fb[H - 1u - y][W - 1u - x];
    default: return fb[x][H - 1u - y];
    }
#else
    return (g_orientation & 2u) ? fb[H - 1u - y][W - 1u - x] : fb[y][x];
#endif
}

/* the three colour bits of one plane of a pixel, as port C takes them */
static inline unsigned px_bits(const uint8_t *g, unsigned bit)
{
    return ((g[0] >> bit) & 1u) | (((g[1] >> bit) & 1u) << 1) | (((g[2] >> bit) & 1u) << 2);
}

int display_show(const uint8_t fb[BOARD_H][BOARD_W][3])
{
    if (NBUF > 1u && pending) return 0;            /* the last picture hasn't been taken yet */
    unsigned dst = NBUF > 1u ? showing ^ 1u : 0u, shift = use_pap ? 2u : 0u;   /* PAP: D2-D7 are PC0-5 */
    for (unsigned r = 0; r < SCAN; r++)
        for (unsigned c = 0; c < W; c++) {
            unsigned x = W - 1u - c;                /* shift order: the rightmost column first */
            uint8_t top[3], bot[3] = { 0, 0, 0 };
            const uint8_t *s = src_px(fb, x, r);
            for (unsigned ch = 0; ch < 3u; ch++) top[ch] = g_gamma ? gamma_lut[s[ch]] : s[ch];
            if (DUAL) {
                s = src_px(fb, x, r + SCAN);
                for (unsigned ch = 0; ch < 3u; ch++) bot[ch] = g_gamma ? gamma_lut[s[ch]] : s[ch];
            }
            for (unsigned p = 0; p < PLANES; p++) {
                unsigned v = px_bits(top, PLANE0 + p) | (px_bits(bot, PLANE0 + p) << 3);
                pbuf[dst][p][r][c] = (uint8_t)(v << shift);
            }
        }
    if (NBUF > 1u) pending = 1;
    return 1;
}

void display_show_wait(const uint8_t fb[BOARD_H][BOARD_W][3])
{
    for (unsigned i = 0; i < 1000u && !display_show(fb); i++) os_time_dly(1);
}

void display_blank(void)
{
    memset(pbuf, 0, sizeof pbuf);
}

void display_suspend(void)
{
    stopped = 1;
    JL_PORTA->OUT |= PIN_OE;
}

uint32_t display_rows_scanned(void) { return rows_scanned; }
