/* The 192 x 32's link to its Bluetooth chip (BOARD_FAMILY 29).
 *
 * On this board the AC635N doesn't do Bluetooth itself (the SDK's stack isn't even started: build.py,
 * sdk.patch): a separate chip does, and passes each packet the phone writes on to the AC635N the way the stock
 * firmware expects (docs/OTHER-PANELS.md, "The JieLi panels"):
 *
 *   chip -> AC635N  first only the packet's length (2 bytes, little-endian) on UART2 RX (PB10); the UART
 *                   interrupt then sets SPI1 up as a slave to take exactly that many bytes by DMA, and the chip
 *                   clocks in the whole packet, length included (clock PB0, data PB2, PB3 low while it sends)
 *   AC635N -> chip  replies as the bare packet (len cmd status extra) on UART2 TX (PB9)
 *   both            3 Mbaud 8N1, no checksum, no flow control
 *
 * Whole packets go into port_link.c's ring, so the app takes them as on the other boards. The chip's own
 * messages are handled here, from link_poll():
 *   0xC005  from the chip (what it means isn't known): answered as the stock firmware does, once its start-up
 *           is over; bytes 4-5 go on to proto.c, which reports them as the module's version (0x8005)
 *   0x55AA  payload 2: the update. The panel goes dark, echoes the packet, closes UART2 and hands PB9/PB10 to
 *           JieLi's UART update code (the SDK's uart_update.c, slave, on UART1); the chip then feeds it the
 *           .ufw. It restarts into the new bank when done; if the update fails it stays dark until it's
 *           switched off and on, as the stock firmware does. Other payloads are only echoed.
 *
 * What the stock firmware doesn't settle is a named constant below (README.md lists them). */
#include "app/board.h"
#if BOARD_FAMILY == 29
#include <string.h>
#include "system/includes.h"
#include "asm/clock.h"
#include "asm/uart_dev.h"
#include "uart_update.h"
#include "app/fwinfo.h"
#include "app/screens.h"
#include "drv/display.h"
#include "drv/link.h"
#include "hal/timer.h"
#include "oipc.h"

#define PIN_TX        IO_PORTB_09                 /* UART2's own pins */
#define PIN_RX        IO_PORTB_10
#define PIN_SCK       IO_PORTB_00                 /* SPI1, pin set A; its data out PB1 stays unused */
#define PIN_SDI       IO_PORTB_02
#define PIN_CS        IO_PORTB_03
#define LINK_BAUD     3000000u
#define RX_MAX        OIPC_PKT_MAX                /* longer packets aren't taken (stock: up to 12 320 bytes) */

/* SPI1 CON bits (named as in the SDK's spi.c) */
#define SPI_EN        (1u << 0)
#define SPI_SLAVE     (1u << 1)
#define SPI_CS_EN     (1u << 2)
#define SPI_BIDIR     (1u << 3)                   /* data in on DI, out on DO */
#define SPI_SMP_FALL  (1u << 4)                   /* sample on the falling clock edge */
#define SPI_UD_FALL   (1u << 5)                   /* change DO on the falling edge */
#define SPI_CLK_IDLE_H (1u << 6)
#define SPI_CS_IDLE_H (1u << 7)
#define SPI_DIR_IN    (1u << 12)
#define SPI_IE        (1u << 13)
#define SPI_CLR_PND   (1u << 14)
#define SPI_PND       (1u << 15)

/* the open points, set as the stock firmware sets them */
#define SPI_MODE      SPI_SMP_FALL                /* clock idle low, data sampled on its falling edge (mode 1) */
#define SPI_CS        SPI_CS_EN                   /* the controller's CS enable (SPI1 has no CS pin of its own) */
#define SPI_CLK_HZ    2000000u                    /* only fills BAUD: the chip's clock sets the pace */
#define CS_CHECK      1                           /* a packet counts only if PB3 is low when it has arrived */
#define C005_READY_MS SCREENS_BOOT_MS             /* answer 0xC005 after the boot screen (stock: start-up animation) */
static const uint8_t C005_ANSWER[3] = { 0x01, 0x16, 0x8F };   /* after status 0: "1.22" and the model byte */
#define UPDATE_ARG    2u                          /* 05 00 AA 55 02 */
#define ECHO_WAIT     2000u                       /* ~0.1 ms: the echo's last byte leaves before UART2 closes */

static uint8_t uart_ring[16] __attribute__((aligned(4)));         /* UART2's receive DMA: only headers */
static uint8_t spi_buf[RX_MAX] __attribute__((aligned(4)));       /* SPI1's DMA: one packet */
static uint8_t tx_buf[32] __attribute__((aligned(4)));            /* replies, for UART2's DMA */
static const uart_bus_t *uart;
static volatile uint16_t armed;                                    /* the length SPI1 is taking, 0 = none */
static uint32_t t_start;
static uint8_t c005_seen, c005_ver[2];

/* SPI1 done: the packet is complete if it's as long as announced and PB3 is low */
___interrupt static void spi_isr(void)
{
    unsigned len = armed;
    JL_SPI1->CON = (JL_SPI1->CON & ~(SPI_EN | SPI_PND)) | SPI_CLR_PND;   /* off until the next header */
    armed = 0;
    if (!len || (CS_CHECK && (JL_PORTB->IN & (1u << 3)))) return;
    if ((unsigned)(spi_buf[0] | (spi_buf[1] << 8)) != len) return;
    oipc_link_rx(spi_buf, len);
}

