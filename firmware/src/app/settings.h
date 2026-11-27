/* Settings and picture that survive a power cycle (see settings.c). */
#pragma once
#include <stdint.h>
#include "board.h"

#define PICTURE_BYTES    (BOARD_W * BOARD_H * 3u)
#define PICTURE_SECTORS  ((16u + PICTURE_BYTES + 0xFFFu) / 0x1000u)    /* header + pixels: 1 on 32 x 32 */
#define SETTINGS_SECTOR  0x001FD000u     /* 16 slots x 256 B, newest valid record wins */
#define PICTURE_SECTOR   (SETTINGS_SECTOR - PICTURE_SECTORS * 0x1000u)   /* the picture (0x1FC000 on 32 x 32) */
#define TEXTBITS_SECTOR  (PICTURE_SECTOR - 0x1000u)                      /* text as a picture strip (Arabic etc.) */

void     settings_load(uint32_t now, int apply);    /* once at boot, right after modes_init() */
void     settings_tick(uint32_t now, int allowed);  /* main loop; writes flash only when allowed */
unsigned settings_info(uint8_t out[8]);              /* status for cmd 0xF109, returns 8 */
