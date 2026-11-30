// license:BSD-3-Clause
// copyright-holders:Angelo Salese, ElSemi, Ville Linde, Matthew Daniels
//
// Fujitsu MB86235 (TGPx4) - interpreter ported from MAME (src/devices/cpu/mb86235)
//
// The program space holds 0x1000 64-bit words, the A and B buses each have
// 0x400 dwords of internal RAM. A-bus accesses at 0x400 and up go to the
// external bus, banked by EB.

#include "burnint.h"
#include "mb86235_intf.h"
#include <math.h>

#define AD  0x00000001
#define AU  0x00000002
#define AV  0x00000004
#define AZ  0x00000008
#define AN  0x00000010
#define ZC  0x00000100
#define IL  0x00000200
#define NR  0x00000400
#define ZD  0x00000800
#define RP  0x00004000
#define LP  0x00008000
#define MD  0x00010000
#define MU  0x00020000
#define MV  0x00040000
#define MZ  0x00080000
#define MN  0x00100000
#define F0  0x10000000
#define F1  0x20000000
#define F2  0x40000000

struct mb86235_regs {
	UINT32 pc, delay_pc, ppc;
	UINT32 aa[8], ab[8], ma[8], mb[8], ar[8];
	UINT32 sp, eb, eo, rpc, lpc, prp, pwp;
	UINT32 pr[24];
	UINT32 mod, st;
	UINT32 pcp, pcs[4];
	UINT32 pdr, ddr;
	UINT32 stall_pc;
	UINT8 has_stalled;
	UINT8 delay_slot;
	UINT8 halt;
	UINT32 ram_a[0x400];
	UINT32 ram_b[0x400];
	INT32 total_cycles;
};

static mb86235_regs core;

static INT32 icount;
static INT32 cycles_to_run;
static INT32 end_run;

static UINT64 *program = NULL;
static UINT32 (*ext_read)(UINT32) = NULL;
static void (*ext_write)(UINT32, UINT32) = NULL;
static UINT32 (*fifo_read)() = NULL;
static void (*fifo_write)(UINT32) = NULL;
static INT32 (*fifo_status)(INT32) = NULL;
static void (*fifo_clear)(INT32) = NULL;

#define FSET(f) core.st |= (f)
#define FCLR(f) core.st &= ~(f)

static inline float u2f(UINT32 v) { union { UINT32 u; float f; } x; x.u = v; return x.f; }
static inline UINT32 f2u(float v) { union { UINT32 u; float f; } x; x.f = v; return x.u; }

static inline UINT32 external_read(UINT32 a) { return ext_read ? ext_read(a & 0xffffff) : 0; }
static inline void external_write(UINT32 a, UINT32 d) { if (ext_write) ext_write(a & 0xffffff, d); }

static void handle_single_step_execution()
{
	if (core.has_stalled)
		return;

	if (core.st & RP) {
		--core.rpc;
		if (core.rpc == 1)
			FCLR(RP);
	} else {
		core.pc++;
	}
}

static inline INT32 check_previous_op_stall()
{
	return core.has_stalled && (core.st & RP) == 0;
}

static inline void increment_pwp() { if (++core.pwp >= 24) core.pwp = 0; }
static inline void increment_prp() { if (++core.prp >= 24) core.prp = 0; }
static inline void decrement_prp() { if (core.prp == 0) core.prp = 24; core.prp--; }

static inline UINT32 modmask(INT32 isbbus)
{
	return 0x1ff >> (7 - (isbbus ? ((core.mod >> 8) & 7) : ((core.mod >> 12) & 7)));
}

static UINT32 decode_ea(UINT8 mode, UINT8 rx, UINT8 ry, UINT16 disp, INT32 isbbus)
{
	UINT32 res;

	switch (mode) {
		case 0x00: return core.ar[rx];
		case 0x01:
			res = core.ar[rx];
			if (!core.has_stalled) core.ar[rx] = (core.ar[rx] + 1) & 0x3fff;
			return res;
		case 0x02:
			res = core.ar[rx];
			if (!core.has_stalled) core.ar[rx] = (core.ar[rx] - 1) & 0x3fff;
			return res;
		case 0x03:
			res = core.ar[rx];
			if (!core.has_stalled) core.ar[rx] = (core.ar[rx] + disp) & 0x3fff;
			return res;
		case 0x04: return core.ar[rx] + core.ar[ry];
		case 0x05:
			res = core.ar[ry];
			if (!core.has_stalled) core.ar[ry] = (core.ar[ry] + 1) & 0x3fff;
			return core.ar[rx] + res;
		case 0x06:
			res = core.ar[ry];
			if (!core.has_stalled) core.ar[ry] = (core.ar[ry] - 1) & 0x3fff;
			return core.ar[rx] + res;
		case 0x07:
			res = core.ar[ry];
			if (!core.has_stalled) core.ar[ry] = (core.ar[ry] + disp) & 0x3fff;
			return core.ar[rx] + res;
		case 0x08: return core.ar[rx] + (isbbus ? (core.ar[ry] & 0x7f) : (core.ar[ry] >> 7));
		case 0x09: return core.ar[rx] + (isbbus ? (core.ar[ry] >> 7) : (core.ar[ry] & 0x7f));
		case 0x0a: return core.ar[rx] + disp;
		case 0x0b: return core.ar[rx] + core.ar[ry] + disp;
		case 0x0d:
			res = core.ar[ry] & modmask(isbbus);
			if (!core.has_stalled) core.ar[ry] = (core.ar[ry] + 1) & 0x3fff;
			return core.ar[rx] + res;
		case 0x0e:
			res = core.ar[ry] & modmask(isbbus);
			if (!core.has_stalled) core.ar[ry] = (core.ar[ry] - 1) & 0x3fff;
			return core.ar[rx] + res;
		case 0x0f:
			res = core.ar[ry] & modmask(isbbus);
			if (!core.has_stalled) core.ar[ry] = (core.ar[ry] + disp) & 0x3fff;
			return core.ar[rx] + res;
	}

	return 0;
}

