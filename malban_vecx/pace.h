/* pace.h -- the time of an emulated 6809 whose program draws with the console's own VIA.
 *
 * Malban's loop zeroes the cycle counter at the end of every instruction and waits for that
 * instruction's own cycles: what one takes too long is never made up, and what the loop itself
 * costs is added to each. BIOS text is a write to the shift register every 18 cycles, with
 * nothing but the cycle count to place it: one E late and the letters lose dots.
 *
 * Here the program has ONE clock, `due`, when the instruction must be over. The console's E is
 * what rules it: every write to the VIA ends on an edge of E, and there the clock is put on that
 * edge. How long a write takes and how long E is are measured at the start, not assumed.
 *
 * AND IT RUNS AHEAD. An instruction that touches nothing of the console's may be over before its
 * time, nobody sees it: only the reads and the writes wait for theirs. Waiting in every one, as
 * the first version of this did, the emulation never had anything in hand: it needs nearly the
 * two E that the shortest instructions take, so a stumble (the caches) right before a write made
 * it late, 300 times a second in Mr. Boston, and the BIOS's text, which comes back from each row
 * by counting, shook with every one (2026-12-18). */
#ifndef PACE_H
#define PACE_H
#include <stdint.h>

/* Later than this and it is not emulation that was slow (the monitor's turn, the card, the
 * library drawing): nothing to make up. 18: a character of the BIOS's text. */
enum { PACE_MAX_LATE_E = 18 };
/* The furthest ahead: a program that asks for nothing is still held. 2/3 of a millisecond. */
enum { PACE_AHEAD_E = 1000 };
/* A read is made in the last cycle of its instruction, the 4th of the shortest (BITA <$0D). */
enum { PACE_READ_E = 4 };

/* what happened, to be read afterwards */
struct pace { uint32_t e, write_min, write_max, write_pair, writes, slipped, dropped, late_max, e_q8; } pace;
static uint32_t pace_due, pace_part;      /* (and the 256ths of a cycle still owed to it) */

/* (event counter 0, which counts cycles too: his library zeroes the cycle counter itself) */
static inline uint32_t pace_now(void) { uint32_t t; CCNT0(t); return t; }

/* `n` cycles of E in the board's. E is not a whole number of them (666.6), and what is lost adds
 * up over a long wait: see pace_measure_e. */
static inline uint32_t pace_cycles(uint32_t n) { return (uint32_t)(((uint64_t)n * pace.e_q8) >> 8); }

/* HOW LONG E IS. Writes end to end take a whole number of E, but not always the same: every so
 * often one misses its edge and takes one more. Their mean over a thousand was 669 on a Zero 2
 * whose E is 666.6, and a wait of 130 E, the way back of a row of the BIOS's text, came out an E
 * too long: the letters leant, and shook (Bedlam, 2026-12-19; 667 put in its place while it ran,
 * straight and still; 668, leaning). So the E that went by are COUNTED, the late ones included:
 * the shortest of a few short runs gives E well enough to tell how many there were in a longer
 * one, and that one gives it better. */
static uint32_t pace_run(uint32_t writes)
{
    vectrexwrite(0xD00E, 0);                                      /* from an edge... */
    const uint32_t t = pace_now();
    for (uint32_t i = 0; i < writes; i++) vectrexwrite(0xD00E, 0);
    return pace_now() - t;                                        /* ...to another */
}
static void pace_measure_e(uint32_t nominal)
{
    enum { TRIES = 16, SHORT = 64, LONGER = 4, LONGEST = 1024 };
    uint32_t least = ~0u;
    for (int i = 0; i < TRIES; i++) { const uint32_t t = pace_run(SHORT); if (t < least) least = t; }
    pace.write_pair = (least / SHORT + nominal / 2) / nominal;
    if (!pace.write_pair) pace.write_pair = 1;
    pace.e_q8 = (uint32_t)(((uint64_t)least << 8) / (SHORT * pace.write_pair));
    for (uint32_t n = SHORT * LONGER; n <= LONGEST; n *= LONGER) {
        const uint64_t t = (uint64_t)pace_run(n) << 8;
        const uint32_t edges = (uint32_t)((t + pace.e_q8 / 2) / pace.e_q8);
        pace.e_q8 = (uint32_t)(t / edges);
    }
    pace.e = (pace.e_q8 + 128) >> 8;
}

