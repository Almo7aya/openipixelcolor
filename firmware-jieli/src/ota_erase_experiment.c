/* EXPERIMENTAL, enabled for JieLi test builds. The pinned SDK's download_loop bitcode
 * calls these functions in place of its unchecked app-bank erase/write calls.
 * This cannot be installed on an already OTA-locked device by itself.
 * Rewriting a sector shared with uboot is not power-loss safe. Never use a
 * customer's panel for the first hardware test. */
#ifdef OIPC_EXPERIMENTAL_OTA_ERASE
#include "system/includes.h"
#include "system/boot.h"
#include "system/fs/sdfile.h"
#include "ota_erase_plan.h"

extern int norflash_origin_read(uint8_t *, uint32_t, uint32_t);
extern uint8_t sfc_erase(uint32_t, uint32_t);
extern int sfc_write(uint8_t *, uint32_t, uint32_t);

static uint32_t target_lo, target_hi, active_lo, active_hi, vm_lo;
static int failed;

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (uint16_t)p[1] << 8); }

static int read_raw(void *p, uint32_t addr, uint32_t n)
{
    return norflash_origin_read(p, addr, n) == (int)n ? 0 : -1;
}

static int read_header(uint8_t *p, uint32_t addr)
{
    uint16_t key = 0xffffu, crc = 0;
    if (read_raw(p, addr, 32u)) return -1;
    for (unsigned i = 0; i < 32u; i++) {
        p[i] ^= (uint8_t)key;
        key = (uint16_t)((key << 1) ^ ((key & 0x8000u) ? 0x1021u : 0u));
        if (i >= 2u) {
            crc ^= (uint16_t)p[i] << 8;
            for (unsigned j = 0; j < 8u; j++)
                crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000u) ? 0x1021u : 0u));
        }
    }
    return crc == le16(p) ? 0 : -1;
}

/* All supported board profiles have a 1 MiB chip and EOFFSET=0. Do not
 * infer bank offsets from panel dimensions or overwrite the boot layout. */
void oipc_ota_begin(void)
{
    uint8_t h[32];
    failed = 1;
    target_lo = target_hi = active_lo = active_hi = vm_lo = 0;
    if (boot_info.flash_size < 0xff000u || boot_info.flash_size > 0x100000u ||
        read_header(h, 0) || h[12] != 2u ||
        (h[13] != 1u && h[13] != 16u) || h[13] != boot_info.vm.align) return;
    if (read_header(h, 0x60u) || h[12] != 0x81u ||
        memcmp(h + 16, "app_dir_head", 13u)) return;
    uint32_t a = le32(h + 4);
    if (a < 0x1020u || a > 0x10020u || le32(h + 8) != a - 32u) return;
    if (read_header(h, 0x80u) || h[12] != 0x81u ||
        memcmp(h + 16, "app_dir_head2", 14u)) return;
    uint32_t b = le32(h + 4);
    if ((b != 0x7f020u && b != 0x7f820u) || le32(h + 8) != b - 32u ||
        ((a | b) & 0xffu) != 0x20u) return;
    vm_lo = boot_info.vm.vm_saddr;
    if (vm_lo <= b || vm_lo > 0xff000u) return;
    uint32_t active = boot_info.sfc.sfc_base_addr;
    if (active != a && active != b) return;
    if (read_header(h, active - 32u)) return;
    uint32_t n = le32(h + 8);
    uint32_t active_limit = active == a ? b - 32u : vm_lo;
    if (!n || n > active_limit - active) return;
    active_lo = active - 32u;
    active_hi = active + n;
    target_lo = (active == a ? b : a) - 32u;
    target_hi = active == a ? b - 32u + (b - a) : b - 32u;
    if (target_hi > vm_lo) target_hi = vm_lo;
    if (target_lo >= target_hi) return;
    failed = 0;
}

static int target_range(uint32_t addr, uint32_t len)
{
    return !failed && len && addr >= target_lo && addr < target_hi && len <= target_hi - addr;
}

static int allow_sector(uint32_t base)
{
    uint32_t end = base + OIPC_SECTOR;
    /* No active program, active boot record, VM, BTIF or key/MAC sector.
     * The first bank may share a sector with uboot; its bytes are restored
     * by the algorithm, but this remains an explicit lab-only experiment. */
    return base < 0x100000u && end <= vm_lo && base >= 0x1000u &&
           (end <= active_lo || base >= active_hi) &&
           !sdfile_check_write_protect(base, OIPC_SECTOR);
}
static int erase_raw(uint32_t addr, uint32_t len)
{
    if (sdfile_check_write_protect(addr, len)) return -1;
    clr_wdt();
    /* sfc_erase itself reports success even when norflash_erase failed.
     * The generic algorithm checks the actual bytes after each operation. */
    (void)sfc_erase(len == OIPC_SECTOR ? 2u : 3u, addr);
    return 0;
}
static int program_raw(const void *p, uint32_t addr, uint32_t n)
{
    if (sdfile_check_write_protect(addr, n)) return -1;
    clr_wdt();
    return sfc_write((uint8_t *)p, addr, n) == (int)n ? 0 : -1;
}

void oipc_ota_erase_range(uint32_t addr, uint32_t len, int (*original)(int, int))
{
    (void)original;
    if (!target_range(addr, len)) { failed = 1; return; }
    uint8_t *scratch = malloc(OIPC_SECTOR + OIPC_PAGE);
    if (!scratch) { failed = 1; return; }
    static const struct oipc_erase_io io = {read_raw, program_raw, erase_raw, allow_sector};
    if (oipc_erase_pages(&io, addr, len, scratch)) failed = 1;
    free(scratch);
}

/* Fail closed on a failed erase or program, including the final boot record.
 * The vendor library trusts the reported write length, so verify raw bytes. */
int oipc_ota_write(uint8_t *p, uint32_t addr, uint32_t len)
{
    uint8_t check[128];
    if (!target_range(addr, len)) goto fail;
    for (uint32_t off = 0; off < len;) {
        uint32_t n = len - off < sizeof check ? len - off : sizeof check;
        if (read_raw(check, addr + off, n)) goto fail;
        for (uint32_t i = 0; i < n; i++)
            if ((check[i] & p[off + i]) != p[off + i]) goto fail;
        off += n;
    }
    if (program_raw(p, addr, len)) goto fail;
    for (uint32_t off = 0; off < len;) {
        uint32_t n = len - off < sizeof check ? len - off : sizeof check;
        if (read_raw(check, addr + off, n) || memcmp(check, p + off, n)) goto fail;
        off += n;
    }
    return (int)len;
fail:
    failed = 1;
    return 0;
}
#endif
