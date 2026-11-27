/* The panel this build is for. There is one build per vendor firmware family: the major number the panel's
 * stock firmware reports (3 for the 32 x 32 panel with the P2064AF2 board). Build another with
 * `make BOARD_FAMILY=<n>`; firmware/boards.json lists them and which have been tried on a real panel.
 *
 * All of them run on the same MVSilicon chip family, with the same update path and the same Bluetooth link
 * (docs/OTHER-PANELS.md). They differ in the panel:
 *  - families 3, 8, 13: 32 x 32, row address A-E on P1.8-12 (drv/display.c);
 *  - families 2, 4, 5, 7, 10, 16: 64 x 64, two RGB data triples, row address A-D from the LED controller
 *    and E on P1.12. Everything is drawn at 32 x 32 and shown at twice the size.
 *
 * BOARD_W x BOARD_H is the drawing size (GFX_W x GFX_H, animation files, 0xF113): 32 x 32 on every board.
 * Apps learn the rest when they connect: the 0x8001 reply carries the vendor's model byte, and 0xF113 (panel
 * info) the drawing size, the board, the family and the panel's own size. */
#pragma once

#ifndef BOARD_FAMILY
#define BOARD_FAMILY 3
#endif

#define BOARD_W            32       /* drawing size */
#define BOARD_H            32

#if BOARD_FAMILY == 3 || BOARD_FAMILY == 8 || BOARD_FAMILY == 13
#define BOARD_ID           1        /* 32 x 32, row address by GPIO (the P2064AF2 board and its siblings) */
#define BOARD_PANEL_W      32
#define BOARD_PANEL_H      32
#define BOARD_DEVICE_TYPE  0x81u    /* the vendor's model byte for this panel (0x8001 reply) */
#define BOARD_ORIENT_DEFAULT 2u     /* the vendor firmware's default (1) turned to match the picture: display.c */
#elif BOARD_FAMILY == 2 || BOARD_FAMILY == 4 || BOARD_FAMILY == 5 || BOARD_FAMILY == 7 || BOARD_FAMILY == 10 || \
      BOARD_FAMILY == 16
#define BOARD_ID           2        /* 64 x 64, row address A-D from the LED controller */
#define BOARD_PANEL_W      64
#define BOARD_PANEL_H      64
#define BOARD_DEVICE_TYPE  0x80u
#if BOARD_FAMILY == 5 || BOARD_FAMILY == 10 || BOARD_FAMILY == 16
#define BOARD_ORIENT_DEFAULT 1u     /* vendor default 0, turned the same way as on the 32 x 32 board */
#else
#define BOARD_ORIENT_DEFAULT 2u     /* vendor default 1 */
#endif
#elif BOARD_FAMILY == 23
#define BOARD_ID           3        /* 48 x 24, JieLi AC635N (firmware-jieli): drawn at 32 x 32, fitted to the panel */
#define BOARD_PANEL_W      48
#define BOARD_PANEL_H      24
#define BOARD_DEVICE_TYPE  0x89u
#define BOARD_ORIENT_DEFAULT 0u
#else
#error "unknown BOARD_FAMILY: see firmware/boards.json"
#endif

/* P0.31: the vendor firmware of these families makes it an output (role unknown) */
#define BOARD_P0_31_OUT    (BOARD_FAMILY == 8 || BOARD_FAMILY == 13 || BOARD_FAMILY == 5 || BOARD_FAMILY == 10 || \
                            BOARD_FAMILY == 16)

#define BOARD_STR_(x)      #x
#define BOARD_STR(x)       BOARD_STR_(x)
/* in the image (the start-up message), so a tool can tell which panel an update file is for */
#define BOARD_TAG          "board f" BOARD_STR(BOARD_FAMILY) " " BOARD_STR(BOARD_PANEL_W) "x" BOARD_STR(BOARD_PANEL_H)

#define FW_CMD_PANEL_INFO  0xF113u  /* reply: w(2) h(2) board type family panel_w(2) panel_h(2) */
#define FW_CMD_XFLASH      0xF114u  /* external flash probe (proto.c) */
