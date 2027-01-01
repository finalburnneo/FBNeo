// FinalBurn Neo TMS9995 cpu core
//
// An instruction-level interpreter.  Compared to the TMS9900 this chip has an
// 8-bit data bus, 256 bytes of ram, a decrementer and a few flags on the chip,
// an instruction prefetch, 4 more instructions and a very different timing.
// Byte instructions only access the addressed byte.

#include "burnint.h"
#include "tms9995_intf.h"

#define ST_LGT	0x8000
#define ST_AGT	0x4000
#define ST_EQ	0x2000
#define ST_C	0x1000
#define ST_OV	0x0800
#define ST_OP	0x0400
#define ST_X	0x0200

// bits of the flag register (cru 1ee0-1efe)
#define FLAG_EVENT	0x01	// decrementer counts int4 instead of the clock
#define FLAG_DECEN	0x02	// decrementer enable
#define FLAG_INT1	0x04	// interrupt latches
#define FLAG_DECINT	0x08
#define FLAG_INT4	0x10

struct tms9995_regs
{
	UINT16 pc;
	UINT16 wp;
	UINT16 st;
	UINT16 flag;
	UINT16 dec_start;
	UINT16 dec_value;
	UINT8 dec_div;
	UINT8 mid_flag;
	UINT8 idle;
	UINT8 nmi_line;
	UINT8 int1_line;
	UINT8 int4_line;
	UINT8 ram[0x100];
};

static tms9995_regs tms;

static INT32 auto_wait = 0;

static INT32 total_cycles = 0;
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

static inline INT32 is_onchip(UINT16 address)
{
	return (address >= 0xf000 && address < 0xf0fc) || address >= 0xfffa;
}

static inline INT32 is_decrementer(UINT16 address)
{
	return (address & 0xfffe) == 0xfffa;
}

static inline UINT8 bus_read(UINT16 address)
{
	UINT8 *p = mem_map_read[address >> 8];

	return p ? p[address & 0xff] : read_byte(address);
}

static inline void bus_write(UINT16 address, UINT8 data)
{
	UINT8 *p = mem_map_write[address >> 8];

	if (p) {
		p[address & 0xff] = data;
	} else {
		write_byte(address, data);
	}
}

static inline UINT16 read_word(UINT16 address)
{
	address &= ~1;

	if (is_onchip(address)) {
		icount--;
		if (is_decrementer(address)) return tms.dec_value;
		return (tms.ram[address & 0xff] << 8) | tms.ram[(address & 0xff) + 1];
	}

	icount -= 2 + auto_wait * 2;

	UINT8 hi = bus_read(address);

	return (hi << 8) | bus_read(address + 1);
}

static inline void write_word(UINT16 address, UINT16 data)
{
	address &= ~1;

	if (is_onchip(address)) {
		icount--;
		if (is_decrementer(address)) {
			tms.dec_start = tms.dec_value = data;
			return;
		}
		tms.ram[(address & 0xff) + 0] = data >> 8;
		tms.ram[(address & 0xff) + 1] = data & 0xff;
		return;
	}

	icount -= 2 + auto_wait * 2;

	bus_write(address + 0, data >> 8);
	bus_write(address + 1, data & 0xff);
}

static inline UINT8 read_operand_byte(UINT16 address)
{
	icount--;

	if (is_onchip(address)) {
		if (is_decrementer(address)) return (address & 1) ? (tms.dec_value & 0xff) : (tms.dec_value >> 8);
		return tms.ram[address & 0xff];
	}

	icount -= auto_wait;

	return bus_read(address);
}

static inline void write_operand_byte(UINT16 address, UINT8 data)
{
	icount--;

	if (is_onchip(address)) {
		if (is_decrementer(address)) { // both bytes get the same value
			tms.dec_start = tms.dec_value = (data << 8) | data;
			return;
		}
		tms.ram[address & 0xff] = data;
		return;
	}

	icount -= auto_wait;

	bus_write(address, data);
}

#define REG_ADDR(n)		((UINT16)(tms.wp + ((n) << 1)))
#define READ_REG(n)		read_word(REG_ADDR(n))
#define WRITE_REG(n,d)	write_word(REG_ADDR(n), d)

