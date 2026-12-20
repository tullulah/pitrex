/* replay.h -- the picture of a slow program drawn again at the tube's pace.
 *
 * The exact emulator passes every access to the console's VIA in its own cycle (pace.h), so a
 * program that takes 31 ms for a picture (Fortress of Narzod) shows 32 of them a second, and they
 * flicker, as on the console with the cartridge in. Here such a program runs on an emulated VIA,
 * at its own speed, and its writes are RECORDED, with the cycles between them. The last whole
 * picture is played to the console 50 times a second in the time the emulation leaves: between two
 * instructions, whatever falls due is written.
 *
 * WHICH PROGRAMS. Every one starts straight to the console. One whose pictures (rp_recal, rp_timer:
 * where they end) are mostly slower than RP_SLOW_E has two recorded while it still draws, and goes on
 * recorded. A program at 50 gains nothing by it and would have its controller a picture later.
 * Straight for good (rp_lock): one that draws on and on with no end of a picture, one that asks for
 * the light pen's interrupt, and one that drives the 3D Imager's wheel: those live by the moment a thing is drawn in.
 *
 * WHAT IS CUT. A picture must fit in 20 ms, and more than a third of it is the program thinking.
 * A wait with the beam lit or a ramp running is whole. Any other is cut to what something of the
 * console's still needs: the integrators pulled to the centre (RP_ZERO_E), a sample-and-hold
 * charging (RP_SAMPLE_E), the shift register (RP_SHIFT_E), or just the next access (RP_NEXT_E).
 *
 * What is left of the 20 ms is then given back to the waits at the centre, the shortest first: the
 * deflection takes its time to come back from the edge, and Bedlam, which writes LEVEL at the bottom
 * right, centres for 1463 cycles and draws its ship there, had a curved line across the screen with
 * 66 (2026-12-19).
 *
 * WHAT IS LEFT OUT of a recording: T2 and the interrupt registers (emulated), and the sound
 * chip's strobes and the direction of port A. Sound, the controllers and the radios have their
 * turn between two pictures. */
#ifndef REPLAY_H
#define REPLAY_H

enum { RP_MAX = 12288, RP_PSG_MAX = 256 };
enum { RP_PERIOD_E = 30000,              /* 20 ms */
       RP_ZERO_E = 45,                   /* a Reset0Ref's zero is ~40 */
       RP_SAMPLE_E = 12,                 /* the BIOS's own are 6 to 13 */
       RP_NEXT_E = 4,                    /* the board does one access every 2 */
       RP_MARGIN_E = 300,                /* of the 20 ms, besides the time between two pictures */
       RP_SHIFT_E = 18,                  /* the shift register, a byte out */
       RP_GUARD_E = 4,                   /* a write this near is waited for: the longest instruction took 5 */
       RP_SLOW_E = 33000,                /* a picture slower than this (45 a second) is a slow one */
       RP_SLOW_ONES = 25,                /* so many more slow than not, and it is recorded */
       RP_NO_RECAL = 4,                  /* timer 2 started so many times and no Wait_Recal: not one that calls it */
       RP_LONGEST_E = 120000,            /* a picture is not 80 ms long: the program does not say where it ends */
       RP_AHEAD_E = 1000,                /* the emulation ahead of the clock, at most */
       RP_BEHIND_E = 60000 };            /* and behind: more is forgotten */
enum { R_ORB, R_ORA, R_DDRB, R_DDRA, R_T1CL, R_T1CH, R_T1LL, R_T1LH, R_T2CL, R_T2CH, R_SR, R_ACR, R_PCR, R_IFR, R_IER };
enum { MUX_OFF_BIT = 1, PSG_STROBES = 0x18, RAMP_OFF = 0x80, ZEROED = 0xCC };

struct rp_cmd { uint16_t gap; uint8_t reg, data; };       /* E cycles after the one before */
struct rp_pic { uint32_t n, e; uint8_t sh[3], orb, ddrb, t1ll, acr, pcr; struct rp_cmd c[RP_MAX]; };
static struct rp_pic rp_pics[3], *rp_rec = &rp_pics[0], *rp_ready = &rp_pics[1], *rp_play = &rp_pics[2];
static int rp_is_new;
static enum { RP_STRAIGHT, RP_RECORDED, RP_REPLAYED } rp_mode;   /* RP_RECORDED: both, the two pictures of the change */
static int rp_locked, rp_leave;
/* This program is not one for this: straight to the console, from the next instruction on. */
static void rp_lock(int why);

/* to be read afterwards */
struct rp_stat { uint32_t recorded, shown, shown_new, cmds, play_e, raw_e, writes, late, late_max, behind, locked, between_max; } rp_stat;

