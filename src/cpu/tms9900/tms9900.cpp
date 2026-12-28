// FinalBurn Neo TMS9900 / TMS9980A cpu core
//
// An instruction-level interpreter of the TMS9900 instruction set.  The
// TMS9980A variant has an 8-bit data bus (every word access is two bytes),
// a 14-bit address bus, an 11-bit cru space and three interrupt code lines.
//
// Cycle counts follow the TMS9900 data manual (cycles C plus the source and
// destination addressing overhead); the TMS9980A adds two clock cycles to
// every memory word access.
//
// Status register:
//   0x8000 L>  logical greater than
//   0x4000 A>  arithmetic greater than
//   0x2000 EQ  equal
//   0x1000 C   carry
//   0x0800 OV  overflow
//   0x0400 OP  odd parity
//   0x0200 X   xop
//   0x000f     interrupt mask

#include "burnint.h"
#include "tms9900_intf.h"

#define ST_LGT	0x8000
#define ST_AGT	0x4000
#define ST_EQ	0x2000
#define ST_C	0x1000
#define ST_OV	0x0800
#define ST_OP	0x0400
#define ST_X	0x0200

struct tms9900_regs
{
	UINT16 pc;
	UINT16 wp;
	UINT16 st;
	UINT8 idle;
	UINT8 irq_state;
	UINT8 irq_level;
	UINT8 load_state;
	INT32 total_cycles;
};

static tms9900_regs tms;

static INT32 cpu_type = TMS9900_TYPE_9980A;
static UINT16 addr_mask = 0x3fff;
static UINT16 cru_mask = 0x0ffe;
static INT32 mem_access_extra = 2;

static INT32 icount = 0;
static INT32 cycles_to_run = 0;
static INT32 end_run = 0;

static UINT8 (*read_byte)(UINT16) = NULL;
static void (*write_byte)(UINT16, UINT8) = NULL;
static UINT8 (*cru_read)(UINT16) = NULL;
static void (*cru_write)(UINT16, UINT8) = NULL;

static UINT8 *mem_map_read[0x100];
static UINT8 *mem_map_write[0x100];

static UINT8 dummy_read(UINT16) { return 0; }
static void dummy_write(UINT16, UINT8) { }

static inline UINT8 program_read_byte(UINT16 address)
{
	address &= addr_mask;

	UINT8 *p = mem_map_read[address >> 8];
	if (p) return p[address & 0xff];

	return read_byte(address);
}

static inline void program_write_byte(UINT16 address, UINT8 data)
{
	address &= addr_mask;

	UINT8 *p = mem_map_write[address >> 8];
	if (p) {
		p[address & 0xff] = data;
		return;
	}

	write_byte(address, data);
}

static inline UINT16 read_word(UINT16 address)
{
	address &= ~1;
	icount -= mem_access_extra;

	return (program_read_byte(address) << 8) | program_read_byte(address + 1);
}

static inline void write_word(UINT16 address, UINT16 data)
{
	address &= ~1;
	icount -= mem_access_extra;

	program_write_byte(address, data >> 8);
	program_write_byte(address + 1, data & 0xff);
}

static inline UINT8 read_operand_byte(UINT16 address)
{
	// the bus always reads the whole word
	UINT16 w = read_word(address);

	return (address & 1) ? (w & 0xff) : (w >> 8);
}

static inline void write_operand_byte(UINT16 address, UINT8 data)
{
	// the word at the destination is fetched before it is overwritten
	UINT16 w = read_word(address);

	if (address & 1) {
		w = (w & 0xff00) | data;
	} else {
		w = (w & 0x00ff) | (data << 8);
	}

	write_word(address, w);
}

#define REG_ADDR(n)		((tms.wp + ((n) << 1)) & addr_mask)
#define READ_REG(n)		read_word(REG_ADDR(n))
#define WRITE_REG(n,d)	write_word(REG_ADDR(n), d)

static inline UINT16 fetch()
{
	UINT16 w = read_word(tms.pc);
	tms.pc = (tms.pc + 2) & addr_mask;
	return w;
}

static inline INT32 parity8(UINT8 v)
{
	v ^= v >> 4;
	v ^= v >> 2;
	v ^= v >> 1;
	return v & 1;
}