static inline UINT16 fetch()
{
	UINT16 w = read_word(tms.pc);
	tms.pc += 2;
	return w;
}

static inline INT32 parity8(UINT8 v)
{
	v ^= v >> 4;
	v ^= v >> 2;
	v ^= v >> 1;
	return v & 1;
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
	compare_word(a << 8, b << 8);

	tms.st &= ~ST_OP;
	if (parity8(a)) tms.st |= ST_OP;
}

static inline void set_lae(UINT16 value)
{
	compare_word(value, 0);
}

static inline void set_lae_byte(UINT8 value)
{
	compare_byte(value, 0);
}

static inline UINT16 add_word(UINT16 a, UINT16 b)
{
	UINT32 res = a + b;

	tms.st &= ~(ST_C | ST_OV);
	if (res & 0x10000) tms.st |= ST_C;
	if ((a ^ res) & (b ^ res) & 0x8000) tms.st |= ST_OV;

	set_lae(res);

	return res;
}

static inline UINT16 sub_word(UINT16 d, UINT16 s) // d - s
{
	UINT32 res = d + (s ^ 0xffff) + 1;

	tms.st &= ~(ST_C | ST_OV);
	if (res & 0x10000) tms.st |= ST_C;
	if ((d ^ s) & (d ^ res) & 0x8000) tms.st |= ST_OV;

	set_lae(res);

	return res;
}

static inline UINT8 add_byte(UINT8 a, UINT8 b)
{
	UINT8 res = add_word(a << 8, b << 8) >> 8;
	set_lae_byte(res);
	return res;
}

static inline UINT8 sub_byte(UINT8 d, UINT8 s) // d - s
{
	UINT8 res = sub_word(d << 8, s << 8) >> 8;
	set_lae_byte(res);
	return res;
}

// general addressing, returns the operand address
static UINT16 decode_address(INT32 t, INT32 reg, INT32 is_byte)
{
	UINT16 addr = REG_ADDR(reg);

	switch (t)
	{
		case 1: // workspace register indirect
			addr = READ_REG(reg);
		break;

		case 2: // symbolic / indexed
			if (reg) {
				addr = READ_REG(reg);
				icount--;
				addr += fetch();
			} else {
				addr = fetch();
			}
		break;

		case 3: // workspace register indirect auto increment
			addr = READ_REG(reg);
			WRITE_REG(reg, addr + (is_byte ? 1 : 2));
			icount--;
		break;
	}

	return addr;
}

static void context_switch(UINT16 vector)
{
	UINT16 old_wp = tms.wp;

	tms.wp = read_word(vector) & ~1;

	WRITE_REG(15, tms.st);
	WRITE_REG(14, tms.pc);
	WRITE_REG(13, old_wp);

	tms.pc = read_word(vector + 2) & ~1;
}

static void cru_write_bit(UINT16 address, UINT8 data)
{
	address &= ~1;

	if (address == 0x1fda) {
		tms.mid_flag = data;
	} else if ((address & 0xffe0) == 0x1ee0) {
		INT32 bit = (address >> 1) & 0xf;
		if (bit < 2 || bit > 4) { // the interrupt latches are read only
			tms.flag = (tms.flag & ~(1 << bit)) | (data << bit);
		}
	}

	// writes to the internal flags are visible outside too
	if (cru_write) cru_write(address, data);

	icount -= 2;
}

static UINT8 cru_read_bit(UINT16 address)
{
	address &= ~1;

	icount -= 2;

	if (address == 0x1fda) return tms.mid_flag;
	if ((address & 0xffe0) == 0x1ee0) return (tms.flag >> ((address >> 1) & 0xf)) & 1;

	return cru_read ? (cru_read(address) & 1) : 0;
}

static INT32 execute_one(UINT16 op);