static inline UINT32 read_abus(UINT32 addr)
{
	if ((addr & 0x3fff) >= 0x400)
		return external_read((addr & 0x3fff) + (core.eb & 0xffc000));

	return core.ram_a[addr & 0x3ff];
}

static inline UINT32 read_bbus(UINT32 addr)
{
	return core.ram_b[addr & 0x3ff];
}

static inline void write_abus(UINT32 addr, UINT32 data)
{
	if ((addr & 0x3fff) >= 0x400)
		external_write((addr & 0x3fff) + (core.eb & 0xffc000), data);
	else
		core.ram_a[addr & 0x3ff] = data;
}

static inline void write_bbus(UINT32 addr, UINT32 data)
{
	core.ram_b[addr & 0x3ff] = data;
}

// ALU

static inline void set_alu_flagsd(UINT32 val)
{
	FCLR(AN | AZ);
	if (val & 0x80000000) FSET(AN);
	if (val == 0) FSET(AZ);
}

static inline void set_alu_flagsf(float val)
{
	FCLR(AN | AZ);
	if (val < 0.0f) FSET(AN);
	if (val == 0.0f) FSET(AZ);
}

static inline void set_alu_flagsi(INT32 val)
{
	FCLR(AN | AZ);
	if (val < 0) FSET(AN);
	if (val == 0) FSET(AZ);
}

static inline UINT32 get_prx(UINT8 which)
{
	UINT32 res = core.pr[core.prp];

	switch (which & 7) {
		case 1: increment_prp(); break;
		case 2: decrement_prp(); break;
		case 3: core.prp = 0; break;
	}

	return res;
}

static inline UINT32 get_constfloat(UINT8 which)
{
	static const float float_table[8] = { -1.0f, 0.0f, 0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 5.0f };
	return f2u(float_table[which & 7]);
}

static inline UINT32 get_constint(UINT8 which)
{
	switch (which & 7) {
		case 1: return 1;
		case 2: return 0xffffffff;
	}

	return 0;
}

static inline UINT32 get_alureg(UINT8 which, INT32 isfloatop)
{
	switch (which >> 3) {
		case 0: return core.aa[which & 7];
		case 1: return core.ab[which & 7];
		case 2: return get_prx(which & 7);
	}

	return isfloatop ? get_constfloat(which & 7) : get_constint(which & 7);
}

static inline UINT32 get_mulreg(UINT8 which, INT32 isfloatop)
{
	switch (which >> 3) {
		case 0: return core.ma[which & 7];
		case 1: return core.mb[which & 7];
		case 2: return get_prx(which & 7);
	}

	return isfloatop ? get_constfloat(which & 7) : get_constint(which & 7);
}

static inline void set_alureg(UINT8 which, UINT32 value)
{
	switch (which >> 3) {
		case 0: core.ma[which & 7] = value; break;
		case 1: core.mb[which & 7] = value; break;
		case 2: core.aa[which & 7] = value; break;
		case 3: core.ab[which & 7] = value; break;
	}
}

