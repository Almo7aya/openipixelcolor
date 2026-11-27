/* THE FINALS emblem as pixel masks (tools/gen_emblem.py), for the fan-made animations in fx_finals.c.
 * THE FINALS and its emblem belong to Embark Studios. Row y, pixel x: (rows[y] >> (W - 1 - x)) & 1.
 * Masks wider than 32 px take (W + 31) / 32 words a row, the first word holding the leftmost pixels. */
#pragma once
#include <stdint.h>

#define EMBLEM_BIG_W   28
#define EMBLEM_BIG_H   17
#define EMBLEM_SMALL_W 18
#define EMBLEM_SMALL_H 11
#define EMBLEM_MID_W   26           /* 16-row strips */
#define EMBLEM_MID_H   16
#define EMBLEM_HUGE_W  49           /* 32-row strips */
#define EMBLEM_HUGE_H  30

extern const uint32_t emblem_big[EMBLEM_BIG_H];
extern const uint32_t emblem_small[EMBLEM_SMALL_H];
extern const uint32_t emblem_mid[EMBLEM_MID_H];
extern const uint32_t emblem_huge[EMBLEM_HUGE_H * 2];