static inline void set_lae(UINT16 value)
{
	tms.st &= ~(ST_LGT | ST_AGT | ST_EQ);

	if (value != 0) tms.st |= ST_LGT;
	if ((INT16)value > 0) tms.st |= ST_AGT;
	if (value == 0) tms.st |= ST_EQ;
}

static inline void set_lae_byte(UINT8 value)
{
	tms.st &= ~(ST_LGT | ST_AGT | ST_EQ | ST_OP);

	if (value != 0) tms.st |= ST_LGT;
	if ((INT8)value > 0) tms.st |= ST_AGT;
	if (value == 0) tms.st |= ST_EQ;
	if (parity8(value)) tms.st |= ST_OP;
}

static inline void compare_word(UINT16 a, UINT16 b)
{
	tms.st &= ~(ST_LGT | ST_AGT | ST_EQ);

	if (a > b) tms.st |= ST_LGT;
	if ((INT16)a > (INT16)b) tms.st |= ST_AGT;
	if (a == b) tms.st |= ST_EQ;
}

static inline void compare_byte(UINT8 a, UINT8 b)
{
	tms.st &= ~(ST_LGT | ST_AGT | ST_EQ | ST_OP);

	if (a > b) tms.st |= ST_LGT;
	if ((INT8)a > (INT8)b) tms.st |= ST_AGT;
	if (a == b) tms.st |= ST_EQ;
	if (parity8(a)) tms.st |= ST_OP;
}

static inline UINT16 add_word(UINT16 a, UINT16 b)
{
	UINT32 res = a + b;

	tms.st &= ~(ST_C | ST_OV);
	if (res & 0x10000) tms.st |= ST_C;
	if (((a ^ res) & (b ^ res)) & 0x8000) tms.st |= ST_OV;

	set_lae(res & 0xffff);

	return res & 0xffff;
}

static inline UINT16 sub_word(UINT16 d, UINT16 s) // d - s
{
	UINT32 res = d + (s ^ 0xffff) + 1;

	tms.st &= ~(ST_C | ST_OV);
	if (res & 0x10000) tms.st |= ST_C;
	if (((d ^ s) & (d ^ res)) & 0x8000) tms.st |= ST_OV;

	set_lae(res & 0xffff);

	return res & 0xffff;
}

static inline UINT8 add_byte(UINT8 a, UINT8 b)
{
	UINT32 res = a + b;

	tms.st &= ~(ST_C | ST_OV);
	if (res & 0x100) tms.st |= ST_C;
	if (((a ^ res) & (b ^ res)) & 0x80) tms.st |= ST_OV;

	set_lae_byte(res & 0xff);

	return res & 0xff;
}

static inline UINT8 sub_byte(UINT8 d, UINT8 s) // d - s
{
	UINT32 res = d + (s ^ 0xff) + 1;

	tms.st &= ~(ST_C | ST_OV);
	if (res & 0x100) tms.st |= ST_C;
	if (((d ^ s) & (d ^ res)) & 0x80) tms.st |= ST_OV;

	set_lae_byte(res & 0xff);

	return res & 0xff;
}

// general addressing, returns the operand address and adds the addressing overhead
static UINT16 decode_address(INT32 t, INT32 reg, INT32 is_byte)
{
	UINT16 addr = 0;

	switch (t)
	{
		case 0: // workspace register
			addr = REG_ADDR(reg);
		break;

		case 1: // workspace register indirect
			addr = READ_REG(reg);
			icount -= 4;
		break;

		case 2: // symbolic / indexed
			addr = fetch();
			if (reg) addr += READ_REG(reg);
			icount -= 8;
		break;

		case 3: // workspace register indirect auto increment
		{
			addr = READ_REG(reg);
			WRITE_REG(reg, addr + (is_byte ? 1 : 2));
			icount -= is_byte ? 6 : 8;
		}
		break;
	}

	return addr & addr_mask;
}

static void context_switch(UINT16 vector)
{
	UINT16 old_wp = tms.wp;
	UINT16 old_pc = tms.pc;
	UINT16 old_st = tms.st;

	tms.wp = read_word(vector) & addr_mask & ~1;
	tms.pc = read_word(vector + 2) & addr_mask & ~1;

	WRITE_REG(13, old_wp);
	WRITE_REG(14, old_pc);
	WRITE_REG(15, old_st);
}

