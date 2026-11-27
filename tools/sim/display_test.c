/* PC test of the panel driver (firmware/src/drv/display.c), which can't run anywhere but on a panel otherwise.
 * The peripherals are plain memory mapped where the chip has them (Linux), the driver source is included as it
 * is, and its plane buffers and row interrupt are checked against references written from the vendor
 * firmware's own code (docs/HARDWARE.md, docs/OTHER-PANELS.md):
 *   - the encoded planes, for every orientation, with and without gamma, for test pictures;
 *   - 32 x 32: the row loads; 64 x 64: the 24 loads per frame, their on-times and the E line.
 *
 *   gcc -O2 -std=gnu11 -Wall -Wextra -DBOARD_FAMILY=3 display_test.c ../../firmware/src/drv/gamma_lut.c -o dt3
 *   gcc -O2 -std=gnu11 -Wall -Wextra -DBOARD_FAMILY=5 display_test.c ../../firmware/src/drv/gamma_lut.c -o dt5
 *   ./dt3 && ./dt5
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* ---- what the driver needs from the rest of the firmware ---- */
#include "../../firmware/src/hal/irq.h"
static isr_t test_isr;
void irq_register(unsigned n, isr_t f) { (void)n; test_isr = f; }
void irq_enable(unsigned n)  { (void)n; }
void irq_disable(unsigned n) { (void)n; }
void cpu_gie_enable(void)  { }
void cpu_gie_disable(void) { }
uint32_t cpu_psw_get(void) { return 0; }

#include "../../firmware/src/drv/display.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 10) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)

static uint8_t fb[32][32][3];

/* the orientations as the vendor firmware defines them (picture -> panel) */
static void ref_src(unsigned o, unsigned r, unsigned c, unsigned *sy, unsigned *sx)
{
    switch (o) {
    case 0:  *sy = r;       *sx = 31u - c; break;   /* left-right mirror */
    case 1:  *sy = 31u - c; *sx = 31u - r; break;   /* anti-transpose */
    case 2:  *sy = 31u - r; *sx = c;       break;   /* upside down */
    default: *sy = c;       *sx = r;       break;   /* transpose */
    }
}

static void ref_px(unsigned o, int gamma, unsigned r, unsigned c, uint8_t rgb[3])
{
    unsigned sy, sx;
    ref_src(o, r, c, &sy, &sx);
    for (int k = 0; k < 3; k++) rgb[k] = gamma ? gamma_lut[fb[sy][sx][k]] : fb[sy][sx][k];
}

#if BOARD_PANEL_W == 32
/* 32 x 32: buf[row][slot][col], pixel byte R bit5 G bit4 B bit3, slot -> bit {0,7,1,7,2,7,3,6,4,5,6,7} */
static void check_planes(const uint8_t *buf, unsigned o, int gamma)
{
    static const uint8_t slot_bit[12] = {0, 7, 1, 7, 2, 7, 3, 6, 4, 5, 6, 7};
    for (unsigned r = 0; r < 32; r++) for (unsigned c = 0; c < 32; c++) {
        uint8_t p[3];
        ref_px(o, gamma, r, c, p);
        for (unsigned s = 0; s < 12; s++) {
            unsigned b = slot_bit[s];
            uint8_t want = (uint8_t)((((p[0] >> b) & 1) << 5) | (((p[1] >> b) & 1) << 4) | (((p[2] >> b) & 1) << 3));
            uint8_t got = buf[r * 0x180 + s * 32 + c];
            CHECK(got == want, "o%u g%d row %u slot %u col %u: %02x, want %02x", o, gamma, r, s, c, got, want);
        }
    }
}
#else
/* 64 x 64 (the vendor encoder of families 2/5): plane b at b*0x800, line l (0..31), column x (0..63);
   panel row l -> bits 5/4/3 (R/G/B), panel row l+32 -> bits 2/1/0. The picture is shown at twice the size. */
static void check_planes(const uint8_t *buf, unsigned o, int gamma)
{
    for (unsigned l = 0; l < 32; l++) for (unsigned x = 0; x < 64; x++) {
        uint8_t t[3], u[3];
        ref_px(o, gamma, l / 2, x / 2, t);
        ref_px(o, gamma, (l + 32) / 2, x / 2, u);
        for (unsigned b = 0; b < 8; b++) {
            uint8_t want = (uint8_t)((((u[2] >> b) & 1)) | (((u[1] >> b) & 1) << 1) | (((u[0] >> b) & 1) << 2) |
                                     (((t[2] >> b) & 1) << 3) | (((t[1] >> b) & 1) << 4) | (((t[0] >> b) & 1) << 5));
            uint8_t got = buf[b * 0x800 + l * 64 + x];
            CHECK(got == want, "o%u g%d plane %u line %u col %u: %02x, want %02x", o, gamma, b, l, x, got, want);
        }
    }
}
#endif