static void op_format1(UINT16 op) // two general operands
{
	INT32 is_byte = (op >> 12) & 1;
	INT32 type = (op >> 13) & 7;

	UINT16 saddr = decode_address((op >> 4) & 3, op & 0xf, is_byte);

	if (is_byte)
	{
		UINT8 sv = read_operand_byte(saddr);
		UINT16 daddr = decode_address((op >> 10) & 3, (op >> 6) & 0xf, is_byte);

		if (type == 6) { // movb
			set_lae_byte(sv);
			write_operand_byte(daddr, sv);
			return;
		}

		UINT8 dv = read_operand_byte(daddr);

		switch (type)
		{
			case 2: // szcb
				dv &= ~sv;
				set_lae_byte(dv);
			break;

			case 3: // sb
				dv = sub_byte(dv, sv);
			break;

			case 4: // cb
				compare_byte(sv, dv);
				icount--;
			return;

			case 5: // ab
				dv = add_byte(dv, sv);
			break;

			case 7: // socb
				dv |= sv;
				set_lae_byte(dv);
			break;
		}

		write_operand_byte(daddr, dv);
	}
	else
	{
		UINT16 sv = read_word(saddr);
		UINT16 daddr = decode_address((op >> 10) & 3, (op >> 6) & 0xf, is_byte);

		if (type == 6) { // mov
			set_lae(sv);
			write_word(daddr, sv);
			return;
		}

		UINT16 dv = read_word(daddr);

		switch (type)
		{
			case 2: // szc
				dv &= ~sv;
				set_lae(dv);
			break;

			case 3: // s
				dv = sub_word(dv, sv);
			break;

			case 4: // c
				compare_word(sv, dv);
				icount--;
			return;

			case 5: // a
				dv = add_word(dv, sv);
			break;

			case 7: // soc
				dv |= sv;
				set_lae(dv);
			break;
		}

		write_word(daddr, dv);
	}
}

static INT32 significant_bits(UINT16 v)
{
	INT32 n = 0;

	while (v) {
		v >>= 1;
		n++;
	}

	return n;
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
			icount--;
		}
		break;

		case 1: { // czc
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 dv = READ_REG(d);
			tms.st &= ~ST_EQ;
			if ((sv & dv) == 0) tms.st |= ST_EQ;
			icount--;
		}
		break;

		case 2: { // xor
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 r = READ_REG(d) ^ sv;
			set_lae(r);
			WRITE_REG(d, r);
		}
		break;

		case 3: { // xop
			UINT16 saddr = decode_address(ts, s, 0);
			context_switch(0x40 + (d << 2));
			WRITE_REG(11, saddr);
			tms.st |= ST_X;
			icount -= 8;
		}
		break;

		case 4: { // ldcr
			INT32 count = d ? d : 16;
			UINT16 saddr = decode_address(ts, s, count <= 8);
			UINT16 value;

			if (count <= 8) {
				value = read_operand_byte(saddr);
				set_lae_byte(value);
			} else {
				value = read_word(saddr);
				set_lae(value);
			}

			UINT16 address = READ_REG(12);

			for (INT32 i = 0; i < count; i++, address += 2) {
				cru_write_bit(address, (value >> i) & 1);
			}

			icount -= 5;
		}
		break;

		case 5: { // stcr
			INT32 count = d ? d : 16;
			UINT16 daddr = decode_address(ts, s, count <= 8);
			UINT16 address = READ_REG(12);
			UINT16 value = 0;

			for (INT32 i = 0; i < count; i++, address += 2) {
				value |= cru_read_bit(address) << i;
			}

			if (count <= 8) {
				set_lae_byte(value);
				write_operand_byte(daddr, value);
				icount -= 16;
			} else {
				set_lae(value);
				write_word(daddr, value);
				icount -= 24;
			}
		}
		break;

		case 6: { // mpy
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT32 r = (UINT32)READ_REG(d) * sv;
			WRITE_REG(d, r >> 16);
			WRITE_REG(d + 1, r & 0xffff);
			icount -= 18;
		}
		break;

		case 7: { // div
			UINT16 sv = read_word(decode_address(ts, s, 0));
			UINT16 hi = READ_REG(d);

			if (sv <= hi) {
				tms.st |= ST_OV;
				icount -= 3;
			} else {
				UINT32 dividend = (hi << 16) | READ_REG(d + 1);
				tms.st &= ~ST_OV;
				WRITE_REG(d, dividend / sv);
				WRITE_REG(d + 1, dividend % sv);
				icount -= 4 + significant_bits(dividend % sv);
			}
		}
		break;
	}
}