static void cru_output(UINT16 address, INT32 count, UINT16 value)
{
	for (INT32 i = 0; i < count; i++) {
		if (cru_write) cru_write(address & cru_mask, value & 1);
		value >>= 1;
		address += 2;
	}
}

static UINT16 cru_input(UINT16 address, INT32 count)
{
	UINT16 value = 0;

	for (INT32 i = 0; i < count; i++) {
		if (cru_read && (cru_read(address & cru_mask) & 1)) value |= (1 << i);
		address += 2;
	}

	return value;
}

static INT32 execute_one(UINT16 op);

static void op_format1(UINT16 op) // two general operands
{
	INT32 is_byte = (op >> 12) & 1;
	INT32 ts = (op >> 4) & 3;
	INT32 s = op & 0xf;
	INT32 td = (op >> 10) & 3;
	INT32 d = (op >> 6) & 0xf;

	UINT16 saddr = decode_address(ts, s, is_byte);
	UINT16 daddr;
	INT32 type = (op >> 13) & 7;

	icount -= 14;

	if (is_byte)
	{
		UINT8 sv = read_operand_byte(saddr);
		daddr = decode_address(td, d, is_byte);

		switch (type)
		{
			case 2: { // szcb
				UINT8 r = read_operand_byte(daddr) & ~sv;
				set_lae_byte(r);
				write_operand_byte(daddr, r);
			}
			break;

			case 3: { // sb
				UINT8 r = sub_byte(read_operand_byte(daddr), sv);
				write_operand_byte(daddr, r);
			}
			break;

			case 4: // cb
				compare_byte(sv, read_operand_byte(daddr));
			break;

			case 5: { // ab
				UINT8 r = add_byte(read_operand_byte(daddr), sv);
				write_operand_byte(daddr, r);
			}
			break;

			case 6: // movb
				set_lae_byte(sv);
				write_operand_byte(daddr, sv);
			break;

			case 7: { // socb
				UINT8 r = read_operand_byte(daddr) | sv;
				set_lae_byte(r);
				write_operand_byte(daddr, r);
			}
			break;
		}
	}
	else
	{
		UINT16 sv = read_word(saddr);
		daddr = decode_address(td, d, is_byte);

		switch (type)
		{
			case 2: { // szc
				UINT16 r = read_word(daddr) & ~sv;
				set_lae(r);
				write_word(daddr, r);
			}
			break;

			case 3: // s
				write_word(daddr, sub_word(read_word(daddr), sv));
			break;

			case 4: // c
				compare_word(sv, read_word(daddr));
			break;

			case 5: // a
				write_word(daddr, add_word(read_word(daddr), sv));
			break;

			case 6: // mov
				set_lae(sv);
				read_word(daddr); // the destination is fetched too
				write_word(daddr, sv);
			break;

			case 7: { // soc
				UINT16 r = read_word(daddr) | sv;
				set_lae(r);
				write_word(daddr, r);
			}
			break;
		}
	}
}

