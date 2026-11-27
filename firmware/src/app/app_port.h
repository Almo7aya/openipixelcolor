/* What the app layer needs from the platform (firmware: app_port.c, PC simulator: stubs). */
#pragma once
#include <stdint.h>

void app_set_brightness_pct(unsigned pct);      /* 0..100 */
void app_set_orientation(unsigned o);           /* 0..3, same meaning as in the vendor app */
void app_reply(uint16_t cmd, uint8_t status, const uint8_t *extra, unsigned n);   /* <= 11 extra bytes */

/* Storage for settings.c and anim.c (MVSilicon: internal flash read as memory; JieLi: the settings sectors
 * live in the external flash; simulator: a RAM array with NOR-flash rules). Return 0 = ok, <0 = error. */
const void *app_flash_ptr(uint32_t addr);       /* the internal flash as memory (anim.c's internal slots) */
int app_flash_read(uint32_t addr, void *dst, uint32_t len);
int app_flash_write_sector(uint32_t addr, const void *src, uint32_t len);   /* erase 4 KiB, then program */
int app_flash_program(uint32_t addr, const void *src, uint32_t len);        /* program erased bytes only */
int app_flash_busy(void);       /* 1: can't write now (try again later), 0: ready */
void app_flash_forget(void);    /* drop cached flash reads: call before reading back what was rewritten */

/* external flash (anim.c): addresses from 0; size 0 = the panel has none */
uint32_t app_xflash_size(void);
int app_xflash_read(uint32_t addr, void *dst, uint32_t len);
int app_xflash_program(uint32_t addr, const void *src, uint32_t len);       /* erased bytes only */
int app_xflash_write_sector(uint32_t addr, const void *src, uint32_t len);  /* erase 4 KiB, then program */
int app_xflash_erase_all(void);  /* start erasing the whole chip; app_xflash_busy() says when it's done */
int app_xflash_busy(void);       /* 1 busy, 0 ready, -1 no answer */
