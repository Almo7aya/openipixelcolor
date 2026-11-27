/* app_port.h on the JieLi boards.
 *
 * Storage for settings.c: on the MVSilicon boards sectors of the internal flash (settings log, picture, text
 * strip: settings.h). Here the program owns the internal flash (two banks of JieLi's update scheme), so the
 * same addresses are kept in the external flash from 0x2000 up, below the animation slots (anim.h). While the
 * chip is busy (it erases itself for up to 40 s on the first start) settings.c waits. Without the external
 * flash nothing is kept: the panel starts with factory settings each time. */
#include <string.h>
#include "app/app_port.h"
#include "app/anim.h"
#include "app/settings.h"
#include "drv/display.h"
#include "drv/link.h"
#include "drv/xflash.h"
#include "oipc.h"

#define SECTOR     4096u
#define WIN_BASE   TEXTBITS_SECTOR                  /* settings.c's sectors: text strip, picture, settings log */
#define WIN_END    (SETTINGS_SECTOR + SECTOR)
#define X_BASE     0x2000u                          /* their place in the external flash */

_Static_assert(X_BASE >= ANIM_XMARK + SECTOR && X_BASE + (WIN_END - WIN_BASE) <= ANIM_XBASE,
               "the settings sectors must fit between the marker and the animation slots");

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

/* settings.c's address -> the external flash's, or -1 */
static int64_t xaddr(uint32_t addr, uint32_t len)
{
    if (!ext || addr < WIN_BASE || addr + len > WIN_END) return -1;
    return X_BASE + (addr - WIN_BASE);
}

/* the internal flash as memory: only anim.c's internal slots use it, and this board has none */
const void *app_flash_ptr(uint32_t addr) { (void)addr; return erased; }

int app_flash_read(uint32_t addr, void *dst, uint32_t len)
{
    int64_t x = xaddr(addr, len);
    return x < 0 ? -1 : xflash_read((uint32_t)x, dst, len);
}

int app_flash_write_sector(uint32_t addr, const void *src, uint32_t len)
{
    int64_t x = xaddr(addr, SECTOR);
    if (x < 0 || (addr & (SECTOR - 1u)) || len > SECTOR) return -1;
    return xflash_write_sector((uint32_t)x, src, len);
}

int app_flash_program(uint32_t addr, const void *src, uint32_t len)
{
    int64_t x = xaddr(addr, len);
    return x < 0 ? -1 : xflash_program((uint32_t)x, src, len);
}

int app_flash_busy(void) { return ext && xflash_busy() > 0; }

void app_flash_forget(void) {}

void oipc_storage_load(void)
{
    ext = xflash_init() && xflash_size() >= ANIM_XBASE;
}

/* the external flash for anim.c */
uint32_t app_xflash_size(void) { return ext ? xflash_size() : 0; }
int app_xflash_read(uint32_t addr, void *dst, uint32_t len)               { return xflash_read(addr, dst, len); }
int app_xflash_program(uint32_t addr, const void *src, uint32_t len)      { return xflash_program(addr, src, len); }
int app_xflash_write_sector(uint32_t addr, const void *src, uint32_t len) { return xflash_write_sector(addr, src, len); }
int app_xflash_busy(void)                                                  { return xflash_busy(); }
int app_xflash_erase_all(void)                                             { return xflash_erase_all_start(); }
