// A small x86-64 assembler: the instructions the backend needs, encoded by
// hand (REX, ModRM, SIB, RIP-relative), into a buffer at a known address.
#pragma once

#include "../../core/ir.h"

#include <cstring>
#include <vector>

namespace drc {
namespace x64 {

enum Reg {
	RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI,
	R8, R9, R10, R11, R12, R13, R14, R15
};

enum Cond {
	CC_O, CC_NO, CC_B, CC_AE, CC_E, CC_NE, CC_BE, CC_A,
	CC_S, CC_NS, CC_P, CC_NP, CC_L, CC_GE, CC_LE, CC_G
};

// a memory operand: [base + index * scale + disp], or [rip + target]
struct Mem {
	bool rip;
	int base;
	int index;			// -1: none
	int scale;			// log2: 0..3
	i32 disp;
	u64 target;

	Mem() : rip(false), base(RSP), index(-1), scale(0), disp(0), target(0) {}

	static Mem at(int base, i32 disp) { Mem m; m.base = base; m.disp = disp; return m; }
	static Mem idx(int base, int index, int scale) { Mem m; m.base = base; m.index = index; m.scale = scale; return m; }
	static Mem abs(u64 target) { Mem m; m.rip = true; m.target = target; return m; }
};

// (scoped as in C++11: Alu::Add)
struct Alu {
	enum E { Add = 0, Or = 1, And = 4, Sub = 5, Xor = 6, Cmp = 7 };
	Alu(E e) : v(e) {}
	operator E() const { return v; }
	E v;
};
struct Shift {
	enum E { Rol = 0, Ror = 1, Shl = 4, Shr = 5, Sar = 7 };
	Shift(E e) : v(e) {}
	operator E() const { return v; }
	E v;
};

class Assembler {
public:
	// code is written to buf, and will run at address `origin`
	Assembler(u8* buf, size_t capacity, u64 origin) : buf_(buf), cap_(capacity), origin_(origin), pos_(0), overflow_(false) {}

	size_t size() const { return pos_; }
	bool overflow() const { return overflow_; }
	u64 here() const { return origin_ + pos_; }

	static bool fits_i8(i64 v) { return v >= -128 && v <= 127; }
	static bool fits_i32(i64 v) { return v >= -i64(0x80000000) && v <= i64(0x7fffffff); }
	bool rip_reachable(u64 target, int extra = 16) const
	{
		const i64 d = i64(target) - i64(here());
		return fits_i32(d + extra) && fits_i32(d - extra - 64);
	}

	// --- moves ---
	void mov(int size, int dst, int src)		// reg <- reg (size 32 or 64)
	{
		if (size == 64) op_rr(0x89, true, src, dst);
		else op_rr(0x89, false, src, dst);
	}
	void mov_imm32(int dst, u32 imm)			// zero-extends to 64
	{
		rex(false, 0, 0, dst);
		byte(0xB8 + (dst & 7));
		dword(imm);
	}
	void mov_imm64(int dst, u64 imm)
	{
		if (imm <= 0xffffffffULL) return mov_imm32(dst, u32(imm));
		rex(true, 0, 0, dst);
		byte(0xB8 + (dst & 7));
		qword(imm);
	}
	void load(int size, int dst, const Mem& m)	// zero-extends 8/16
	{
		switch (size) {
			case 8:  op_rm2(0x0F, 0xB6, false, dst, m, 0); break;
			case 16: op_rm2(0x0F, 0xB7, false, dst, m, 0); break;
			case 32: op_rm(0x8B, false, dst, m, 0); break;
			default: op_rm(0x8B, true, dst, m, 0); break;
		}
	}
	void store(int size, const Mem& m, int src)
	{
		switch (size) {
			case 8:  op_rm(0x88, false, src, m, 0, true); break;
			case 16: byte(0x66); op_rm(0x89, false, src, m, 0); break;
			case 32: op_rm(0x89, false, src, m, 0); break;
			default: op_rm(0x89, true, src, m, 0); break;
		}
	}
	void store_imm32(const Mem& m, u32 imm)		// mov dword [m], imm32
	{
		op_rm(0xC7, false, 0, m, 4);
		dword(imm);
	}
	void movzx(int dst, int src, int from)		// from 8 or 16, into 32
	{
		rex(false, dst, 0, src, from == 8 && src >= 4);
		byte(0x0F);
		byte(from == 8 ? 0xB6 : 0xB7);
		modrm_rr(dst, src);
	}
	void movsx(int dst, int src, int from)		// from 8 or 16, into 32
	{
		rex(false, dst, 0, src, from == 8 && src >= 4);
		byte(0x0F);
		byte(from == 8 ? 0xBE : 0xBF);
		modrm_rr(dst, src);
	}
	void movsxd(int dst, int src)				// 32 -> 64
	{
		op_rr(0x63, true, dst, src);
	}

