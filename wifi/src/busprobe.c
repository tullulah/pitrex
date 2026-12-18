/* busprobe.c — what the PiTrex board does with requests that do not wait for it.
 *
 * The library's write (vectrexwrite) raises LATCH_EN, waits for RDY to fall and to rise, and
 * only then lets go: two such writes in a row take two periods of E each. This measures,
 * before the beam's core has the bus (the runtime's hook) and with nothing else running:
 *
 *   ANATOMY   one write requested `offset` after the one before returned, in 32 steps over
 *             two periods: when RDY was seen to fall and to rise, counted from the request.
 *   TRAIN     n writes requested BLIND, one every `gap` eighths of a period, RDY not looked
 *             at, at 16 phases after a handshaken write's return. Write i goes to the VIA's
 *             timer 1 latch, low (odd i) or high (even i), with the value 0x10+i; the two
 *             are read back after each train of 1..TRAIN_MAX. A train "lands" when both
 *             read what its last odd and last even write carried — and since every shorter
 *             train is tried too, a write lost in the middle shows in the train that ends
 *             on it.
 *
 * The results go out with netlog every few seconds (tools/wifilog.py).
 */
#include <stdint.h>
#include <stdio.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_pitrex.h"
#include "net.h"
#include "netsvc.h"

uint32_t uvm2_now_us(void);
extern uint32_t uvm2_cycles_per_e_q8;
void vectrexwrite(unsigned int address, unsigned char data);
unsigned char vectrexread(unsigned int address);

#define GPIO_REG(off)   (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x200000u + (off)))
#define GPIO_SET0       GPIO_REG(0x1Cu)
#define GPIO_CLR0       GPIO_REG(0x28u)
#define GPIO_LEV0       GPIO_REG(0x34u)
#define PIN_RW          (1u << 13)
#define PIN_RDY         (1u << 24)
#define PIN_LATCH_EN    (1u << 25)
#define BUS_PINS(reg, data) (((uint32_t)(uint8_t)(data) << 16) | ((0x30u | ((reg) & 0x0Fu)) << 7))
#define VIA             0xD000u
#define T1LL            0x06u
#define T1LH            0x07u
#define DDRA            0x03u

static inline uint32_t ccnt(void) { uint32_t v; __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(v)); return v; }
static inline void until(uint32_t from, uint32_t span) { while ((int32_t)(ccnt() - from) < (int32_t)span) { } }
static inline uint32_t irq_off(void)
{
    uint32_t c; __asm__ volatile("mrs %0, cpsr\n cpsid if" : "=r"(c)); return c;
}
static inline void irq_back(uint32_t c) { __asm__ volatile("msr cpsr_c, %0" : : "r"(c)); }

#define STEPS      32
#define REPS       16
#define TRAIN_MAX  8
#define PHASES     16
#define GAPS       4                    /* trains at 8, 10, 12 and 16 eighths of a period */
static const uint8_t gap_eighths[GAPS] = { 8, 10, 12, 16 };
#define HOLDS      2                    /* LATCH_EN held up to the next request (0), or dropped after half a gap (1) */

static uint32_t s_period;
static struct { uint32_t fall, rise, fall_min, rise_min, timeouts; } s_anat[STEPS];
static uint8_t  s_train[HOLDS][GAPS][PHASES];   /* bit n-1: the train of n landed */
static uint32_t s_ran, s_took_us;

#define TIMEOUT_CYCLES 20000000u
/* a write by hand: 0 if RDY never moved */
static int write_timed(uint32_t reg, uint32_t data, uint32_t *t_req, uint32_t *t_fall, uint32_t *t_rise)
{
    GPIO_CLR0 = 0xFFFFFFFFu;
    GPIO_SET0 = BUS_PINS(reg, data);
    const uint32_t t0 = ccnt();
    GPIO_SET0 = PIN_LATCH_EN;
    while (GPIO_LEV0 & PIN_RDY) if (ccnt() - t0 > TIMEOUT_CYCLES) return 0;
    const uint32_t tf = ccnt();
    while (!(GPIO_LEV0 & PIN_RDY)) if (ccnt() - t0 > TIMEOUT_CYCLES) return 0;
    const uint32_t tr = ccnt();
    GPIO_CLR0 = 0xFFFFFFFFu;
    GPIO_SET0 = PIN_RW;
    *t_req = t0; *t_fall = tf; *t_rise = tr;
    return 1;
}