static void op_format3(UINT16 op) // coc, czc, xor, xop, ldcr, stcr, mpy, div
{
	INT32 ts = (op >> 4) & 3;
	INT32 s = op & 0xf;
	INT32 d = (op >> 6) & 0xf;

	switch ((op >> 10) & 7)
	{
		case 0: { // coc
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 dv = READ_REG(d);
			tms.st &= ~ST_EQ;
			if ((sv & dv) == sv) tms.st |= ST_EQ;
			icount -= 14;
		}
		break;

		case 1: { // czc
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 dv = READ_REG(d);
			tms.st &= ~ST_EQ;
			if ((sv & dv) == 0) tms.st |= ST_EQ;
			icount -= 14;
		}
		break;

		case 2: { // xor
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 r = READ_REG(d) ^ sv;
			set_lae(r);
			WRITE_REG(d, r);
			icount -= 14;
		}
		break;

		case 3: { // xop
			UINT16 saddr = decode_address(ts, s, 0);
			context_switch(0x40 + (d << 2));
			WRITE_REG(11, saddr);
			tms.st |= ST_X;
			icount -= 36;
		}
		break;

		case 4: { // ldcr
			INT32 count = d ? d : 16;
			INT32 is_byte = (count <= 8);
			UINT16 saddr = decode_address(ts, s, is_byte);
			UINT16 value;

			if (is_byte) {
				value = read_operand_byte(saddr);
				set_lae_byte(value);
			} else {
				value = read_word(saddr);
				set_lae(value);
			}

			cru_output(READ_REG(12), count, value);
			icount -= 20 + 2 * count;
		}
		break;

		case 5: { // stcr
			INT32 count = d ? d : 16;
			INT32 is_byte = (count <= 8);
			UINT16 daddr = decode_address(ts, s, is_byte);
			UINT16 value = cru_input(READ_REG(12), count);

			if (is_byte) {
				set_lae_byte(value & 0xff);
				write_operand_byte(daddr, value & 0xff);
				icount -= (count == 8) ? 44 : 42;
			} else {
				set_lae(value);
				write_word(daddr, value);
				icount -= (count == 16) ? 60 : 58;
			}
		}
		break;

		case 6: { // mpy
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT32 r = (UINT32)READ_REG(d) * sv;
			WRITE_REG(d, r >> 16);
			WRITE_REG((d + 1) & 0xf, r & 0xffff);
			icount -= 52;
		}
		break;

		case 7: { // div
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 hi = READ_REG(d);

			if (sv <= hi) {
				tms.st |= ST_OV;
				icount -= 16;
			} else {
				UINT32 dividend = ((UINT32)hi << 16) | READ_REG((d + 1) & 0xf);
				tms.st &= ~ST_OV;
				WRITE_REG(d, dividend / sv);
				WRITE_REG((d + 1) & 0xf, dividend % sv);
				icount -= 108;
			}
		}
		break;
	}
}

static INT32 op_format6(UINT16 op) // single general operand, returns 1 if no interrupt check should follow
{
	INT32 ts = (op >> 4) & 3;
	INT32 s = op & 0xf;

	switch ((op >> 6) & 0xf)
	{
		case 0x0: { // blwp
			UINT16 addr = decode_address(ts, s, 0);
			context_switch(addr);
			icount -= 26;
		}
		return 1;

		case 0x1: { // b
			tms.pc = decode_address(ts, s, 0) & ~1;
			icount -= 8;
		}
		break;

		case 0x2: { // x
			UINT16 ins = read_word(decode_address(ts, s, 0));
			icount -= 8 - 4;
			return execute_one(ins);
		}

		case 0x3: { // clr
			UINT16 addr = decode_address(ts, s, 0);
			read_word(addr);
			write_word(addr, 0);
			icount -= 10;
		}
		break;

		case 0x4: { // neg
			UINT16 addr = decode_address(ts, s, 0);
			write_word(addr, sub_word(0, read_word(addr)));
			icount -= 12;
		}
		break;

		case 0x5: { // inv
			UINT16 addr = decode_address(ts, s, 0);
			UINT16 r = ~read_word(addr);
			set_lae(r);
			write_word(addr, r);
			icount -= 10;
		}
		break;

		case 0x6: { // inc
			UINT16 addr = decode_address(ts, s, 0);
			write_word(addr, add_word(read_word(addr), 1));
			icount -= 10;
		}
		break;

		case 0x7: { // inct
			UINT16 addr = decode_address(ts, s, 0);
			write_word(addr, add_word(read_word(addr), 2));
			icount -= 10;
		}
		break;

		case 0x8: { // dec
			UINT16 addr = decode_address(ts, s, 0);
			write_word(addr, sub_word(read_word(addr), 1));
			icount -= 10;
		}
		break;

		case 0x9: { // dect
			UINT16 addr = decode_address(ts, s, 0);
			write_word(addr, sub_word(read_word(addr), 2));
			icount -= 10;
		}
		break;

		case 0xa: { // bl
			UINT16 addr = decode_address(ts, s, 0);
			WRITE_REG(11, tms.pc);
			tms.pc = addr & ~1;
			icount -= 12;
		}
		break;

		case 0xb: { // swpb
			UINT16 addr = decode_address(ts, s, 0);
			UINT16 v = read_word(addr);
			write_word(addr, (v >> 8) | (v << 8));
			icount -= 10;
		}
		break;

		case 0xc: { // seto
			UINT16 addr = decode_address(ts, s, 0);
			read_word(addr);
			write_word(addr, 0xffff);
			icount -= 10;
		}
		break;

		case 0xd: { // abs, flags from the original word, carry always reset
			UINT16 addr = decode_address(ts, s, 0);
			UINT16 v = read_word(addr);
			tms.st &= ~(ST_C | ST_OV);
			if (v == 0x8000) tms.st |= ST_OV;
			set_lae(v);
			if (v & 0x8000) {
				write_word(addr, (~v + 1) & 0xffff);
				icount -= 14;
			} else {
				icount -= 12;
			}
		}
		break;

		default: // illegal
			icount -= 6;
		break;
	}

	return 0;
}