	// --- arithmetic ---
	void alu(Alu op, int size, int dst, int src)	// dst op= src
	{
		op_rr(u8(int(op) * 8 + 1), size == 64, src, dst);
	}
	void alu_imm(Alu op, int size, int dst, i32 imm)
	{
		if (fits_i8(imm)) {
			op_rr(0x83, size == 64, int(op), dst);
			byte(u8(imm));
		} else {
			op_rr(0x81, size == 64, int(op), dst);
			dword(u32(imm));
		}
	}
	void alu_rm(Alu op, int size, int dst, const Mem& m)	// dst op= [m]
	{
		op_rm(u8(int(op) * 8 + 3), size == 64, dst, m, 0);
	}
	void alu_mem_imm(Alu op, int size, const Mem& m, i32 imm)
	{
		if (fits_i8(imm)) {
			op_rm(0x83, size == 64, int(op), m, 1);
			byte(u8(imm));
		} else {
			op_rm(0x81, size == 64, int(op), m, 4);
			dword(u32(imm));
		}
	}
	void test(int size, int a, int b) { op_rr(0x85, size == 64, b, a); }
	void test_imm(int size, int r, u32 imm)		// test r, imm32
	{
		op_rr(0xF7, size == 64, 0, r);
		dword(imm);
	}
	// test r8, imm8: ZF as test_imm's for a mask below 0x100 (2-4 bytes, not 6-7)
	void test8_imm(int r, u8 imm)
	{
		if (r == RAX) {
			byte(0xA8);
			byte(imm);
			return;
		}
		rex(false, 0, 0, r, r >= 4);		// (spl..dil take a REX)
		byte(0xF6);
		modrm_rr(0, r);
		byte(imm);
	}
	void imul(int size, int dst, int src)
	{
		rex(size == 64, dst, 0, src);
		byte(0x0F);
		byte(0xAF);
		modrm_rr(dst, src);
	}
	void shift_imm(Shift op, int size, int dst, int count)
	{
		op_rr(0xC1, size == 64, int(op), dst);
		byte(u8(count));
	}
	void shift_cl(Shift op, int size, int dst) { op_rr(0xD3, size == 64, int(op), dst); }
	void not_(int size, int dst) { op_rr(0xF7, size == 64, 2, dst); }
	void neg(int size, int dst) { op_rr(0xF7, size == 64, 3, dst); }
	void setcc(Cond cc, int dst)				// dst8 = cc
	{
		rex(false, 0, 0, dst, dst >= 4);
		byte(0x0F);
		byte(u8(0x90 + cc));
		modrm_rr(0, dst);
	}
	void cmov(Cond cc, int size, int dst, int src)
	{
		rex(size == 64, dst, 0, src);
		byte(0x0F);
		byte(u8(0x40 + cc));
		modrm_rr(dst, src);
	}

