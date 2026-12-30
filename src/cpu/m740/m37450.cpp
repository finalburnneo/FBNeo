// FinalBurn Neo Mitsubishi M37450 (M740 family) microcontroller core
// Based on the MAME m740 / m3745x cores
// license:BSD-3-Clause
// copyright-holders:Olivier Galibert, R. Belmont

// A 6502 with bit instructions, a memory to memory mode for the arithmetic and logic
// instructions (T flag) and on-board peripherals.  Only the peripherals Namco's C68 uses are
// here: i/o ports, a/d converter and the interrupt control registers.

#include "burnint.h"
#include <stddef.h>
#include "m37450.h"

#define F_C	0x01
#define F_Z	0x02
#define F_I	0x04
#define F_D	0x08
#define F_B	0x10
#define F_T	0x20
#define F_V	0x40
#define F_N	0x80

// interrupt request / control register bits
#define IRQ1_INT1	0x04
#define IRQ1_INT2	0x08
#define IRQ1_INT3	0x10
#define IRQ2_ADC	0x20

#define ADCTRL_COMPLETE	0x08
#define ADC_CYCLES		50

struct m37450_state
{
	// start of scanned area
	UINT16 pc;
	UINT8 a, x, y, s, p;
	UINT8 waiting;		// stopped by WIT / STP until an interrupt
	UINT8 ram[0x200];
	UINT8 ports[4];
	UINT8 ddrs[4];
	UINT8 intreq[2];
	UINT8 intctrl[2];
	UINT8 adctrl;
	INT32 adc_timer;
	INT32 reset_line;
	INT32 icount;
	INT32 segment;
	INT32 total_cycles;
	// end of scanned area
	UINT8 scan_end;

	UINT8 *rom[0x100];
	UINT8 (*read)(UINT16);
	void (*write)(UINT16, UINT8);
	UINT8 (*port_read)(INT32);
	void (*port_write)(INT32, UINT8);
	UINT8 (*analog_read)(INT32);
};

static m37450_state m;

static const UINT8 cycle_table[256] = {
	7,6,7,4,3,3,5,5, 3,2,2,2,4,4,6,5,
	2,5,2,4,4,4,6,5, 2,5,2,2,5,5,7,5,
	6,6,5,4,3,3,5,5, 4,2,2,2,4,4,6,5,
	2,5,2,4,4,4,6,5, 2,5,2,2,4,5,7,5,
	6,6,2,4,5,3,5,5, 3,2,2,2,3,4,6,5,
	2,5,2,4,4,4,6,5, 2,5,2,2,5,5,7,5,
	6,6,2,4,3,3,5,5, 4,2,2,2,5,4,6,5,
	2,5,2,4,4,4,6,5, 2,5,2,2,5,5,7,5,
	2,7,8,4,4,4,4,5, 2,2,2,2,5,5,5,5,
	2,7,2,4,5,5,5,5, 2,6,2,2,5,6,5,5,
	2,6,2,4,3,3,3,5, 2,2,2,2,4,4,4,5,
	2,5,4,4,4,4,4,5, 2,5,2,2,5,5,5,5,
	2,6,2,4,3,3,5,5, 2,2,2,2,4,4,6,5,
	2,5,2,4,4,4,6,5, 2,5,2,2,5,5,7,5,
	2,6,2,4,3,3,5,5, 2,2,2,2,4,4,6,5,
	2,5,2,4,4,4,6,5, 2,5,2,2,5,5,7,5
};

static UINT8 port_in(INT32 n)
{
	UINT8 in = (m.port_read) ? m.port_read(3 + n) : 0xff;

	return (in & ~m.ddrs[n]) | (m.ports[n] & m.ddrs[n]);
}

static void port_out(INT32 n)
{
	if (m.port_write) m.port_write(3 + n, m.ports[n] & m.ddrs[n]);
}

