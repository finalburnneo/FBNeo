// The MIPS III / MIPS IV frontend (R4600, VR5500; little-endian): the
// instruction set in the DSL, and the translation of one of the
// interpreter's blocks into IR (see mips3_drc.h and mips3_jit.cpp).
#pragma once

#include "../../dsl/dsl.h"
#include "../../dsl/decoder.h"
#include "burnint.h"						// the emulator's types, for mips3_drc.h
#include "../../../mips3/mips3_drc.h"

namespace drc {
namespace mips3 {

using namespace drc::dsl;

// the opcodes left to the interpreter's handlers, by primary opcode, and by
// function for SPECIAL / format for COP1 (for the report)
extern u64 g_interpreted[64], g_interpreted_special[64], g_interpreted_cop1[32];
extern u64 g_interpreted_cop0[64];		// by rs; MFC0 by register: 32 + rd

class Mips3Jit : public Frontend {
public:
	explicit Mips3Jit(const Mips3DrcRefs& r);

	// a block of the interpreter (see Mips3DrcTranslate); false if it holds
	// something not translated this way
	bool translate(Block& block, u32 vpage, u32 start, const Mips3DrcEntry* entries, int count, u32 fall, bool chain);
	// exits to a pc known now link straight to the next block (else through the chaining table)
	void set_direct_links(bool on) { direct_links = on; }

	// --- semantics (public for the ISA table) ---
	void SLL(); void SRL(); void SRA(); void SLLV(); void SRLV(); void SRAV();
	void DSLL(); void DSRL(); void DSRA(); void DSLL32(); void DSRL32(); void DSRA32();
	void DSLLV(); void DSRLV(); void DSRAV();
	void MOVZ(); void MOVN(); void JR(); void JALR(); void SYNC();
	void MFHI(); void MTHI(); void MFLO(); void MTLO();
	void MULT(); void MULTU(); void DIV(); void DIVU();
	void ADD(); void ADDU(); void SUB(); void SUBU(); void AND(); void OR(); void XOR(); void NOR();
	void SLT(); void SLTU(); void DADD(); void DADDU(); void DSUB(); void DSUBU();
	void BLTZ(); void BGEZ(); void BLTZL(); void BGEZL(); void BLTZAL(); void BGEZAL();
	void J(); void JAL(); void BEQ(); void BNE(); void BLEZ(); void BGTZ();
	void BEQL(); void BNEL(); void BLEZL(); void BGTZL();
	void ADDI(); void ADDIU(); void SLTI(); void SLTIU(); void ANDI(); void ORI(); void XORI(); void LUI();
	void DADDI(); void DADDIU();
	void LB(); void LH(); void LWL(); void LW(); void LBU(); void LHU(); void LWR(); void LWU(); void LD();
	void SB(); void SH(); void SW(); void SD(); void PREF(); void LDL(); void LDR();
	void MFC0(); void DMFC0(); void MTC0(); void CACHE();
	// SPECIAL2 (VR5500)
	void MADD(); void MADDU(); void MUL(); void MSUB(); void MSUBU();
	// COP1
	void LWC1(); void LDC1(); void SWC1(); void SDC1();
	void MFC1(); void DMFC1(); void CFC1(); void MTC1(); void DMTC1(); void CTC1();
	void BC1F(); void BC1T(); void BC1FL(); void BC1TL();
	void COP1_SD(); void COP1_WL(); void COP1X();

