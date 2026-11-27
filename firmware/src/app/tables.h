#pragma once
#include <stdint.h>
#include "board.h"

/* the polar tables have the drawing size (BOARD_W x BOARD_H; tools/gen_tables.py makes a pair per size) */
#if (BOARD_W - 1) * (BOARD_W - 1) + (BOARD_H - 1) * (BOARD_H - 1) <= 4064   /* corner within 255/8 px */
typedef uint8_t dist_t;
#else
typedef uint16_t dist_t;
#endif

extern const uint8_t sin8[256];                    /* 128 + 127 sin */
extern const uint8_t ang_tab[BOARD_H][BOARD_W];    /* angle around the centre, 0..255 */
extern const dist_t  dist_tab[BOARD_H][BOARD_W];   /* distance from the centre, 1/8 px */
extern const uint8_t font5x7[95][5];               /* ASCII 32..126, column bytes, bit0 = top row */

#define cos8(i) sin8[(uint8_t)((i) + 64)]