static UINT8 internal_read(UINT16 a)
{
	switch (a)
	{
		case 0xd6: return port_in(0);
		case 0xd7: return m.ddrs[0];
		case 0xd8: return port_in(1);
		case 0xd9: return 0xff;
		case 0xda: return port_in(2);
		case 0xdb: return m.ddrs[2];
		case 0xdc: return port_in(3);
		case 0xdd: return m.ddrs[3];

		case 0xe2:
			m.intreq[1] &= ~IRQ2_ADC;
			return (m.analog_read) ? m.analog_read(m.adctrl & 7) : 0xff;

		case 0xe3: return m.adctrl;

		case 0xfc: return m.intreq[0];
		case 0xfd: return m.intreq[1];
		case 0xfe: return m.intctrl[0];
		case 0xff: return m.intctrl[1];
	}

	return m.ram[a];
}

static void internal_write(UINT16 a, UINT8 d)
{
	switch (a)
	{
		case 0xd6: m.ports[0] = d; port_out(0); return;
		case 0xd7: m.ddrs[0] = d; port_out(0); return;
		case 0xd8: m.ports[1] = d; port_out(1); return;
		case 0xda: m.ports[2] = d; port_out(2); return;
		case 0xdb: m.ddrs[2] = d; port_out(2); return;
		case 0xdc: m.ports[3] = d; port_out(3); return;
		case 0xdd: m.ddrs[3] = d; port_out(3); return;

		case 0xe3:
			m.adctrl = d;
			if (~d & ADCTRL_COMPLETE) m.adc_timer = ADC_CYCLES;
			return;

		case 0xfc: m.intreq[0] = d; return;
		case 0xfd: m.intreq[1] = d; return;
		case 0xfe: m.intctrl[0] = d; return;
		case 0xff: m.intctrl[1] = d; return;
	}

	m.ram[a] = d;
}

static inline UINT8 rd(UINT16 a)
{
	if (a < 0x200) {
		if (a < 0xc0 || a >= 0x100) return m.ram[a];
		return internal_read(a);
	}
	if (m.rom[a >> 8]) return m.rom[a >> 8][a & 0xff];
	return (m.read) ? m.read(a) : 0xff;
}

static inline void wr(UINT16 a, UINT8 d)
{
	if (a < 0x200) {
		if (a < 0xc0 || a >= 0x100) { m.ram[a] = d; return; }
		internal_write(a, d);
		return;
	}
	if (m.write) m.write(a, d);
}

static inline UINT8 fetch() { return rd(m.pc++); }
static inline UINT16 fetch16() { UINT16 l = fetch(); return l | (fetch() << 8); }
static inline UINT16 rd16(UINT16 a) { return rd(a) | (rd(a + 1) << 8); }
static inline UINT16 rd16zp(UINT8 a) { return rd(a) | (rd((UINT8)(a + 1)) << 8); }
static inline void push(UINT8 d) { m.ram[0x100 | m.s--] = d; }
static inline UINT8 pull() { return m.ram[0x100 | ++m.s]; }

static inline UINT8 setnz(UINT8 v)
{
	m.p = (m.p & ~(F_N | F_Z)) | (v & F_N) | (v ? 0 : F_Z);
	return v;
}

// effective addresses of the group 1 (and most of the group 2) modes
static inline UINT16 ea_zp() { return fetch(); }
static inline UINT16 ea_zpx() { return (UINT8)(fetch() + m.x); }
static inline UINT16 ea_zpy() { return (UINT8)(fetch() + m.y); }
static inline UINT16 ea_abs() { return fetch16(); }
static inline UINT16 ea_abx() { return fetch16() + m.x; }
static inline UINT16 ea_aby() { return fetch16() + m.y; }
static inline UINT16 ea_idx() { return rd16zp(fetch() + m.x); }
static inline UINT16 ea_idy() { return rd16zp(fetch()) + m.y; }

static UINT8 do_adc(UINT8 r, UINT8 v)
{
	INT32 c = (m.p & F_C) ? 1 : 0;
	INT32 sum = r + v + c;

	m.p &= ~(F_N | F_V | F_Z | F_C);

	if (m.p & F_D) {
		INT32 al = (r & 15) + (v & 15) + c;
		if (al > 9) al += 6;
		INT32 ah = (r >> 4) + (v >> 4) + (al > 15);
		if ((sum & 0xff) == 0) m.p |= F_Z;
		else if (ah & 8) m.p |= F_N;
		if (~(r ^ v) & (r ^ (ah << 4)) & 0x80) m.p |= F_V;
		if (ah > 9) ah += 6;
		if (ah > 15) m.p |= F_C;
		return (ah << 4) | (al & 15);
	}

	if ((sum & 0xff) == 0) m.p |= F_Z;
	if (sum & 0x80) m.p |= F_N;
	if (~(r ^ v) & (r ^ sum) & 0x80) m.p |= F_V;
	if (sum & 0x100) m.p |= F_C;

	return sum;
}