static void pace_measure(void)
{
    /* interrupt enable with bit 7 at 0 and no other: a write that changes nothing */
    enum { IER = 0xD00E, PHASES = 500, PHASE_STEP = 7 };
#if RASPPI == 1
    PMNC(1);                                 /* on, and both event counters counting cycles (nothing set them yet) */
#else
    enum { EVENT_CYCLES = 0x11, COUNTER_0 = 1 };                  /* ARMv8's own event number */
    asm volatile("mcr p15, 0, %0, c14, c12, 0" :: "r"(EVENT_CYCLES));         /* PMEVTYPER0 */
    asm volatile("mcr p15, 0, %0, c9, c12, 1" :: "r"(COUNTER_0));             /* PMCNTENSET */
    asm volatile("isb");
#endif
    uint32_t t;
    pace_measure_e(ONE_WAIT_UNIT);
    pace.write_min = ~0u; pace.write_max = 0;
    for (int i = 0; i < PHASES; i++) {                            /* and from any moment of E */
        t = pace_now();
        while (pace_now() - t < (uint32_t)(i * PHASE_STEP)) ;
        t = pace_now();
        vectrexwrite(IER, 0);
        const uint32_t took = pace_now() - t;
        if (took < pace.write_min) pace.write_min = took;
        if (took > pace.write_max) pace.write_max = took;
    }
    pace_due = pace_now();
}

/* An instruction has been emulated. `due` is never left far behind, nor ahead of what it can be. */
static inline void pace_instruction(uint32_t cycles)
{
    const int32_t late = (int32_t)(pace_now() - pace_due);
    if (late > (int32_t)(PACE_MAX_LATE_E * pace.e) || late < -(int32_t)((PACE_AHEAD_E + PACE_MAX_LATE_E) * pace.e)) {
        pace.dropped++;
        pace_due = pace_now();
    } else if (late > (int32_t)pace.late_max) pace.late_max = (uint32_t)late;
    pace_part += cycles * pace.e_q8;
    pace_due += pace_part >> 8;
    pace_part &= 0xFF;
}
static inline void pace_wait(uint32_t before)
{
    while ((int32_t)(pace_now() - (pace_due - before)) < 0) ;
}
/* An instruction with no access: on, unless it is too far ahead. `live`: the program waits for a
 * line of the console's that is looked at between instructions. */
static inline void pace_ahead(int live) { pace_wait(live ? 0 : PACE_AHEAD_E * pace.e); }
/* Before anything that reaches the console outside pace_wait_write: at the instruction's start... */
static inline void pace_sync(void) { if (pace.e) pace_wait(0); }
/* ...and a read of the flags, so that it ends on its own cycle: a program waits there for a timer.
 * Any other is made at once: INC and CLR of a port read it, and have their write two cycles later. */
static inline void pace_wait_read(unsigned reg)
{
    enum { IFR = 13 };
    if (pace.e) pace_wait(reg == IFR ? pace.write_min + pace.e / 2 - PACE_READ_E * pace.e : 0);
}
/* Ask for a write so that it ends on the edge of `due`: half an E from missing it either way.
 * `more`: the writes of the same instruction that come after this one. */
static inline void pace_wait_write(uint32_t more)
{
    pace_wait(pace.write_min + pace.e / 2 + more * pace.e);
}
/* A write has just ended: now is an edge of E. Whole E's late stay to be made up. */
static inline void pace_edge(void)
{
    const uint32_t now = pace_now(), half = pace.e / 2;
    int32_t late = (int32_t)(now - pace_due) + (int32_t)half, whole = 0;
    while (late >= (int32_t)pace.e && whole < PACE_MAX_LATE_E) { late -= (int32_t)pace.e; whole++; }
    pace.writes++;
    if (whole) pace.slipped++;
    pace_due = now - (uint32_t)whole * pace.e;
}
#endif
