/* Dual-bank OTA on 256-byte-aligned JieLi panels: page erase is ignored by the
 * NOR, so the inactive bank is programmed through verified sector RMW.
 * Boards ship with FLASH_WRITE_PROTECT=YES: clear WP at begin or sfc_write is a
 * silent no-op (bank2 stays 0xFF). App writes run from .volatile_ram_code so a
 * later SFC suspend stays safe. Sector RMW shared with uboot is not power-loss
 * atomic. */
#ifdef OIPC_OTA_ERASE_TEST
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
#include "ota_erase_plan.h"

static uint8_t fake[0x100000];
static int read_raw(void *p, uint32_t addr, uint32_t n)
{
    memcpy(p, fake + addr, n);
    return 0;
}
static int program_raw(const void *p, uint32_t addr, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        fake[addr + i] &= ((const uint8_t *)p)[i];
    }
    return 0;
}
static int erase_raw(uint32_t addr, uint32_t len)
{
    memset(fake + addr, 0xff, len);
    return 0;
}
static int allow_sector(uint32_t base)
{
    (void)base;
    return 1;
}

int main(void)
{
    memset(fake, 0xA5, sizeof fake);
    uint8_t scratch[OIPC_SECTOR + OIPC_PAGE];
    static const struct oipc_erase_io io = { read_raw, program_raw, erase_raw, allow_sector };
    if (oipc_erase_pages(&io, 0x7F800u, 0x200u, scratch)) {
        return 1;
    }
    for (uint32_t i = 0; i < 0x200u; i++) {
        if (fake[0x7F800u + i] != 0xffu) {
            return 2;
        }
    }
    if (fake[0x7F000u] != 0xA5 || fake[0x7F7FFu] != 0xA5) {
        return 3;
    }
    return 0;
}
#else
#include "system/includes.h"
#include "system/boot.h"
#include "system/fs/sdfile.h"
#include "asm/power_interface.h"
#include "ota_erase_plan.h"

extern u8 sfc_erase(u32, u32);
extern u32 sfc_read(u8 *, u32, u32);
extern u32 sfc_write(u8 *, u32, u32);
extern u8 __real_sfc_erase(u32, u32);
/* RAM-resident (.data): clears FLASH_WRITE_PROTECT / PRCT block protect.
 * Same role as norflash_set_write_protect(0, 0) on newer SDKs. */
extern void update_norflash_write_protect(u8 en);

static u32 target_lo, target_hi, active_lo, active_hi, vm_lo;
static int failed;
static u8 ota_scratch[OIPC_SECTOR + OIPC_PAGE];

void oipc_ota_begin(void) __attribute__((used));
void oipc_ota_erase_range(u32 addr, u32 len, int (*original)(int, int)) __attribute__((used));
int oipc_ota_write(u8 *data, u32 addr, u32 len) __attribute__((used));

/* Planning reads use sfc_read (not norflash_origin_read): enough for RMW on
 * erased flash, which reads as 0xFF. */
static int read_plan(void *p, u32 addr, u32 n)
{
    return sfc_read(p, addr, n) == n ? 0 : -1;
}

/* Board layout from boot_info (no flash IO at begin).
 * Pair bank1↔bank2 by the address the panel actually runs from — do not
 * derive bank2 only from vm.align. Stock OTA may leave us in 0x7F820 while
 * align still looks like the 0x7F020 layout; rejecting that skipped WP unlock
 * and every later custom→custom OTA died with verify DATA (E6=04 / 0x86). */
static int begin_from_boot_info(void)
{
    u32 align = boot_info.vm.align;
    u32 active = boot_info.sfc.sfc_base_addr;
    vm_lo = boot_info.vm.vm_saddr;
    if (boot_info.flash_size < 0xff000u || boot_info.flash_size > 0x100000u) {
        return -1;
    }
    if (align != 1u && align != 16u) {
        return -1;
    }
    if (vm_lo <= 0x7f820u || vm_lo > 0xff000u) {
        return -1;
    }
    u32 a, b;
    if (active == 0x2220u || active == 0x1020u) {
        a = active;
        b = (active == 0x2220u) ? 0x7f820u : 0x7f020u;
    } else if (active == 0x7f820u || active == 0x7f020u) {
        b = active;
        a = (active == 0x7f820u) ? 0x2220u : 0x1020u;
    } else {
        return -1;
    }
    active_lo = active - 32u;
    active_hi = active + 0x60000u;
    u32 active_limit = active == a ? b - 32u : vm_lo;
    if (active_hi > active_limit) {
        active_hi = active_limit;
    }
    target_lo = (active == a ? b : a) - 32u;
    target_hi = active == a ? b - 32u + (b - a) : b - 32u;
    if (target_hi > vm_lo) {
        target_hi = vm_lo;
    }
    return target_lo < target_hi ? 0 : -1;
}

void oipc_ota_begin(void)
{
    failed = 1;
    target_lo = target_hi = active_lo = active_hi = vm_lo = 0;
    /* Layout from boot_info only (matches board.json). */
    if (!begin_from_boot_info()) {
        /* JieLi dual-bank demos clear WP before update; without this, sfc_write
         * returns len while the NOR stays erased under FLASH_WRITE_PROTECT. */
        update_norflash_write_protect(0);
        failed = 0;
    }
}

static int target_range(u32 addr, u32 len)
{
    return !failed && len && addr >= target_lo && addr < target_hi
        && len <= target_hi - addr;
}

static int allow_sector(u32 base)
{
    u32 end = base + OIPC_SECTOR;
    return base < 0x100000u && end <= vm_lo && base >= 0x1000u
        && (end <= active_lo || base >= active_hi)
        && !sdfile_check_write_protect(base, OIPC_SECTOR);
}

static int erase_raw(u32 addr, u32 len)
{
    if (sdfile_check_write_protect(addr, len)) {
        return -1;
    }
    clr_wdt();
    (void)__real_sfc_erase(len == OIPC_SECTOR ? 2u : 3u, addr);
    return 0;
}

static int program_raw(const void *p, u32 addr, u32 n)
{
    if (sdfile_check_write_protect(addr, n)) {
        return -1;
    }
    clr_wdt();
    return sfc_write((u8 *)p, addr, n) == n ? 0 : -1;
}

void oipc_ota_erase_range(u32 addr, u32 len, int (*original)(int, int))
{
    (void)original;
    if (!len) {
        return;
    }
    u32 end = addr + len;
    addr &= ~(OIPC_PAGE - 1u);
    end = (end + (OIPC_PAGE - 1u)) & ~(OIPC_PAGE - 1u);
    len = end - addr;
    if (!target_range(addr, len)) {
        failed = 1;
        return;
    }
    static const struct oipc_erase_io io = { read_plan, program_raw, erase_raw, allow_sector };
    if (oipc_erase_pages(&io, addr, len, ota_scratch)) {
        failed = 1;
    }
}

/* write_hdl from volatile RAM: sfc_write is a short flash stub into RAM SPI
 * code. Avoid norflash_origin_read / flash-resident norflash_write here while
 * SFC may be suspended. */
AT_VOLATILE_RAM_CODE
int oipc_ota_write(u8 *p, u32 addr, u32 len)
{
    return (int)sfc_write(p, addr, len);
}

bool __wrap_sfc_erase(u32 cmd, u32 addr)
{
    return __real_sfc_erase(cmd, addr) != 0;
}
#endif
