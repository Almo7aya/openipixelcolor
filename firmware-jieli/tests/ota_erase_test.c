/* Simulated NOR with optional 256-byte erase, failures, and write protection. */
#include <assert.h>
#include <stdio.h>
#include "../src/ota_erase_plan.h"

static uint8_t flash[OIPC_SECTOR * 3u], original[sizeof flash];
static uint8_t scratch[OIPC_SECTOR + OIPC_PAGE];
static unsigned page_ok, protected_sector, fail_sector, fail_program, page_count, sector_count, programs;

static int read_flash(void *p, uint32_t addr, uint32_t n)
{
    assert(addr <= sizeof flash && n <= sizeof flash - addr);
    memcpy(p, flash + addr, n);
    return 0;
}
static int program_flash(const void *p, uint32_t addr, uint32_t n)
{
    const uint8_t *bytes = p;
    programs++;
    if (fail_program) return -1;
    assert(addr <= sizeof flash && n <= sizeof flash - addr);
    for (uint32_t i = 0; i < n; i++) flash[addr + i] &= bytes[i];
    return 0;
}
static int erase_flash(uint32_t addr, uint32_t n)
{
    assert(addr % n == 0u && addr <= sizeof flash && n <= sizeof flash - addr);
    if (n == OIPC_PAGE) {
        page_count++;
        if (!page_ok) return 0; /* the chip silently ignores 0x81 */
    } else {
        assert(n == OIPC_SECTOR);
        sector_count++;
        if (fail_sector) return 0; /* false success from SDK */
    }
    memset(flash + addr, 0xff, n);
    return 0;
}
static int allow_sector(uint32_t base) { return base != protected_sector; }
static const struct oipc_erase_io io = {read_flash, program_flash, erase_flash, allow_sector};

static void setup(void)
{
    for (unsigned i = 0; i < sizeof flash; i++) flash[i] = (uint8_t)(i * 17u + i / 256u);
    memcpy(original, flash, sizeof flash);
    page_ok = fail_sector = fail_program = page_count = sector_count = programs = 0;
    protected_sector = UINT32_MAX;
}
static void check(uint32_t start, uint32_t n)
{
    assert(!memcmp(flash, original, start));
    assert(oipc_all_ff(flash + start, n));
    assert(!memcmp(flash + start + n, original + start + n, sizeof flash - start - n));
}
int main(void)
{
    /* A dirty unaligned first bank plus an aligned following sector. */
    setup();
    assert(oipc_erase_pages(&io, 512u, 7680u, scratch) == 0);
    check(512u, 7680u);
    assert(page_count == 14u && sector_count == 2u && programs == 2u);

    /* Page-capable flash must not rewrite its shared physical sector. */
    setup(); page_ok = 1;
    assert(oipc_erase_pages(&io, 512u, 3584u, scratch) == 0);
    check(512u, 3584u);
    assert(page_count == 14u && !sector_count && !programs);

    /* Already erased bytes are not erased again. */
    setup(); memset(flash + 512u, 0xff, 3584u);
    assert(oipc_erase_pages(&io, 512u, 3584u, scratch) == 0);
    assert(!page_count && !sector_count && !programs);

    /* A protected shared sector cannot be rewritten. */
    setup(); protected_sector = 0;
    assert(oipc_erase_pages(&io, 512u, 3584u, scratch) != 0);
    assert(!memcmp(flash, original, sizeof flash));
    assert(!sector_count && !programs);

    /* If a real erase is ignored, do not try to program into dirty flash. */
    setup(); fail_sector = 1;
    assert(oipc_erase_pages(&io, 512u, 3584u, scratch) != 0);
    assert(!programs && !memcmp(flash, original, sizeof flash));

    /* Failed restore must never be reported as a successful erase. */
    setup(); fail_program = 1;
    assert(oipc_erase_pages(&io, 512u, 3584u, scratch) != 0);
    assert(sector_count == 1u && programs == 1u);

    /* End boundary and malformed ranges. */
    setup();
    assert(oipc_erase_pages(&io, OIPC_SECTOR, 4608u, scratch) == 0);
    check(OIPC_SECTOR, 4608u);
    setup();
    assert(oipc_erase_pages(&io, 1u, 256u, scratch) != 0);
    assert(oipc_erase_pages(&io, 0, 0, scratch) != 0);
    assert(oipc_erase_pages(&io, 0xffffff00u, 512u, scratch) != 0);
    assert(!page_count && !sector_count && !programs);
    puts("JieLi erase fallback tests passed");
}