static void decode_aluop(UINT8 opcode, UINT32 src1, UINT32 src2, UINT8 imm, UINT8 dst_which)
{
	switch (opcode) {
		case 0x00: // FADD
		case 0x01: // FADDZ
		case 0x02: // FSUB
		case 0x03: // FSUBZ
		{
			float f1 = u2f(src1);
			float f2 = u2f(src2);
			float d = (opcode & 2) ? (f2 - f1) : (f1 + f2);

			if (opcode & 1) {
				FCLR(ZC);
				if (d < 0.0f) {
					FSET(ZC);
					d = 0.0f;
				}
			}

			set_alu_flagsf(d);
			set_alureg(dst_which, f2u(d));
			break;
		}

		case 0x04: // FCMP
		case 0x06: // FABC
		{
			float f1 = u2f(src1);
			float f2 = u2f(src2);
			float d = (opcode & 2) ? (fabsf(f2) - fabsf(f1)) : (f2 - f1);
			set_alu_flagsf(d);
			break;
		}

		case 0x05: // FABS
		{
			float d = fabsf(u2f(src1));
			set_alu_flagsf(d);
			set_alureg(dst_which, f2u(d));
			break;
		}

		case 0x07: // NOP
			break;

		case 0x08: // FEA
		case 0x09: // FES
		{
			UINT32 exp = (src1 >> 23) & 0xff;
			src1 &= ~0x7f800000;
			if (opcode & 1) exp -= imm;
			else exp += imm;
			src1 |= (exp & 0xff) << 23;
			set_alu_flagsd(src1);
			set_alureg(dst_which, src1);
			break;
		}

		case 0x0a: // FRCP
		{
			float f = u2f(src1);
			FCLR(ZD);
			if (f == 0.0f) FSET(ZD);
			f = 1.0f / f;
			set_alu_flagsf(f);
			set_alureg(dst_which, f2u(f));
			break;
		}

		case 0x0b: // FRSQ
		{
			float f = u2f(src1);
			FCLR(NR);
			if (f <= 0.0f) FSET(NR);
			f = 1.0f / sqrtf(f);
			set_alu_flagsf(f);
			set_alureg(dst_which, f2u(f));
			break;
		}

		case 0x0c: // FLOG
		{
			float f = u2f(src1);
			FCLR(IL);
			if (f <= 0.0f) FSET(IL);
			f = (float)log(f) / 0.301030f;
			set_alu_flagsf(f);
			set_alureg(dst_which, f2u(f));
			break;
		}

		case 0x0d: // CIF
		{
			float f = (float)(INT32)src1;
			set_alu_flagsf(f);
			set_alureg(dst_which, f2u(f));
			break;
		}

		case 0x0e: // CFI
		{
			INT32 v = (INT32)u2f(src1);
			set_alu_flagsi(v);
			set_alureg(dst_which, (UINT32)v);
			break;
		}

		case 0x0f: // CFIB
		{
			float f = u2f(src1);
			UINT32 res = (f < 0.0f) ? 0 : ((f >= 4294967296.0f) ? 0xffffffff : (UINT32)f);
			if (f < 0.0f) FSET(AU);
			FCLR(AZ);
			if (res == 0) FSET(AZ);
			if (res > 0xff) {
				FSET(AV);
				res = 0xff;
			}
			set_alureg(dst_which, res);
			break;
		}

		case 0x10: // ADD
		case 0x11: // ADDZ
		case 0x12: // SUB
		case 0x13: // SUBZ
		{
			UINT32 r = (opcode & 2) ? (src2 - src1) : (src1 + src2);
			INT32 res = (INT32)r;

			if (opcode & 1) {
				FCLR(ZC);
				if (res < 0) {
					FSET(ZC);
					res = 0;
				}
			}
			set_alu_flagsi(res);
			set_alureg(dst_which, (UINT32)res);
			break;
		}

		case 0x14: // CMP
			set_alu_flagsi((INT32)(src2 - src1));
			break;

		case 0x15: // ABS
			if (src1 & 0x80000000) src1 = 0 - src1;
			set_alu_flagsd(src1);
			set_alureg(dst_which, src1);
			break;

		case 0x16: // ATR
		case 0x17: // ATRZ
			if (opcode & 1) {
				FCLR(ZC);
				if (src1 & 0x80000000) {
					FSET(ZC);
					src1 = 0;
				}
			}
			set_alureg(dst_which, src1);
			break;

		case 0x18: src1 &= src2; set_alu_flagsd(src1); set_alureg(dst_which, src1); break; // AND
		case 0x19: src1 |= src2; set_alu_flagsd(src1); set_alureg(dst_which, src1); break; // OR
		case 0x1a: src1 ^= src2; set_alu_flagsd(src1); set_alureg(dst_which, src1); break; // XOR
		case 0x1b: src1 = ~src1; set_alu_flagsd(src1); set_alureg(dst_which, src1); break; // NOT

		case 0x1c: // LSR
			src1 = (imm < 32) ? (src1 >> imm) : 0;
			set_alu_flagsd(src1);
			set_alureg(dst_which, src1);
			break;

		case 0x1d: // LSL
			src1 = (imm < 32) ? (src1 << imm) : 0;
			set_alu_flagsd(src1);
			set_alureg(dst_which, src1);
			break;

		case 0x1e: // ASR
		{
			INT32 res = (INT32)src1 >> ((imm < 32) ? imm : 31);
			set_alu_flagsi(res);
			set_alureg(dst_which, (UINT32)res);
			break;
		}

		case 0x1f: // ASL
		{
			INT32 res = (INT32)((imm < 32) ? (src1 << imm) : 0);
			set_alu_flagsi(res);
			set_alureg(dst_which, (UINT32)res);
			break;
		}
	}
}