static void op_shift(UINT16 op)
{
	INT32 reg = op & 0xf;
	INT32 count = (op >> 4) & 0xf;
	UINT32 value = READ_REG(reg);

	icount -= 12;

	if (count == 0) {
		count = READ_REG(0) & 0xf;
		icount -= 8;
	}

	if (count == 0) count = 16;

	INT32 carry = 0;
	INT32 overflow = 0;
	UINT32 sign = (op & 0x0300) == 0x0000 ? (value & 0x8000) : 0;

	for (INT32 i = 0; i < count; i++)
	{
		switch ((op >> 8) & 3)
		{
			case 0: // sra
			case 1: // srl
				carry = value & 1;
				value = (value >> 1) | sign;
			break;

			case 2: // sla
				carry = (value >> 15) & 1;
				value = (value << 1) & 0xffff;
				if (carry != ((value >> 15) & 1)) overflow = 1;
			break;

			case 3: // src
				carry = value & 1;
				value = (value >> 1) | (carry << 15);
			break;
		}
	}

	icount -= 2 * count;

	tms.st &= ~(ST_C | ST_OV);
	if (carry) tms.st |= ST_C;
	if (overflow && ((op >> 8) & 3) == 2) tms.st |= ST_OV;

	set_lae(value & 0xffff);
	WRITE_REG(reg, value & 0xffff);
}

static void op_jump(UINT16 op)
{
	INT32 disp = (INT8)(op & 0xff);
	INT32 cond = 0;
	UINT16 st = tms.st;

	switch ((op >> 8) & 0xf)
	{
		case 0x0: cond = 1; break;															// jmp
		case 0x1: cond = !(st & ST_AGT) && !(st & ST_EQ); break;							// jlt
		case 0x2: cond = !(st & ST_LGT) || (st & ST_EQ); break;								// jle
		case 0x3: cond = (st & ST_EQ) != 0; break;											// jeq
		case 0x4: cond = (st & ST_LGT) || (st & ST_EQ); break;								// jhe
		case 0x5: cond = (st & ST_AGT) != 0; break;											// jgt
		case 0x6: cond = !(st & ST_EQ); break;												// jne
		case 0x7: cond = !(st & ST_C); break;												// jnc
		case 0x8: cond = (st & ST_C) != 0; break;											// joc
		case 0x9: cond = !(st & ST_OV); break;												// jno
		case 0xa: cond = !(st & ST_LGT) && !(st & ST_EQ); break;							// jl
		case 0xb: cond = (st & ST_LGT) && !(st & ST_EQ); break;								// jh
		case 0xc: cond = (st & ST_OP) != 0; break;											// jop

		case 0xd: // sbo
			if (cru_write) cru_write((READ_REG(12) + (disp << 1)) & cru_mask, 1);
			icount -= 12;
		return;

		case 0xe: // sbz
			if (cru_write) cru_write((READ_REG(12) + (disp << 1)) & cru_mask, 0);
			icount -= 12;
		return;

		case 0xf: // tb
			tms.st &= ~ST_EQ;
			if (cru_read && (cru_read((READ_REG(12) + (disp << 1)) & cru_mask) & 1)) tms.st |= ST_EQ;
			icount -= 12;
		return;
	}

	if (cond) {
		tms.pc = (tms.pc + (disp << 1)) & addr_mask;
		icount -= 10;
	} else {
		icount -= 8;
	}
}

