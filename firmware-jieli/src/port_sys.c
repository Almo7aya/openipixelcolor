/* The small platform pieces the app expects (firmware/src/hal/timer.h, hal/sys.h, lib/printf.h,
 * drv/iflash.h, app/ota.h) on the JieLi board, and its key. */
#include <stdarg.h>
#include "system/includes.h"
#include "asm/timer.h"
#include "hal/timer.h"
#include "hal/sys.h"
#include "lib/printf.h"
#include "drv/iflash.h"
#include "app/ota.h"
#include "oipc.h"

/* ---- time --------------------------------------------------------------------------------- */
static uint32_t ms_extra;

uint32_t millis(void) { return timer_get_ms() + ms_extra; }
void tick_advance(uint32_t ms) { ms_extra += ms; }
void delay_ms(uint32_t ms)
{
    uint32_t t0 = millis();
    while (millis() - t0 < ms) os_time_dly(1);
}

void sys_reset(void)
{
    cpu_reset();
    for (;;) ;
}

/* no console on this board: the debug UART's pins drive the panel */
void kvprintf(const char *fmt, va_list ap) { (void)fmt; (void)ap; }
void kprintf(const char *fmt, ...) { (void)fmt; }

/* ---- internal flash: safe 256-byte page-erase fallback (openipixelcolor issue #1) -----------
 * Some JieLi panels' internal flash chips ignore SPI opcode 0x81 (256-byte page erase) and only
 * honour 0x20 (4 KiB sector erase). JieLi's dual-bank OTA calls sfc_erase(3, addr) (PAGE_ERASER)
 * to erase the start of Bank 1 (0x2200..0x2FFF, which shares sector 0x2000 with isd_config.ini).
 * Verify after PAGE_ERASER; if any byte stayed non-0xFF, do a raw 4 KiB sector read-modify-write. */
extern int norflash_ioctl(void *device, uint32_t cmd, uint32_t arg);
extern int norflash_origin_read(uint8_t *buf, uint32_t offset, uint32_t len);
extern int sfc_write(const void *buf, uint32_t addr, uint32_t len);
extern void clr_wdt(void);

__attribute__((used)) bool sfc_erase(int cmd, uint32_t addr)
{
    static const uint32_t masks[3] = { ~0xFFFFu, ~0xFFFu, ~0xFFu };
    static const uint32_t ioctls[3] = { 201u, 200u, 204u }; /* BLOCK, SECTOR, PAGE */
    if (cmd < 1 || cmd > 3) return false;
    norflash_ioctl(NULL, ioctls[cmd - 1], addr & masks[cmd - 1]);
    if (cmd == 3) {                                 /* PAGE_ERASER (256 B) */
        uint32_t paddr = addr & ~0xFFu;
        uint8_t page[256];
        norflash_origin_read(page, paddr, 256u);
        int dirty = 0;
        for (unsigned i = 0; i < 256u; i++) {
            if (page[i] != 0xFFu) { dirty = 1; break; }
        }
        if (dirty) {
            uint8_t *sec = malloc(4096u);
            if (sec) {
                uint32_t sbase = paddr & ~0xFFFu;
                norflash_origin_read(sec, sbase, 4096u);
                memset(sec + (paddr - sbase), 0xFF, 256u);
                clr_wdt();
                norflash_ioctl(NULL, 200u, sbase);  /* IOCTL_ERASE_SECTOR (4 KiB, opcode 0x20) */
                for (uint32_t off = 0; off < 4096u; off += 256u) {
                    int all_ff = 1;
                    for (unsigned j = 0; j < 256u; j++) {
                        if (sec[off + j] != 0xFFu) { all_ff = 0; break; }
                    }
                    if (!all_ff) {
                        clr_wdt();
                        sfc_write(sec + off, sbase + off, 256u);
                    }
                }
                free(sec);
            }
        }
    }
    return true;
}

/* ---- the internal flash belongs to JieLi's update scheme ------------------------------------ */
int iflash_write(uint32_t addr, const void *src, uint32_t len)   { (void)addr; (void)src; (void)len; return -1; }
int iflash_program(uint32_t addr, const void *src, uint32_t len) { (void)addr; (void)src; (void)len; return -1; }

/* ---- updates: JieLi's own (RCSP, on the Bluetooth service AE00), not the 0xC000 commands ------
 * The SDK's update handlers (rcsp_user_update.c, through sdk.patch) call oipc_update_started() for every
 * update command and every block of the file. An update counts as running until 20 s pass without either
 * (one that was given up) or the link ends (oipc_ble.c); a finished one restarts the panel. Up to 109
 * nothing called it, so the app kept drawing and writing to both flashes during updates. */
#define UPDATE_IDLE_MS 20000u
static volatile uint8_t rcsp_running;
static volatile uint32_t rcsp_last;

void oipc_update_started(void) { rcsp_last = millis(); rcsp_running = 1; }
void oipc_update_ended(void)   { rcsp_running = 0; }

int ota_begin(uint8_t count, uint32_t crc_encoded, uint32_t size) { (void)count; (void)crc_encoded; (void)size; return OTA_FAIL; }
int ota_chunk(const uint8_t *pkt, uint32_t pkt_len) { (void)pkt; (void)pkt_len; return OTA_FAIL; }
int ota_active(void)
{
    if (rcsp_running && millis() - rcsp_last > UPDATE_IDLE_MS) rcsp_running = 0;
    return rcsp_running;
}
void ota_abort(void) {}
void ota_progress(uint32_t *done, uint32_t *total) { *done = 0; *total = 0; }

/* ---- the key: PB05 (S1/KEY1) on TR2310H116, PB01 on the other JieLi boards ------------------- */
#if BOARD_FAMILY == 11
#define KEY_IO      IO_PORTB_05
#else
#define KEY_IO      IO_PORTB_01
#endif
#define DEBOUNCE_MS 30u
#define LONG_MS     1500u                           /* well before the chip's own 8 s reset */

static uint8_t key_ready, key_raw, key_down, key_long_sent, key_event;
static uint32_t key_t0, key_change;

void oipc_key_poll_hw(uint32_t now)
{
    if (!key_ready) {
        gpio_set_direction(KEY_IO, 1);
        gpio_set_pull_up(KEY_IO, 1);
        gpio_set_pull_down(KEY_IO, 0);
        gpio_set_die(KEY_IO, 1);
        key_ready = 1;
        key_change = now;
        return;
    }
    uint8_t raw = gpio_read(KEY_IO) == 0;
    if (raw != key_raw) { key_raw = raw; key_change = now; return; }
    if (raw != key_down && now - key_change >= DEBOUNCE_MS) {
        key_down = raw;
        if (raw) { key_t0 = now; key_long_sent = 0; }
        else if (!key_long_sent) key_event = 1;     /* short press: on release */
    }
    if (key_down && !key_long_sent && now - key_t0 >= LONG_MS) { key_long_sent = 1; key_event = 2; }
}

/* 0 none, 1 short, 2 long */
int oipc_key_event(void)
{
    int e = key_event;
    key_event = 0;
    return e;
}

int oipc_key_is_down(void) { return key_ready && gpio_read(KEY_IO) == 0; }