static void decode_mulop(INT32 isfmul, UINT32 src1, UINT32 src2, UINT8 dst_which)
{
	if (isfmul) {
		float res = u2f(src1) * u2f(src2);
		UINT32 r = f2u(res);
		UINT32 mag = r & 0x7fffffff;
		FCLR(MN | MZ | MD); // MV and MU are sticky
		if (res < 0.0f) FSET(MN);
		if (res == 0.0f) FSET(MZ);
		if (mag == 0x7f800000) FSET(MV);
		if (mag < 0x00800000) FSET(MU);
		if (mag > 0x7f800000) FSET(MD);
		set_alureg(dst_which, r);
	} else {
		INT32 res = (INT32)((UINT32)((INT32)src1 * (INT64)(INT32)src2));
		FCLR(MN | MZ);
		if (res < 0) FSET(MN);
		if (res == 0) FSET(MZ);
		set_alureg(dst_which, (UINT32)res);
	}
}

#define GETAOP(x)	((UINT8)((x >> 56) & 0x1f))
#define GETAI1(x)	((UINT8)((x >> 52) & 0x0f))
#define GETAI2(x)	((UINT8)((x >> 47) & 0x1f))
#define GETAO(x)	((UINT8)((x >> 42) & 0x1f))

#define GETMOP(x)	((UINT8)((x >> 41) & 0x01))
#define GETMI1(x)	((UINT8)((x >> 37) & 0x0f))
#define GETMI2(x)	((UINT8)((x >> 32) & 0x1f))
#define GETMO(x)	((UINT8)((x >> 27) & 0x1f))

#define OPBIT(x, n)	((INT32)((x >> (n)) & 1))

static inline INT32 get_alu_second_src(UINT8 which)
{
	if ((which & 0x1c) == 0x1c) return 0;	// shifts
	if ((which & 0x1e) == 0x16) return 0;	// ATRx
	if ((which & 0x0f) == 0x05) return 0;	// ABS/FABS
	if ((which & 0x18) == 0x08) return 0;	// one operand float ops
	return 1;
}

static void do_alu1(UINT64 op)
{
	if (core.has_stalled)
		return;

	if (OPBIT(op, 41)) {
		UINT8 aluop = GETAOP(op);
		UINT32 alusrc1 = get_alureg(GETAI1(op), 0);
		UINT32 alusrc2 = get_alu_second_src(aluop) ? get_alureg(GETAI2(op), (aluop & 0x10) == 0) : 0;
		decode_aluop(aluop, alusrc1, alusrc2, GETAI2(op), GETAO(op));
	} else {
		INT32 isfmul = GETAOP(op) != 0;
		UINT32 mulsrc1 = get_mulreg(GETAI1(op), 0);
		UINT32 mulsrc2 = get_mulreg(GETAI2(op), isfmul);
		decode_mulop(isfmul, mulsrc1, mulsrc2, GETAO(op));
	}
}

static void do_alu2(UINT64 op)
{
	if (core.has_stalled)
		return;

	UINT8 aluop = GETAOP(op);
	UINT32 alusrc1 = get_alureg(GETAI1(op), 0);
	UINT32 alusrc2 = get_alu_second_src(aluop) ? get_alureg(GETAI2(op), (aluop & 0x10) == 0) : 0;

	INT32 isfmul = GETMOP(op) != 0;
	UINT32 mulsrc1 = get_mulreg(GETMI1(op), 0);
	UINT32 mulsrc2 = get_mulreg(GETMI2(op), isfmul);

	decode_aluop(aluop, alusrc1, alusrc2, GETAI2(op), GETAO(op));
	decode_mulop(isfmul, mulsrc1, mulsrc2, GETMO(op));
}

// transfers

static UINT32 get_transfer_reg(UINT8 which)
{
	switch (which >> 3) {
		case 0: return core.ma[which & 7];
		case 1: return core.aa[which & 7];
		case 2:
			switch (which & 7) {
				case 0: return core.eb;
				case 1: return core.eb >> 14;
				case 2: return core.eb & 0x3fff;
				case 3: return core.eo;
				case 4: return core.sp;
				case 5: return core.st;
				case 6: return core.mod;
				case 7: return core.lpc;
			}
			break;
		case 3: return core.ar[which & 7];
		case 4: return core.mb[which & 7];
		case 5: return core.ab[which & 7];
		case 6:
			switch (which & 7) {
				case 0: return core.pr[core.prp];
				case 1: { // FI
					UINT32 res = fifo_read ? fifo_read() : 0;
					if (core.has_stalled && (core.st & RP) == 0)
						core.stall_pc = core.ppc;
					return res;
				}
				case 4: return core.pdr;
				case 5: return core.ddr;
				case 6: return core.prp;
				case 7: return core.pwp;
			}
			break;
	}

	return 0;
}

