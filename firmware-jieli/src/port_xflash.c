/* The external SPI flash of the 48 x 24 JieLi board (firmware/src/drv/xflash.h): SPI2 in the SDK's pin set
 * 'B' (clock on USB D+, data out on USB D-, data in on PA13, firmware-jieli/src/oipc_board.c) and chip select
 * on PB11, as the vendor firmware has it. Standard SPI NOR commands; the chip is found by its JEDEC id.
 *
 * Single bytes go through the SPI's registers here rather than the SDK's spi_send_byte()/spi_recv_byte(),
 * whose wait for the end of a byte can run for minutes when the SPI never finishes one: the first try on
 * a 32 x 16 panel restarted (the 4 s watchdog) every time in this file's xflash_init(). Here a byte that
 * hasn't finished after about a millisecond means there is no usable chip, and nothing more is sent. */
#include <string.h>
#include "system/includes.h"
#include "asm/spi.h"
#include "drv/xflash.h"
#include "hal/timer.h"
#include "oipc.h"

#define CS_BIT   (1u << 11)                         /* PB11 */
#define FLASH_SPI SPI2
#define SPI_DIR_IN  (1u << 12)                      /* JL_SPI2->CON, as the SDK's cpu/br23/spi.c names them */
#define SPI_PND_CLR (1u << 14)
#define SPI_PND     (1u << 15)
#define BYTE_POLLS  20000u                          /* a byte takes under 1 us at 12 MHz; this is ~1 ms */

static uint8_t  found, st_init, dead;               /* dead: a byte never finished */
static uint32_t jedec, size;

static inline void cs(int level) { if (level) JL_PORTB->OUT |= CS_BIT; else JL_PORTB->OUT &= ~CS_BIT; }

static int byte_done(void)
{
    for (unsigned n = 0; !dead && n < BYTE_POLLS; n++)
        if (JL_SPI2->CON & SPI_PND) { JL_SPI2->CON |= SPI_PND_CLR; return 0; }
    dead = 1;
    return -1;
}

static void tx(uint8_t b)
{
    if (dead) return;
    JL_SPI2->CON &= ~SPI_DIR_IN;
    JL_SPI2->BUF = b;
    byte_done();
}

static uint8_t rx(void)
{
    if (dead) return 0xFF;
    JL_SPI2->CON |= SPI_DIR_IN;
    JL_SPI2->BUF = 0xFF;
    return byte_done() ? 0xFF : (uint8_t)JL_SPI2->BUF;
}

static void cmd_addr(uint8_t c, uint32_t a)
{
    tx(c); tx((uint8_t)(a >> 16)); tx((uint8_t)(a >> 8)); tx((uint8_t)a);
}

static uint8_t read_status(void)
{
    cs(0); tx(0x05); uint8_t s = rx(); cs(1);
    return s;
}

static void write_enable(void) { cs(0); tx(0x06); cs(1); }

static int wait_ready(uint32_t ms)
{
    uint32_t t0 = millis();
    while (read_status() & 1u) {
        if (dead || millis() - t0 > ms) return -1;
        if (ms > 20u) os_time_dly(1);
    }
    return dead ? -1 : 0;
}

/* each part notes itself first (oipc_main.c), so a start that dies here says where */
int xflash_init(void)
{
    oipc_diag_detail(XF_PINS);
    gpio_set_pull_up(IO_PORTB_11, 0);
    gpio_set_pull_down(IO_PORTB_11, 0);
    gpio_set_die(IO_PORTB_11, 1);
    gpio_direction_output(IO_PORTB_11, 1);
    oipc_diag_detail(XF_OPEN);
    if (spi_open(FLASH_SPI) != 0) return 0;

    oipc_diag_detail(XF_ID);
    cs(0); tx(0x9F);
    uint8_t m = rx(), t = rx(), c = rx();
    cs(1);
    jedec = ((uint32_t)m << 16) | ((uint32_t)t << 8) | c;
    if (dead || m == 0x00 || m == 0xFF || c < 0x10 || c > 0x19) return 0;
    size = 1u << c;
    oipc_diag_detail(XF_STATUS);
    st_init = read_status();
    if (st_init & 0x3Cu) {                          /* block protection on: clear it */
        write_enable();
        cs(0); tx(0x01); tx(0x00); cs(1);
        wait_ready(50);
    }
    if (dead) return 0;
    found = 1;
    return 1;
}

int      xflash_ok(void)             { return found; }
uint32_t xflash_id(void)             { return jedec; }
uint32_t xflash_size(void)           { return found ? size : 0; }
uint8_t  xflash_status(void)         { return found ? read_status() : 0; }
uint8_t  xflash_status_at_init(void) { return st_init; }

int xflash_read(uint32_t addr, void *dst, uint32_t n)
{
    if (!found || addr + n > size) return -1;
    uint8_t *d = dst;
    while (n) {
        uint32_t k = n > 4096u ? 4096u : n;
        cs(0);
        cmd_addr(0x03, addr);
        int r = spi_dma_recv(FLASH_SPI, d, k);
        cs(1);
        if (r < 0) return -1;
        addr += k; d += k; n -= k;
    }
    return 0;
}

int xflash_erase(uint32_t addr)
{
    if (!found || addr >= size || wait_ready(3000) != 0) return -1;
    write_enable();
    cs(0); cmd_addr(0x20, addr & ~0xFFFu); cs(1);
    return wait_ready(1000);
}

int xflash_program(uint32_t addr, const void *src, uint32_t n)
{
    if (!found || addr + n > size) return -1;
    const uint8_t *s = src;
    while (n) {
        uint32_t k = 256u - (addr & 0xFFu);
        if (k > n) k = n;
        if (wait_ready(3000) != 0) return -1;
        write_enable();
        cs(0);
        cmd_addr(0x02, addr);
        for (uint32_t i = 0; i < k; i++) tx(s[i]);
        cs(1);
        addr += k; s += k; n -= k;
    }
    return wait_ready(50);
}

int xflash_write_sector(uint32_t addr, const void *src, uint32_t n)
{
    if (n > XFLASH_SECTOR || (addr & (XFLASH_SECTOR - 1u)) || xflash_erase(addr) != 0) return -1;
    return n ? xflash_program(addr, src, n) : 0;
}

int xflash_erase_all_start(void)
{
    if (!found || wait_ready(3000) != 0) return -1;
    write_enable();
    cs(0); tx(0xC7); cs(1);
    return 0;
}

int xflash_busy(void)
{
    if (!found) return -1;
    return read_status() & 1u;
}
