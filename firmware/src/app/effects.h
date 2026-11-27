#pragma once
#include <stdint.h>
#include "board.h"

typedef struct {
    const char *name;
    void (*init)(void);
    void (*frame)(uint32_t t);      /* t = milliseconds, called ~40x per second; 0: not on this panel */
} effect_t;

/* Every board has all the numbers; an effect whose state doesn't fit a panel's effect memory is a gap there
   (frame 0): the panel skips it and the web app doesn't offer it. */
extern const effect_t effects[];
extern const unsigned effect_count;
int      effect_ok(unsigned e);         /* there, and on this panel */
unsigned effect_next(unsigned e);       /* the next one on this panel after e, wrapping */

/* State memory shared by all effects (only one runs at a time; its init() resets what it uses): 4 KiB, or
 * 2 bytes a pixel on larger panels, or what the board allows (BOARD_FX_RAM). Clock faces keep their state in
 * the second half. */
#ifdef BOARD_FX_RAM
#define FX_SCRATCH_BYTES BOARD_FX_RAM
#else
#define FX_SCRATCH_BYTES (BOARD_W * BOARD_H * 2u > 4096u ? BOARD_W * BOARD_H * 2u : 4096u)
#endif
void *fx_scratch(void);

/* shared by the rhythm/equalizer mode: 11 bars, levels 0..15 */
void eq_draw(const uint8_t lvl[11], unsigned style, uint32_t t);