static void set_transfer_reg(UINT8 which, UINT32 value)
{
	switch (which >> 3) {
		case 0: core.ma[which & 7] = value; break;
		case 1: core.aa[which & 7] = value; break;
		case 2:
			switch (which & 7) {
				case 0: core.eb = value; break;
				case 1: core.eb = (core.eb & 0x3fff) | (value << 14); break;
				case 2: core.eb = (core.eb & 0xffc000) | (value & 0x3fff); break;
				case 3: core.eo = value; break;
				case 4: core.sp = value; break;
				case 5: core.st = value; break;
				case 6: core.mod = value; break;
				case 7: core.lpc = value; break;
			}
			break;
		case 3: core.ar[which & 7] = value & 0x3fff; break;
		case 4: core.mb[which & 7] = value; break;
		case 5: core.ab[which & 7] = value; break;
		case 6:
			switch (which & 7) {
				case 0:
					core.pr[core.pwp] = value;
					if (!core.has_stalled) increment_pwp();
					break;
				case 2: // FO0
				case 3: // FO1
					if (fifo_write) fifo_write(value);
					break;
				case 4: core.pdr = value; break;
				case 5: core.ddr = value; break;
				case 6: if (value < 24) core.prp = value; break;
				case 7: if (value < 24) core.pwp = value; break;
			}
			break;
	}
}

static inline INT32 sext6(UINT32 v)
{
	v &= 0x3f;
	return (v & 0x20) ? (INT32)v - 0x40 : (INT32)v;
}

// double transfer type 1
static void do_alu2_trans2_1(UINT64 op)
{
	UINT8 sd = (op >> 25) & 3;
	UINT32 ares = 0, bres = 0;

	switch (sd) {
		case 0:
		case 1:
			ares = get_transfer_reg((op >> 20) & 0x1f);
			bres = get_transfer_reg(((op >> 10) & 0xf) | 0x20);
			break;
		case 2: {
			UINT32 addr = decode_ea(op & 0xf, (op >> 17) & 7, (op >> 14) & 7, 0, 0);
			ares = read_abus(addr);
			addr = decode_ea(op & 0xf, (op >> 7) & 7, (op >> 4) & 7, 0, 1);
			bres = read_bbus(addr);
			break;
		}
	}

	do_alu2(op);

	switch (sd) {
		case 0:
		case 2:
			set_transfer_reg((op >> 20) & 0x1f, ares);
			set_transfer_reg(((op >> 10) & 0xf) | 0x20, bres);
			break;
		case 1: {
			UINT32 addr = decode_ea(op & 0xf, (op >> 17) & 7, (op >> 14) & 7, 0, 0);
			write_abus(addr, ares);
			addr = decode_ea(op & 0xf, (op >> 7) & 7, (op >> 4) & 7, 0, 1);
			write_bbus(addr, bres);
			break;
		}
	}
}

// transfer type 1
static void do_alu2_trans1_1(UINT64 op)
{
	UINT8 sr, dr;
	UINT32 res;

	if (OPBIT(op, 26)) { // external transfer
		if (OPBIT(op, 25)) { // ext -> int
			res = external_read(core.eb + core.eo);

			do_alu2(op);

			dr = (op >> 12) & 0x7f;
			if (dr & 0x40) {
				INT32 isbbus = (dr & 0x20) == 0x20;
				UINT32 addr = decode_ea(op & 0xf, dr & 7, (op >> 4) & 7, (op >> 7) & 0x1f, isbbus) & 0x3ff;
				if (isbbus) write_bbus(addr, res);
				else write_abus(addr, res);
			} else {
				set_transfer_reg(dr, res);
			}

			core.eo += sext6(op >> 19);
		} else { // int -> ext
			sr = (op >> 12) & 0x7f;
			if (sr & 0x40) {
				INT32 isbbus = (sr & 0x20) == 0x20;
				UINT32 addr = decode_ea(op & 0xf, sr & 7, (op >> 4) & 7, (op >> 7) & 0x1f, isbbus) & 0x3ff;
				res = isbbus ? read_bbus(addr) : read_abus(addr);
			} else {
				res = get_transfer_reg(sr);
			}

			do_alu2(op);

			external_write(core.eb + core.eo, res);

			core.eo += sext6(op >> 19);
		}
	} else {
		sr = (op >> 19) & 0x7f;
		if (sr & 0x40) {
			if (sr == 0x58) {
				res = op & 0xfff;
			} else {
				INT32 isbbus = (sr & 0x20) == 0x20;
				UINT32 addr = decode_ea(op & 0xf, sr & 7, (op >> 4) & 7, (op >> 7) & 0x1f, isbbus);
				res = isbbus ? read_bbus(addr) : read_abus(addr);
			}
		} else {
			res = get_transfer_reg(sr);
		}

		do_alu2(op);

		dr = (op >> 12) & 0x7f;
		if (dr & 0x40) {
			INT32 isbbus = (dr & 0x20) == 0x20;
			UINT32 addr = decode_ea(op & 0xf, dr & 7, (op >> 4) & 7, (op >> 7) & 0x1f, isbbus);
			if (isbbus) write_bbus(addr, res);
			else write_abus(addr, res);
		} else {
			set_transfer_reg(dr, res);
		}
	}
}