static INT32 op_immediate(UINT16 op) // returns 1 if no interrupt check should follow
{
	INT32 reg = op & 0xf;

	switch ((op >> 5) & 0x1f)
	{
		case 0x10: { // li
			UINT16 v = fetch();
			set_lae(v);
			WRITE_REG(reg, v);
			icount -= 12;
		}
		break;

		case 0x11: { // ai
			UINT16 v = fetch();
			WRITE_REG(reg, add_word(READ_REG(reg), v));
			icount -= 14;
		}
		break;

		case 0x12: { // andi
			UINT16 v = fetch() & READ_REG(reg);
			set_lae(v);
			WRITE_REG(reg, v);
			icount -= 14;
		}
		break;

		case 0x13: { // ori
			UINT16 v = fetch() | READ_REG(reg);
			set_lae(v);
			WRITE_REG(reg, v);
			icount -= 14;
		}
		break;

		case 0x14: { // ci
			UINT16 v = fetch();
			compare_word(READ_REG(reg), v);
			icount -= 14;
		}
		break;

		case 0x15: // stwp
			WRITE_REG(reg, tms.wp);
			icount -= 8;
		break;

		case 0x16: // stst
			WRITE_REG(reg, tms.st);
			icount -= 8;
		break;

		case 0x17: // lwpi
			tms.wp = fetch() & addr_mask & ~1;
			icount -= 10;
		break;

		case 0x18: // limi
			tms.st = (tms.st & 0xfff0) | (fetch() & 0x000f);
			icount -= 16;
		break;

		case 0x1a: // idle
			tms.idle = 1;
			icount -= 12;
		break;

		case 0x1b: // rset
			tms.st &= 0xfff0;
			icount -= 12;
		break;

		case 0x1c: { // rtwp
			UINT16 wp = tms.wp;
			tms.st = read_word((wp + 30) & addr_mask);
			tms.pc = read_word((wp + 28) & addr_mask) & addr_mask & ~1;
			tms.wp = read_word((wp + 26) & addr_mask) & addr_mask & ~1;
			icount -= 14;
		}
		break;

		case 0x1d: // ckon
		case 0x1e: // ckof
		case 0x1f: // lrex
			icount -= 12;
		break;

		default: // illegal
			icount -= 6;
		break;
	}

	return 0;
}

static INT32 execute_one(UINT16 op)
{
	if (op >= 0x4000) {
		op_format1(op);
		return 0;
	}

	if (op >= 0x2000) {
		op_format3(op);
		return ((op & 0xfc00) == 0x2c00) ? 1 : 0; // no interrupt check after xop
	}

	if (op >= 0x1000) {
		op_jump(op);
		return 0;
	}

	if (op >= 0x0c00) {
		icount -= 6; // illegal on the 9900
		return 0;
	}

	if (op >= 0x0800) {
		op_shift(op);
		return 0;
	}

	if (op >= 0x0400) {
		return op_format6(op);
	}

	if (op >= 0x0200) {
		return op_immediate(op);
	}

	icount -= 6; // illegal
	return 0;
}

static INT32 check_interrupts()
{
	if (tms.load_state) {
		tms.load_state = 0;
		tms.idle = 0;
		context_switch(0xfffc & addr_mask);
		icount -= 22;
		return 1;
	}

	if (tms.irq_state && tms.irq_level <= (tms.st & 0x000f))
	{
		INT32 level = tms.irq_level;

		tms.idle = 0;
		context_switch(level << 2);

		if (level > 0) tms.st = (tms.st & 0xfff0) | (level - 1);

		icount -= 22;
		return 1;
	}

	return 0;
}

INT32 tms9900Run(INT32 cycles)
{
	icount = cycles;
	cycles_to_run = cycles;
	end_run = 0;

	while (icount > 0 && !end_run)
	{
		if (check_interrupts()) continue;

		if (tms.idle) {
			icount = 0;
			break;
		}

		INT32 no_int = execute_one(fetch());

		// no interrupt is taken right after blwp and xop
		if (no_int && icount > 0) {
			execute_one(fetch());
		}
	}

	INT32 ran = cycles_to_run - icount;

	tms.total_cycles += ran;
	cycles_to_run = icount = 0;

	return ran;
}