/* ── the recording ── */
enum { RP_CUTS = 1024, RP_SLICE = 16 };                   /* (a slice: well under RP_GUARD_E) */
static struct { uint32_t at, e; } rp_cut[RP_CUTS];        /* the waits at the centre made shorter */
static uint32_t rp_cuts;
static uint32_t rp_t, rp_last_t, rp_ramp_end, rp_sr_t, rp_pic_t, rp_zeroed_e;
static uint8_t  rp_sh[3], rp_orb = 0x81, rp_ddrb = 0x9F, rp_acr = 0x98, rp_pcr = ZEROED, rp_sr, rp_t1ll, rp_ora;

static int rp_lit(uint32_t t) { return (rp_acr & 0x1C) == 0x18 ? (rp_sr & 1) || t - rp_sr_t < RP_SHIFT_E : (rp_pcr & 0xE0) == 0xE0; }
static uint32_t rp_left(uint32_t until) { return (int32_t)(until - rp_last_t) > 0 ? until - rp_last_t : 0; }   /* from the last write */
static void rp_put(uint8_t reg, uint8_t data, uint32_t t)
{
	uint32_t gap = t - rp_last_t;
	const int ramping = !(rp_acr & 0x80) && !(rp_orb & RAMP_OFF);
	if (!rp_lit(t) && !ramping) {
		const uint32_t ramp = rp_left(rp_ramp_end), shift = rp_left(rp_sr_t + RP_SHIFT_E);
		const int sampling = !(rp_orb & MUX_OFF_BIT) && (rp_orb & 6) != 6, zero = (rp_pcr & 0x0E) == 0x0C;
		uint32_t keep = ramp + (sampling ? RP_SAMPLE_E : RP_NEXT_E);
		if (shift > keep) keep = shift;
		/* the last write before the zero is let go waits for what is left of it */
		if (zero && reg == R_PCR && rp_zeroed_e + keep < RP_ZERO_E) keep = RP_ZERO_E - rp_zeroed_e;
		if (gap > keep) {
			if (zero && rp_cuts < RP_CUTS) { rp_cut[rp_cuts].at = rp_rec->n; rp_cut[rp_cuts++].e = gap - keep; }
			gap = keep;
		}
		rp_zeroed_e = zero ? rp_zeroed_e + gap : 0;
	} else rp_zeroed_e = 0;
	rp_last_t = t;
	if (rp_rec->n >= RP_MAX - 2) { rp_lock(1); return; }
	if (rp_rec->e > RP_LONGEST_E) { rp_lock(2); return; }
	rp_rec->e += gap;
	rp_rec->c[rp_rec->n++] = (struct rp_cmd){ (uint16_t)(gap > 65535 ? 65535 : gap), reg, data };
}
static void rp_write(unsigned reg, uint8_t data, uint32_t t)
{
	switch (reg &= 15) {
	case R_T2CL: case R_T2CH: case R_IFR: case R_IER: case R_DDRA: return;
	case R_ORB:  data &= (uint8_t)~PSG_STROBES; if (data == rp_orb) return; break;
	case R_DDRB: if (data == rp_ddrb) return; break;
	case R_ACR:  if (data == rp_acr) return; break;
	case R_PCR:  if (data == rp_pcr) return; break;
	case 15:     reg = R_ORA; /* fall through */
	case R_ORA:  if (data == rp_ora) return; break;
	}
	rp_put((uint8_t)reg, data, t);
	switch (reg) {
	case R_ORB:  rp_orb = data; break;
	case R_ORA:  rp_ora = data; break;
	case R_DDRB: rp_ddrb = data; break;
	case R_ACR:  rp_acr = data; break;
	case R_PCR:  rp_pcr = data; break;
	case R_SR:   rp_sr = data; rp_sr_t = t; break;
	case R_T1CL: case R_T1LL: rp_t1ll = data; break;
	case R_T1CH: if (rp_acr & 0x80) rp_ramp_end = t + (data << 8 | rp_t1ll) + 2; break;
	}
	if (!(rp_orb & MUX_OFF_BIT) && (rp_orb >> 1 & 3) < 3) rp_sh[rp_orb >> 1 & 3] = rp_ora;
}
/* A picture starts with what the one before leaves in the VIA and in the three sample-and-holds. */
static void rp_begin(void)
{
	struct rp_pic *p = rp_rec;
	p->n = p->e = 0;
	for (int i = 0; i < 3; i++) p->sh[i] = rp_sh[i];
	p->orb = rp_orb; p->ddrb = rp_ddrb; p->t1ll = rp_t1ll; p->acr = rp_acr; p->pcr = rp_pcr;
	rp_sr = 0; rp_ora = p->sh[0]; rp_last_t = rp_pic_t = rp_t;
}
static uint32_t rp_between_e = 1000;                      /* measured: 0.6 ms, and 3 more with the sound over Bluetooth */
/* The time left, back to the waits at the centre: each up to its own, and as much for one as for another. */
static void rp_service(void);                             /* (the picture being played goes on meanwhile) */
static void rp_give_back(struct rp_pic *p)
{
	const int32_t spare = RP_PERIOD_E - RP_MARGIN_E - (int32_t)rp_between_e - (int32_t)p->e;
	uint32_t most = 0;
	for (uint32_t step = 1 << 14; step && spare > 0; step >>= 1) {
		uint32_t sum = 0;
		rp_service();
		for (uint32_t i = 0; i < rp_cuts; i++) {
			sum += rp_cut[i].e < most + step ? rp_cut[i].e : most + step;
			if (i % RP_SLICE == RP_SLICE - 1) rp_service();
		}
		if (sum <= (uint32_t)spare) most += step;
	}
	rp_service();
	for (uint32_t i = 0; i < rp_cuts; i++) {
		const uint32_t e = rp_cut[i].e < most ? rp_cut[i].e : most;
		p->c[rp_cut[i].at].gap += (uint16_t)e; p->e += e;
		if (i % RP_SLICE == RP_SLICE - 1) rp_service();
	}
	rp_cuts = 0;
	rp_service();
}
/* The picture is whole: on to the next. */
static void rp_picture(void)
{
	struct rp_pic *p = rp_rec;
	const uint32_t ramp = rp_left(rp_ramp_end);
	p->c[p->n++] = (struct rp_cmd){ (uint16_t)(ramp + RP_SHIFT_E), R_SR, 0 };
	p->c[p->n++] = (struct rp_cmd){ RP_SHIFT_E, R_PCR, ZEROED };
	rp_give_back(p);
	rp_stat.recorded++; rp_stat.cmds = p->n; rp_stat.play_e = p->e; rp_stat.raw_e = rp_t - rp_pic_t;
	rp_rec = rp_ready; rp_ready = p; rp_is_new = 1;
	rp_begin();
}