static UINT8 do_sbc(UINT8 r, UINT8 v)
{
	INT32 c = (m.p & F_C) ? 0 : 1;
	INT32 diff = r - v - c;

	m.p &= ~(F_N | F_V | F_Z | F_C);

	if ((diff & 0xff) == 0) m.p |= F_Z;
	if (diff & 0x80) m.p |= F_N;
	if ((r ^ v) & (r ^ diff) & 0x80) m.p |= F_V;
	if (diff >= 0) m.p |= F_C;

	if (m.p & F_D) {
		INT32 al = (r & 15) - (v & 15) - c;
		INT32 ah = (r >> 4) - (v >> 4) - (al < 0);
		if (al < 0) al -= 6;
		if (ah < 0) ah -= 6;
		return (ah << 4) | (al & 15);
	}

	return diff;
}

static inline void do_cmp(UINT8 r, UINT8 v)
{
	m.p &= ~F_C;
	if (r >= v) m.p |= F_C;
	setnz(r - v);
}

// group 1: with the T flag set the accumulator is replaced with the zero page byte at X
static inline void alu(UINT8 op, UINT8 v)
{
	const INT32 t = m.p & F_T;
	UINT8 r = (t && op != 5) ? rd(m.x) : m.a;

	switch (op)
	{
		case 0: r = setnz(r | v); break;
		case 1: r = setnz(r & v); break;
		case 2: r = setnz(r ^ v); break;
		case 3: r = do_adc(r, v); break;
		case 5: r = setnz(v); break;
		case 6: do_cmp(r, v); if (t) m.icount -= 1; return;
		case 7: r = do_sbc(r, v); break;
	}

	if (t) {
		wr(m.x, r);
		m.icount -= (op == 5) ? 2 : 3;
	} else {
		m.a = r;
	}
}

static inline UINT8 shift(UINT8 op, UINT8 v)
{
	const UINT8 c = m.p & F_C;

	m.p &= ~F_C;

	switch (op)
	{
		case 0: m.p |= v >> 7; v <<= 1; break;				// asl
		case 1: m.p |= v >> 7; v = (v << 1) | c; break;		// rol
		case 2: m.p |= v & 1; v >>= 1; break;				// lsr
		case 3: m.p |= v & 1; v = (v >> 1) | (c << 7); break;	// ror
	}

	return setnz(v);
}

static inline void branch(INT32 cond)
{
	const INT8 d = (INT8)fetch();

	if (cond) {
		m.pc += d;
		m.icount -= 2;
	}
}

static inline void do_bit(UINT8 v)
{
	m.p = (m.p & ~(F_N | F_V | F_Z)) | (v & (F_N | F_V)) | ((v & m.a) ? 0 : F_Z);
}

static inline INT32 irq_pending()
{
	return (m.intreq[0] & m.intctrl[0] & (IRQ1_INT1 | IRQ1_INT2 | IRQ1_INT3)) || (m.intreq[1] & m.intctrl[1] & IRQ2_ADC);
}

static void take_irq()
{
	const UINT8 r1 = m.intreq[0] & m.intctrl[0];
	UINT16 vector = 0xffe2;	// a/d converter

	if (r1 & IRQ1_INT1) vector = 0xfff8;
	else if (r1 & IRQ1_INT2) vector = 0xfff6;
	else if (r1 & IRQ1_INT3) vector = 0xfff4;

	push(m.pc >> 8);
	push(m.pc);
	push(m.p & ~F_B);
	m.p |= F_I;
	m.pc = rd16(vector);
	m.icount -= 7;
}

