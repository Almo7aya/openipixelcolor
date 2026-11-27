/* app_port.h on the JieLi board.
 *
 * Storage for settings.c: on the other boards three 4 KiB sectors of the internal flash (settings log, picture,
 * text strip) read as memory. Here the program owns the internal flash (two banks of JieLi's update scheme), so
 * the three sectors live in RAM and are written to the external flash at 0x2000-0x4FFF, below the animation
 * slots (anim.h). A write always succeeds in RAM; the flash copy follows from the main loop when the chip is
 * free (after the first start it erases itself for up to 40 s). Without the external flash they stay in RAM:
 * the panel then starts with factory settings each time. */
#include <string.h>
#include "app/app_port.h"
#include "drv/display.h"
#include "drv/link.h"
#include "drv/xflash.h"
#include "oipc.h"

#define WIN_BASE   0x1FB000u                        /* settings.c: text strip 0x1FB000, picture 0x1FC000, log 0x1FD000 */
#define WIN_N      3u
#define SECTOR     4096u
#define X_BASE     0x2000u                          /* their place in the external flash */

static uint8_t win[WIN_N][SECTOR] __attribute__((aligned(4)));
static uint8_t dirty;                               /* bit per sector: the flash copy is behind */
static uint8_t ext;                                 /* the external flash is there */
static const uint8_t erased[256] = { [0 ... 255] = 0xFF };

void app_set_brightness_pct(unsigned pct)
{
    unsigned level = pct / 6u;                      /* as on the other boards: min(pct / 6, 15) */
    display_set_brightness(level > 15u ? 15u : level);
}

void app_set_orientation(unsigned o) { display_set_orientation(o & 3u); }

void app_reply(uint16_t cmd, uint8_t status, const uint8_t *extra, unsigned n)
{
    if (n > 11u) n = 11u;                           /* replies are 16 bytes at most, as on the other boards */
    link_reply(cmd, status, extra, n);
}

static int window(uint32_t addr, uint32_t len)
{
    if (addr < WIN_BASE || addr + len > WIN_BASE + WIN_N * SECTOR) return -1;
    return (int)((addr - WIN_BASE) / SECTOR);
}

const void *app_flash_ptr(uint32_t addr)
{
    int w = window(addr, 1);
    return w < 0 ? (const void *)erased : (const void *)&win[0][addr - WIN_BASE];
}

int app_flash_write_sector(uint32_t addr, const void *src, uint32_t len)
{
    int w = window(addr, len);
    if (w < 0 || (addr & (SECTOR - 1u)) || len > SECTOR) return -1;
    memset(win[w], 0xFF, SECTOR);
    memcpy(win[w], src, len);
    dirty |= (uint8_t)(1u << w);
    return 0;
}

int app_flash_program(uint32_t addr, const void *src, uint32_t len)
{
    int w = window(addr, len);
    if (w < 0) return -1;
    uint8_t *d = &win[0][addr - WIN_BASE];
    const uint8_t *s = src;
    for (uint32_t i = 0; i < len; i++) d[i] &= s[i];
    dirty |= (uint8_t)(1u << w);
    return 0;
}

void app_flash_forget(void) {}

void oipc_storage_load(void)
{
    ext = xflash_init() && xflash_size() >= X_BASE + WIN_N * SECTOR;
    if (!ext || xflash_read(X_BASE, win, sizeof win) != 0) memset(win, 0xFF, sizeof win);
    dirty = 0;
}

void oipc_storage_tick(void)
{
    if (!ext || !dirty || xflash_busy() != 0) return;
    for (unsigned w = 0; w < WIN_N; w++)
        if (dirty & (1u << w)) {
            if (xflash_write_sector(X_BASE + w * SECTOR, win[w], SECTOR) == 0) dirty &= (uint8_t)~(1u << w);
            return;                                 /* one sector per call: the main loop keeps going */
        }
}

/* the external flash for anim.c */
uint32_t app_xflash_size(void) { return ext ? xflash_size() : 0; }
int app_xflash_read(uint32_t addr, void *dst, uint32_t len)               { return xflash_read(addr, dst, len); }
int app_xflash_program(uint32_t addr, const void *src, uint32_t len)      { return xflash_program(addr, src, len); }
int app_xflash_write_sector(uint32_t addr, const void *src, uint32_t len) { return xflash_write_sector(addr, src, len); }
int app_xflash_busy(void)                                                  { return xflash_busy(); }

/* anim.c erases the chip once, when it isn't ours yet: what the RAM copy holds came from the old contents */
int app_xflash_erase_all(void)
{
    int r = xflash_erase_all_start();
    memset(win, 0xFF, sizeof win);
    dirty = 0;
    return r;
}