static INT32 op_format6(UINT16 op) // single general operand, returns 1 if no interrupt check should follow
{
	UINT16 addr = decode_address((op >> 4) & 3, op & 0xf, 0);

	switch ((op >> 6) & 0xf)
	{
		case 0x0: // blwp
			context_switch(addr);
			icount -= 5;
		return 1;

		case 0x1: // b
			tms.pc = addr & ~1;
			icount -= 2;
		return 0;

		case 0x2: { // x
			UINT16 ins = read_word(addr);
			icount--;
			return execute_one(ins);
		}

		case 0x3: // clr
			write_word(addr, 0);
			icount--;
		return 0;

		case 0xa: { // bl
			UINT16 ret = tms.pc;
			tms.pc = addr & ~1;
			WRITE_REG(11, ret);
			icount -= 3;
		}
		return 0;

		case 0xc: // seto
			write_word(addr, 0xffff);
			icount--;
		return 0;
	}

	UINT16 v = read_word(addr);

	switch ((op >> 6) & 0xf)
	{
		case 0x4: // neg
			v = sub_word(0, v);
		break;

		case 0x5: // inv
			v = ~v;
			set_lae(v);
		break;

		case 0x6: // inc
			v = add_word(v, 1);
		break;

		case 0x7: // inct
			v = add_word(v, 2);
		break;

		case 0x8: // dec
			v = add_word(v, 0xffff);
		break;

		case 0x9: // dect
			v = add_word(v, 0xfffe);
		break;

		case 0xb: // swpb
			v = (v >> 8) | (v << 8);
			icount -= 10;
		break;

		case 0xd: // abs, flags from the original word, carry always reset
			tms.st &= ~(ST_C | ST_OV);
			if (v == 0x8000) tms.st |= ST_OV;
			set_lae(v);
			if (v & 0x8000) v = -v;
		break;
	}

	write_word(addr, v);

	return 0;
}