/* ── what the program reads ── */
enum { RP_ASKED = 10 };                                   /* a stick's axis asked about is read in this many pictures more */
static uint8_t rp_asked[4];
static uint8_t rp_held = 0xFF;                            /* the buttons, 0: down */
static uint8_t rp_read(unsigned reg)
{
	switch (reg &= 15) {
	case R_ORB:  rp_asked[VIA.orb >> 1 & 3] = RP_ASKED; return via_read8_port_b();
	case R_ORA: case 15: return via_read8_port_a();
	case R_DDRB: return VIA.ddrb;
	case R_DDRA: return VIA.ddra;
	case R_T1CL: VIA.ifr &= 0xBF; int_update(); return (uint8_t)VIA.t1c;
	case R_T1CH: return (uint8_t)(VIA.t1c >> 8);
	case R_T1LL: return VIA.t1ll;
	case R_T1LH: return VIA.t1lh;
	case R_T2CL: VIA.ifr &= 0xDF; int_update(); return (uint8_t)VIA.t2c;
	case R_T2CH: return (uint8_t)(VIA.t2c >> 8);
	case R_SR:   return VIA.sr;
	case R_ACR:  return VIA.acr;
	case R_PCR:  return VIA.pcr;
	case R_IFR: {
		/* The access is the instruction's last cycle and the timers are stepped after it, so one that
		 * ends meanwhile is seen here, as on the console. Bedlam waits for timer 2 with its interrupt
		 * on, which starts it again: told only afterwards, its second game waited for ever. */
		enum { READ_E = 4 };                      /* BITA direct */
		const uint8_t t2 = VIA.t2on && VIA.t2int && !(VIA.acr & 0x20) && VIA.t2c < READ_E ? 0x20 : 0;
		return (uint8_t)((VIA.ifr & ~4) | t2 | (rp_t - rp_sr_t >= RP_SHIFT_E ? 4 : 0));
	}
	default:     return (uint8_t)(VIA.ier | 0x80);
	}
}

/* ── the sound, kept for the next turn ── */
static struct { uint8_t reg, value; } rp_psg[RP_PSG_MAX];
static uint32_t rp_psg_n;
static void rp_sound(uint8_t reg, uint8_t value)
{
	if (rp_psg_n < RP_PSG_MAX) { rp_psg[rp_psg_n].reg = reg; rp_psg[rp_psg_n++].value = value; }
}