	// --- scalar SSE2: xmm registers numbered 0-15 like the GPRs ---
	// prefix (0, 0x66, 0xF2, 0xF3), REX, 0F op, modrm (reg, rm)
	void sse(u8 prefix, u8 op, bool w, int reg, int rm)
	{
		if (prefix)
			byte(prefix);
		rex(w, reg, 0, rm);
		byte(0x0F);
		byte(op);
		modrm_rr(reg, rm);
	}
	void movd_to_xmm(int size, int x, int r) { sse(0x66, 0x6E, size == 64, x, r); }	// movd/movq xmm, r
	void movd_from_xmm(int size, int r, int x) { sse(0x66, 0x7E, size == 64, x, r); }	// movd/movq r, xmm
	// addss 58, mulss 59, subss 5C, divss 5E, sqrtss 51 (the sd forms with dbl)
	void sse_arith(u8 op, bool dbl, int dst, int src) { sse(dbl ? 0xF2 : 0xF3, op, false, dst, src); }
	void ucomis(bool dbl, int a, int b) { sse(dbl ? 0x66 : 0, 0x2E, false, a, b); }		// flags of a ? b
	void cvtsi2s(bool dbl, int size, int x, int r) { sse(dbl ? 0xF2 : 0xF3, 0x2A, size == 64, x, r); }
	void cvts2si(bool dbl, bool trunc, int size, int r, int x) { sse(dbl ? 0xF2 : 0xF3, trunc ? 0x2C : 0x2D, size == 64, r, x); }
	void cvts2s(bool from_dbl, int dst, int src) { sse(from_dbl ? 0xF2 : 0xF3, 0x5A, false, dst, src); }	// cvtss2sd / cvtsd2ss
	void xorps(int dst, int src) { sse(0, 0x57, false, dst, src); }

	// --- packed SSE2 (the vectors) ---
	// prefix, REX, 0F op, modrm (reg, [m]); imm_size: an imm8 follows
	void sse_mem(u8 prefix, u8 op, int reg, const Mem& m, int imm_size = 0)
	{
		if (prefix)
			byte(prefix);
		rex(false, reg, index_of(m), m.rip ? 0 : m.base);
		byte(0x0F);
		byte(op);
		modrm_mem(reg, m, imm_size);
	}
	void sse_imm(u8 prefix, u8 op, int reg, int rm, u8 imm) { sse(prefix, op, false, reg, rm); byte(imm); }
	// the shifts by an immediate: 66 0F 71/72/73 /ext ib
	void sse_shift_imm(u8 op, int ext, int x, u8 imm)
	{
		byte(0x66);
		rex(false, 0, 0, x);
		byte(0x0F);
		byte(op);
		modrm_rr(ext, x);
		byte(imm);
	}
	void movdqa(int dst, int src) { if (dst != src) sse(0x66, 0x6F, false, dst, src); }
	void movdqa_load(int x, const Mem& m) { sse_mem(0x66, 0x6F, x, m); }		// aligned
	void movdqu_load(int x, const Mem& m) { sse_mem(0xF3, 0x6F, x, m); }
	void movdqu_store(const Mem& m, int x) { sse_mem(0xF3, 0x7F, x, m); }
	void movdqa_store(const Mem& m, int x) { sse_mem(0x66, 0x7F, x, m); }	// aligned

	// --- raw data (a block's constants) ---
	void align(size_t to) { while ((origin_ + pos_) % to) byte(0); }		// the address
	void data(const void* p, size_t n) { for (size_t i = 0; i < n; i++) byte(static_cast<const u8*>(p)[i]); }

