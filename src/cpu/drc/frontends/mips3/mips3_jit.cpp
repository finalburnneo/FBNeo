// MIPS III / MIPS IV frontend for the recompiler.
//
// A block here is a block of the interpreter (src/cpu/mips3/mips3.cpp): the
// same entries, ending where it ends. Each instruction mirrors its handler
// there, and the block's end does what ExecBlock() does: the cycles (the
// interpreter's count of the entries run, plus the extra ones of MULT, DIV...)
// are added once it is over, then the pc. A superblock's SB_EXIT leaves as
// op_SbExit does: its branch taken, or the run's limit reached. What isn't
// described here runs as the interpreter's handler (interpret()).
//
// Exceptions end the block where they happen, the state final: taken by the
// core's slow paths (memory: TLB, alignment, handlers) and by the handlers
// run through interpret(), which set the abort slot; or found inline
// (overflow), which exit with the exception slot set for the core to raise.
#include "mips3_jit.h"

#include <climits>

namespace drc {
namespace mips3 {

static const int kExcCpu = 11;			// EXC_CPU
static const int kExcOverflow = 12;		// EXC_OV

u64 g_interpreted[64], g_interpreted_special[64], g_interpreted_cop1[32], g_interpreted_cop0[64];

static u32 (*g_interpret)(u32, u32, u32);
static u32 (*g_interpret_branch)(u32, u32, u32);

static void count_op(u32 op)
{
	g_interpreted[op >> 26]++;
	if ((op >> 26) == 0)
		g_interpreted_special[op & 63]++;
	else if ((op >> 26) == 0x11)
		g_interpreted_cop1[(op >> 21) & 31]++;
	else if ((op >> 26) == 0x10)
		g_interpreted_cop0[((op >> 21) & 31) == 0 ? 32 + ((op >> 11) & 31) : (op >> 21) & 31]++;
}

static u32 counted_interpret(u32 op, u32 pc, u32 info)
{
	count_op(op);
	return g_interpret(op, pc, info);
}

static u32 counted_interpret_branch(u32 op, u32 pc, u32 info)
{
	count_op(op);
	return g_interpret_branch(op, pc, info);
}

// DIV, DIVU as op_DIV, op_DIVU: lo | hi << 32, each to be sign-extended
static u64 div32(u32 a, u32 b)
{
	const i32 x = i32(a), y = i32(b);
	u32 lo, hi;
	if (y == 0) {
		lo = x >= 0 ? 0xffffffffu : 1u;
		hi = a;
	} else if (x == INT_MIN && y == -1) {
		lo = 0x80000000u;
		hi = 0;
	} else {
		lo = u32(x / y);
		hi = u32(x % y);
	}
	return u64(lo) | (u64(hi) << 32);
}

static u64 divu32(u32 a, u32 b)
{
	if (b == 0)
		return u64(0xffffffffu) | (u64(a) << 32);
	return u64(a / b) | (u64(a % b) << 32);
}

// ---------------------------------------------------------------------------
// The instruction set. A pattern matches exactly the opcodes Mips3Decode()
// hands to the same handler; 'x' marks the bits it ignores (the VR5500's
// variants of a pattern, a rotate for a shift say, are told apart in the
// semantics). The rest (most of COP0, traps, SYSCALL, the 64-bit multiplies
// and divides, the unaligned stores, LL/SC...) go to the interpreter. The
// FPU's arithmetic runs as the interpreter's handlers, decoded once (its
// loads, stores, moves and branches are native).

#define R_(f)  "000000 sssss ttttt ddddd xxxxx " f
#define SH_(f) "000000 xxxxx ttttt ddddd aaaaa " f
#define I_(o)  o " sssss ttttt iiiiiiiiiiiiiiii"

static const Insn<Mips3Jit> kIsa[] = {
	// SPECIAL
	{ SH_("000000"), "sll",     &Mips3Jit::SLL,    0 },
	{ SH_("000010"), "srl",     &Mips3Jit::SRL,    0 },
	{ SH_("000011"), "sra",     &Mips3Jit::SRA,    0 },
	{ R_("000100"),  "sllv",    &Mips3Jit::SLLV,   0 },
	{ R_("000110"),  "srlv",    &Mips3Jit::SRLV,   0 },
	{ R_("000111"),  "srav",    &Mips3Jit::SRAV,   0 },
	{ "000000 sssss xxxxx xxxxx xxxxx 001000", "jr",   &Mips3Jit::JR,   0 },
	{ "000000 sssss xxxxx ddddd xxxxx 001001", "jalr", &Mips3Jit::JALR, 0 },
	{ R_("001010"),  "movz",    &Mips3Jit::MOVZ,   0 },
	{ R_("001011"),  "movn",    &Mips3Jit::MOVN,   0 },
	{ "000000 xxxxx xxxxx xxxxx xxxxx 001111", "sync", &Mips3Jit::SYNC, 0 },
	{ "000000 xxxxx xxxxx ddddd xxxxx 010000", "mfhi", &Mips3Jit::MFHI, 0 },
	{ "000000 sssss xxxxx xxxxx xxxxx 010001", "mthi", &Mips3Jit::MTHI, 0 },
	{ "000000 xxxxx xxxxx ddddd xxxxx 010010", "mflo", &Mips3Jit::MFLO, 0 },
	{ "000000 sssss xxxxx xxxxx xxxxx 010011", "mtlo", &Mips3Jit::MTLO, 0 },
	{ R_("010100"),  "dsllv",   &Mips3Jit::DSLLV,  0 },
	{ R_("010110"),  "dsrlv",   &Mips3Jit::DSRLV,  0 },
	{ R_("010111"),  "dsrav",   &Mips3Jit::DSRAV,  0 },
	{ R_("011000"),  "mult",    &Mips3Jit::MULT,   0 },
	{ R_("011001"),  "multu",   &Mips3Jit::MULTU,  0 },
	{ R_("011010"),  "div",     &Mips3Jit::DIV,    0 },
	{ R_("011011"),  "divu",    &Mips3Jit::DIVU,   0 },
	{ R_("100000"),  "add",     &Mips3Jit::ADD,    0 },
	{ R_("100001"),  "addu",    &Mips3Jit::ADDU,   0 },
	{ R_("100010"),  "sub",     &Mips3Jit::SUB,    0 },
	{ R_("100011"),  "subu",    &Mips3Jit::SUBU,   0 },
	{ R_("100100"),  "and",     &Mips3Jit::AND,    0 },
	{ R_("100101"),  "or",      &Mips3Jit::OR,     0 },
	{ R_("100110"),  "xor",     &Mips3Jit::XOR,    0 },
	{ R_("100111"),  "nor",     &Mips3Jit::NOR,    0 },
	{ R_("101010"),  "slt",     &Mips3Jit::SLT,    0 },
	{ R_("101011"),  "sltu",    &Mips3Jit::SLTU,   0 },
	{ R_("101100"),  "dadd",    &Mips3Jit::DADD,   0 },
	{ R_("101101"),  "daddu",   &Mips3Jit::DADDU,  0 },
	{ R_("101110"),  "dsub",    &Mips3Jit::DSUB,   0 },
	{ R_("101111"),  "dsubu",   &Mips3Jit::DSUBU,  0 },
	{ SH_("111000"), "dsll",    &Mips3Jit::DSLL,   0 },
	{ SH_("111010"), "dsrl",    &Mips3Jit::DSRL,   0 },
	{ SH_("111011"), "dsra",    &Mips3Jit::DSRA,   0 },
	{ SH_("111100"), "dsll32",  &Mips3Jit::DSLL32, 0 },
	{ SH_("111110"), "dsrl32",  &Mips3Jit::DSRL32, 0 },
	{ SH_("111111"), "dsra32",  &Mips3Jit::DSRA32, 0 },
	// REGIMM
	{ "000001 sssss 00000 iiiiiiiiiiiiiiii", "bltz",   &Mips3Jit::BLTZ,   0 },
	{ "000001 sssss 00001 iiiiiiiiiiiiiiii", "bgez",   &Mips3Jit::BGEZ,   0 },
	{ "000001 sssss 00010 iiiiiiiiiiiiiiii", "bltzl",  &Mips3Jit::BLTZL,  0 },
	{ "000001 sssss 00011 iiiiiiiiiiiiiiii", "bgezl",  &Mips3Jit::BGEZL,  0 },
	{ "000001 sssss 10000 iiiiiiiiiiiiiiii", "bltzal", &Mips3Jit::BLTZAL, 0 },
	{ "000001 sssss 10001 iiiiiiiiiiiiiiii", "bgezal", &Mips3Jit::BGEZAL, 0 },
	// jumps and branches
	{ "000010 jjjjjjjjjjjjjjjjjjjjjjjjjj", "j",   &Mips3Jit::J,   0 },
	{ "000011 jjjjjjjjjjjjjjjjjjjjjjjjjj", "jal", &Mips3Jit::JAL, 0 },
	{ I_("000100"),  "beq",     &Mips3Jit::BEQ,    0 },
	{ I_("000101"),  "bne",     &Mips3Jit::BNE,    0 },
	{ "000110 sssss xxxxx iiiiiiiiiiiiiiii", "blez",  &Mips3Jit::BLEZ,  0 },
	{ "000111 sssss xxxxx iiiiiiiiiiiiiiii", "bgtz",  &Mips3Jit::BGTZ,  0 },
	{ I_("010100"),  "beql",    &Mips3Jit::BEQL,   0 },
	{ I_("010101"),  "bnel",    &Mips3Jit::BNEL,   0 },
	{ "010110 sssss xxxxx iiiiiiiiiiiiiiii", "blezl", &Mips3Jit::BLEZL, 0 },
	{ "010111 sssss xxxxx iiiiiiiiiiiiiiii", "bgtzl", &Mips3Jit::BGTZL, 0 },
	// immediates
	{ I_("001000"),  "addi",    &Mips3Jit::ADDI,   0 },
	{ I_("001001"),  "addiu",   &Mips3Jit::ADDIU,  0 },
	{ I_("001010"),  "slti",    &Mips3Jit::SLTI,   0 },
	{ I_("001011"),  "sltiu",   &Mips3Jit::SLTIU,  0 },
	{ I_("001100"),  "andi",    &Mips3Jit::ANDI,   0 },
	{ I_("001101"),  "ori",     &Mips3Jit::ORI,    0 },
	{ I_("001110"),  "xori",    &Mips3Jit::XORI,   0 },
	{ "001111 xxxxx ttttt iiiiiiiiiiiiiiii", "lui",   &Mips3Jit::LUI,   0 },
	{ I_("011000"),  "daddi",   &Mips3Jit::DADDI,  0 },
	{ I_("011001"),  "daddiu",  &Mips3Jit::DADDIU, 0 },
	// SPECIAL2 (VR5500; elsewhere a reserved instruction: the interpreter)
	{ "011100 sssss ttttt xxxxx xxxxx 000000", "madd",  &Mips3Jit::MADD,  0 },
	{ "011100 sssss ttttt xxxxx xxxxx 000001", "maddu", &Mips3Jit::MADDU, 0 },
	{ "011100 sssss ttttt ddddd xxxxx 000010", "mul",   &Mips3Jit::MUL,   0 },
	{ "011100 sssss ttttt xxxxx xxxxx 000100", "msub",  &Mips3Jit::MSUB,  0 },
	{ "011100 sssss ttttt xxxxx xxxxx 000101", "msubu", &Mips3Jit::MSUBU, 0 },
	// COP0 reads, CACHE (the checks of Cop0Usable() only)
	{ "010000 00000 ttttt ddddd xxxxxxxxxxx", "mfc0",  &Mips3Jit::MFC0,  0 },
	{ "010000 00001 ttttt ddddd xxxxxxxxxxx", "dmfc0", &Mips3Jit::DMFC0, 0 },
	{ "010000 00100 ttttt ddddd xxxxxxxxxxx", "mtc0",  &Mips3Jit::MTC0,  0 },
	{ "101111 xxxxx xxxxx xxxxxxxxxxxxxxxx", "cache", &Mips3Jit::CACHE, 0 },
	// loads and stores
	{ I_("011010"),  "ldl",     &Mips3Jit::LDL,    0 },
	{ I_("011011"),  "ldr",     &Mips3Jit::LDR,    0 },
	{ I_("100000"),  "lb",      &Mips3Jit::LB,     0 },
	{ I_("100001"),  "lh",      &Mips3Jit::LH,     0 },
	{ I_("100010"),  "lwl",     &Mips3Jit::LWL,    0 },
	{ I_("100011"),  "lw",      &Mips3Jit::LW,     0 },
	{ I_("100100"),  "lbu",     &Mips3Jit::LBU,    0 },
	{ I_("100101"),  "lhu",     &Mips3Jit::LHU,    0 },
	{ I_("100110"),  "lwr",     &Mips3Jit::LWR,    0 },
	{ I_("100111"),  "lwu",     &Mips3Jit::LWU,    0 },
	{ I_("101000"),  "sb",      &Mips3Jit::SB,     0 },
	{ I_("101001"),  "sh",      &Mips3Jit::SH,     0 },
	{ I_("101011"),  "sw",      &Mips3Jit::SW,     0 },
	{ "110011 xxxxx xxxxx xxxxxxxxxxxxxxxx", "pref",  &Mips3Jit::PREF,  0 },
	{ I_("110111"),  "ld",      &Mips3Jit::LD,     0 },
	{ I_("111111"),  "sd",      &Mips3Jit::SD,     0 },
	// COP1
	{ I_("110001"),  "lwc1",    &Mips3Jit::LWC1,   0 },
	{ I_("110101"),  "ldc1",    &Mips3Jit::LDC1,   0 },
	{ I_("111001"),  "swc1",    &Mips3Jit::SWC1,   0 },
	{ I_("111101"),  "sdc1",    &Mips3Jit::SDC1,   0 },
	{ "010001 00000 ttttt ddddd xxxxxxxxxxx", "mfc1",  &Mips3Jit::MFC1,  0 },
	{ "010001 00001 ttttt ddddd xxxxxxxxxxx", "dmfc1", &Mips3Jit::DMFC1, 0 },
	{ "010001 00010 ttttt ddddd xxxxxxxxxxx", "cfc1",  &Mips3Jit::CFC1,  0 },
	{ "010001 00100 ttttt ddddd xxxxxxxxxxx", "mtc1",  &Mips3Jit::MTC1,  0 },
	{ "010001 00101 ttttt ddddd xxxxxxxxxxx", "dmtc1", &Mips3Jit::DMTC1, 0 },
	{ "010001 00110 ttttt ddddd xxxxxxxxxxx", "ctc1",  &Mips3Jit::CTC1,  0 },
	{ "010001 01000 xxx00 iiiiiiiiiiiiiiii", "bc1f",  &Mips3Jit::BC1F,  0 },
	{ "010001 01000 xxx01 iiiiiiiiiiiiiiii", "bc1t",  &Mips3Jit::BC1T,  0 },
	{ "010001 01000 xxx10 iiiiiiiiiiiiiiii", "bc1fl", &Mips3Jit::BC1FL, 0 },
	{ "010001 01000 xxx11 iiiiiiiiiiiiiiii", "bc1tl", &Mips3Jit::BC1TL, 0 },
	// formats S and D, W and L: by function in the semantics, as DecodeCop1()
	{ "010001 1000x ttttt ddddd aaaaa xxxxxx", "cop1.sd", &Mips3Jit::COP1_SD, 0 },
	{ "010001 1010x ttttt ddddd aaaaa xxxxxx", "cop1.wl", &Mips3Jit::COP1_WL, 0 },
	// COP1X (VR5500), as DecodeCop1x()
	{ "010011 sssss ttttt ddddd aaaaa xxxxxx", "cop1x",   &Mips3Jit::COP1X,   0 },
};

#undef R_
#undef SH_
#undef I_

static const FieldBinding<Mips3Jit> kFields[] = {
	{ 's', &Mips3Jit::s }, { 't', &Mips3Jit::t }, { 'd', &Mips3Jit::d },
	{ 'a', &Mips3Jit::a }, { 'i', &Mips3Jit::i }, { 'j', &Mips3Jit::j },
};

// The memory as the interpreter's Load*/Store* see it: native code reads its
// caches of virtual pages, the functions do the rest
static Space make_space(const Mips3DrcRefs& r)
{
	Space s;
	s.read8 = r.read8;
	s.read16 = r.read16;
	s.read32 = r.read32;
	s.read64 = r.read64;
	s.write8 = r.write8;
	s.write16 = r.write16;
	s.write32 = r.write32;
	s.write64 = r.write64;
	s.name = "vmem";
	s.pages.page_shift = 12;
	s.pages.page_mask = 0xfff;
	s.pages.read_cache = r.host_read;
	s.pages.write_cache = r.host_write;
	s.pages.cache_mask = r.host_mask;
	return s;
}

// ---------------------------------------------------------------------------

Mips3Jit::Mips3Jit(const Mips3DrcRefs& r)
	: s(0), t(0), d(0), a(0), i(0), j(0),
	  refs(r),
	  GPR(reg_file<Type::I64, 32>(r.r, "r")),
	  HI(reg<Type::I64>(r.hi, "hi")),
	  LO(reg<Type::I64>(r.lo, "lo")),
	  // exposed: the handlers move it (wait states: mips3_burn_cycles)
	  TOTAL(reg<Type::I64>(r.total_cycles, "total", true)),
	  PC(reg<Type::I32>(r.pc, "pc")),
	  ABORT(reg<Type::I32>(r.abort, "abort", true)),
	  INSN_PC(reg<Type::I32>(r.insn_pc, "insn_pc")),
	  INSN_INFO(reg<Type::I32>(r.insn_info, "insn_info")),
	  EXC(reg<Type::I32>(r.exception, "exception")),
	  DELAY_PENDING(reg<Type::I32>(r.delay_pending, "delay_pending")),
	  DELAY_TARGET(reg<Type::I32>(r.delay_target, "delay_target")),
	  NEXT_EVENT(reg<Type::I64>(r.next_event, "next_event", true)),
	  RUN_LIMIT(reg<Type::I64>(r.run_limit, "run_limit", true)),
	  CP0(reg_file<Type::I64, 32>(r.cp0, "cp0_", true)),
	  FPR(reg_file<Type::I64, 32>(r.fpr, "f")),
	  FCR31(reg<Type::I32>(r.fcr31, "fcr31")),
	  COUNT_ZERO(reg<Type::I64>(r.count_zero, "count_zero")),
	  COMPARE_FIRE(reg<Type::I64>(r.compare_fire, "compare_fire", true)),
	  FAST_GEN(reg<Type::I32>(r.fast_gen, "fast_gen", true)),
	  FAST_GEN_SEEN(reg<Type::I32>(r.fast_gen_seen, "fast_gen_seen", true)),
	  BRK(reg<Type::I32>(r.brk, "brk")),
	  mem(space(make_space(r))),
	  h_interpret(helper(&counted_interpret, "interpret")),
	  h_interpret_branch(helper(&counted_interpret_branch, "interpret_branch")),
	  h_div(helper(&div32, "div")),
	  h_divu(helper(&divu32, "divu")),
	  h_fpu_exec(helper(r.fpu_exec, "fpu")),
	  ents(NULL), vpage(0), vpc0(0), count(0), chain(false), direct_links(true), index(0), op(0), pc(0), info(0),
	  synced(false), failed(false), has_next(false), next_known(false), next_pc(0),
	  two_way(false), two_true(0), two_false(0), mid_pending(false), mid_target(0)
{
	g_interpret = r.interpret;
	g_interpret_branch = r.interpret_branch;
	env.abort_slot = ABORT.slot();
	env.jump.pc_slot = PC.slot();
	decoder.build(kIsa);
}

V64 Mips3Jit::R(int n)
{
	return n ? GPR[n].read() : c64(0);
}

void Mips3Jit::W(int n, const V64& v)
{
	if (n)
		GPR[n] = v;
}

const Mem& Mips3Jit::memory()
{
	if (!synced) {
		SyncItem items[2] = {
			make_sync(INSN_PC.slot(), kNoSlot, i32(pc), false),
			make_sync(INSN_INFO.slot(), kNoSlot, i32(info), false),
		};
		b->set_memory_sync(b->sync(items, 2));
		synced = true;
	}
	return mem;
}

void Mips3Jit::eat(int cycles)
{
	TOTAL += u64(cycles);
}

void Mips3Jit::raise_if(const Bool& c, int code)
{
	if (b->is_const(c.value())) {
		if (b->const_value(c.value()))
			failed = true;		// always: left to the interpreter
		return;
	}
	SyncItem items[3] = {
		make_sync(EXC.slot(), kNoSlot, code + 1, false),
		make_sync(INSN_PC.slot(), kNoSlot, i32(pc), false),
		make_sync(INSN_INFO.slot(), kNoSlot, i32(info), false),
	};
	b->exit_if(c.value(), false, 0, b->sync(items, 3));
}

// The block's last branch (A): the delay slot is the last entry, or A, PRE,
// B, POST, C ends the block
bool Mips3Jit::is_branch_a(int k) const
{
	if (k + 1 < count && ents[k + 1].kind == MIPS3_DRC_PRE)
		return true;
	return k == count - 2 && ents[count - 1].delay && ents[count - 1].kind == MIPS3_DRC_INSN;
}

// B: the branch in A's delay slot
bool Mips3Jit::is_branch_b(int k) const
{
	return k >= 1 && ents[k - 1].kind == MIPS3_DRC_PRE;
}

// a branch a superblock goes on past: its delay slot, then SB_EXIT
bool Mips3Jit::is_branch_mid(int k) const
{
	return k + 2 < count && ents[k + 2].kind == MIPS3_DRC_SB_EXIT;
}

// A branch decides now; taken, its delay slot runs and then the target, not
// taken the slot runs and the block goes on after it, or (likely) the block
// ends before the slot, as op_B*L: pc + 8, the instructions up to the branch.
// The block's branch (A) gives where it goes; a branch in its delay slot (B)
// is sorted out at POST, a superblock's at its SB_EXIT.
void Mips3Jit::take(const Bool& taken_, const V32& target, bool likely)
{
	// the interpreter's Mx.next_pc == 1 means "not taken": a jump to address 1
	// (JR, JALR) is one not taken there
	Bool taken = taken_;
	if (!b->is_const(target.value()) || b->const_value(target.value()) == 1)
		taken = taken_ & (target != 1u);
	const bool first = is_branch_a(index), second = is_branch_b(index), mid = is_branch_mid(index);
	if ((!first && !second && !mid) || (mid && likely)) {
		failed = true;
		return;
	}
	if (likely) {
		// (Mx.brk: unchained blocks only, the idle loops)
		SyncItem items[3] = { make_sync(TOTAL.slot(), TOTAL.slot(), cycles_at(index), false) };
		u32 n = 1;
		if (!chain)
			items[n++] = make_sync(BRK.slot(), kNoSlot, 1, false);
		const Bool not_taken = !taken;
		exit_to_pc(&not_taken, pc + 8, items, n);
	}
	if (second) {
		b_taken = taken;
		b_target = target;
		return;
	}
	if (mid) {
		if (!b->is_const(target.value())) {
			failed = true;
			return;
		}
		mid_pending = true;
		mid_taken = taken;
		mid_target = u32(b->const_value(target.value()));
		return;
	}
	if (index + 1 < count && ents[index + 1].kind == MIPS3_DRC_PRE) {
		a_taken = taken;
		a_target = target;
		return;
	}
	has_next = true;
	next_known = false;
	next = likely ? target : select(taken, target, c32(pc + 8));
	if (!likely && b->is_const(target.value()))
		two_ways(taken, u32(b->const_value(target.value())), pc + 8);
}

void Mips3Jit::two_ways(const Bool& cond, u32 if_true, u32 if_false)
{
	two_way = true;
	two_cond = cond;
	two_true = if_true;
	two_false = if_false;
}

// An exit (if cond holds) to a pc known now, after the record's items (room
// for one more): chained, linked straight to the next block (or through the
// pc's table entry), or a loop inside the block back to its start; else back
// to the interpreter's loop.
void Mips3Jit::exit_to_pc(const Bool* cond, u32 target, SyncItem* items, u32 n)
{
	if (chain && target != vpc0 && !direct_links) {
		const u32 rec = n ? b->sync(items, n) : 0;
		if (cond)
			b->exit_known_if(cond->value(), target, rec);
		else
			b->exit_known(target, rec);
		return;
	}
	items[n++] = make_sync(PC.slot(), kNoSlot, i32(target), false);
	const u32 rec = b->sync(items, n);
	if (cond)
		b->exit_if(cond->value(), chain, target, rec);
	else
		b->exit(chain, target, rec);
}

// POST (op_DelayBranchPost): A not taken, B is an ordinary branch and C its
// delay slot; A taken, the block ends at A's target, B taken too with B's
// target as a delay slot still to run (an event forced).
void Mips3Jit::delay_branch_end()
{
	const i32 k = cycles_at(index);
	SyncItem both[7] = {
		make_sync(TOTAL.slot(), TOTAL.slot(), k, false),
		make_sync(PC.slot(), kNoSlot, 0, false, a_target.value()),
		make_sync(DELAY_PENDING.slot(), kNoSlot, 1, false),
		make_sync(DELAY_TARGET.slot(), kNoSlot, 0, false, b_target.value()),
		make_sync(NEXT_EVENT.slot(), kNoSlot, 0, false),
		make_sync(RUN_LIMIT.slot(), kNoSlot, 0, false),
		make_sync(BRK.slot(), kNoSlot, 1, false),
	};
	b->exit_if((a_taken & b_taken).value(), false, 0, b->sync(both, 7));
	if (b->ended())
		return;
	if (b->is_const(a_target.value())) {
		SyncItem items[3] = { make_sync(TOTAL.slot(), TOTAL.slot(), k, false) };
		u32 n = 1;
		if (!chain)
			items[n++] = make_sync(BRK.slot(), kNoSlot, 1, false);
		exit_to_pc(&a_taken, u32(b->const_value(a_target.value())), items, n);
	} else {
		SyncItem only_a[3] = {
			make_sync(TOTAL.slot(), TOTAL.slot(), k, false),
			make_sync(PC.slot(), kNoSlot, 0, false, a_target.value()),
			make_sync(BRK.slot(), kNoSlot, 1, false),
		};
		const u32 rec = b->sync(only_a, chain ? 2 : 3);
		if (chain)
			b->exit_indirect_if(a_taken.value(), rec);
		else
			b->exit_if(a_taken.value(), false, 0, rec);
	}
	if (b->ended())
		return;
	has_next = true;
	next_known = false;
	next = select(b_taken, b_target, c32(pc + 8));
	if (b->is_const(b_target.value()))
		two_ways(b_taken, u32(b->const_value(b_target.value())), pc + 8);
}

// SB_EXIT (op_SbExit), after a superblock's branch and its delay slot: the
// branch taken, the block ends at its target; not taken, it ends here too
// when the run loop would have looked at events had the block ended here
// (total + its cycles >= the run's limit), else it goes on.
void Mips3Jit::superblock_exit()
{
	if (!mid_pending) {
		failed = true;
		return;
	}
	mid_pending = false;
	const i32 k = cycles_at(index);
	const V64 total = TOTAL.read();
	SyncItem items[4] = { make_sync(TOTAL.slot(), TOTAL.slot(), k, false) };
	u32 n = 1;
	if (!chain)
		items[n++] = make_sync(BRK.slot(), kNoSlot, 1, false);
	exit_to_pc(&mid_taken, mid_target, items, n);
	if (b->ended())
		return;
	const Bool at_limit = (total + u64(k)) >= RUN_LIMIT.read();
	SyncItem out[3] = {
		make_sync(TOTAL.slot(), TOTAL.slot(), k, false),
		make_sync(PC.slot(), kNoSlot, i32(pc), false),
		make_sync(BRK.slot(), kNoSlot, 1, false),
	};
	b->exit_if(at_limit.value(), false, 0, b->sync(out, chain ? 2 : 3));
}

void Mips3Jit::interpret()
{
	const bool mid = is_branch_mid(index);
	if (is_branch_a(index) || is_branch_b(index) || mid) {
		// a branch (BC1FL, BLTZALL...): where it goes (1: not taken), or
		// (likely, not taken; an exception) the block is over
		const V32 r = call32(h_interpret_branch, op, pc, info);
		exit_if(ABORT != 0u);
		if (!b->ended()) {
			const Bool taken = r != 1u;
			if (is_branch_b(index)) {
				b_taken = taken;
				b_target = r;
			} else if (mid) {
				mid_pending = true;
				mid_taken = taken;
				mid_target = pc + 4 + u32(i32(i16(op)) * 4);	// (the ones a superblock goes past: relative)
			} else if (index + 1 < count && ents[index + 1].kind == MIPS3_DRC_PRE) {
				a_taken = taken;
				a_target = r;
			} else {
				has_next = true;
				next_known = false;
				next = select(taken, r, c32(pc + 8));
			}
		}
		return;
	}
	const V32 r = call32(h_interpret, op, pc, info);
	exit_if(r != 0u);
}

void Mips3Jit::run_semantics()
{
	const int index_in_isa = decoder.lookup(op);
	if (index_in_isa < 0) {
		interpret();
		return;
	}
	decoder.bind_fields(*this, index_in_isa, op, kFields);
	(this->*(decoder.entry(index_in_isa).semantics))();
}

bool Mips3Jit::translate(Block& blk, u32 vpg, u32 start, const Mips3DrcEntry* e, int n, u32 fall, bool chn)
{
	if (n < 1)
		return false;
	Builder builder(env, blk);
	b = &builder;
	ents = e;
	vpage = vpg;
	vpc0 = vpg + start;
	blk.guest_pc = vpc0;
	count = n;
	chain = chn;
	failed = false;
	has_next = next_known = false;
	two_way = false;
	mid_pending = false;
	next = V32();
	two_cond = a_taken = b_taken = mid_taken = Bool();
	a_target = b_target = V32();
	b->set_memory_abort_exit(true);

	for (int k = 0; k < n && !b->ended(); k++) {
		index = k;
		op = e[k].op;
		pc = vpage + e[k].pc;
		info = MIPS3_DRC_INFO(e[k].cycles, e[k].delay);
		synced = false;
		b->set_memory_sync(0);
		switch (e[k].kind) {
			case MIPS3_DRC_PRE:
				break;					// (A's decision is a_taken)
			case MIPS3_DRC_POST:
				delay_branch_end();
				break;
			case MIPS3_DRC_SB_EXIT:
				superblock_exit();
				break;
			default:
				run_semantics();
				blk.guest_insns++;
				break;
		}
		if (failed) {
			b = NULL;
			return false;
		}
	}

	// the end of ExecBlock(): the cycles, then the pc
	if (!b->ended()) {
		if (mid_pending) {
			b = NULL;
			return false;
		}
		TOTAL += u64(cycles_at(n - 1));
		if (!has_next) {
			next_known = true;
			next_pc = vpage + fall;
		} else if (!next_known && b->is_const(next.value())) {
			next_known = true;
			next_pc = u32(b->const_value(next.value()));
		}
		SyncItem items[2];
		if (next_known) {
			exit_to_pc(NULL, next_pc, items, 0);
		} else if (two_way) {
			exit_to_pc(&two_cond, two_true, items, 0);
			if (!b->ended())
				exit_to_pc(NULL, two_false, items, 0);
		} else {
			PC = next;
			if (chain)
				b->exit_indirect();
			else
				b->exit();
		}
	}
	b = NULL;
	return true;
}

// ---------------------------------------------------------------------------
// Semantics. Each mirrors the handler op_<name> of mips3.cpp.

void Mips3Jit::SLL()    { W(d, sext64(R32(t) << u32(a))); }
void Mips3Jit::SRA()    { W(d, sext64(sar(R32(t), u32(a)))); }
// (the IR takes shift amounts modulo the width: & 31, & 63)
void Mips3Jit::SLLV()   { W(d, sext64(R32(t) << R32(s))); }
void Mips3Jit::SRAV()   { W(d, sext64(sar(R32(t), R32(s)))); }
void Mips3Jit::DSLLV()  { W(d, R(t) << R(s)); }
void Mips3Jit::DSRAV()  { W(d, sar(R(t), R(s))); }
void Mips3Jit::DSLL()   { W(d, R(t) << u64(a)); }
void Mips3Jit::DSRA()   { W(d, sar(R(t), u64(a))); }
void Mips3Jit::DSLL32() { W(d, R(t) << u64(a + 32)); }
void Mips3Jit::DSRA32() { W(d, sar(R(t), u64(a + 32))); }

// the VR5500's rotates: SRL, DSRL, DSRL32 with rs = 1, SRLV, DSRLV with sa = 1
void Mips3Jit::SRL()
{
	if (vr5500() && op_rs() == 1)
		W(d, sext64(ror(R32(t), u32(a))));		// ROR
	else
		W(d, sext64(R32(t) >> u32(a)));
}

void Mips3Jit::SRLV()
{
	if (vr5500() && op_sa() == 1)
		W(d, sext64(ror(R32(t), R32(s))));		// RORV
	else
		W(d, sext64(R32(t) >> R32(s)));
}

void Mips3Jit::DSRLV()
{
	if (vr5500() && op_sa() == 1)
		W(d, ror(R(t), R(s) & 31u));			// DRORV (by rs & 31, as op_DRORV)
	else
		W(d, R(t) >> R(s));
}

void Mips3Jit::DSRL()
{
	if (vr5500() && op_rs() == 1)
		W(d, ror(R(t), u64(a)));				// DROR
	else
		W(d, R(t) >> u64(a));
}

void Mips3Jit::DSRL32()
{
	if (vr5500() && op_rs() == 1)
		W(d, ror(R(t), u64(a + 32)));			// DROR32
	else
		W(d, R(t) >> u64(a + 32));
}

void Mips3Jit::MOVZ()   { W(d, select(R(t) == 0u, R(s), R(d))); }
void Mips3Jit::MOVN()   { W(d, select(R(t) != 0u, R(s), R(d))); }
void Mips3Jit::SYNC()   {}
void Mips3Jit::PREF()   {}

void Mips3Jit::JR()     { jump(R32(s)); }

void Mips3Jit::JALR()
{
	const V32 target = R32(s);
	W(d, c64(u64(i64(i32(pc + 8)))));
	jump(target);
}

void Mips3Jit::MFHI()   { W(d, HI.read()); }
void Mips3Jit::MTHI()   { HI = R(s); }
void Mips3Jit::MFLO()   { W(d, LO.read()); }
void Mips3Jit::MTLO()   { LO = R(s); }

void Mips3Jit::MULT()
{
	if (vr5500() && (op & 0x7c0)) {
		vr5500_mul();
		return;
	}
	const V64 p = sext64(R32(s)) * sext64(R32(t));
	LO = sext64(trunc32(p));
	HI = sext64(trunc32(p >> 32u));
	eat(3);
}

void Mips3Jit::MULTU()
{
	if (vr5500() && (op & 0x7c0)) {
		vr5500_mul();
		return;
	}
	const V64 p = zext64(R32(s)) * zext64(R32(t));
	LO = sext64(trunc32(p));
	HI = sext64(trunc32(p >> 32u));
	eat(3);
}

// MulAcc(): HI:LO's low words as a 64-bit accumulator, p added or taken off
void Mips3Jit::mul_acc(const V64& p, bool sub)
{
	const V64 acc0 = (zext64(trunc32(HI.read())) << 32u) | zext64(trunc32(LO.read()));
	const V64 acc = sub ? acc0 - p : acc0 + p;
	LO = sext64(trunc32(acc));
	HI = sext64(trunc32(acc >> 32u));
}

// op_VR5500_MUL: sa bit 1 negates, bit 2 accumulates, bit 3 writes HI rather than LO to rd
void Mips3Jit::vr5500_mul()
{
	const u32 sa = op_sa();
	V64 p = (op & 1) ? zext64(R32(s)) * zext64(R32(t)) : sext64(R32(s)) * sext64(R32(t));
	if (sa & 2)
		p = -p;
	if (sa & 4) {
		mul_acc(p, false);
	} else {
		LO = sext64(trunc32(p));
		HI = sext64(trunc32(p >> 32u));
	}
	if (d)
		W(d, (sa & 8) ? HI.read() : LO.read());
	eat(3);
}

void Mips3Jit::MADD()
{
	if (!vr5500()) { interpret(); return; }
	mul_acc(sext64(R32(s)) * sext64(R32(t)), false);
	eat(1);
}

void Mips3Jit::MADDU()
{
	if (!vr5500()) { interpret(); return; }
	mul_acc(zext64(R32(s)) * zext64(R32(t)), false);
	eat(1);
}

void Mips3Jit::MSUB()
{
	if (!vr5500()) { interpret(); return; }
	mul_acc(sext64(R32(s)) * sext64(R32(t)), true);
	eat(1);
}

void Mips3Jit::MSUBU()
{
	if (!vr5500()) { interpret(); return; }
	mul_acc(zext64(R32(s)) * zext64(R32(t)), true);
	eat(1);
}

void Mips3Jit::MUL()
{
	if (!vr5500()) { interpret(); return; }
	if (!d)
		return;			// op_NOP
	W(d, sext64(R32(s) * R32(t)));
	eat(1);
}

void Mips3Jit::DIV()
{
	const V64 q = V64(b, call(h_div, R32(s), R32(t)));
	LO = sext64(trunc32(q));
	HI = sext64(trunc32(q >> 32u));
	eat(35);
}

void Mips3Jit::DIVU()
{
	const V64 q = V64(b, call(h_divu, R32(s), R32(t)));
	LO = sext64(trunc32(q));
	HI = sext64(trunc32(q >> 32u));
	eat(35);
}

// signed overflow: same signs in, another sign out
void Mips3Jit::ADD()
{
	const V32 x = R32(s), y = R32(t);
	raise_if(add_overflows(x, y), kExcOverflow);
	W(d, sext64(x + y));
}

void Mips3Jit::SUB()
{
	const V32 x = R32(s), y = R32(t);
	raise_if(sub_overflows(x, y), kExcOverflow);
	W(d, sext64(x - y));
}

void Mips3Jit::DADD()
{
	const V64 x = R(s), y = R(t);
	raise_if(add_overflows(x, y), kExcOverflow);
	W(d, x + y);
}

void Mips3Jit::DSUB()
{
	const V64 x = R(s), y = R(t);
	raise_if(sub_overflows(x, y), kExcOverflow);
	W(d, x - y);
}

void Mips3Jit::ADDU()   { W(d, sext64(R32(s) + R32(t))); }
void Mips3Jit::SUBU()   { W(d, sext64(R32(s) - R32(t))); }
void Mips3Jit::AND()    { W(d, R(s) & R(t)); }
void Mips3Jit::OR()     { W(d, R(s) | R(t)); }
void Mips3Jit::XOR()    { W(d, R(s) ^ R(t)); }
void Mips3Jit::NOR()    { W(d, ~(R(s) | R(t))); }
void Mips3Jit::SLT()    { W(d, zext64(slt(R(s), R(t)))); }
void Mips3Jit::SLTU()   { W(d, zext64(R(s) < R(t))); }
void Mips3Jit::DADDU()  { W(d, R(s) + R(t)); }
void Mips3Jit::DSUBU()  { W(d, R(s) - R(t)); }

// --- branches ---

static u32 branch_target(u32 pc, i32 simm) { return pc + 4 + u32(simm * 4); }
static u64 link_value(u32 pc) { return u64(i64(i32(pc + 8))); }

void Mips3Jit::BLTZ()   { branch(slt(R(s), 0u), branch_target(pc, simm()), false); }
void Mips3Jit::BGEZ()   { branch(sge(R(s), 0u), branch_target(pc, simm()), false); }
void Mips3Jit::BLTZL()  { branch(slt(R(s), 0u), branch_target(pc, simm()), true); }
void Mips3Jit::BGEZL()  { branch(sge(R(s), 0u), branch_target(pc, simm()), true); }

void Mips3Jit::BLTZAL()
{
	const Bool taken = slt(R(s), 0u);		// before r31 changes
	W(31, c64(link_value(pc)));
	branch(taken, branch_target(pc, simm()), false);
}

void Mips3Jit::BGEZAL()
{
	const Bool taken = sge(R(s), 0u);
	W(31, c64(link_value(pc)));
	branch(taken, branch_target(pc, simm()), false);
}

void Mips3Jit::J()      { jump_to(((pc + 4) & 0xf0000000u) | (u32(j) << 2)); }

void Mips3Jit::JAL()
{
	W(31, c64(link_value(pc)));
	jump_to(((pc + 4) & 0xf0000000u) | (u32(j) << 2));
}

void Mips3Jit::BEQ()    { branch(R(s) == R(t), branch_target(pc, simm()), false); }
void Mips3Jit::BNE()    { branch(R(s) != R(t), branch_target(pc, simm()), false); }
void Mips3Jit::BLEZ()   { branch(sle(R(s), 0u), branch_target(pc, simm()), false); }
void Mips3Jit::BGTZ()   { branch(sgt(R(s), 0u), branch_target(pc, simm()), false); }
void Mips3Jit::BEQL()   { branch(R(s) == R(t), branch_target(pc, simm()), true); }
void Mips3Jit::BNEL()   { branch(R(s) != R(t), branch_target(pc, simm()), true); }
void Mips3Jit::BLEZL()  { branch(sle(R(s), 0u), branch_target(pc, simm()), true); }
void Mips3Jit::BGTZL()  { branch(sgt(R(s), 0u), branch_target(pc, simm()), true); }

// --- immediates ---

void Mips3Jit::ADDI()
{
	const V32 x = R32(s);
	raise_if(add_overflows(x, u32(simm())), kExcOverflow);
	W(t, sext64(x + u32(simm())));
}

void Mips3Jit::DADDI()
{
	const V64 x = R(s);
	raise_if(add_overflows(x, u64(i64(simm()))), kExcOverflow);
	W(t, x + u64(i64(simm())));
}

void Mips3Jit::ADDIU()  { W(t, sext64(R32(s) + u32(simm()))); }
void Mips3Jit::DADDIU() { W(t, R(s) + u64(i64(simm()))); }
void Mips3Jit::SLTI()   { W(t, zext64(slt(R(s), u64(i64(simm()))))); }
void Mips3Jit::SLTIU()  { W(t, zext64(R(s) < u64(i64(simm())))); }
void Mips3Jit::ANDI()   { W(t, R(s) & u64(i)); }
void Mips3Jit::ORI()    { W(t, R(s) | u64(i)); }
void Mips3Jit::XORI()   { W(t, R(s) ^ u64(i)); }
void Mips3Jit::LUI()    { W(t, c64(u64(i64(i32(u32(i) << 16))))); }

// --- loads and stores (made even when the register is r0: handlers) ---

void Mips3Jit::LB()     { const V8 v = memory().read8(ea()); W(t, sext64(v)); }
void Mips3Jit::LBU()    { const V8 v = memory().read8(ea()); W(t, zext64(v)); }
void Mips3Jit::LH()     { const V16 v = memory().read16(ea()); W(t, sext64(v)); }
void Mips3Jit::LHU()    { const V16 v = memory().read16(ea()); W(t, zext64(v)); }
void Mips3Jit::LW()     { const V32 v = memory().read32(ea()); W(t, sext64(v)); }
void Mips3Jit::LWU()    { const V32 v = memory().read32(ea()); W(t, zext64(v)); }
void Mips3Jit::LD()     { const V64 v = memory().read64(ea()); W(t, v); }

void Mips3Jit::LWL()
{
	const V32 e = ea();
	const V32 shift = (~e & 3u) << 3u;
	const V32 mask = c32(0xffffffffu) << shift;
	const V32 v = memory().read32(e & ~3u);
	if (t)
		W(t, sext64((R32(t) & ~mask) | (v << shift)));
}

void Mips3Jit::LWR()
{
	const V32 e = ea();
	const V32 shift = (e & 3u) << 3u;
	const V32 mask = c32(0xffffffffu) >> shift;
	const V32 v = memory().read32(e & ~3u);
	if (t)
		W(t, sext64((R32(t) & ~mask) | (v >> shift)));
}

void Mips3Jit::SB()     { memory().write8(ea(), R(t)); }
void Mips3Jit::SH()     { memory().write16(ea(), R(t)); }
void Mips3Jit::SW()     { memory().write32(ea(), R(t)); }
void Mips3Jit::SD()     { memory().write64(ea(), R(t)); }

void Mips3Jit::LDL()
{
	const V32 e = ea();
	const V64 shift = zext64((~e & 7u) << 3u);
	const V64 mask = c64(~u64(0)) << shift;
	const V64 v = memory().read64(e & ~7u);
	if (t)
		W(t, (R(t) & ~mask) | (v << shift));
}

void Mips3Jit::LDR()
{
	const V32 e = ea();
	const V64 shift = zext64((e & 7u) << 3u);
	const V64 mask = c64(~u64(0)) >> shift;
	const V64 v = memory().read64(e & ~7u);
	if (t)
		W(t, (R(t) & ~mask) | (v >> shift));
}

// --- COP0 ---

// user mode without CU0 (and not in an exception): unusable
void Mips3Jit::cop0_check()
{
	const V32 sr = trunc32(CP0[12].read());
	raise_if(((sr & 0x18u) != 0u) & ((sr & 0x10000006u) == 0u), kExcCpu);
}

// Count follows the cycles, as CyclesNow(): the block's cycles so far, the
// instructions before this one
V64 Mips3Jit::cop0_read(int r)
{
	if (r == 9) {
		const u64 before = u64(cycles_at(index) - 1);
		return zext64(trunc32((TOTAL.read() + before - COUNT_ZERO.read()) >> 1u));
	}
	return CP0[r].read();
}

void Mips3Jit::MFC0()
{
	if (d == 1) {		// Random
		interpret();
		return;
	}
	cop0_check();
	if (failed)
		return;
	const V64 v = cop0_read(d);
	W(t, sext64(trunc32(v)));
}

void Mips3Jit::DMFC0()
{
	if (d == 1) {
		interpret();
		return;
	}
	cop0_check();
	if (failed)
		return;
	W(t, cop0_read(d));
}

// MTC0 to Status (Cop0Write: the value as it is, FORCE_EVENT(); the block ends
// after it, EndBlockAfter()). The run loop's event that follows does nothing
// unless an interrupt can be taken now, Count has met Compare, another event
// is pending already, the block lookup is to be flushed or a delay slot is
// pending: then the block leaves as the interpreter's does. Otherwise it goes
// on to pc + 4 (a block of its own) as the run loop would, chained. Other
// registers: the handler.
void Mips3Jit::MTC0()
{
	if (d != 12 || ents[index].delay) {
		interpret();
		return;
	}
	cop0_check();
	if (failed || b->ended())
		return;
	const V64 v = sext64(R32(t));
	CP0[12] = v;
	const i32 k = cycles_at(index);
	const V64 total = TOTAL.read();
	const V64 after = total + u64(k);
	const V32 sr = trunc32(v);
	const V32 cause = trunc32(CP0[13].read());
	const Bool takeable = ((sr & 7u) == 1u) & ((cause & sr & 0xfc00u) != 0u);
	const Bool quiet = (!takeable) & (after < COMPARE_FIRE.read()) & (NEXT_EVENT.read() == COMPARE_FIRE.read())
		& (FAST_GEN.read() == FAST_GEN_SEEN.read()) & (DELAY_PENDING.read() == 0u);
	SyncItem loud[5] = {
		make_sync(TOTAL.slot(), TOTAL.slot(), k, false),
		make_sync(PC.slot(), kNoSlot, i32(pc + 4), false),
		make_sync(NEXT_EVENT.slot(), kNoSlot, 0, false),
		make_sync(RUN_LIMIT.slot(), kNoSlot, 0, false),
		make_sync(BRK.slot(), kNoSlot, 1, false),
	};
	b->exit_if((!quiet).value(), false, 0, b->sync(loud, 5));
	SyncItem items[3] = { make_sync(TOTAL.slot(), TOTAL.slot(), k, false) };
	u32 n = 1;
	if (!chain)
		items[n++] = make_sync(BRK.slot(), kNoSlot, 1, false);
	exit_to_pc(NULL, pc + 4, items, n);
}

void Mips3Jit::CACHE()
{
	// the VR5500's data cache operations: the handler (they may write memory)
	if (vr5500() && (((op >> 16) & 31) & 3) == 1) {
		interpret();
		return;
	}
	cop0_check();		// the stores keep the cached code right already
}

// --- COP1 ---

static const u32 kSrFr = 0x04000000;
static const u32 kSrCu1 = 0x20000000;
static const int kExcCpu1 = kExcCpu | (1 << 8);	// coprocessor 1 unusable (Cause.CE = 1)

// COP1_CHECK: without CU1, the exception; false when the instruction is over
bool Mips3Jit::cop1_check()
{
	const V32 sr = trunc32(CP0[12].read());
	raise_if((sr & kSrCu1) == 0u, kExcCpu1);
	return !failed && !b->ended();
}

Bool Mips3Jit::fr_mode()
{
	return (trunc32(CP0[12].read()) & kSrFr) != 0u;
}

// Fpr32(): FR=1, the register's low half; FR=0, an odd single is the upper half of the even
// register before it
V32 Mips3Jit::fpr32(int n)
{
	if (!(n & 1))
		return trunc32(FPR[n].read());
	return select(fr_mode(), trunc32(FPR[n].read()), trunc32(FPR[n - 1].read() >> 32u));
}

// SetFpr32(): FR=1, the register zero-extended; FR=0, its half of the even register
void Mips3Jit::set_fpr32(int n, const V32& v)
{
	const Bool fr = fr_mode();
	const V64 x = zext64(v);
	if (!(n & 1)) {
		FPR[n] = select(fr, x, (FPR[n].read() & 0xffffffff00000000ull) | x);
		return;
	}
	const V64 even = FPR[n - 1].read();
	FPR[n] = select(fr, x, FPR[n].read());
	FPR[n - 1] = select(fr, even, (even & 0xffffffffull) | (x << 32u));
}

// SetFpr32() only if cond: every register it would touch keeps its value otherwise (FR=1 would
// clear the high half, FR=0 the other half of the even register)
void Mips3Jit::set_fpr32_if(const Bool& cond, int n, const V32& v)
{
	const Bool fr = fr_mode();
	const V64 x = zext64(v);
	if (!(n & 1)) {
		const V64 old = FPR[n].read();
		FPR[n] = select(cond, select(fr, x, (old & 0xffffffff00000000ull) | x), old);
		return;
	}
	const V64 own = FPR[n].read(), even = FPR[n - 1].read();
	FPR[n] = select(cond & fr, x, own);
	FPR[n - 1] = select(cond & !fr, (even & 0xffffffffull) | (x << 32u), even);
}

// Fpr64(), SetFpr64(): FR=0, an odd register is the even one
V64 Mips3Jit::fpr64(int n)
{
	if (!(n & 1))
		return FPR[n].read();
	return select(fr_mode(), FPR[n].read(), FPR[n - 1].read());
}

void Mips3Jit::set_fpr64(int n, const V64& v)
{
	if (!(n & 1)) {
		FPR[n] = v;
		return;
	}
	const Bool fr = fr_mode();
	const V64 own = FPR[n].read(), even = FPR[n - 1].read();
	FPR[n] = select(fr, v, own);
	FPR[n - 1] = select(fr, even, v);
}

// FCC_BIT(): cc0 is fcr31 bit 23, cc1-cc7 bits 25-31 (the interpreter reads
// them on any cpu)
u32 Mips3Jit::cc_bit(u32 n) const
{
	n &= 7u;
	return n ? (1u << (24 + n)) : 0x00800000u;
}

// the interpreter's handler (the state in memory around the call); CU1 is checked here, so it
// takes no exception
void Mips3Jit::fpu_handler()
{
	if (!cop1_check())
		return;
	const u64 insn = refs.fpu_insn(op);
	if (!insn) {
		interpret();
		return;
	}
	call(h_fpu_exec, insn);
}

void Mips3Jit::LWC1()
{
	if (!cop1_check())
		return;
	const V32 v = memory().read32(ea());
	set_fpr32(t, v);
}

void Mips3Jit::LDC1()
{
	if (!cop1_check())
		return;
	const V64 v = memory().read64(ea());
	set_fpr64(t, v);
}

void Mips3Jit::SWC1()   { if (cop1_check()) memory().write32(ea(), fpr32(t)); }
void Mips3Jit::SDC1()   { if (cop1_check()) memory().write64(ea(), fpr64(t)); }
void Mips3Jit::MFC1()   { if (cop1_check()) W(t, sext64(fpr32(d))); }
void Mips3Jit::DMFC1()  { if (cop1_check()) W(t, fpr64(d)); }
void Mips3Jit::MTC1()   { if (cop1_check()) set_fpr32(d, R32(t)); }
void Mips3Jit::DMTC1()  { if (cop1_check()) set_fpr64(d, R(t)); }

void Mips3Jit::CFC1()
{
	if (!cop1_check())
		return;
	if (d == 31)
		W(t, sext64(FCR31.read()));
	else
		W(t, c64(d == 0 ? u64(i64(i32(refs.fcr0))) : 0));
}

void Mips3Jit::CTC1()
{
	if (cop1_check() && d == 31)
		FCR31 = R32(t);
}

void Mips3Jit::bc1(bool on_true, bool likely)
{
	if (!cop1_check())
		return;
	const Bool set = (FCR31.read() & cc_bit(op >> 18)) != 0u;
	branch(on_true ? set : !set, branch_target(pc, simm()), likely);
}

void Mips3Jit::BC1F()   { bc1(false, false); }
void Mips3Jit::BC1T()   { bc1(true, false); }
void Mips3Jit::BC1FL()  { bc1(false, true); }
void Mips3Jit::BC1TL()  { bc1(true, true); }

// formats S and D: the moves natively, the arithmetic, conversions and compares by the handlers
// (fd: a, fs: d, ft: t)
void Mips3Jit::COP1_SD()
{
	const u32 fn = op & 0x3f;
	const bool dbl = ((op >> 21) & 31) == 0x11;
	int kind = 0;		// 1 abs, 2 mov, 3 neg, 4 movf/movt, 5 movz, 6 movn
	if (vr5500() && fn >= 0x11 && fn <= 0x13)
		kind = (fn == 0x11) ? 4 : (fn == 0x12) ? 5 : 6;
	else if (fn == 0x05)
		kind = 1;
	else if (fn == 0x06)
		kind = 2;
	else if (fn == 0x07)
		kind = 3;
	if (!kind) {
		fpu_handler();
		return;
	}
	if (!cop1_check())
		return;

	Bool cond;
	if (kind == 4) {
		const Bool c = (FCR31.read() & cc_bit(op >> 18)) != 0u;
		cond = ((op >> 16) & 1) ? c : !c;
	} else if (kind == 5) {
		cond = R(t) == 0u;
	} else if (kind == 6) {
		cond = R(t) != 0u;
	}

	if (dbl) {
		const V64 v = fpr64(d);
		switch (kind) {
			case 1: set_fpr64(a, v & 0x7fffffffffffffffull); break;
			case 2: set_fpr64(a, v); break;
			case 3: set_fpr64(a, v ^ 0x8000000000000000ull); break;
			default: set_fpr64(a, select(cond, v, fpr64(a))); break;
		}
	} else {
		const V32 v = fpr32(d);
		switch (kind) {
			case 1: set_fpr32(a, v & 0x7fffffffu); break;
			case 2: set_fpr32(a, v); break;
			case 3: set_fpr32(a, v ^ 0x80000000u); break;
			default: set_fpr32_if(cond, a, v); break;
		}
	}
}

// formats W and L: conversions
void Mips3Jit::COP1_WL()  { fpu_handler(); }

// COP1X (VR5500): the indexed loads and stores natively (base: s, index: t), PREFX, MADD and the
// others by the handlers; any other function is reserved (the interpreter's op_RI, no CU1 check)
void Mips3Jit::COP1X()
{
	if (!vr5500()) {
		interpret();		// COP3 there
		return;
	}
	const u32 fn = op & 0x3f;
	switch (fn) {
		case 0x00: case 0x01: case 0x08: case 0x09:
			break;
		case 0x0f: case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0x38: case 0x39:
			fpu_handler();
			return;
		default:
			interpret();
			return;
	}
	if (!cop1_check())
		return;
	const V32 e = R32(s) + R32(t);
	switch (fn) {
		case 0x00: { const V32 v = memory().read32(e); set_fpr32(a, v); break; }
		case 0x01: { const V64 v = memory().read64(e); set_fpr64(a, v); break; }
		case 0x08: memory().write32(e, fpr32(d)); break;
		case 0x09: memory().write64(e, fpr64(d)); break;
	}
}

} // namespace mips3
} // namespace drc