/* ── the playing ── */
static uint32_t rp_i, rp_ref, rp_next, rp_due;
static void rp_out(uint8_t reg, uint8_t data) { vectrexwrite(0xD000 | reg, data); rp_ref = pace_now(); }
static void rp_wait(uint32_t cycles) { while (pace_now() - rp_ref < cycles * pace.e) ; }

/* A stick's axis: the mux lets it in, and is closed to compare (as the BIOS's Joy_Analog has it). */
static uint8_t rp_axis(uint8_t channel)
{
	enum { CHARGE_E = 60, SETTLE_E = 8, COMPARE = 0x20 };
	const uint8_t orb = (uint8_t)(RAMP_OFF | MUX_OFF_BIT | channel << 1);
	uint8_t at = 0;
	rp_out(R_ORB, orb); rp_out(R_ORA, 0); rp_out(R_ORB, orb & ~MUX_OFF_BIT); rp_wait(CHARGE_E); rp_out(R_ORB, orb);
	for (uint8_t bit = 0x80; bit; bit >>= 1) {
		rp_out(R_ORA, (uint8_t)((at | bit) ^ 0x80)); rp_wait(SETTLE_E);
		if (vectrexread(0xD000) & COMPARE) at |= bit;
	}
	return at;
}
static void rp_sticks(void)
{
	uint16_t *const at[4] = { &DAC.jch0, &DAC.jch1, &DAC.jch2, &DAC.jch3 };
	for (uint8_t ch = 0; ch < 4; ch++) if (rp_asked[ch]) { rp_asked[ch]--; *at[ch] = rp_axis(ch); }
}
static void rp_flush_sound(void)
{
	for (uint32_t i = 0; i < rp_psg_n; i++) v_writePSG(rp_psg[i].reg, rp_psg[i].value);
	rp_psg_n = 0;
}
static void rp_holds(const uint8_t *sh)
{
	enum { SAMPLE_E = 20 };
	for (int ch = 2; ch >= 0; ch--) {
		const uint8_t orb = (uint8_t)(RAMP_OFF | MUX_OFF_BIT | ch << 1);
		rp_out(R_ORB, orb); rp_out(R_ORA, sh[ch]); rp_out(R_ORB, orb & ~MUX_OFF_BIT); rp_wait(SAMPLE_E); rp_out(R_ORB, orb);
	}
}
/* Between two pictures: the beam is dark and held at the centre. */
static void rp_between(void)
{
	enum { ZERO_E = 60 };
	const uint32_t from = pace_now();
	rp_sticks();
	rp_held = (uint8_t)~v_directReadButtons();
	rp_flush_sound();
	radios_idle(0);
	if (rp_is_new) { struct rp_pic *p = rp_play; rp_play = rp_ready; rp_ready = p; rp_is_new = 0; rp_stat.shown_new++; }
	const struct rp_pic *p = rp_play;
	rp_i = 0;
	if (p->n) {
		rp_out(R_DDRA, 0xFF); rp_out(R_DDRB, p->ddrb); rp_out(R_ACR, p->acr); rp_out(R_SR, 0); rp_out(R_PCR, ZEROED);
		rp_wait(ZERO_E);
		rp_holds(p->sh);
		rp_out(R_ORB, p->orb); rp_out(R_T1LL, p->t1ll); rp_out(R_PCR, p->pcr);
		rp_stat.shown++;
	}
	const uint32_t now = pace_now();
	rp_ref = now;
	rp_next += pace_cycles(RP_PERIOD_E);
	if ((int32_t)(now - rp_next) > 0) rp_next = now;      /* (a picture longer than 20 ms: the next at once) */
	const uint32_t took = (now - from) / pace.e;
	enum { FORGET = 64 };
	rp_between_e = took > rp_between_e ? took : rp_between_e - (rp_between_e - took + FORGET - 1) / FORGET;
	if (now - from > rp_stat.between_max) rp_stat.between_max = now - from;
}
/* Whatever falls due before an instruction more could be emulated. */
static void rp_service(void)
{
	if (rp_mode != RP_REPLAYED) return;
	const uint32_t early = pace.write_min + pace.e / 2;
	for (;;) {
		const struct rp_cmd *c = &rp_play->c[rp_i];
		const int there = rp_i < rp_play->n;
		const uint32_t at = there ? rp_ref + pace_cycles(c->gap) - early : rp_next;
		int32_t left = (int32_t)(at - pace_now());
		if (left > (int32_t)(RP_GUARD_E * pace.e)) return;
		if (!there) { rp_between(); continue; }
		if (pace_cycles(c->gap) > early && left < -(int32_t)pace.e / 2) { rp_stat.late++; if ((uint32_t)-left > rp_stat.late_max) rp_stat.late_max = (uint32_t)-left; }
		while (left > 0) left = (int32_t)(at - pace_now());
		rp_out(c->reg, c->data);
		rp_stat.writes++; rp_i++;
	}
}
/* ── one way and the other ── */
static void rp_lock(int why)
{
	if (rp_locked) return;
	rp_locked = rp_stat.locked = why;
	if (rp_mode == RP_REPLAYED) rp_leave = 1; else rp_mode = RP_STRAIGHT;
}
/* The console's VIA takes the emulated one's place, timers included: the program may be waiting for them. */
static void rp_to_straight(void)
{
	rp_leave = 0;
	rp_out(R_SR, 0); rp_out(R_PCR, ZEROED); rp_out(R_DDRA, 0xFF);
	rp_flush_sound();
	rp_out(R_DDRB, VIA.ddrb); rp_out(R_ACR, VIA.acr);
	rp_holds(rp_sh);
	rp_out(R_ORA, VIA.ora); rp_out(R_ORB, VIA.orb); rp_out(R_DDRA, VIA.ddra);
	rp_out(R_IER, 0x7F); rp_out(R_IER, 0x80 | VIA.ier);
	const uint32_t t2 = VIA.t2int ? VIA.t2c & 0xFFFF : 1, t1 = VIA.t1int ? VIA.t1c & 0xFFFF : 1;
	if (VIA.t2on) { rp_out(R_T2CL, (uint8_t)t2); rp_out(R_T2CH, (uint8_t)(t2 >> 8)); }
	rp_out(R_T1CL, (uint8_t)t1); rp_out(R_T1CH, (uint8_t)(t1 >> 8));
	rp_out(R_T1LL, VIA.t1ll);
	rp_out(R_PCR, VIA.pcr); rp_out(R_SR, VIA.sr);
	rp_mode = RP_STRAIGHT;
	pace_due = pace_now();
}
/* The program's picture is over. */
static void rp_frame(void)
{
	static uint32_t from;
	static int slow, recorded;
	const int is_slow = rp_t - from > RP_SLOW_E;
	from = rp_t;
	if (rp_locked) return;
	if (VIA.ier & 2) { rp_lock(3); return; }
	if (rp_mode == RP_STRAIGHT) {
		slow = is_slow ? slow + 1 : slow > 0 ? slow - 1 : 0;
		if (slow < RP_SLOW_ONES) return;
		/* from here on recorded, with what the VIA and the holds have now */
		rp_orb = VIA.orb & (uint8_t)~PSG_STROBES; rp_ora = VIA.ora; rp_ddrb = VIA.ddrb;
		rp_acr = VIA.acr; rp_pcr = VIA.pcr; rp_t1ll = VIA.t1ll; rp_sr = 0;
		rp_sh[0] = DAC.ysh ^ 0x80; rp_sh[1] = DAC.rsh ^ 0x80; rp_sh[2] = DAC.zsh;
		rp_last_t = rp_pic_t = rp_ramp_end = rp_sr_t = rp_t;
		rp_cuts = recorded = 0;
		rp_begin();
		rp_mode = RP_RECORDED;
		return;
	}
	rp_picture();
	if (rp_mode == RP_RECORDED && ++recorded == 2) {
		rp_due = rp_next = rp_ref = pace_now();
		rp_i = 0; rp_play->n = 0;
		rp_mode = RP_REPLAYED;
	}
}
/* Where a picture ends: the BIOS's Wait_Recal. A program with a frame of its own (Polar Rescue, Tour
 * de France, Spinball) never goes there, and it is where it starts timer 2 again. */
static int rp_timers;                                     /* started since Wait_Recal was last seen */
static void rp_recal(void) { rp_timers = 0; rp_frame(); }
static void rp_timer(void) { if (rp_timers < RP_NO_RECAL) rp_timers++; else rp_frame(); }
/* An instruction has been emulated, and its writes recorded. */
static void rp_step(uint32_t cycles)
{
	if (rp_leave) { rp_to_straight(); return; }
	static uint32_t part;
	part += cycles * pace.e_q8;
	rp_due += part >> 8;
	part &= 0xFF;
	for (;;) {
		rp_service();
		const int32_t ahead = (int32_t)(rp_due - pace_now());
		if (ahead < -(int32_t)(RP_BEHIND_E * pace.e)) { rp_stat.behind++; rp_due = pace_now(); }
		if (ahead <= (int32_t)(RP_AHEAD_E * pace.e)) return;
	}
}
#endif
