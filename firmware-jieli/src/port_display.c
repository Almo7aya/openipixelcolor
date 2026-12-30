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
 * of every row of every bit plane, in shift order (the rightmost column first). Five planes, the top five
 * bits of each colour, lit for 100, 200, 400, 800 and 1600 ticks of the 24 MHz clock; brightness shortens
 * each on-time and the rest of the slot is dark. A lit time up to 20 us is timed inside the handler, longer
 * ones end with the next interrupt (light()). A timer interrupt shows them in one of two orders, as each
 * board's vendor firmware does:
 *  - plane by plane (all boards): every row of a plane, then the next plane. With the CPU as clock a row is
 *    shifted in while the panel is dark; the parallel port sends the next row while the current one is lit.
 *  - row by row (ROW_MAJOR, as the 32 x 16's stock firmware): every plane of a row, then the next row, so
 *    the address only changes once a row. The first plane is shown while the second is shifted in, for as
 *    many columns as its time takes (lit0); the others are lit by the timer. On the 32 x 16 it was worse
 *    than plane by plane (111, 112), so nothing uses it now. (The 32 x 16 garbles every picture that isn't
 *    the same along a row, the 48 x 24 with the same code doesn't: not solved.)
 * The handler and everything it reads live in RAM, so it keeps running while the flash is being written. */
#include <string.h>
#include "system/includes.h"
#include "asm/power_interface.h"
#include "drv/display.h"
#include "app/board.h"
#include "oipc.h"
#define PAP_BOARD (BOARD_FAMILY == 24 || BOARD_FAMILY == 29)   /* two data lines per colour, maybe the PAP */
/* scanned row by row, as the 32 x 16's stock firmware does: tried on the 32 x 16 in 111 and 112 and it was
   worse than plane by plane, so no board uses it for now (OIPC_ROW_MAJOR=1 to build it) */
#ifdef OIPC_ROW_MAJOR
#define ROW_MAJOR OIPC_ROW_MAJOR
#else
#define ROW_MAJOR 0
#endif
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
_Static_assert(!(ROW_MAJOR && PAP_BOARD), "row by row is for the boards clocked by the CPU");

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
#define LIT0_COLS 8u                                /* row by row: columns shifted while the first plane is lit
                                                       (~4 us, half the second plane's 200 ticks) */
#define GAP_TICKS 48u                               /* row by row: from latching the first plane to the next shift */
#if BOARD_FAMILY == 11
#define BUSY_MAX  240u                              /* 10 us: planes 0..2 busy-wait, 3..4 use timer IRQ */
#else
#define BUSY_MAX  480u                              /* lit times up to 20 us are timed inside the handler */
#endif
#define TMR_PND   (1u << 15)

extern const uint8_t gamma_lut[256];               /* firmware/src/drv/gamma_lut.c, gamma 2.2 */
static const uint16_t BRIGHT_ON[16] = {56, 63, 71, 80, 90, 102, 115, 130, 147, 166, 208, 261, 327, 409, 512, 640};   /* of 640 */
#if BOARD_FAMILY == 11
static const uint16_t SLOT[PLANES] = {50, 100, 200, 400, 800};   /* 1/32 scan: 2x faster planes (~220-260 Hz) */
#else
static const uint16_t SLOT[PLANES] = {100, 200, 400, 800, 1600};
#endif

/* used by the interrupt handler (code in RAM, data in RAM: nothing it touches is in the flash) */
static uint8_t pbuf[NBUF][PLANES][SCAN][W] __attribute__((aligned(4)));
static uint32_t addr_bits[SCAN], addr_mask;        /* each row's address on port A */
static volatile uint8_t showing;                    /* which picture the handler shows */
static volatile uint8_t pending;                    /* the other one is ready: take it at the next picture */
static volatile uint8_t row, plane, dark_phase, stopped;
static volatile uint16_t dark_ticks;               /* the dark rest of the slot being lit */
static volatile uint32_t rows_scanned;
static uint16_t on_ticks[PLANES], off_ticks[PLANES];
static volatile uint8_t lit0;                       /* row by row: columns the first plane stays lit */
static uint8_t use_pap, pap_sent;                   /* 192 x 32: the parallel port clocks; a row went out */
static uint8_t inited;

static uint8_t g_orientation = BOARD_ORIENT_DEFAULT;
static uint8_t g_gamma = 1;
static uint8_t g_level = 13;

/* Shifting a column in. The 32 x 16 keeps the vendor firmware's pace: 8 cycles from setting the data to
 * raising the clock, 20 with the clock high, the data left as it is for a while after the clock falls, each
 * write read back first so the wait starts once it has reached the pin (it garbles pictures at any pace
 * tried, not solved). The other boards shift about three times as fast, near 109's pace (perfect on the
 * 48 x 24): at the slow pace the 96 x 16's handler kept the CPU ~80 % busy and the effects ran at ~10 fps. */
#define NOP4() __asm__ volatile("nop\n nop\n nop\n nop")
#define WIDE() do { NOP4(); NOP4(); NOP4(); NOP4(); NOP4(); } while (0)   /* about 0.2 us at 96 MHz */
#if BOARD_FAMILY == 17
#define SETUP() do { NOP4(); NOP4(); } while (0)
#define HIGH()  WIDE()
#define HOLD()  do { NOP4(); NOP4(); NOP4(); NOP4(); } while (0)          /* about 0.17 us */
#define PIN_WRITE(port, v) do { (port)->OUT = (v); (void)(port)->OUT; } while (0)
#define CPU_CAP 0                                   /* as 113: no dark added (slot_pad) */
#else
#define SETUP() NOP4()
#define HIGH()  do { NOP4(); NOP4(); } while (0)    /* about 0.1 us, plus the port writes */
#define HOLD()  do { } while (0)
#define PIN_WRITE(port, v) do { (port)->OUT = (v); } while (0)
#define CPU_CAP 1
#endif

/* latch what was shifted in; a: port A with the row's address, clock and latch low, OE high */
static inline __attribute__((always_inline)) void latch(uint32_t a)
{
    PIN_WRITE(JL_PORTA, a | PIN_LAT);
    WIDE();
    PIN_WRITE(JL_PORTA, a);
    WIDE();
}

/* shift one row of one plane in, the rightmost column first, and latch it. During the first lit_cols
   columns OE is low: what was latched before stays lit (same row) */
static inline __attribute__((always_inline)) void shift_latch(const uint8_t *px, uint32_t a, unsigned lit_cols)
{
    uint32_t lit = a & ~PIN_OE;
    PIN_WRITE(JL_PORTA, lit_cols ? lit : a);
    for (unsigned c = 0; c < W; c++) {
        uint32_t lo = c < lit_cols ? lit : a;
        PIN_WRITE(JL_PORTC, px[c]);
        SETUP();
        PIN_WRITE(JL_PORTA, lo | PIN_CLK);
        HIGH();
        PIN_WRITE(JL_PORTA, lo);
        HOLD();
    }
    PIN_WRITE(JL_PORTA, a);
    SETUP();
    latch(a);
}

/* Light the latched row for plane p's time, then dark for the rest of its slot; a: port A, OE high. A short
 * time is timed here, by the running timer's count: an interrupt that comes late (the Bluetooth's, the
 * system's) then only lengthens the dark that follows, where ended by the next interrupt it lengthened
 * the light, a 1 us plane by tens of us: dim pictures and low bits flickered (48 x 24, 109). */
static inline __attribute__((always_inline)) void light(uint32_t a, unsigned p, unsigned pad)
{
    uint32_t on = on_ticks[p], off = off_ticks[p] + pad;
    JL_TIMER0->CNT = 0;
    if (on <= BUSY_MAX) {
        JL_TIMER0->PRD = on + off;                  /* the next interrupt: the end of the slot */
        JL_TIMER0->CON |= TMR_RUN;
        JL_PORTA->OUT = a & ~PIN_OE;
        for (unsigned n = 0; JL_TIMER0->CNT < on && !(JL_TIMER0->CON & TMR_PND) && n < 100000u; n++) { }
        JL_PORTA->OUT = a;
        dark_phase = 0;
    } else {
        JL_TIMER0->PRD = on;
        dark_ticks = (uint16_t)off;
        dark_phase = off != 0;
        JL_PORTA->OUT = a & ~PIN_OE;
        JL_TIMER0->CON |= TMR_RUN;
    }
}

/* Dark added to each plane's slot (pads[], worked out by update_pads() outside the handler) so the handler
 * leaves the app most of the CPU: a slot lasts 2.5 times what the handler spends in it (the shift, and a lit
 * time it waits out), but the refresh stays at MIN_HZ or more (the 192 x 32's long rows get less). The 96 x 16
 * at the slow pace refreshed ~110 times a second with the CPU ~80 % in here; now ~135, ~40 %. */
#if BOARD_FAMILY == 11
#define MIN_HZ 220u                                 /* 32-row scan: >=220 Hz eliminates visible scan bar */
#else
#define MIN_HZ 100u
#endif
#if CPU_CAP
static volatile uint16_t shift_ticks;               /* a row's shift, measured by the handler (24 MHz ticks) */
#endif
static volatile uint16_t pads[PLANES];

static void update_pads(void)
{
#if CPU_CAP
    unsigned st = shift_ticks, row = 0, add = 0, want[PLANES];
    for (unsigned p = 0; p < PLANES; p++) {
        unsigned on = on_ticks[p], have = st + on + off_ticks[p];
        unsigned busy = st + (on <= BUSY_MAX ? on : 0u), w = busy * 5u / 2u;
        want[p] = w > have ? w - have : 0u;
        row += have;
        add += want[p];
    }
    unsigned row_max = 24000000u / (MIN_HZ * SCAN), room = row_max > row ? row_max - row : 0u;
    for (unsigned p = 0; p < PLANES; p++)
        pads[p] = (uint16_t)(add <= room ? want[p] : want[p] * room / add);
#endif
}

/* the rest of a lit slot: dark. 1 if this interrupt was that */
static inline __attribute__((always_inline)) int dark_rest(void)
{
    if (!dark_phase) return 0;
    JL_PORTA->OUT |= PIN_OE;
    dark_phase = 0;
    JL_TIMER0->CNT = 0;
    JL_TIMER0->PRD = dark_ticks;
    JL_TIMER0->CON |= TMR_RUN;
    return 1;
}

#if ROW_MAJOR
AT_VOLATILE_RAM_CODE ___interrupt static void led_isr(void)
{
    JL_TIMER0->CON |= TMR_CLR;
    JL_TIMER0->CON &= ~TMR_RUN;
    if (stopped) { JL_PORTA->OUT |= PIN_OE; return; }
    if (dark_rest()) return;

    unsigned r = row, p = plane;
    JL_PORTA->OUT |= PIN_OE;                        /* the last plane's time is over */
    uint32_t a = (JL_PORTA->OUT & ~(addr_mask | PIN_CLK | PIN_LAT)) | addr_bits[r];   /* changes at plane 0 only */
    shift_latch(pbuf[showing][p][r], a, p == 1u ? lit0 : 0u);   /* plane 1 goes in while plane 0 is shown */

    unsigned cur = p;
    rows_scanned++;
    if (++p >= PLANES) {
        p = 0;
        if (++r >= SCAN) {
            r = 0;
            if (pending) { showing ^= 1u; pending = 0; }
        }
    }
    row = (uint8_t)r;
    plane = (uint8_t)p;
    if (cur == 0u) {                                /* shown during the next shift */
        dark_phase = 0;
        JL_TIMER0->CNT = 0;
        JL_TIMER0->PRD = GAP_TICKS;
        JL_TIMER0->CON |= TMR_RUN;
    } else {
        light(a, cur, 0u);
    }
}
#else
AT_VOLATILE_RAM_CODE ___interrupt static void led_isr(void)
{
    JL_TIMER0->CON |= TMR_CLR;
    JL_TIMER0->CON &= ~TMR_RUN;
    if (stopped) { JL_PORTA->OUT |= PIN_OE; return; }
    if (dark_rest()) return;

    unsigned r = row, p = plane;
    JL_PORTA->OUT |= PIN_OE;                        /* dark while changing rows */
    uint32_t a = (JL_PORTA->OUT & ~(addr_mask | PIN_CLK | PIN_LAT)) | addr_bits[r];
#if CPU_CAP
    JL_TIMER0->CNT = 0;                             /* time the shift (light() starts the timer again) */
    JL_TIMER0->PRD = 0xFFFFu;
    JL_TIMER0->CON |= TMR_RUN;
#endif
#if PAP_BOARD
    if (use_pap) {                                  /* this row went out while the last one was lit */
        for (unsigned n = 0; pap_sent && n < 20000u && !(JL_PAP->CON & (1u << 7)); n++) { }   /* ~45 us */
        JL_PAP->CON |= 1u << 6;
        a = (JL_PORTA->OUT & ~(addr_mask | PIN_LAT)) | addr_bits[r];
        PIN_WRITE(JL_PORTA, a);
        latch(a);
    } else
#endif
        shift_latch(pbuf[showing][p][r], a, 0u);
#if CPU_CAP
    shift_ticks = (uint16_t)((shift_ticks * 7u + JL_TIMER0->CNT) >> 3);
#endif

    unsigned cur = p;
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
#if PAP_BOARD
    if (use_pap) {                                  /* send the next row while this one is lit */
        JL_PAP->ADR = (uint32_t)pbuf[showing][p][r];
        JL_PAP->CNT = W;
        pap_sent = 1;
    }
#endif
    light(a, cur, pads[cur]);                       /* light the row */
}
#endif
/* ---------------------------------------------------------------------------------------------------- */

static void set_times(void)
{
    for (unsigned p = 0; p < PLANES; p++) {
        uint32_t on = (uint32_t)SLOT[p] * BRIGHT_ON[g_level] / 640u;
        if (on < 4u) on = 4u;
        on_ticks[p] = (uint16_t)on;
        off_ticks[p] = (uint16_t)(SLOT[p] - on);
    }
    lit0 = (uint8_t)((LIT0_COLS * BRIGHT_ON[g_level] + 320u) / 640u);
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

static void timer_start(void)
{
    JL_TIMER0->CON = TMR_CLR;
    JL_TIMER0->CNT = 0;
    JL_TIMER0->PRD = 2400;                          /* first interrupt after 0.1 ms */
    JL_TIMER0->CON = TMR_RUN | TMR_OSC;
}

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
#if !PAP_BOARD
    /* as the stock firmwares of these boards set them up: the fast lines (clock, latch, enable, colour data)
       with the port's strong drive, and PA12, PB6 and PB7 held low (113 left both as the chip starts them;
       the 32 x 16's data lines, which change at every column, may need the strength) */
    static const uint8_t fast[] = { IO_PORTA_02, IO_PORTA_03, IO_PORTA_05, IO_PORTC_00, IO_PORTC_01, IO_PORTC_02 };
    for (unsigned i = 0; i < sizeof fast; i++) gpio_set_hd(fast[i], 1);
    out_pin(IO_PORTA_12, 0);
    out_pin(IO_PORTB_06, 0);
    out_pin(IO_PORTB_07, 0);
#endif
    addr_mask = ((1u << bits) - 1u) << shift;
#if BOARD_FAMILY == 11
    /* TR2310H116 32x32: 4x TC7262G row decoders share A0-A2 on PA6-PA8; E1/~E2 enables use PA9 (bit 3),
       PA10 (bit 4) and PA12 (~bit 4) so exactly one decoder is active for each of the 32 rows. */
    addr_mask |= 1u << 12;
#endif
    for (unsigned r = 0; r < SCAN; r++) {
        unsigned addr = (BOARD_FAMILY == 23 && r >= 16u) ? r + 8u : r;   /* 48 x 24: rows 16-23 at 24-31 */
        addr_bits[r] = (uint32_t)addr << shift;
#if BOARD_FAMILY == 11
        if (r < 16u) addr_bits[r] |= 1u << 12;      /* PA12 = ~PA10: U27 (0-7), U28 (8-15), U29 (16-23), U30 (24-31) */
#endif
    }
    memset(pbuf, 0, sizeof pbuf);
    showing = 0; pending = 0; row = 0; plane = 0; dark_phase = 0; stopped = 0; pap_sent = 0;
    set_times();

    request_irq(IRQ_TIME0_IDX, 6, led_isr, 0);
    timer_start();
    inited = 1;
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
    update_pads();                                  /* follows the measured shift and the brightness */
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

/* the handler stops the timer at its next interrupt and leaves the panel dark */
void display_suspend(void)
{
    if (!inited) return;
    stopped = 1;
    JL_PORTA->OUT |= PIN_OE;
}

void display_resume(void)
{
    if (!inited || !stopped) return;
    row = 0; plane = 0; dark_phase = 0; pap_sent = 0;
    stopped = 0;
    timer_start();
}

uint32_t display_rows_scanned(void) { return rows_scanned; }