// double transfer type 2
static void do_alu1_trans2_2(UINT64 op)
{
	UINT8 sda = (op >> 38) & 3;
	UINT8 sdb = (op >> 18) & 3;
	UINT32 ares = 0, bres = 0;

	switch (sda) {
		case 0:
		case 1:
			ares = get_transfer_reg((op >> 33) & 0x1f);
			break;
		case 2:
			ares = read_abus(decode_ea((op >> 20) & 0xf, (op >> 30) & 7, (op >> 27) & 7, (op >> 24) & 7, 0));
			break;
	}

	switch (sdb) {
		case 0:
		case 1:
			bres = get_transfer_reg(((op >> 13) & 0x1f) | 0x20);
			break;
		case 2:
			bres = read_bbus(decode_ea(op & 0xf, (op >> 10) & 7, (op >> 7) & 7, (op >> 4) & 7, 1));
			break;
	}

	do_alu1(op);

	switch (sda) {
		case 0:
		case 2:
			set_transfer_reg((op >> 28) & 0x1f, ares);
			break;
		case 1:
			write_abus(decode_ea((op >> 20) & 0xf, (op >> 30) & 7, (op >> 27) & 7, (op >> 24) & 7, 0), ares);
			break;
	}

	switch (sdb) {
		case 0:
		case 2:
			set_transfer_reg(((op >> 8) & 0x1f) | 0x20, bres);
			break;
		case 1:
			write_bbus(decode_ea(op & 0xf, (op >> 10) & 7, (op >> 7) & 7, (op >> 4) & 7, 1), bres);
			break;
	}
}

// transfer type 2
static void do_alu1_trans1_2(UINT64 op)
{
	UINT8 sr, dr;
	UINT32 res;

	if (OPBIT(op, 38)) { // external transfer
		if (OPBIT(op, 37)) { // ext -> int
			res = external_read(core.eb + core.eo);

			do_alu1(op);

			dr = (op >> 24) & 0x7f;
			if (dr & 0x40) {
				INT32 isbbus = (dr & 0x20) == 0x20;
				UINT32 addr = decode_ea(op & 0xf, dr & 7, (op >> 4) & 7, (op >> 7) & 0x3fff, isbbus) & 0x3ff;
				if (isbbus) write_bbus(addr, res);
				else write_abus(addr, res);
			} else {
				set_transfer_reg(dr, res);
			}

			core.eo += sext6(op >> 31);
		} else { // int -> ext
			sr = (op >> 24) & 0x7f;
			if (sr & 0x40) {
				if (sr == 0x58) {
					res = op & 0xffffff;
				} else {
					INT32 isbbus = (sr & 0x20) == 0x20;
					UINT32 addr = decode_ea(op & 0xf, sr & 7, (op >> 4) & 7, (op >> 7) & 0x3fff, isbbus) & 0x3ff;
					res = isbbus ? read_bbus(addr) : read_abus(addr);
				}
			} else {
				res = get_transfer_reg(sr);
			}

			do_alu1(op);

			external_write(core.eb + core.eo, res);

			core.eo += sext6(op >> 31);
		}
	} else {
		sr = (op >> 31) & 0x7f;
		if (sr & 0x40) {
			if (sr == 0x58) {
				res = op & 0xffffff;
			} else {
				INT32 isbbus = (sr & 0x20) == 0x20;
				UINT32 addr = decode_ea(op & 0xf, sr & 7, (op >> 4) & 7, (op >> 7) & 0x3fff, isbbus);
				res = isbbus ? read_bbus(addr) : read_abus(addr);
			}
		} else {
			res = get_transfer_reg(sr);
		}

		do_alu1(op);

		dr = (op >> 24) & 0x7f;
		if (dr & 0x40) {
			INT32 isbbus = (dr & 0x20) == 0x20;
			UINT32 addr = decode_ea(op & 0xf, dr & 7, (op >> 4) & 7, (op >> 7) & 0x3fff, isbbus);
			if (isbbus) write_bbus(addr, res);
			else write_abus(addr, res);
		} else {
			set_transfer_reg(dr, res);
		}
	}
}

// transfer type 3
static void do_trans1_3(UINT64 op)
{
	UINT8 dr = (op >> 19) & 0x7f;
	UINT32 imm = (UINT32)(op >> 27);

	if (dr & 0x40) {
		INT32 isbbus = (dr & 0x20) == 0x20;
		UINT32 addr = decode_ea(op & 0xf, dr & 7, (op >> 4) & 7, (op >> 7) & 0xfff, isbbus);
		if (isbbus) write_bbus(addr, imm);
		else write_abus(addr, imm);
	} else {
		set_transfer_reg(dr, imm);
	}
}