void tms9900RunEnd()
{
	end_run = 1;
}

INT32 tms9900TotalCycles()
{
	return tms.total_cycles + (cycles_to_run - icount);
}

void tms9900NewFrame()
{
	tms.total_cycles = 0;
}

INT32 tms9900Idle(INT32 cycles)
{
	tms.total_cycles += cycles;

	return cycles;
}

void tms9900Reset()
{
	tms.st = 0;
	tms.idle = 0;
	tms.irq_state = 0;
	tms.load_state = 0;

	tms.wp = read_word(0x0000) & addr_mask & ~1;
	tms.pc = read_word(0x0002) & addr_mask & ~1;
}

// tms9980a: the int lines carry a level code, 0/1 reset, 2 load, 3-6 levels 1-4, 7 clear
void tms9900SetIRQLine(INT32 line, INT32 state)
{
	if (cpu_type == TMS9900_TYPE_9980A)
	{
		INT32 level = (state == CPU_IRQSTATUS_NONE) ? TMS9980A_INT_CLEAR : line;

		switch (level)
		{
			case 0:
			case 1:
				tms9900Reset();
			return;

			case TMS9980A_INT_LOAD:
				tms.load_state = 1;
			return;

			case TMS9980A_INT_LEVEL1:
			case TMS9980A_INT_LEVEL2:
			case TMS9980A_INT_LEVEL3:
			case TMS9980A_INT_LEVEL4:
				tms.irq_level = level - 2;
				tms.irq_state = 1;
			return;

			case TMS9980A_INT_CLEAR:
				tms.irq_state = 0;
				tms.load_state = 0;
			return;
		}

		return;
	}

	// tms9900: line is the interrupt level 0-15
	if (state == CPU_IRQSTATUS_NONE) {
		tms.irq_state = 0;
	} else {
		tms.irq_level = line & 0xf;
		tms.irq_state = 1;
	}
}

void tms9900Init(INT32 type)
{
	cpu_type = type;

	if (type == TMS9900_TYPE_9980A) {
		addr_mask = 0x3fff;
		cru_mask = 0x0ffe;		// 11 bit cru space, address is shifted left by one
		mem_access_extra = 2;	// two byte accesses per word
	} else {
		addr_mask = 0xffff;
		cru_mask = 0x1ffe;
		mem_access_extra = 0;
	}

	memset (&tms, 0, sizeof(tms));
	memset (mem_map_read, 0, sizeof(mem_map_read));
	memset (mem_map_write, 0, sizeof(mem_map_write));

	read_byte = dummy_read;
	write_byte = dummy_write;
	cru_read = NULL;
	cru_write = NULL;
}

void tms9900Exit()
{
	read_byte = NULL;
	write_byte = NULL;
	cru_read = NULL;
	cru_write = NULL;
}

void tms9900Open(INT32)
{
}

void tms9900Close()
{
}

void tms9900MapMemory(UINT8 *ptr, UINT16 start, UINT16 end, INT32 flags)
{
	for (UINT32 i = start >> 8; i <= (UINT32)(end >> 8); i++)
	{
		UINT8 *p = ptr ? (ptr + ((i << 8) - start)) : NULL;

		if (flags & MAP_READ) mem_map_read[i] = p;
		if (flags & MAP_WRITE) mem_map_write[i] = p;
	}
}

void tms9900SetReadHandler(UINT8 (*handler)(UINT16))
{
	read_byte = handler ? handler : dummy_read;
}

void tms9900SetWriteHandler(void (*handler)(UINT16, UINT8))
{
	write_byte = handler ? handler : dummy_write;
}

void tms9900SetCRUReadHandler(UINT8 (*handler)(UINT16))
{
	cru_read = handler;
}

void tms9900SetCRUWriteHandler(void (*handler)(UINT16, UINT8))
{
	cru_write = handler;
}

UINT16 tms9900GetPC()
{
	return tms.pc;
}

INT32 tms9900Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&tms, sizeof(tms), "TMS9900 Regs");
	}

	return 0;
}
