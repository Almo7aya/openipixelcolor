/* openipixelcolor on JieLi chips: what the pieces in firmware-jieli/src share. The app itself is the same
 * code as on the other boards (firmware/src/app); these files give it the platform it expects
 * (firmware/src/drv, hal and lib headers, app_port.h) on top of JieLi's SDK. */
#pragma once
#include <stdint.h>

/* the app task (oipc_main.c), started when Bluetooth starts */
void oipc_start(void);

/* Bluetooth (oipc_ble.c) */
void oipc_ble_notify(const uint8_t *data, unsigned len);   /* on FA03, if a client listens */
int  oipc_ble_connected(void);

/* packets from Bluetooth to the app task (port_link.c) */
void oipc_link_rx(const uint8_t *data, unsigned len);      /* Bluetooth task: bytes written to FA02 */
void oipc_link_reset(void);                                /* a connection began or ended */

/* storage (port_app.c): settings, picture and text strip in the external flash */
void oipc_storage_load(void);

/* key on PB01 (port_sys.c), polled from the app task every few ms */
void oipc_key_poll_hw(uint32_t now);
int  oipc_key_event(void);                                 /* 0 none, 1 short press, 2 long press */
int  oipc_key_is_down(void);

/* JieLi's Bluetooth update (RCSP): oipc_ble.c tells the app when one runs */
void oipc_update_started(void);