// control

static inline void push_pc(UINT32 pcval)
{
	core.pcs[core.pcp++] = pcval;
	core.pcp &= 3;
}

static inline UINT32 pop_pc()
{
	core.pcp = (core.pcp - 1) & 3;
	return core.pcs[core.pcp];
}

static UINT32 do_control_dst(UINT64 op)
{
	UINT32 addr = 0;

	switch ((op >> 13) & 7) {
		case 0: addr = op & 0xfff; break;
		case 1: addr = core.ar[(op >> 6) & 7]; break;
		case 2: addr = OPBIT(op, 11) ? core.ab[(op >> 6) & 7] : core.aa[(op >> 6) & 7]; break;
		case 3: addr = OPBIT(op, 11) ? core.mb[(op >> 6) & 7] : core.ma[(op >> 6) & 7]; break;
		case 4: addr = read_abus(op & 0x3ff); break;
		case 5: addr = read_bbus(op & 0x3ff); break;
		case 6: addr = read_abus(core.ar[(op >> 6) & 7]); break;
		case 7: addr = read_bbus(core.ar[(op >> 6) & 7]); break;
	}

	if (OPBIT(op, 12)) {
		icount--;
		return (core.pc + addr) & 0xfff;
	}

	return addr & 0xfff;
}

static inline void set_mod(UINT16 mod1, UINT16 mod2)
{
	core.mod &= ~mod1;
	core.mod |= mod2;
}

static INT32 decode_branch_jump(UINT8 which)
{
	if (which < 19) {
		static const UINT32 condition_table[19] = { MN, MZ, MV, MU, ZD, NR, IL, ZC, AN, AZ, AV, AU, MD, AD, 0, 0, F0, F1, F2 };
		return (core.st & condition_table[which]) != 0;
	}

	switch (which) {
		case 20: return fifo_status ? fifo_status(MB86235_FIFO_IFF) : 0;
		case 21: return fifo_status ? fifo_status(MB86235_FIFO_IFE) : 1;
		case 22: return fifo_status ? fifo_status(MB86235_FIFO_OFF) : 0;
		case 23: return fifo_status ? fifo_status(MB86235_FIFO_OFE) : 1;
	}

	return 0;
}

static inline void delayed_branch(UINT32 dest)
{
	core.delay_slot = 1;
	core.delay_pc = dest;
}

static void do_alu_control(UINT64 op)
{
	UINT32 cop = (op >> 22) & 0x1f;
	UINT32 ef1 = (op >> 16) & 0x3f;
	UINT16 ef2 = op & 0xffff;

	switch (cop) {
		case 0x00: // NOP
			break;
		case 0x01: // REP
			core.rpc = (ef1 == 0x3f) ? core.ar[(ef2 >> 13) & 7] : ef2;
			FSET(RP);
			break;
		case 0x02: // SETL
			core.lpc = (ef1 == 0x3f) ? core.ar[(ef2 >> 13) & 7] : ef2;
			FSET(LP);
			break;
		case 0x03: // CLRF
			if (fifo_clear) {
				if (ef1 & 1) fifo_clear(MB86235_FIFO_IN);
				if (ef1 & 2) fifo_clear(MB86235_FIFO_OUT);
			}
			break;
		case 0x04: // PUSH
			core.sp = (core.sp - 1) & 0x3ff;
			core.ram_b[core.sp] = get_transfer_reg((ef2 >> 6) & 0x3f);
			break;
		case 0x05: // POP, done once the alu op completes
			break;
		case 0x08: set_mod(0xffff, ef2); break;	// SETM
		case 0x09: set_mod(0x7000, ef2); break;	// SETMCBSA
		case 0x0a: set_mod(0x0e00, ef2); break;	// SETMCBSB
		case 0x0b: set_mod(0x0080, ef2); break;	// SETMRF
		case 0x0c: set_mod(0x0010, ef2); break;	// SETMRDY
		case 0x0d: set_mod(0x0007, ef2); break;	// SETMWAIT

		case 0x10: // DBcc
			if (decode_branch_jump(ef1)) delayed_branch(do_control_dst(op));
			icount--;
			break;
		case 0x11: // DBNcc
			if (!decode_branch_jump(ef1)) delayed_branch(do_control_dst(op));
			icount--;
			break;
		case 0x12: // DJMP
			delayed_branch(do_control_dst(op));
			icount--;
			break;
		case 0x13: // DBLP
			if (core.st & LP) delayed_branch((core.pc + (op & 0xfff)) & 0xfff);
			--core.lpc;
			if (core.lpc == 1) FCLR(LP);
			break;
		case 0x14: // DBBC
			if (!(core.ar[(op >> 13) & 7] & (1 << ((op >> 16) & 0xf)))) delayed_branch((core.pc + (op & 0xfff)) & 0xfff);
			icount -= 2;
			break;
		case 0x15: // DBBS
			if (core.ar[(op >> 13) & 7] & (1 << ((op >> 16) & 0xf))) delayed_branch((core.pc + (op & 0xfff)) & 0xfff);
			icount -= 2;
			break;
		case 0x18: // DCcc
			if (decode_branch_jump(ef1)) {
				delayed_branch(do_control_dst(op));
				push_pc(core.pc + 1);
			}
			icount--;
			break;
		case 0x19: // DCNcc
			if (!decode_branch_jump(ef1)) {
				delayed_branch(do_control_dst(op));
				push_pc(core.pc + 1);
			}
			icount--;
			break;
		case 0x1a: // DCALL
			delayed_branch(do_control_dst(op));
			push_pc(core.pc + 1);
			break;
		case 0x1b: // DRET
			delayed_branch(pop_pc());
			break;
	}

	if (OPBIT(op, 63)) do_alu1(op);
	else do_alu2(op);

	if (cop == 0x05) {
		set_transfer_reg((ef2 >> 6) & 0x3f, core.ram_b[core.sp]);
		core.sp = (core.sp + 1) & 0x3ff;
	}
}