static void op_shift(UINT16 op)
{
	INT32 reg = op & 0xf;
	INT32 count = (op >> 4) & 0xf;
	INT32 type = (op >> 8) & 3;
	UINT32 value = READ_REG(reg);

	if (count == 0) count = READ_REG(0) & 0xf;
	if (count == 0) count = 16;

	INT32 carry = 0;
	INT32 overflow = 0;
	UINT32 sign = (type == 0) ? (value & 0x8000) : 0;

	for (INT32 i = 0; i < count; i++)
	{
		switch (type)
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

	icount -= 2 + count;

	tms.st &= ~ST_C;
	if (carry) tms.st |= ST_C;

	if (type == 2) { // the other shifts don't change ov
		tms.st &= ~ST_OV;
		if (overflow) tms.st |= ST_OV;
	}

	set_lae(value);
	WRITE_REG(reg, value);
}

static void op_jump(UINT16 op)
{
	INT32 disp = (INT8)(op & 0xff) * 2;
	INT32 cond = 0;
	UINT16 st = tms.st;

	switch ((op >> 8) & 0xf)
	{
		case 0x0: cond = 1; break;								// jmp
		case 0x1: cond = !(st & (ST_AGT | ST_EQ)); break;		// jlt
		case 0x2: cond = !(st & ST_LGT) || (st & ST_EQ); break;	// jle
		case 0x3: cond = st & ST_EQ; break;						// jeq
		case 0x4: cond = st & (ST_LGT | ST_EQ); break;			// jhe
		case 0x5: cond = st & ST_AGT; break;					// jgt
		case 0x6: cond = !(st & ST_EQ); break;					// jne
		case 0x7: cond = !(st & ST_C); break;					// jnc
		case 0x8: cond = st & ST_C; break;						// joc
		case 0x9: cond = !(st & ST_OV); break;					// jno
		case 0xa: cond = !(st & (ST_LGT | ST_EQ)); break;		// jl
		case 0xb: cond = (st & ST_LGT) && !(st & ST_EQ); break;	// jh
		case 0xc: cond = st & ST_OP; break;						// jop

		case 0xd: // sbo
		case 0xe: // sbz
			cru_write_bit(READ_REG(12) + disp, ((op >> 8) & 0xf) == 0xd);
			icount -= 4;
		return;

		case 0xf: // tb
			tms.st &= ~ST_EQ;
			if (cru_read_bit(READ_REG(12) + disp)) tms.st |= ST_EQ;
			icount -= 4;
		return;
	}

	if (cond) tms.pc += disp;

	icount -= 2;
}

static void op_illegal() // causes a level 2 interrupt (mid)
{
	bprintf(0, _T("tms9995: illegal opcode, pc %4.4x\n"), tms.pc - 2);

	tms.mid_flag = 1;
	context_switch(0x0008);
	tms.st = (tms.st & 0xfe00) | 1;
	icount -= 8;
}

static void op_immediate(UINT16 op)
{
	INT32 reg = op & 0xf;

	switch ((op >> 5) & 0x1f)
	{
		case 0x10: { // li
			UINT16 v = fetch();
			set_lae(v);
			WRITE_REG(reg, v);
		}
		break;

		case 0x11: { // ai
			UINT16 v = READ_REG(reg);
			WRITE_REG(reg, add_word(v, fetch()));
		}
		break;

		case 0x12: { // andi
			UINT16 v = READ_REG(reg);
			v &= fetch();
			set_lae(v);
			WRITE_REG(reg, v);
		}
		break;

		case 0x13: { // ori
			UINT16 v = READ_REG(reg);
			v |= fetch();
			set_lae(v);
			WRITE_REG(reg, v);
		}
		break;

		case 0x14: { // ci
			UINT16 v = READ_REG(reg);
			compare_word(v, fetch());
			icount--;
		}
		break;

		case 0x15: // stwp
			WRITE_REG(reg, tms.wp);
			icount--;
		break;

		case 0x16: // stst
			WRITE_REG(reg, tms.st);
			icount--;
		break;

		case 0x17: // lwpi
			tms.wp = fetch() & ~1;
			icount -= 2;
		break;

		case 0x18: // limi
			tms.st = (tms.st & 0xfff0) | (fetch() & 0x000f);
			icount -= 3;
		break;

		case 0x1a: // idle
			tms.idle = 1;
			icount -= 6;
		break;

		case 0x1b: // rset
			tms.st &= 0xfff0;
			icount -= 6;
		break;

		case 0x1c: { // rtwp
			UINT16 wp = tms.wp;
			tms.st = read_word(wp + 30);
			tms.pc = read_word(wp + 28) & ~1;
			tms.wp = read_word(wp + 26) & ~1;
			icount -= 2;
		}
		break;

		case 0x1d: // ckon
		case 0x1e: // ckof
		case 0x1f: // lrex
			icount -= 6;
		break;

		default:
			op_illegal();
		break;
	}
}

static void op_9995(UINT16 op) // these don't exist on the other chips
{
	switch (op & 0xfff0)
	{
		case 0x0080: // lst
			tms.st = READ_REG(op & 0xf);
			icount -= 3;
		return;

		case 0x0090: // lwp
			tms.wp = READ_REG(op & 0xf) & ~1;
			icount -= 2;
		return;
	}

	switch (op & 0xffc0)
	{
		case 0x0180: { // divs
			INT16 divisor = read_word(decode_address((op >> 4) & 3, op & 0xf, 0));
			UINT16 hi = READ_REG(0);
			INT64 dividend = (INT32)((hi << 16) | READ_REG(1));
			INT64 quotient = divisor ? (dividend / divisor) : 0x10000;

			if (quotient < -0x8000 || quotient > 0x7fff) {
				tms.st |= ST_OV;
				icount -= 4;
			} else {
				UINT16 remainder = dividend % divisor;
				tms.st &= ~ST_OV;
				WRITE_REG(0, quotient);
				WRITE_REG(1, remainder);
				icount -= 4 + significant_bits(remainder);
			}
		}
		return;

		case 0x01c0: { // mpys
			INT16 sv = read_word(decode_address((op >> 4) & 3, op & 0xf, 0));
			INT32 r = sv * (INT16)READ_REG(0);
			WRITE_REG(0, r >> 16);
			WRITE_REG(1, r);
			icount -= 17;
		}
		return;
	}

	op_illegal();
}

static INT32 execute_one(UINT16 op)
{
	if (op >= 0x4000) {
		op_format1(op);
		return 0;
	}

	if (op >= 0x2000) {
		op_format3(op);
		return (op & 0xfc00) == 0x2c00; // no interrupt check after xop
	}

	if (op >= 0x1000) {
		op_jump(op);
	} else if (op >= 0x0c00) {
		op_illegal();
	} else if (op >= 0x0800) {
		op_shift(op);
	} else if (op >= 0x0780) {
		op_illegal();
	} else if (op >= 0x0400) {
		return op_format6(op);
	} else if (op >= 0x0200) {
		op_immediate(op);
	} else {
		op_9995(op);
	}

	return 0;
}

static void take_interrupt(UINT16 vector, INT32 mask)
{
	tms.idle = 0;
	context_switch(vector);
	tms.st = (tms.st & 0xfe00) | mask;
	icount -= 8;
}

static INT32 check_interrupts()
{
	INT32 mask = tms.st & 0xf;

	if (tms.nmi_line) {
		tms.nmi_line = 0;
		take_interrupt(0xfffc, 0);
		return 1;
	}

	if (mask >= 1 && (tms.int1_line || (tms.flag & FLAG_INT1))) {
		tms.flag &= ~FLAG_INT1;
		take_interrupt(0x0004, 0);
		return 1;
	}

	if (mask >= 3 && (tms.flag & FLAG_DECINT)) {
		tms.flag &= ~FLAG_DECINT;
		take_interrupt(0x000c, 2);
		return 1;
	}

	if (mask >= 4 && (tms.int4_line || (tms.flag & FLAG_INT4))) {
		tms.flag &= ~FLAG_INT4;
		take_interrupt(0x0010, 3);
		return 1;
	}

	return 0;
}

static void decrement()
{
	if (tms.dec_start == 0) return; // off

	tms.dec_value--;

	if (tms.dec_value == 0) {
		tms.dec_value = tms.dec_start;
		if (tms.flag & FLAG_DECEN) tms.flag |= FLAG_DECINT;
	}
}

static void update_decrementer(INT32 cycles)
{
	if ((tms.flag & (FLAG_EVENT | FLAG_DECEN)) != FLAG_DECEN) return;

	cycles += tms.dec_div;
	tms.dec_div = cycles & 3;

	for (cycles >>= 2; cycles > 0; cycles--) {
		decrement();
	}
}

INT32 tms9995Run(INT32 cycles)
{
	icount = cycles;
	cycles_to_run = cycles;
	end_run = 0;

	while (icount > 0 && !end_run)
	{
		INT32 start = icount;

		if (!check_interrupts())
		{
			if (tms.idle) {
				if ((tms.flag & (FLAG_EVENT | FLAG_DECEN)) == FLAG_DECEN) {
					icount--; // the decrementer can end it
				} else {
					icount = 0;
				}
			} else if (execute_one(fetch())) {
				execute_one(fetch()); // no interrupt is taken right after blwp and xop
			}
		}

		update_decrementer(start - icount);
	}

	INT32 ran = cycles_to_run - icount;

	total_cycles += ran;
	cycles_to_run = icount = 0;

	return ran;
}

void tms9995RunEnd()
{
	end_run = 1;
}

INT32 tms9995TotalCycles()
{
	return total_cycles + (cycles_to_run - icount);
}

void tms9995NewFrame()
{
	total_cycles = 0;
}

INT32 tms9995Idle(INT32 cycles)
{
	total_cycles += cycles;

	return cycles;
}

void tms9995Reset()
{
	tms.st = 0;
	tms.flag = 0;
	tms.dec_div = 0;
	tms.mid_flag = 0;
	tms.idle = 0;
	tms.nmi_line = 0;
	tms.int1_line = 0;
	tms.int4_line = 0;

	context_switch(0x0000);

	tms.st = 0;
}

void tms9995SetIRQLine(INT32 line, INT32 state)
{
	INT32 active = (state != CPU_IRQSTATUS_NONE);
	INT32 held = active && (state != CPU_IRQSTATUS_HOLD) && (state != CPU_IRQSTATUS_AUTO);

	switch (line)
	{
		case CPU_IRQLINE_NMI:
			tms.nmi_line = active;
		return;

		case TMS9995_INT1:
			tms.int1_line = held;
			if (active) tms.flag |= FLAG_INT1;
		return;

		case TMS9995_INT4:
			if (tms.flag & FLAG_EVENT) {
				if (active) decrement();
				return;
			}
			tms.int4_line = held;
			if (active) tms.flag |= FLAG_INT4;
		return;
	}
}

void tms9995SetAutoWait(INT32 enable)
{
	auto_wait = enable ? 1 : 0;
}

void tms9995Init()
{
	memset (&tms, 0, sizeof(tms));
	memset (mem_map_read, 0, sizeof(mem_map_read));
	memset (mem_map_write, 0, sizeof(mem_map_write));

	total_cycles = 0;
	cycles_to_run = icount = 0;
	auto_wait = 0;

	read_byte = dummy_read;
	write_byte = dummy_write;
	cru_read = NULL;
	cru_write = NULL;

	CpuCheatRegister(0, &TMS9995Config);
}

void tms9995Exit()
{
	read_byte = NULL;
	write_byte = NULL;
	cru_read = NULL;
	cru_write = NULL;
}

void tms9995Open(INT32)
{
}

void tms9995Close()
{
}

INT32 tms9995GetActive()
{
	return 0;
}

void tms9995MapMemory(UINT8 *ptr, UINT16 start, UINT16 end, INT32 flags)
{
	for (INT32 i = start >> 8; i <= (end >> 8); i++)
	{
		UINT8 *p = ptr ? (ptr + ((i << 8) - start)) : NULL;

		if (flags & MAP_READ) mem_map_read[i] = p;
		if (flags & MAP_WRITE) mem_map_write[i] = p;
	}
}

void tms9995SetReadHandler(UINT8 (*handler)(UINT16))
{
	read_byte = handler ? handler : dummy_read;
}

void tms9995SetWriteHandler(void (*handler)(UINT16, UINT8))
{
	write_byte = handler ? handler : dummy_write;
}

void tms9995SetCRUReadHandler(UINT8 (*handler)(UINT16))
{
	cru_read = handler;
}

void tms9995SetCRUWriteHandler(void (*handler)(UINT16, UINT8))
{
	cru_write = handler;
}

UINT16 tms9995GetPC()
{
	return tms.pc;
}

UINT8 tms9995ReadByte(UINT16 address)
{
	if (is_onchip(address)) {
		if (is_decrementer(address)) return (address & 1) ? (tms.dec_value & 0xff) : (tms.dec_value >> 8);
		return tms.ram[address & 0xff];
	}

	return bus_read(address);
}

void tms9995WriteByte(UINT16 address, UINT8 data)
{
	if (is_onchip(address)) {
		if (!is_decrementer(address)) tms.ram[address & 0xff] = data;
		return;
	}

	bus_write(address, data);
}

void tms9995WriteROM(UINT32 address, UINT8 data)
{
	address &= 0xffff;

	if (is_onchip(address)) {
		tms9995WriteByte(address, data);
		return;
	}

	UINT8 *r = mem_map_read[address >> 8];
	UINT8 *w = mem_map_write[address >> 8];

	if (r) r[address & 0xff] = data;
	if (w && w != r) w[address & 0xff] = data;
	if (!r && !w) write_byte(address, data);
}

static UINT8 tms9995CheatRead(UINT32 address)
{
	return tms9995ReadByte(address);
}

static void core_set_irq(INT32 /*cpu*/, INT32 line, INT32 state)
{
	tms9995SetIRQLine(line, state);
}

INT32 tms9995Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&tms, sizeof(tms), "TMS9995 Regs");
		SCAN_VAR(total_cycles);
	}

	return 0;
}

struct cpu_core_config TMS9995Config =
{
	"TMS9995",
	tms9995Open,
	tms9995Close,
	tms9995CheatRead,
	tms9995WriteROM,
	tms9995GetActive,
	tms9995TotalCycles,
	tms9995NewFrame,
	tms9995Idle,
	core_set_irq,
	tms9995Run,
	tms9995RunEnd,
	tms9995Reset,
	tms9995Scan,
	tms9995Exit,
	0x10000,
	0
};
