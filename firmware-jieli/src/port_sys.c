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

/* ---- the key: PB01 to ground (the vendor's settings name it the reset key, held 8 s) --------- */
#define KEY_IO      IO_PORTB_01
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