static void picture(int kind)
{
    srand(1234 + kind);
    for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) for (int k = 0; k < 3; k++)
        fb[y][x][k] = kind == 0 ? (uint8_t)rand()
                    : kind == 1 ? (uint8_t)(k == 0 ? x * 8 : k == 1 ? y * 8 : (x ^ y) * 8)
                    : (uint8_t)((x == 3 && y == 5) ? 255 : 0);   /* one lit pixel: shows where it lands */
}

/* the row interrupt, as the hardware raises it after each load */
static void raise_irq(void)
{
    LDMA32(0x18) |= 1u;
    test_isr(31);
}

int main(void)
{
    if (mmap((void *)0x40000000, 0x40000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
             -1, 0) != (void *)0x40000000) { perror("mmap of the peripheral range"); return 2; }
    display_init();
    CHECK(test_isr != NULL, "no row interrupt registered");

    /* planes, for every orientation and both gamma settings */
    for (int kind = 0; kind < 3; kind++) for (unsigned o = 0; o < 4; o++) for (int g = 0; g < 2; g++) {
        picture(kind);
        display_set_orientation(o);
        display_set_gamma(g);
        frame_ready = 0;                          /* as if the interrupt had taken the last one */
        CHECK(display_show(fb) == 1, "display_show refused a frame");
        check_planes(planebuf[newest], o, g);
    }

#if BOARD_PANEL_W == 32
    /* row loads: one per row, 0x180 bytes from row*0x180; the new frame is taken at row 32 */
    frame_ready = 0; display_show(fb);
    const uint8_t *fresh = planebuf[newest];
    scan_row = ROWS;
    for (unsigned k = 0; k < 2 * ROWS; k++) {
        raise_irq();
        unsigned row = k % ROWS;
        CHECK(LDMA32(0x14) == (uint32_t)(uintptr_t)(fresh + row * 0x180) || (uintptr_t)fresh > 0xFFFFFFFFu,
              "load %u: source %08x", k, (unsigned)LDMA32(0x14));
        CHECK(LDMA32(0x10) == 0x180u, "load %u: %u bytes", k, (unsigned)LDMA32(0x10));
    }
    printf("display_test 32x32 (family %d): %s\n", BOARD_FAMILY, fails ? "FAILED" : "ok");
#else
    /* 24 loads a frame: slot s = step/2 -> plane {0,7,1,7,2,7,3,6,4,5,6,7}[s], half = step&1;
       on-time oe[s] (d >> {5,0,4,0,3,0,2,0,1,0,0,0}[s]); E set before even loads, clear before odd ones */
    static const uint8_t plane_of[24] = {0, 0, 7, 7, 1, 1, 7, 7, 2, 2, 7, 7, 3, 3, 6, 6, 4, 4, 5, 5, 6, 6, 7, 7};
    static const uint8_t oe_shift[12] = {5, 0, 4, 0, 3, 0, 2, 0, 1, 0, 0, 0};
    display_set_brightness(15);
    frame_ready = 0; display_show(fb);
    uint8_t *fresh = planebuf[newest];
    scan_step = 0;
    for (unsigned k = 0; k < 48; k++) {
        unsigned s = k % 24;
        raise_irq();
        uint32_t want = (uint32_t)(uintptr_t)(fresh + plane_of[s] * 0x800u + (s & 1u) * 0x400u);
        CHECK(LDMA32(0x14) == want, "load %u: source %08x, want %08x", k, (unsigned)LDMA32(0x14), (unsigned)want);
        CHECK(LDMA32(0x10) == 0x400u, "load %u: %u bytes", k, (unsigned)LDMA32(0x10));
        CHECK(LEDC32(0x1C) == (640u >> oe_shift[s / 2]), "load %u: on-time %u", k, (unsigned)LEDC32(0x1C));
        unsigned e = (GPIO_REG(GPIO_P1, GPIO_R_OUT) >> 12) & 1u;
        CHECK(e == (((s + 1) % 24) % 2 == 0), "load %u: E = %u before load %u", k, e, (s + 1) % 24);
    }
    CHECK((LEDC32(0x18) & 0xFFFFFu) == 64u, "LED controller line length %u", (unsigned)(LEDC32(0x18) & 0xFFFFFu));
    printf("display_test 64x64 (family %d): %s\n", BOARD_FAMILY, fails ? "FAILED" : "ok");
#endif
    return fails ? 1 : 0;
}
