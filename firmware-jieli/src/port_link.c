/* The app's packet link (firmware/src/drv/link.h) over Bluetooth LE.
 *
 * Bytes written to characteristic FA02 arrive in the Bluetooth task (oipc_ble.c) and go into a ring; the app
 * task takes packets out of it in link_poll(): u16 length (header included, little-endian), u16 command,
 * payload, the same packets as on the other boards. A client may split a packet over several writes.
 * Replies go out as notifications on FA03: u16 length | u16 command | u8 status | extra.
 *
 * On the 192 x 32 the panel's separate Bluetooth chip fills the ring instead, a whole packet at a time, and
 * takes the replies (port_btchip.c). */
#include <string.h>
#include "drv/link.h"
#include "hal/timer.h"
#include "oipc.h"

#define RING      8192u                 /* power of two */
#define PKT_MAX   OIPC_PKT_MAX
#define STALE_MS  1000u                 /* a packet that stops half way is dropped */

static uint8_t ring[RING];
static volatile uint32_t head, tail;    /* head: Bluetooth task, tail: app task */
static volatile uint8_t  drop;          /* the ring overflowed: start over at the next packet */

static uint8_t  pkt[PKT_MAX] __attribute__((aligned(4)));
static uint32_t pkt_len, pkt_want, pkt_t0;
static uint8_t  pkt_done;

void oipc_link_rx(const uint8_t *data, unsigned len)
{
    uint32_t h = head, t = tail;
    if (RING - (h - t) < len) { drop = 1; return; }
    for (unsigned i = 0; i < len; i++) ring[(h + i) & (RING - 1u)] = data[i];
    head = h + len;
}

void oipc_link_reset(void) { drop = 1; }

void link_init(void)
{
    head = tail = 0; pkt_len = 0; pkt_done = 0;
#if BOARD_FAMILY == 29
    oipc_btchip_init();
#endif
}

unsigned link_poll(const uint8_t **out)
{
    uint32_t now = millis();
    if (pkt_done) { pkt_done = 0; pkt_len = 0; }
    if (drop) { drop = 0; tail = head; pkt_len = 0; return 0; }
    if (pkt_len && now - pkt_t0 > STALE_MS) pkt_len = 0;

    uint32_t t = tail, h = head;
    while (t != h) {
        if (pkt_len == 0) pkt_t0 = now;
        uint32_t want = pkt_len < 2u ? 2u : pkt_want;
        while (t != h && pkt_len < want) pkt[pkt_len++] = ring[t++ & (RING - 1u)];
        if (pkt_len == 2u) {
            pkt_want = (uint32_t)pkt[0] | ((uint32_t)pkt[1] << 8);
            if (pkt_want < 4u || pkt_want > PKT_MAX) { pkt_len = 0; continue; }   /* not a packet start: resync */
        }
        if (pkt_len >= 2u && pkt_len == pkt_want) {
            tail = t;
#if BOARD_FAMILY == 29
            if (oipc_btchip_own(pkt, pkt_len)) { pkt_len = 0; continue; }   /* the chip's own messages */
#endif
            pkt_done = 1;
            *out = pkt;
            return pkt_len;
        }
    }
    tail = t;
    return 0;
}

void link_reply(uint16_t cmd, uint8_t status, const uint8_t *extra, unsigned extra_len)
{
    uint8_t b[32];
    if (extra_len > sizeof b - 5u) extra_len = sizeof b - 5u;
    unsigned len = 5u + extra_len;
    b[0] = (uint8_t)len; b[1] = (uint8_t)(len >> 8);
    b[2] = (uint8_t)cmd; b[3] = (uint8_t)(cmd >> 8);
    b[4] = status;
    if (extra_len) memcpy(b + 5, extra, extra_len);
#if BOARD_FAMILY == 29
    oipc_btchip_send(b, len);
#else
    oipc_ble_notify(b, len);
#endif
}