static void execute_one()
{
	const UINT8 op = fetch();
	UINT16 ea;

	m.icount -= cycle_table[op];

	// bit test and branch, bit set / clear
	if ((op & 0x03) == 0x03) {
		const UINT8 bit = 1 << (op >> 5);

		switch (op & 0x1f)
		{
			case 0x03: branch(m.a & bit); return;		// bbs a
			case 0x13: branch(~m.a & bit); return;		// bbc a
			case 0x07: { UINT8 v = rd(fetch()); branch(v & bit); return; }	// bbs zp
			case 0x17: { UINT8 v = rd(fetch()); branch(~v & bit); return; }	// bbc zp
			case 0x0b: m.a |= bit; return;				// seb a
			case 0x1b: m.a &= ~bit; return;				// clb a
			case 0x0f: ea = fetch(); wr(ea, rd(ea) | bit); return;		// seb zp
			case 0x1f: ea = fetch(); wr(ea, rd(ea) & ~bit); return;		// clb zp
		}
	}

	// ora, and, eor, adc, sta, lda, cmp, sbc
	if ((op & 0x03) == 0x01) {
		const UINT8 fn = op >> 5;

		if (op == 0x89) { fetch(); return; }

		if ((op & 0x1f) == 0x09) {
			alu(fn, fetch());
			return;
		}

		switch (op & 0x1c)
		{
			case 0x00: ea = ea_idx(); break;
			case 0x04: ea = ea_zp(); break;
			case 0x0c: ea = ea_abs(); break;
			case 0x10: ea = ea_idy(); break;
			case 0x14: ea = ea_zpx(); break;
			case 0x18: ea = ea_aby(); break;
			default:   ea = ea_abx(); break;
		}

		if (fn == 4) wr(ea, m.a);
		else alu(fn, rd(ea));
		return;
	}

	switch (op)
	{
		case 0x00: // brk
			m.pc++;
			push(m.pc >> 8);
			push(m.pc);
			push(m.p | F_B);
			m.p |= F_I;
			m.pc = rd16(0xffe0);
		return;

		case 0x02: { // jsr (zp)
			UINT8 z = fetch();
			m.pc--;
			push(m.pc >> 8);
			push(m.pc);
			m.pc = rd16zp(z);
			return;
		}

		case 0x22: { // jsr \special page
			UINT8 z = fetch();
			m.pc--;
			push(m.pc >> 8);
			push(m.pc);
			m.pc = 0xff00 | z;
			return;
		}

		case 0x20: // jsr abs
			ea = fetch16();
			m.pc--;
			push(m.pc >> 8);
			push(m.pc);
			m.pc = ea;
		return;

		case 0x40: // rti
			m.p = pull() | F_B;
			m.pc = pull();
			m.pc |= pull() << 8;
		return;

		case 0x60: // rts
			m.pc = pull();
			m.pc |= pull() << 8;
			m.pc++;
		return;

		case 0x4c: m.pc = fetch16(); return;
		case 0x6c: { ea = fetch16(); UINT16 l = rd(ea); m.pc = l | (rd((ea & 0xff00) | ((ea + 1) & 0xff)) << 8); return; }
		case 0xb2: m.pc = rd16zp(fetch()); return;

		case 0x10: branch(~m.p & F_N); return;
		case 0x30: branch(m.p & F_N); return;
		case 0x50: branch(~m.p & F_V); return;
		case 0x70: branch(m.p & F_V); return;
		case 0x80: branch(1); return;
		case 0x90: branch(~m.p & F_C); return;
		case 0xb0: branch(m.p & F_C); return;
		case 0xd0: branch(~m.p & F_Z); return;
		case 0xf0: branch(m.p & F_Z); return;

		case 0x08: push(m.p | F_B); return;
		case 0x28: m.p = pull() | F_B; return;
		case 0x48: push(m.a); return;
		case 0x68: m.a = setnz(pull()); return;

		case 0x18: m.p &= ~F_C; return;
		case 0x38: m.p |= F_C; return;
		case 0x58: m.p &= ~F_I; return;
		case 0x78: m.p |= F_I; return;
		case 0xb8: m.p &= ~F_V; return;
		case 0xd8: m.p &= ~F_D; return;
		case 0xf8: m.p |= F_D; return;
		case 0x12: m.p &= ~F_T; return;
		case 0x32: m.p |= F_T; return;

		case 0x88: m.y = setnz(m.y - 1); return;
		case 0xc8: m.y = setnz(m.y + 1); return;
		case 0xca: m.x = setnz(m.x - 1); return;
		case 0xe8: m.x = setnz(m.x + 1); return;
		case 0x1a: m.a = setnz(m.a - 1); return;
		case 0x3a: m.a = setnz(m.a + 1); return;
		case 0x8a: m.a = setnz(m.x); return;
		case 0x98: m.a = setnz(m.y); return;
		case 0xa8: m.y = setnz(m.a); return;
		case 0xaa: m.x = setnz(m.a); return;
		case 0xba: m.x = setnz(m.s); return;
		case 0x9a: m.s = m.x; return;

		case 0x24: do_bit(rd(ea_zp())); return;
		case 0x2c: do_bit(rd(ea_abs())); return;
		case 0x64: setnz(rd(ea_zp())); return;	// tst
		case 0x44: ea = ea_zp(); wr(ea, setnz(rd(ea) ^ 0xff)); return;	// com
		case 0x82: { ea = ea_zp(); UINT8 v = rd(ea); wr(ea, (v << 4) | (v >> 4)); return; }	// rrf
		case 0x3c: { UINT8 v = fetch(); wr(fetch(), v); return; }	// ldm

		case 0xa0: m.y = setnz(fetch()); return;
		case 0xa4: m.y = setnz(rd(ea_zp())); return;
		case 0xac: m.y = setnz(rd(ea_abs())); return;
		case 0xb4: m.y = setnz(rd(ea_zpx())); return;
		case 0xbc: m.y = setnz(rd(ea_abx())); return;
		case 0xa2: m.x = setnz(fetch()); return;
		case 0xa6: m.x = setnz(rd(ea_zp())); return;
		case 0xae: m.x = setnz(rd(ea_abs())); return;
		case 0xb6: m.x = setnz(rd(ea_zpy())); return;
		case 0xbe: m.x = setnz(rd(ea_aby())); return;
		case 0x84: wr(ea_zp(), m.y); return;
		case 0x8c: wr(ea_abs(), m.y); return;
		case 0x94: wr(ea_zpx(), m.y); return;
		case 0x86: wr(ea_zp(), m.x); return;
		case 0x8e: wr(ea_abs(), m.x); return;
		case 0x96: wr(ea_zpy(), m.x); return;

		case 0xc0: do_cmp(m.y, fetch()); return;
		case 0xc4: do_cmp(m.y, rd(ea_zp())); return;
		case 0xcc: do_cmp(m.y, rd(ea_abs())); return;
		case 0xe0: do_cmp(m.x, fetch()); return;
		case 0xe4: do_cmp(m.x, rd(ea_zp())); return;
		case 0xec: do_cmp(m.x, rd(ea_abs())); return;

		case 0x0a: case 0x2a: case 0x4a: case 0x6a: m.a = shift(op >> 5, m.a); return;
		case 0x06: case 0x26: case 0x46: case 0x66: ea = ea_zp(); wr(ea, shift(op >> 5, rd(ea))); return;
		case 0x16: case 0x36: case 0x56: case 0x76: ea = ea_zpx(); wr(ea, shift(op >> 5, rd(ea))); return;
		case 0x0e: case 0x2e: case 0x4e: case 0x6e: ea = ea_abs(); wr(ea, shift(op >> 5, rd(ea))); return;
		case 0x1e: case 0x3e: case 0x5e: case 0x7e: ea = ea_abx(); wr(ea, shift(op >> 5, rd(ea))); return;

		case 0xc6: ea = ea_zp(); wr(ea, setnz(rd(ea) - 1)); return;
		case 0xd6: ea = ea_zpx(); wr(ea, setnz(rd(ea) - 1)); return;
		case 0xce: ea = ea_abs(); wr(ea, setnz(rd(ea) - 1)); return;
		case 0xde: ea = ea_abx(); wr(ea, setnz(rd(ea) - 1)); return;
		case 0xe6: ea = ea_zp(); wr(ea, setnz(rd(ea) + 1)); return;
		case 0xf6: ea = ea_zpx(); wr(ea, setnz(rd(ea) + 1)); return;
		case 0xee: ea = ea_abs(); wr(ea, setnz(rd(ea) + 1)); return;
		case 0xfe: ea = ea_abx(); wr(ea, setnz(rd(ea) + 1)); return;

		case 0x42: // stp
		case 0xc2: // wit
			m.waiting = 1;
		return;

		case 0x04: case 0x14: case 0x34: case 0x54: case 0x74: case 0xd4: case 0xf4: case 0xe2:
			fetch();
		return;

		case 0x0c: case 0x1c: case 0x5c: case 0x7c: case 0x9c: case 0x9e: case 0xdc: case 0xfc:
			fetch16();
		return;

		case 0xea:
		return;

		default:
			bprintf(0, _T("m37450: illegal opcode %2.2x at %4.4x\n"), op, m.pc - 1);
		return;
	}
}