static void anatomy(void)
{
    for (int s = 0; s < STEPS; s++) {
        const uint32_t offset = s_period * 2u * (uint32_t)s / STEPS;
        uint32_t fall = 0, rise = 0, fmin = ~0u, rmin = ~0u, n = 0;
        for (int r = 0; r < REPS; r++) {
            uint32_t a, b, c;
            vectrexwrite(VIA | DDRA, 0xFF);
            const uint32_t t0 = ccnt();
            until(t0, offset);
            if (!write_timed(DDRA, 0xFF, &a, &b, &c)) { s_anat[s].timeouts++; continue; }
            fall += b - a; rise += c - a; n++;
            if (b - a < fmin) fmin = b - a;
            if (c - a < rmin) rmin = c - a;
        }
        if (n) { s_anat[s].fall = fall / n; s_anat[s].rise = rise / n; s_anat[s].fall_min = fmin; s_anat[s].rise_min = rmin; }
    }
}

static int train(int n, uint32_t gap, uint32_t phase, int hold)
{
    vectrexwrite(VIA | T1LL, 0xEE);
    vectrexwrite(VIA | T1LH, 0xEE);
    vectrexwrite(VIA | DDRA, 0xFF);                     /* the reference: its return */
    const uint32_t t0 = ccnt();
    for (int i = 1; i <= n; i++) {
        const uint32_t at = phase + gap * (uint32_t)(i - 1);
        until(t0, at);
        GPIO_CLR0 = 0xFFFFFFFFu;
        GPIO_SET0 = BUS_PINS((i & 1) ? T1LL : T1LH, 0x10 + i);
        GPIO_SET0 = PIN_LATCH_EN;
        if (hold) { until(t0, at + gap / 2u); GPIO_CLR0 = PIN_LATCH_EN; }
    }
    until(t0, phase + gap * (uint32_t)n + 4u * s_period);   /* whatever is in flight ends */
    GPIO_CLR0 = 0xFFFFFFFFu;
    GPIO_SET0 = PIN_RW;
    until(ccnt(), 4u * s_period);
    const int last_odd = (n & 1) ? n : n - 1, last_even = (n & 1) ? n - 1 : n;
    const uint8_t ll = vectrexread(VIA | T1LL), lh = vectrexread(VIA | T1LH);
    return ll == (uint8_t)(0x10 + last_odd) && lh == (uint8_t)(last_even ? 0x10 + last_even : 0xEE);
}

/* the runtime's hook: the bus is set up and measured, the beam's core has not started */
void uvm2_pitrex_before_core1(void)
{
    const uint32_t us0 = uvm2_now_us();
    const uint32_t c = irq_off();
    s_period = uvm2_cycles_per_e_q8 >> 8;
    anatomy();
    for (int h = 0; h < HOLDS; h++)
        for (int g = 0; g < GAPS; g++)
            for (int p = 0; p < PHASES; p++) {
                const uint32_t gap = s_period * gap_eighths[g] / 8u, phase = s_period * (uint32_t)p / PHASES;
                uint8_t ok = 0;
                for (int n = 1; n <= TRAIN_MAX; n++) {
                    int all = 1;
                    for (int r = 0; r < 4 && all; r++) all = train(n, gap, phase, h);
                    if (all) ok |= (uint8_t)(1u << (n - 1));
                }
                s_train[h][g][p] = ok;
            }
    vectrexwrite(VIA | T1LL, 0x7F);
    vectrexwrite(VIA | T1LH, 0x00);
    irq_back(c);
    s_took_us = uvm2_now_us() - us0;
    s_ran = 1;
}

static void report(void)
{
    char l[220];
    netlog("busprobe: ran %lu in %lu us, period %lu CPU cycles", (unsigned long)s_ran, (unsigned long)s_took_us, (unsigned long)s_period);
    for (int s = 0; s < STEPS; s++)
        netlog("anat offset %4lu: fall %5lu (min %5lu) rise %5lu (min %5lu) timeouts %lu", (unsigned long)(s_period * 2u * (uint32_t)s / STEPS),
               (unsigned long)s_anat[s].fall, (unsigned long)s_anat[s].fall_min, (unsigned long)s_anat[s].rise,
               (unsigned long)s_anat[s].rise_min, (unsigned long)s_anat[s].timeouts);
    for (int h = 0; h < HOLDS; h++)
        for (int g = 0; g < GAPS; g++) {
            int n = snprintf(l, sizeof l, "train hold %d gap %2d/8:", h, gap_eighths[g]);
            for (int p = 0; p < PHASES; p++) n += snprintf(l + n, sizeof l - (size_t)n, " %02x", s_train[h][g][p]);
            netlog("%s", l);
        }
}

int main(void)
{
    uint32_t frames = 0;
    const int up = netsvc_start(0);
    (void)up;
    for (;;) {
        if (frames++ % 250u == 0u) report();
        netsvc_poll();
        uvm2_draw_intensity(0x70);
        uvm2_print_text(-80, 20, "BUSPROBE 1", 4, 0x70);
        uvm2_print_text(-80, 0, s_ran ? "RAN" : "DID NOT RUN", 4, 0x70);
        uvm2_frame_end();
        uvm2_frame_begin();
    }
}