	// decoded fields: constants while translating
	int s, t, d, a, i, j;

private:
	// --- translation ---
	void run_semantics();
	void interpret();
	V64 R(int n);					// r0 reads 0
	V32 R32(int n) { return trunc32(R(n)); }
	void W(int n, const V64& v);	// writes to r0 are dropped
	V32 c32(u32 v) { return imm<Type::I32>(v); }
	V64 c64(u64 v) { return imm<Type::I64>(v); }
	i32 simm() const { return i32(i16(i)); }
	V32 ea() { return R32(s) + u32(simm()); }
	const Mem& memory();			// with the record the slow paths read
	void eat(int cycles);			// the interpreter's EAT_CYCLES
	void raise_if(const Bool& c, int code);	// an exception found inline
	// branches: the decision now, the jump after the delay slot
	void branch(const Bool& taken, u32 target, bool likely) { take(taken, c32(target), likely); }
	void jump(const V32& target) { take(Bool(b, b->constant(Type::I1, 1)), target, false); }
	void jump_to(u32 target) { jump(c32(target)); }
	void take(const Bool& taken, const V32& target, bool likely);
	// where the branch at entry k stands: the block's last one (A), the one in
	// its delay slot (B), or one a superblock goes on past (its slot, then an
	// SB_EXIT)
	bool is_branch_a(int k) const;
	bool is_branch_b(int k) const;
	bool is_branch_mid(int k) const;
	i32  cycles_at(int k) const { return i32(ents[k].cycles); }
	bool vr5500() const { return refs.vr5500 != 0; }
	u32  op_rs() const { return (op >> 21) & 31; }
	u32  op_sa() const { return (op >> 6) & 31; }
	void delay_branch_end();		// POST: where a branch in a delay slot leaves
	void superblock_exit();			// SB_EXIT
	void two_ways(const Bool& cond, u32 if_true, u32 if_false);
	void exit_to_pc(const Bool* cond, u32 target, SyncItem* items, u32 n);
	void cop0_check();				// Cop0Usable()
	V64 cop0_read(int r);			// Cop0Read(), Random apart
	// the multiply-accumulates: HI:LO's low words as one 64-bit accumulator
	void mul_acc(const V64& p, bool sub);
	void vr5500_mul();				// MULT/MULTU with sa != 0
	// COP1: COP1_CHECK (false: the instruction is over), the registers as Fpr32()...
	bool cop1_check();
	Bool fr_mode();
	V32 fpr32(int n);
	void set_fpr32(int n, const V32& v);
	void set_fpr32_if(const Bool& cond, int n, const V32& v);
	V64 fpr64(int n);
	void set_fpr64(int n, const V64& v);
	u32 cc_bit(u32 n) const;		// FCC_BIT()
	void bc1(bool on_true, bool likely);
	void fpu_handler();				// the interpreter's handler, decoded once

	Mips3DrcRefs refs;

	// --- guest state: the core's own variables ---
	RegFile<Type::I64, 32> GPR;
	Reg<Type::I64> HI, LO;
	Reg<Type::I64> TOTAL;			// changed by the handlers: exposed
	Reg<Type::I32> PC, ABORT, INSN_PC, INSN_INFO, EXC;
	Reg<Type::I32> DELAY_PENDING, DELAY_TARGET;
	Reg<Type::I64> NEXT_EVENT, RUN_LIMIT;	// FORCE_EVENT() in the handlers: exposed
	RegFile<Type::I64, 32> CP0;		// Cause changes in handlers (IRQ lines): exposed
	RegFile<Type::I64, 32> FPR;
	Reg<Type::I32> FCR31;
	Reg<Type::I64> COUNT_ZERO;
	Reg<Type::I64> COMPARE_FIRE;		// changed by handlers (Compare, Count): exposed
	Reg<Type::I32> FAST_GEN, FAST_GEN_SEEN;	// FAST_INVALIDATE() in handlers: exposed
	Reg<Type::I32> BRK;					// Mx.brk
	Mem mem;
	u32 h_interpret, h_interpret_branch, h_div, h_divu, h_fpu_exec;

	Decoder32<Mips3Jit> decoder;

	// --- the block, the instruction being translated ---
	const Mips3DrcEntry* ents;
	u32  vpage;				// the block's virtual page
	u32  vpc0;				// its first pc
	int  count;
	bool chain;
	bool direct_links;
	int  index;				// of the entry
	u32  op, pc, info;
	bool synced;			// its record for the slow paths is set
	bool failed;
	// where the block goes: next (known at run time), or next_pc
	bool has_next, next_known;
	u32  next_pc;
	V32  next;
	// or, known now, one of two pcs
	bool two_way;
	Bool two_cond;
	u32  two_true, two_false;
	// the end A, PRE, B, POST, C: the two branches
	Bool a_taken, b_taken;
	V32  a_target, b_target;
	// a superblock's branch, until its SB_EXIT
	bool mid_pending;
	Bool mid_taken;
	u32  mid_target;
};

} // namespace mips3
} // namespace drc
