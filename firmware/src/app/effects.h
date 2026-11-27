#pragma once
#include <stdint.h>
#include "board.h"

typedef struct {
    const char *name;
    void (*init)(void);
    void (*frame)(uint32_t t);      /* t = milliseconds, called ~40x per second */
} effect_t;

extern const effect_t effects[];
extern const unsigned effect_count;

/* State memory shared by all effects (only one runs at a time; its init() resets what it uses): 4 KiB, or
 * 2 bytes a pixel on larger panels. Clock faces keep their state in the second half. */
#define FX_SCRATCH_BYTES (BOARD_W * BOARD_H * 2u > 4096u ? BOARD_W * BOARD_H * 2u : 4096u)
void *fx_scratch(void);

/* shared by the rhythm/equalizer mode: 11 bars, levels 0..15 */
void eq_draw(const uint8_t lvl[11], unsigned style, uint32_t t);