INT32 m37450Run(INT32 nCycles)
{
	if (m.reset_line) return m37450Idle(nCycles);

	m.icount = m.segment = nCycles;

	while (m.icount > 0)
	{
		const INT32 before = m.icount;

		if (irq_pending()) {
			m.waiting = 0;
			if (~m.p & F_I) take_irq();
		}

		if (m.waiting) {
			// nothing happens until the a/d converter is done, or until something outside does
			m.icount -= (m.adc_timer > 0 && m.adc_timer < m.icount) ? m.adc_timer : m.icount;
		} else {
			execute_one();
		}

		if (m.adc_timer > 0) {
			m.adc_timer -= before - m.icount;
			if (m.adc_timer <= 0) {
				m.adc_timer = 0;
				m.adctrl |= ADCTRL_COMPLETE;
				m.intreq[1] |= IRQ2_ADC;
			}
		}
	}

	const INT32 ran = m.segment - m.icount;
	m.icount = m.segment = 0;
	m.total_cycles += ran;

	return ran;
}

INT32 m37450Idle(INT32 nCycles)
{
	m.total_cycles += nCycles;
	return nCycles;
}

void m37450NewFrame()
{
	m.total_cycles = 0;
}

INT32 m37450TotalCycles()
{
	return m.total_cycles + (m.segment - m.icount);
}