	// --- control ---
	// jumps and calls return the offset of their rel32, for patching
	size_t jcc(Cond cc)
	{
		byte(0x0F);
		byte(u8(0x80 + cc));
		const size_t at = pos_;
		dword(0);
		return at;
	}
	size_t jmp()
	{
		byte(0xE9);
		const size_t at = pos_;
		dword(0);
		return at;
	}
	void patch_rel32(size_t at, size_t target)
	{
		const i32 rel = i32(i64(target) - i64(at + 4));
		if (at + 4 <= cap_)
			memcpy(buf_ + at, &rel, 4);
	}
	void patch_rel32_to(size_t at, u64 target_abs)		// to an absolute address
	{
		const i32 rel = i32(i64(target_abs) - i64(origin_ + at + 4));
		if (at + 4 <= cap_)
			memcpy(buf_ + at, &rel, 4);
	}
	void jmp_reg(int r)
	{
		rex(false, 0, 0, r);
		byte(0xFF);
		modrm_rr(4, r);
	}
	void lea(int dst, const Mem& m)					// lea r64, [m]
	{
		op_rm(0x8D, true, dst, m, 0);
	}
	void lea_disp(int size, int dst, int base, i32 disp)	// dst = base + disp, in 32 (zero-extended) or 64 bits
	{
		op_rm(0x8D, size == 64, dst, Mem::at(base, disp), 0);
	}
	void jmp_mem(const Mem& m)						// jmp qword [m]
	{
		op_rm(0xFF, false, 4, m, 0);
	}
	void cmp8_mem_imm(const Mem& m, u8 imm)			// cmp byte [m], imm8
	{
		op_rm(0x80, false, 7, m, 1);
		byte(imm);
	}
	void call(u64 target)
	{
		const i64 rel = i64(target) - i64(here() + 5);
		if (fits_i32(rel)) {
			byte(0xE8);
			dword(u32(i32(rel)));
		} else {
			mov_imm64(RAX, target);
			byte(0xFF);
			modrm_rr(2, RAX);
		}
	}
	void push(int r) { rex(false, 0, 0, r); byte(u8(0x50 + (r & 7))); }
	void pop(int r)  { rex(false, 0, 0, r); byte(u8(0x58 + (r & 7))); }
	void ret() { byte(0xC3); }
	void sub_rsp_imm32_patchable(size_t& at)	// sub rsp, imm32
	{
		rex(true, 0, 0, RSP);
		byte(0x81);
		modrm_rr(5, RSP);
		at = pos_;
		dword(0);
	}
	void add_rsp_imm32(u32 imm)
	{
		rex(true, 0, 0, RSP);
		byte(0x81);
		modrm_rr(0, RSP);
		dword(imm);
	}
	void patch_u32(size_t at, u32 v)
	{
		if (at + 4 <= cap_)
			memcpy(buf_ + at, &v, 4);
	}

private:
	void byte(u8 b)
	{
		if (pos_ < cap_) buf_[pos_] = b;
		else overflow_ = true;
		pos_++;
	}
	void dword(u32 v) { for (int i = 0; i < 4; i++) byte(u8(v >> (8 * i))); }
	void qword(u64 v) { for (int i = 0; i < 8; i++) byte(u8(v >> (8 * i))); }

	// force: a REX even when empty, to reach spl/bpl/sil/dil as byte registers
	void rex(bool w, int reg, int index, int base, bool force = false)
	{
		const u8 r = u8(0x40 | (w << 3) | (((reg >> 3) & 1) << 2) | (((index >> 3) & 1) << 1) | ((base >> 3) & 1));
		if (r != 0x40 || force)
			byte(r);
	}
	void modrm_rr(int reg, int rm) { byte(u8(0xC0 | ((reg & 7) << 3) | (rm & 7))); }

	void op_rr(u8 opcode, bool w, int reg, int rm)
	{
		rex(w, reg, 0, rm);
		byte(opcode);
		modrm_rr(reg, rm);
	}

	// reg field + memory operand; imm_size: bytes of immediate after it
	static int index_of(const Mem& m) { return (m.rip || m.index < 0) ? 0 : m.index; }

	void op_rm(u8 opcode, bool w, int reg, const Mem& m, int imm_size, bool byte_reg = false)
	{
		rex(w, reg, index_of(m), m.rip ? 0 : m.base, byte_reg && reg >= 4);
		byte(opcode);
		modrm_mem(reg, m, imm_size);
	}
	void op_rm2(u8 op1, u8 op2, bool w, int reg, const Mem& m, int imm_size)
	{
		rex(w, reg, index_of(m), m.rip ? 0 : m.base);
		byte(op1);
		byte(op2);
		modrm_mem(reg, m, imm_size);
	}
	void modrm_mem(int reg, const Mem& m, int imm_size)
	{
		if (m.rip) {
			byte(u8(0x05 | ((reg & 7) << 3)));
			const i64 disp = i64(m.target) - i64(here() + 4 + imm_size);
			dword(u32(i32(disp)));
			return;
		}
		const int base = m.base & 7;
		const bool sib = base == 4 || m.index >= 0;		// rsp, r12, or an index
		const bool no_disp = m.disp == 0 && base != 5;	// rbp, r13 need a disp
		const int mod = no_disp ? 0 : (fits_i8(m.disp) ? 1 : 2);
		byte(u8((mod << 6) | ((reg & 7) << 3) | (sib ? 4 : base)));
		if (sib) {
			const int index = m.index >= 0 ? (m.index & 7) : 4;	// 4: no index
			byte(u8((m.scale << 6) | (index << 3) | base));
		}
		if (mod == 1) byte(u8(m.disp));
		else if (mod == 2) dword(u32(m.disp));
	}

	u8* buf_;
	size_t cap_;
	u64 origin_;
	size_t pos_;
	bool overflow_;
};

} // namespace x64
} // namespace drc
