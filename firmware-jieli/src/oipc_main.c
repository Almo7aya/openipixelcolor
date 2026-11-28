/* openipixelcolor on JieLi chips: the app task (what firmware/src/main.c is on the other boards).
 *
 * JieLi's SDK runs the system, Bluetooth and the update service (RCSP); this task runs the app: packets from
 * the link, the key, a picture every 25 ms, saving settings. Recovery as on the other boards: the update
 * service doesn't depend on this task, and after three starts in a row that end in a reset within 10 s, or
 * with the key held at power-up, the task leaves the display and the app off (rescue mode) so a fixed
 * build can still be installed.
 *
 * There is no console on these boards, so each start also keeps a note of how far it got (VM_DIAG). The
 * next start reports a start that didn't reach 10 s as the "earlier crash" of the health reply (0xF0F1),
 * which the web app shows: 0xSSRRTTPP = SS the step it had reached (STEP_*), RR which part of the external
 * flash's step (XF_* in oipc.h), or later how many rows the display had shown (in 1024s), TT and PP why
 * the chip was restarted (JL_RST->SRC and the SDK's power_reset_src, read at the start after it). The
 * 32 x 16 reported 01 40 after starts that died finding the external flash: a restart from the power domain,
 * where the 4 s watchdog is.
 *
 * A start after one that died finding the external flash, or starting the display, leaves that part out
 * (and the parts the starts before it left out), so the panel still runs, without storage or picture,
 * and can be reached. Reaching 10 s clears it: the next start tries everything again. */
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
/* VM ids 1-49 are the app's; the SDK's demo board keeps its virtual clock in 47-49 (user_cfg_id.h) */
#define VM_BOOTS        40u                         /* starts that haven't run 10 s yet */
#define VM_DIAG         41u                         /* how far this start got */
#define BOOTS_MAGIC     0xC3u
#define DIAG_MAGIC      0xD1u

/* how far a start got: the step it was in (the last one written) */
enum {
    STEP_STORAGE = 1,                               /* finding the external flash */
    STEP_DISPLAY,                                   /* starting the display and its interrupt */
    STEP_MODES,                                     /* the app's start (boot screen) */
    STEP_SETTINGS,                                  /* loading the settings */
    STEP_FIRST_FRAME,                               /* in the loop: drawing and showing the first picture */
    STEP_RUNNING,                                   /* the first picture is shown */
    STEP_1S, STEP_2S, STEP_3S, STEP_5S, STEP_8S,    /* still running after that long */
    STEP_RESCUE = 14,                               /* rescue mode: no display, no app */
    STEP_DONE = 15,                                 /* ran 10 s, or restarted for an update: not a crash */
};
static const uint16_t STEP_AT_MS[] = { 1000, 2000, 3000, 5000, 8000 };
#define SKIP_STORAGE 1u                             /* parts a start leaves out after the last one died in them */
#define SKIP_DISPLAY 2u

extern u8 power_reset_src;                          /* cpu/br23/setup.c (the SDK) */

static unsigned g_mode, g_crash;
static uint32_t g_last_diag;                        /* the earlier start's note, 0: it didn't crash */
static uint8_t g_step, g_skip;                      /* this start's note */
static fb_t fb;

/* "openipixelcolor <n> board f<family> <w>x<h>": the web app reads which panel an update file is for and its
   version from this text (webui/js/jlufw.js), as it does on the other boards */
const char oipc_tag[] = "openipixelcolor " FW_VERSION_STR " " BOARD_TAG;

static void note(unsigned step, unsigned detail)
{
    g_step = (uint8_t)step;
    uint8_t v[4] = { DIAG_MAGIC, g_step, (uint8_t)detail, step == STEP_DONE ? 0u : g_skip };
    syscfg_write(VM_DIAG, v, 4);
}

static void diag_write(unsigned step)
{
    uint32_t rows = display_rows_scanned() >> 10;
    note(step, rows > 255u ? 255u : rows);
}

void oipc_diag_detail(unsigned detail) { note(g_step, detail); }

/* the earlier start's note: what to report (0xSSRRTTPP, or 0 if it reached 10 s or there is none) and which
   parts to leave out this time */
static void diag_read(void)
{
    uint8_t v[4] = {0};
    if (syscfg_read(VM_DIAG, v, 4) != 4 || v[0] != DIAG_MAGIC || v[1] == 0 || v[1] >= STEP_RESCUE) return;
    g_last_diag = (uint32_t)v[1] << 24 | (uint32_t)v[2] << 16 | (JL_RST->SRC & 0xFFu) << 8 | power_reset_src;
    g_skip = (uint8_t)(v[3] | (v[1] == STEP_STORAGE ? SKIP_STORAGE : v[1] == STEP_DISPLAY ? SKIP_DISPLAY : 0u));
}

unsigned fw_mode(void)          { return g_mode; }
unsigned fw_crash_count(void)   { return g_crash; }
unsigned fw_last_exc_type(void) { return g_last_diag ? DIAG_MAGIC : 0; }
uint32_t fw_last_exc_ipc(void)  { return g_last_diag; }
void     fw_prepare_reset(void)
{
    uint8_t v[2] = { BOOTS_MAGIC, 0 };
    syscfg_write(VM_BOOTS, v, 2);
    diag_write(STEP_DONE);
}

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
    diag_read();
    g_crash = boots_read() + 1u;
    boots_write(g_crash);

    uint32_t boot_ms = millis();
    oipc_key_poll_hw(boot_ms);
    os_time_dly(5);
    for (unsigned i = 0; i < 4u; i++) { oipc_key_poll_hw(millis()); os_time_dly(1); }
    if (oipc_key_is_down())             g_mode = FW_MODE_RESCUE_KEY;
    else if (g_crash > CRASH_RESCUE_AT) g_mode = FW_MODE_RESCUE_CRASH;
    else                                g_mode = FW_MODE_NORMAL;

    unsigned step = STEP_RESCUE, next_step = 0;     /* next_step: STEP_AT_MS[] index */
    if (g_mode == FW_MODE_NORMAL) {
        diag_write(STEP_STORAGE);
        if (!(g_skip & SKIP_STORAGE)) oipc_storage_load();       /* else: no external flash this time */
        diag_write(STEP_DISPLAY);
        if (!(g_skip & SKIP_DISPLAY)) display_init();            /* else: pictures are drawn, not shown */
        diag_write(STEP_MODES);     modes_init(millis());
        diag_write(STEP_SETTINGS);  settings_load(millis(), g_crash <= 1u);
        step = STEP_FIRST_FRAME;
    }
    diag_write(step);

    uint32_t next_frame = 0;
    int stable = 0;                                 /* an update takes longer than 10 s: it never counts */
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
                if (step == STEP_FIRST_FRAME) diag_write(step = STEP_RUNNING);
            }
            settings_tick(now, !ota_active());
            if (!stable && step >= STEP_RUNNING && next_step < sizeof STEP_AT_MS / sizeof STEP_AT_MS[0]
                && now - boot_ms >= STEP_AT_MS[next_step])
                diag_write(step = STEP_1S + next_step++);
        }
        if (!stable && now - boot_ms >= STABLE_MS) { stable = 1; boots_write(0); diag_write(STEP_DONE); }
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
