/* radios.c — Bluetooth sound and controller, and the WiFi, inside Malban's emulator.
 *
 * His programs know nothing of the resident monitor (../../netmon), and a program that does
 * not is started with both radios off: Vectorblade took the speaker and the controller away
 * (2026-12-18). Linked with the monitor's client and this file, they stay. radios.py puts the
 * five calls of radios.h in a copy of his sources.
 *
 * WHEN THE MONITOR RUNS: on the first Zero it is this program that calls it, and the emulated
 * program draws with the console's own timing, so it is called only where that program waits
 * for its frame's timer (T2) and no ramp is running: the beam is off and nobody is counting.
 * With time left in T2 for a turn like the longest of late (they take from a half to three
 * milliseconds, as the speaker and the WiFi ask), or, in a game that leaves none, once every
 * LATE_US anyway: a frame a little longer, not the sound cut.
 *
 * THE SOUND. The program's writes to the PSG are kept; with a speaker connected they are
 * played into the monitor's ring (../../netmon/psg_bt.c), and the console's own three volumes
 * are held at 0.
 *
 * THE CONTROLLER is stick 1, its four buttons the SDK's (uvm2_input.c): what the console
 * answers to the program's own reads is changed on the way. */
#include <stdint.h>
#include <string.h>
#include "uvm2_pitrex.h"
#include "uvm2_pitrex_cpu.h"
#include "uvm2_pitrex_sound.h"
#include "uvm2_pitrex_pad.h"
#include "netmon_client.h"
#include "psg_bt.h"
#include "baremetal/globalVars.h"
#include "e6522.h"
#include "radios.h"

unsigned char vectrexread(unsigned short address);
void vectrexwrite(unsigned short address, unsigned char data);
enum { ORB = 0xD000, ORA = 0xD001, DDRA = 0xD003, T2_HI = 0xD009 };
enum { PSG_BITS = 0x18, PSG_LATCH = 0x18, PSG_WRITE = 0x10, MUX_OFF = 1, VOL_A = 8, VOL_C = 10 };

uint32_t uvm2_now_us(void) { return *(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x003004u); }
int uvm2_pitrex_park_core1(void) { return 1; }                   /* (these programs use one core) */
void __real_returnToPiTrex(void);
__attribute__((weak)) void uvm2_pitrex_leaving(void) { }          /* (the first Zero's client has one that does something) */
void __wrap_returnToPiTrex(void) { uvm2_pitrex_leaving(); __real_returnToPiTrex(); }
void uvm2_pitrex_to_menu(void) { __wrap_returnToPiTrex(); }

/* ── the sound ── */
static int s_muted;
/* the console's three volumes, straight to it: the VIA is left as the program had it */
static void console_volumes(int on)
{
    const uint8_t idle = (uint8_t)((VIA.orb & ~PSG_BITS) | MUX_OFF);
    vectrexwrite(ORB, idle);
    vectrexwrite(DDRA, 0xFF);
    for (int k = VOL_A; k <= VOL_C; k++) {
        vectrexwrite(ORA, (uint8_t)k);
        vectrexwrite(ORB, idle | PSG_LATCH);
        vectrexwrite(ORB, idle);
        vectrexwrite(ORA, on ? psg_bt_reg(k) : 0);
        vectrexwrite(ORB, idle | PSG_WRITE);
        vectrexwrite(ORB, idle);
    }
    vectrexwrite(ORA, VIA.ora);
    vectrexwrite(DDRA, VIA.ddra);
    vectrexwrite(ORB, VIA.orb);
}
static int taken(int reg) { return s_muted && reg >= VOL_A && reg <= VOL_C; }
int radios_take(int reg, uint8_t value) { psg_bt_write(reg, value); return taken(reg); }
uint8_t radios_strobe(uint16_t address, uint8_t data, int reg)
{
    return (address & 15) == 0 && (data & PSG_BITS) == PSG_WRITE && taken(reg) ? (uint8_t)(data & ~PSG_BITS) : data;
}

/* ── the monitor's turn ── */
uint32_t radios_turns, radios_late, radios_turn_max_us;
static uint32_t s_turn_at;
void radios_idle(int waiting)
{
    enum { EVERY_US = 4000, LATE_US = 15000, T2_HI_US = 171, FORGET = 32 };     /* T2_HI counts 256 E cycles */
    static uint32_t longest;
    const uint32_t since = uvm2_now_us() - s_turn_at;
    if (since < EVERY_US) return;
    if (since < LATE_US && (!waiting || vectrexread(T2_HI) < longest / T2_HI_US + 2)) return;
    if (since >= LATE_US) radios_late++;
    s_turn_at = uvm2_now_us();
    netmon_poll();
    const int bt = psg_bt_on();
    if (bt != s_muted) { if (bt) console_volumes(0); s_muted = bt; if (!bt) console_volumes(1); }
    if (bt) psg_bt_render(psg_bt_space());
    radios_turns++;
    const uint32_t took = uvm2_now_us() - s_turn_at;
    longest = took > longest ? took : longest - (longest - took) / FORGET;
    if (took > radios_turn_max_us) radios_turn_max_us = took;
}

/* A program that never asks for T2 (3D Crazy Coaster, waiting for the goggles) gives no turn at
 * the end of a picture, and the board was out of reach until it was switched off (2026-12-18).
 * Asked between slices of the emulation: the turn is taken anyway, whatever the beam is at. */
void radios_overdue(void)
{
    enum { OVERDUE_US = 100000 };            /* two pictures of the slowest programs */
    if (uvm2_now_us() - s_turn_at >= OVERDUE_US) radios_idle(0);
}

/* ── the controller ── */
static int pad_there(void) { return UVM2_PITREX_PAD->magic == UVM2_PITREX_PAD_MAGIC && UVM2_PITREX_PAD->on == 1; }
uint8_t radios_buttons(uint8_t v)
{
    if (!pad_there()) return v;
    const uint32_t b = UVM2_PITREX_PAD->buttons;
    if (b & (UVM2_PAD_WEST | UVM2_PAD_L1)) v &= (uint8_t)~1u;
    if (b & (UVM2_PAD_NORTH | UVM2_PAD_L2)) v &= (uint8_t)~2u;
    if (b & (UVM2_PAD_SOUTH | UVM2_PAD_R2)) v &= (uint8_t)~4u;
    if (b & (UVM2_PAD_EAST | UVM2_PAD_R1)) v &= (uint8_t)~8u;
    return v;
}
/* The comparator: 1 while the stick that the mux has chosen is above the DAC (both signed). At
 * rest the console's own stick answers. */
uint8_t radios_port_b(uint8_t v, uint8_t orb, uint8_t ora)
{
    enum { COMPARE = 0x20, DEADZONE = 24 };
    const struct uvm2_pitrex_pad *p = UVM2_PITREX_PAD;
    const int axis = orb >> 1 & 3;
    if (axis > 1 || !pad_there()) return v;
    const uint32_t b = p->buttons;
    int x = p->lx, y = -(int)p->ly;
    if (b & UVM2_PAD_LEFT) x = -127;
    if (b & UVM2_PAD_RIGHT) x = 127;
    if (b & UVM2_PAD_UP) y = 127;
    if (b & UVM2_PAD_DOWN) y = -127;
    if (x > -DEADZONE && x < DEADZONE && y > -DEADZONE && y < DEADZONE) return v;
    return (uint8_t)((v & ~COMPARE) | ((axis ? y : x) > (int8_t)ora ? COMPARE : 0));
}
