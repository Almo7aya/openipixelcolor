/* openipixelcolor on JieLi chips: the app task (what firmware/src/main.c is on the other boards).
 *
 * JieLi's SDK runs the system, Bluetooth and the update service (RCSP); this task runs the app: packets from
 * the link, the key, a picture every 25 ms, saving settings. Recovery as on the other boards: the update
 * service doesn't depend on this task, and after three starts in a row that end in a reset within 10 s, or
 * with the key held at power-up, the task leaves the display and the app off (rescue mode) so a fixed
 * build can still be installed. */
#include <string.h>
#include "system/includes.h"
#include "syscfg_id.h"
#include "app/fwinfo.h"
#include "app/board.h"
#include "app/gfx.h"
#include "app/modes.h"
#include "app/settings.h"
#include "app/proto.h"
#include "app/ota.h"
#include "drv/link.h"
#include "drv/display.h"
#include "hal/timer.h"
#include "oipc.h"

#define CRASH_RESCUE_AT 3u
#define STABLE_MS       10000u
#define FRAME_MS        25u
#define VM_BOOTS        CFG_USER_DEFINE_END        /* starts that haven't run 10 s yet */
#define BOOTS_MAGIC     0xC3u

static unsigned g_mode, g_crash;
static fb_t fb;

/* "openipixelcolor <n> board f<family> <w>x<h>": the web app reads which panel an update file is for and its
   version from this text (webui/js/jlufw.js), as it does on the other boards */
const char oipc_tag[] = "openipixelcolor " FW_VERSION_STR " " BOARD_TAG;

unsigned fw_mode(void)          { return g_mode; }
unsigned fw_crash_count(void)   { return g_crash; }
unsigned fw_last_exc_type(void) { return 0; }
uint32_t fw_last_exc_ipc(void)  { return 0; }
void     fw_prepare_reset(void) { uint8_t v[2] = { BOOTS_MAGIC, 0 }; syscfg_write(VM_BOOTS, v, 2); }

static unsigned boots_read(void)
{
    uint8_t v[2] = {0};
    return syscfg_read(VM_BOOTS, v, 2) == 2 && v[0] == BOOTS_MAGIC ? v[1] : 0;
}

static void boots_write(unsigned n)
{
    uint8_t v[2] = { BOOTS_MAGIC, (uint8_t)(n > 250u ? 250u : n) };
    syscfg_write(VM_BOOTS, v, 2);
}

static void app_task(void *arg)
{
    (void)arg;
    (void)*(volatile const char *)oipc_tag;         /* keep the tag in the image */
    clk_set("sys", 96 * 1000000L);                  /* the panel is shifted out by the CPU */
    link_init();
    g_crash = boots_read() + 1u;
    boots_write(g_crash);

    uint32_t boot_ms = millis();
    oipc_key_poll_hw(boot_ms);
    os_time_dly(5);
    for (unsigned i = 0; i < 4u; i++) { oipc_key_poll_hw(millis()); os_time_dly(1); }
    if (oipc_key_is_down())             g_mode = FW_MODE_RESCUE_KEY;
    else if (g_crash > CRASH_RESCUE_AT) g_mode = FW_MODE_RESCUE_CRASH;
    else                                g_mode = FW_MODE_NORMAL;

    if (g_mode == FW_MODE_NORMAL) {
        oipc_storage_load();
        display_init();
        modes_init(millis());
        settings_load(millis(), g_crash <= 1u);
    }

    uint32_t next_frame = 0;
    int stable = 0;
    for (;;) {
        uint32_t now = millis();
        const uint8_t *pkt;
        unsigned len;
        for (unsigned n = 0; n < 8u && (len = link_poll(&pkt)) != 0; n++) proto_handle(pkt, len);
        proto_tick();

        if (g_mode == FW_MODE_NORMAL) {
            oipc_key_poll_hw(now);
            int ev = oipc_key_event();
            if (ev && !ota_active()) modes_key(ev == 1 ? MKEY_SHORT : MKEY_LONG, now);
            if ((int32_t)(now - next_frame) >= 0) {
                next_frame = now + FRAME_MS;
                modes_render(&fb, now);
                display_show(fb);
            }
            settings_tick(now, !ota_active());
            oipc_storage_tick();
        }
        if (!stable && now - boot_ms >= STABLE_MS) { stable = 1; boots_write(0); }
        os_time_dly(1);
    }
}

void oipc_start(void)
{
    static uint8_t started;
    if (started) return;
    started = 1;
    os_task_create(app_task, NULL, 1, 2048, 0, "oipc");    /* stack in 4-byte words: 8 KiB */
}
