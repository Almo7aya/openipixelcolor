/* openipixelcolor on JieLi chips: what the pieces in firmware-jieli/src share. The app itself is the same
 * code as on the other boards (firmware/src/app); these files give it the platform it expects
 * (firmware/src/drv, hal and lib headers, app_port.h) on top of JieLi's SDK. */
#pragma once
#include <stdint.h>

/* the app task (oipc_main.c), started when Bluetooth starts (on the 192 x 32 by the SDK's app shell: sdk.patch) */
void oipc_start(void);

/* Bluetooth (oipc_ble.c) */
void oipc_ble_notify(const uint8_t *data, unsigned len);   /* on FA03, if a client listens */
int  oipc_ble_connected(void);

/* packets from Bluetooth to the app task (port_link.c) */
#define OIPC_PKT_MAX 4608u                                 /* the largest packet the app takes (a text strip, ~3.1 KiB) */
void oipc_link_rx(const uint8_t *data, unsigned len);      /* Bluetooth task: bytes written to FA02 */
void oipc_link_reset(void);                                /* a connection began or ended */

/* the 192 x 32's link to its separate Bluetooth chip (port_btchip.c), used by port_link.c */
void oipc_btchip_init(void);
void oipc_btchip_send(const uint8_t *data, unsigned len);  /* a reply, on UART2 */
int  oipc_btchip_own(const uint8_t *pkt, unsigned len);    /* the chip's own messages: 1 = taken here */

/* storage (port_app.c): settings, picture and text strip in the external flash */
void oipc_storage_load(void);

/* the start-up note (oipc_main.c): which part of the current step this start is in. The external flash's
   parts (port_xflash.c): */
enum { XF_PINS = 1, XF_OPEN, XF_ID, XF_STATUS };
void oipc_diag_detail(unsigned detail);

/* key on PB01 (port_sys.c), polled from the app task every few ms */
void oipc_key_poll_hw(uint32_t now);
int  oipc_key_event(void);                                 /* 0 none, 1 short press, 2 long press */
int  oipc_key_is_down(void);

/* JieLi's Bluetooth update (RCSP): oipc_ble.c tells the app when one runs */
void oipc_update_started(void);
