/* Host-testable erase fallback for SPI NOR. No caller may override the platform's
 * write protection. A partial-sector rewrite is NOT power-loss atomic. */
#pragma once
#include <stdint.h>
#include <string.h>

#define OIPC_SECTOR 4096u
#define OIPC_PAGE 256u

struct oipc_erase_io {
    int (*read)(void *, uint32_t, uint32_t);
    int (*program)(const void *, uint32_t, uint32_t);
    int (*erase)(uint32_t, uint32_t);
    int (*allow_sector)(uint32_t);
};

static int oipc_all_ff(const uint8_t *p, uint32_t len)
{
    while (len--) {
        if (*p++ != 0xffu) {
            return 0;
        }
    }
    return 1;
}

/* Compare the raw physical flash, not the memory-mapped/decrypted view. */
static int oipc_sector_matches(const struct oipc_erase_io *io, uint32_t base,
                               const uint8_t *expected, uint8_t *check)
{
    for (uint32_t off = 0; off < OIPC_SECTOR; off += OIPC_PAGE) {
        if (io->read(check, base + off, OIPC_PAGE)
            || memcmp(check, expected + off, OIPC_PAGE)) {
            return 0;
        }
    }
    return 1;
}

/* start/end are page-aligned and inside the inactive bank. Scratch is 4 KiB
 * plus one page. Try the original erase on page-capable chips, then preserve
 * every unrelated byte if a real sector erase is necessary. */
static int oipc_erase_pages(const struct oipc_erase_io *io, uint32_t start,
                            uint32_t len, uint8_t *scratch)
{
    if (!len || ((start | len) & (OIPC_PAGE - 1u)) || len > UINT32_MAX - start) {
        return -1;
    }
    uint8_t *check = scratch + OIPC_SECTOR;
    const uint32_t end = start + len;
    while (start < end) {
        const uint32_t base = start & ~(OIPC_SECTOR - 1u);
        const uint32_t off = start - base;
        const uint32_t n = end - start < OIPC_SECTOR - off ? end - start : OIPC_SECTOR - off;
        if (io->read(scratch, base, OIPC_SECTOR)) {
            return -1;
        }
        if (oipc_all_ff(scratch + off, n)) {
            start += n;
            continue;
        }
        if (!off && n == OIPC_SECTOR) {
            if (!io->allow_sector(base)) {
                return -1;
            }
            memset(scratch, 0xff, OIPC_SECTOR);
            if (io->erase(base, OIPC_SECTOR)
                || !oipc_sector_matches(io, base, scratch, check)) {
                return -1;
            }
        } else {
            for (uint32_t i = off; i < off + n; i += OIPC_PAGE) {
                if (!oipc_all_ff(scratch + i, OIPC_PAGE)) {
                    (void)io->erase(base + i, OIPC_PAGE);
                }
            }
            memset(scratch + off, 0xff, n);
            if (!oipc_sector_matches(io, base, scratch, check)) {
                if (!io->allow_sector(base)) {
                    return -1;
                }
                if (io->erase(base, OIPC_SECTOR)) {
                    return -1;
                }
                for (uint32_t i = 0; i < OIPC_SECTOR; i += OIPC_PAGE) {
                    if (io->read(check, base + i, OIPC_PAGE)
                        || !oipc_all_ff(check, OIPC_PAGE)) {
                        return -1;
                    }
                }
                for (uint32_t i = 0; i < OIPC_SECTOR; i += OIPC_PAGE) {
                    if (!oipc_all_ff(scratch + i, OIPC_PAGE)
                        && io->program(scratch + i, base + i, OIPC_PAGE)) {
                        return -1;
                    }
                }
                if (!oipc_sector_matches(io, base, scratch, check)) {
                    return -1;
                }
            }
        }
        start += n;
    }
    return 0;
}