/* UART2 (interrupt): two bytes arrived = a header, or 1 ms passed with a stray byte */
static void uart_isr(void *bus, u32 status)
{
    KFIFO *f = &((uart_bus_t *)bus)->kfifo;
    if (status == UT_RX && f->buf_in - f->buf_out >= 2u) {
        unsigned len = f->buffer[f->buf_out++ & (f->buf_size - 1u)];
        len |= (unsigned)f->buffer[f->buf_out++ & (f->buf_size - 1u)] << 8;
        JL_SPI1->CON = (JL_SPI1->CON & ~(SPI_EN | SPI_PND)) | SPI_CLR_PND;   /* a transfer cut short is forgotten */
        armed = 0;
        if (len < 4u || len > RX_MAX) return;     /* not taken: SPI1 stays off while the chip sends it */
        armed = (uint16_t)len;
        JL_SPI1->CON |= SPI_EN | SPI_DIR_IN;
        JL_SPI1->ADR = (uint32_t)spi_buf;
        JL_SPI1->CNT = len;                        /* armed: the chip's clock moves the bytes */
    } else if (status == UT_RX_OT) {
        f->buf_out = f->buf_in;                    /* out of step: start again at the next header */
    }
}

static void in_pin(unsigned io, int pull_up)
{
    gpio_set_direction(io, 1);
    gpio_set_pull_up(io, pull_up);
    gpio_set_pull_down(io, 0);
    gpio_set_die(io, 1);
}

void oipc_btchip_init(void)
{
    t_start = millis();
    JL_IOMAP->CON1 &= ~(1u << 4);                  /* SPI1 on pin set A */
    in_pin(PIN_SCK, 0);
    in_pin(PIN_SDI, 0);
    in_pin(PIN_CS, 1);                             /* high while the chip isn't sending */
    JL_SPI1->CON = SPI_SLAVE | SPI_BIDIR | SPI_MODE | SPI_CS | SPI_CS_IDLE_H | SPI_CLR_PND;
    JL_SPI1->BAUD = clk_get("spi") / SPI_CLK_HZ - 1u;
    JL_SPI1->BUF = 0;
    request_irq(IRQ_SPI1_IDX, 5, spi_isr, 0);
    JL_SPI1->CON |= SPI_IE;

    static const struct uart_platform_data_t cfg = {
        .tx_pin = PIN_TX, .rx_pin = PIN_RX,
        .rx_cbuf = uart_ring, .rx_cbuf_size = sizeof uart_ring,
        .frame_length = 2, .rx_timeout = 1,         /* an interrupt for every 2 bytes, or 1 ms after a stray one */
        .isr_cbfun = uart_isr, .baud = LINK_BAUD,
    };
    uart = uart_dev_open(&cfg);
}

void oipc_btchip_send(const uint8_t *data, unsigned len)
{
    if (!uart || len > sizeof tx_buf) return;
    memcpy(tx_buf, data, len);
    uart->write(tx_buf, len);                      /* returns when it's out */
}

/* JieLi's UART update keeps asking classic Bluetooth to leave its power-saving mode (the SDK has that only
 * with classic Bluetooth built in); there's none here */
int bt_comm_edr_sniff_clean(void) { return 1; }

/* 05 00 AA 55 02: hand the chip over to JieLi's UART update, in the stock firmware's order. Doesn't return. */
static void start_update(const uint8_t *pkt)
{
    display_suspend();
    display_blank();
    fw_prepare_reset();                            /* the update ends in a restart: not a crash */
    oipc_btchip_send(pkt, 5);
    for (volatile unsigned d = 0; d < ECHO_WAIT; d++) { }

    irq_disable(IRQ_SPI1_IDX);
    JL_SPI1->CON = SPI_CLR_PND;                    /* from here the chip only uses the UART */
    uart_dev_close((uart_bus_t *)uart);
    uart = NULL;
    in_pin(PIN_TX, 1);
    in_pin(PIN_RX, 1);

    uart_update_cfg cfg = {                        /* UART1, through the pin crossbar, as stock */
        .rx = PIN_RX, .tx = PIN_TX, .input_channel = INPUT_CH1, .output_channel = CH2_UT1_TX,
    };
    uart_update_init(&cfg);
    for (;;) os_time_dly(100);                     /* the app stops here */
}

int oipc_btchip_own(const uint8_t *pkt, unsigned len)
{
    switch (link_cmd(pkt)) {
    case 0xC005: {
        if (fw_mode() != FW_MODE_NORMAL || millis() - t_start >= C005_READY_MS)
            link_reply(0xC005, 0, C005_ANSWER, sizeof C005_ANSWER);
        int news = len >= 6u && (!c005_seen || pkt[4] != c005_ver[0] || pkt[5] != c005_ver[1]);
        if (news) { c005_seen = 1; c005_ver[0] = pkt[4]; c005_ver[1] = pkt[5]; }
        return !news;                              /* the same again: not passed on (proto.c would take it for traffic) */
    }
    case 0x55AA:
        if (len < 5u) return 1;
        if (pkt[4] == UPDATE_ARG) start_update(pkt);
        oipc_btchip_send(pkt, 5);                  /* other payloads: only echoed */
        return 1;
    default:
        return 0;
    }
}

#endif