void m37450Reset()
{
	m.a = m.x = m.y = 0;
	m.s = 0xff;
	m.p = F_I | F_B;
	m.waiting = 0;
	memset(m.ports, 0, sizeof(m.ports));
	memset(m.ddrs, 0, sizeof(m.ddrs));
	memset(m.intreq, 0, sizeof(m.intreq));
	memset(m.intctrl, 0, sizeof(m.intctrl));
	m.adctrl = 0;
	m.adc_timer = 0;
	m.pc = rd16(0xfffe);
}

void m37450SetRESETLine(INT32 state)
{
	if (m.reset_line && state == 0) m37450Reset();

	m.reset_line = state ? 1 : 0;
}

void m37450SetIRQLine(INT32 line, INT32 state)
{
	const UINT8 bit = IRQ1_INT1 << line;

	if (state) m.intreq[0] |= bit;
	else m.intreq[0] &= ~bit;
}

UINT16 m37450GetPC()
{
	return m.pc;
}

void m37450Init()
{
	memset(&m, 0, sizeof(m));
}

void m37450Exit()
{
	memset(&m, 0, sizeof(m));
}

void m37450MapROM(UINT8 *rom, UINT16 start, UINT16 end)
{
	for (INT32 i = start >> 8; i <= (end >> 8); i++) {
		m.rom[i] = rom + ((i - (start >> 8)) << 8);
	}
}

void m37450SetReadHandler(UINT8 (*read)(UINT16)) { m.read = read; }
void m37450SetWriteHandler(void (*write)(UINT16, UINT8)) { m.write = write; }
void m37450SetPortReadHandler(UINT8 (*read)(INT32)) { m.port_read = read; }
void m37450SetPortWriteHandler(void (*write)(INT32, UINT8)) { m.port_write = write; }
void m37450SetAnalogHandler(UINT8 (*read)(INT32)) { m.analog_read = read; }

void m37450Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&m, STRUCT_SIZE_HELPER(m37450_state, scan_end), "M37450 Regs");
	}
}