static void execute_op(UINT64 op)
{
	switch ((op >> 61) & 7) {
		case 0: do_alu2_trans2_1(op); break;
		case 1: do_alu2_trans1_1(op); break;
		case 4: do_alu1_trans2_2(op); break;
		case 5: do_alu1_trans1_2(op); break;
		case 2:
		case 6: do_alu_control(op); break;
		case 7: do_trans1_3(op); break;
	}
}

static void execute()
{
	while (icount > 0 && !end_run && !core.halt) {
		UINT32 curpc = check_previous_op_stall() ? core.stall_pc : core.pc;
		UINT64 opcode = program[curpc & 0xfff];

		core.ppc = curpc;

		if (core.delay_slot) {
			core.pc = core.delay_pc;
			core.delay_slot = 0;
		} else {
			handle_single_step_execution();
		}

		core.has_stalled = 0;
		execute_op(opcode);
		icount--;
	}
}

// interface

void mb86235Init()
{
	memset(&core, 0, sizeof(core));
	program = NULL;
	ext_read = NULL;
	ext_write = NULL;
	fifo_read = NULL;
	fifo_write = NULL;
	fifo_status = NULL;
	fifo_clear = NULL;
	icount = cycles_to_run = end_run = 0;
}

void mb86235Exit()
{
	program = NULL;
}

void mb86235Reset()
{
	core.pc = 0;
	core.delay_pc = 0;
	core.ppc = 0;
	core.delay_slot = 0;
	core.has_stalled = 0;
}

INT32 mb86235Run(INT32 nCycles)
{
	if (nCycles <= 0)
		return 0;

	if (core.halt || program == NULL) {
		core.total_cycles += nCycles;
		return nCycles;
	}

	cycles_to_run = nCycles;
	icount = nCycles;
	end_run = 0;

	execute();

	// halted by a fifo during the slice: the rest of it is spent waiting
	INT32 done = (core.halt && !end_run) ? nCycles : (nCycles - icount);

	core.total_cycles += done;
	cycles_to_run = icount = 0;

	return done;
}

void mb86235RunEnd()
{
	end_run = 1;
}

INT32 mb86235Idle(INT32 nCycles)
{
	core.total_cycles += nCycles;
	return nCycles;
}

INT32 mb86235TotalCycles()
{
	return core.total_cycles + (cycles_to_run - icount);
}

void mb86235NewFrame()
{
	core.total_cycles = 0;
}

INT32 mb86235Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		struct BurnArea ba;
		memset(&ba, 0, sizeof(ba));
		ba.Data	  = &core;
		ba.nLen	  = sizeof(core);
		ba.szName = "MB86235 Regs";
		BurnAcb(&ba);
	}

	return 0;
}

UINT32 mb86235GetPC()
{
	return core.pc;
}

void mb86235SetProgram(UINT64 *pProgram)
{
	program = pProgram;
}

void mb86235SetExternalHandlers(UINT32 (*read)(UINT32), void (*write)(UINT32, UINT32))
{
	ext_read = read;
	ext_write = write;
}

void mb86235SetFifoHandlers(UINT32 (*read)(), void (*write)(UINT32), INT32 (*status)(INT32), void (*clear)(INT32))
{
	fifo_read = read;
	fifo_write = write;
	fifo_status = status;
	fifo_clear = clear;
}

void mb86235Stall()
{
	core.has_stalled = 1;
}

void mb86235SetHalt(INT32 nState)
{
	core.halt = nState ? 1 : 0;
}

INT32 mb86235GetHalt()
{
	return core.halt;
}
