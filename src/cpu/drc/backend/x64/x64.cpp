// x86-64 code generation.
//
// A block becomes a function `void block()`. Values live in the callee-saved
// registers (so they survive the calls to handlers and helpers) or in spill
// slots on the stack; a register is given to a value at its definition and
// taken back at its last use, and when none is free the value whose next use
// is farthest is spilled (Belady). Constants are never allocated: they are
// immediates, or loaded where needed.
//
// Each operation computes into RAX (R10 and RCX hold other operands, R11 far
// addresses) and moves the result to its register last, so a result may take
// the register of an operand dying there without care.
//
// Invariant: a register holds its value zero-extended to 64 bits.
//
// Guest slots in host registers: in a block without calls, the non-exposed
// slots used the most get a register of their own for the whole block,
// loaded at the entry; getreg and setreg become moves, and an exit's stub
// writes back the slots written so far. A fast block's linkable exit to its
// own start becomes a loop inside the block: sync, the guard again, and back
// to the top with the registers as they are.
//
// Cold code: the generated code is mostly bound by instruction fetch, so
// what seldom runs goes to the code cache's second half, out of the lines the
// blocks run in: a memory access's slow path (the sync record, the call, the
// checks after it; the fast path falls through, and the slow path jumps back
// to it), and a linkable exit's request for its link.
//
// Fast memory (Settings::mirror): R15 holds the base of a mirror of the
// guest's address space (runtime/mirror.h), and a cached access is its
// alignment test and the access at [R15 + address]. A page the mirror doesn't
// show faults; the fault handler finds the access (Backend::fault_site) and
// goes on at its slow path, in the cold code, which jumps back after it. The
// cold code also holds the access through the page cache, which an access
// that keeps faulting on one page is sent to for good (patch_site). An
// address base + k (k 16-bit, as aligned as the access) goes in the
// displacement, [R15 + base + k] (Settings::mirror_offsets); the mirror's 64KB
// guards catch what the 32-bit wrap would have sent elsewhere.
//
// The context register (Settings::context_base): R13 near the guest's
// registers, their slots at [R13 + disp8].
//
// The cycle count (Settings::cycle_reg): R14 holds limit - counter across the
// chained blocks, as PPSSPP keeps its downcount in a register. The guard is
// test R14 + jle, counter += k is sub R14, k, the superblock's check limit <=
// counter + k is cmp R14, k. The counter in memory is written only for C
// code (call_c: before the call; R14 read again after it, the handlers move
// either) and on the way back to the dispatcher (the leave thunk).

#include "x64.h"

#if defined(DRC_X64)		// (x64.h: x86-64 hosts only)
#include "asm_x64.h"

#include <algorithm>
#include <cstring>

namespace drc {
namespace x64 {

namespace {

#if defined(_WIN32)
static const int kArgs[] = { RCX, RDX, R8, R9 };
static const int kPool[] = { RBX, RSI, RDI, RBP, R12, R13, R14, R15 };
static const int kShadow = 32;
#else
static const int kArgs[] = { RDI, RSI, RDX, RCX, R8, R9 };
static const int kPool[] = { RBX, RBP, R12, R13, R14, R15 };
static const int kShadow = 0;
#endif
static const int kNumArgs = int(sizeof(kArgs) / sizeof(kArgs[0]));
static const int kCycleReg = R14;		// Settings::cycle_reg (the pool's last but one, R15 after it)
static const int kContextReg = R13;		// Settings::context_base (before R14)
static const int kPoolSize = int(sizeof(kPool) / sizeof(kPool[0]));
static const int kMaxSpills = 64;		// the shared frame's spill area
// R8 and R9 hold values too in blocks without calls: no handler argument
// goes there, and they are saved around a slow path's call, in two slots
// after the spills
static const int kScratchPool[] = { R8, R9 };
static const int kScratchSaves = 2;

// Vectors: V128 values live in xmm3-xmm15; xmm0-xmm2 are the scratch of the
// lowerings (xmm0 and xmm1 the scalar floating point's too, for one
// instruction). Win64 has xmm6-xmm15 callee-saved: a block with vectors saves
// them at its entry and every exit puts them back.
static const int kXPool[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
static const int X0 = 0, X1 = 1, X2 = 2;
static const int kMaxVSpills = 32;		// the shared frame's vector spill area
#if defined(_WIN32)
static const int kXSaves = 10;
#else
static const int kXSaves = 0;
#endif
// (rsp is 16-byte aligned in a block: these are)
inline u32 vspill_base() { return (u32(kShadow + 8 * (kMaxSpills + kScratchSaves)) + 15) & ~15u; }
inline u32 xsave_base() { return vspill_base() + 16 * kMaxVSpills; }

// the frame the thunk sets up: shadow space, spill slots, the vector spills,
// the xmm saves; 16-byte aligned at calls (on entry rsp is 8 off; then the pushes)
inline u32 frame_size()
{
	u32 f = xsave_base() + 16 * kXSaves;
	if ((8 + 8 * kPoolSize + f) % 16 != 0)
		f += 8;
	return f;
}

int width(Type t) { return t == Type::I64 ? 64 : 32; }

int access_bits(Type t)
{
	switch (t) {
		case Type::I1:
		case Type::I8:  return 8;
		case Type::I16: return 16;
		case Type::I32: return 32;
		default:        return 64;
	}
}

bool narrow(Type t) { return t == Type::I1 || t == Type::I8 || t == Type::I16; }

// where a value is now: for the exit stubs, emitted after the block
struct Loc {
	int reg;
	i32 spill;
	bool is_const;
	u64 k;
	Loc() : reg(-1), spill(-1), is_const(false), k(0) {}
};
// an exit with a sync record, a link, a table lookup, slots to write back
// or the loop: its jump lands on a stub (its record's locations: locs[first, first + count))
// (cold: its jump is in the cold code)
struct ExitStub { size_t at; const SyncRecord* rec; bool linkable; bool indirect; bool loop; u32 pc; u32 writeback; u32 first_loc, num_locs; bool known; bool cold; };

inline ExitStub make_stub(size_t at, const SyncRecord* rec, bool linkable, bool indirect, bool loop, u32 pc, u32 writeback, u32 first_loc)
{
	ExitStub s = { at, rec, linkable, indirect, loop, pc, writeback, first_loc, 0, false, false };
	return s;
}

// The compiler's working memory, kept between blocks (the vectors keep their
// room: no allocation per block once they have grown)
struct Scratch {
	std::vector<ExitStub> stubs;
	std::vector<Loc> stub_locs;
	std::vector<int> cached_reg, vpool;
	std::vector<u32> cached_slots, uses, use_cursor, use_end, count, fill, busy, order;
	std::vector<u8> aliased, spill_valid, folded, fused, tested, sync_used, rmw, cyc_cmp, skipped, addfold;
	std::vector<i32> resident, reg_of, spill_of;
	std::vector<i32> free_spills;		// spill slots whose value died: taken again first
	std::vector<Value> current_operands;
	// the V128 values: their xmm register, their vector spill slot
	std::vector<i32> xreg_of, xspill_of;
	std::vector<u8> xspill_valid;
	std::vector<i32> free_vspills;
	std::vector<V128> pool;				// the block's vector constants, then the lowerings'
};

static Scratch& scratch()
{
	static DRC_THREAD_LOCAL Scratch* s = NULL;
	if (s == NULL)
		s = new Scratch();
	return *s;
}

// for_each_operand's function objects
struct CountUses {
	std::vector<u32>& count;
	explicit CountUses(std::vector<u32>& c) : count(c) {}
	void operator()(Value v) { count[v]++; }
};
struct FillUses {
	std::vector<u32>& uses;
	std::vector<u32>& fill;
	u32 pos;
	FillUses(std::vector<u32>& u, std::vector<u32>& f) : uses(u), fill(f), pos(0) {}
	void operator()(Value v) { uses[fill[v]++] = pos; }
};
struct PushOperand {
	std::vector<Value>& out;
	explicit PushOperand(std::vector<Value>& o) : out(o) {}
	void operator()(Value v) { out.push_back(v); }
};
// most used first
struct ByCountDesc {
	const std::vector<u32>& count;
	explicit ByCountDesc(const std::vector<u32>& c) : count(c) {}
	bool operator()(u32 a, u32 b) const { return count[a] > count[b]; }
};

class Compiler {
public:
	Compiler(const Block& b, const Env& e, Assembler& a, Assembler& c, bool near, u64 leave, LinkRequest* req, const Guard* g, u64* cnt,
	         const Settings& o, std::vector<FaultSite>& fs)
		: spills(0), num_cached(0), self_loop(false), entry_offset(0),
		  block(b), env(e), as(a), cold(c), in_cold(false), sites(fs), near_image(near), leave_addr(leave), request(req), guard(g), counter(cnt), opt(o),
		  failed(false), pending_watch(~size_t(0)), pending_resume(0), pending_addr(RAX), pending_precise(false),
		  sc(scratch()), stubs(sc.stubs), cached_reg(sc.cached_reg), cached_slots(sc.cached_slots), aliased(sc.aliased),
		  value_pool(kPoolSize), vpool(sc.vpool), scratch_pool(false), resident(sc.resident), dirty(0), exposed_cached(0),
		  written(0), loop_head(0), uses(sc.uses), use_cursor(sc.use_cursor), use_end(sc.use_end), reg_of(sc.reg_of),
		  spill_of(sc.spill_of), spill_valid(sc.spill_valid), folded(sc.folded), fused(sc.fused), tested(sc.tested),
		  rmw(sc.rmw), fused_cc(CC_E), num_spill_slots(0), current(0), current_operands(sc.current_operands),
		  xreg_of(sc.xreg_of), xspill_of(sc.xspill_of), xspill_valid(sc.xspill_valid), num_vspill_slots(0),
		  xsaved(false), pool_addr(0), k_ffff(0), k_8000(0), k_w8000(0),
		  cyc_on(false), cyc_slot(kNoSlot), lim_slot(kNoSlot), cyc_cmp(sc.cyc_cmp), skipped(sc.skipped), addfold(sc.addfold)
	{
		stubs.clear();
		sc.stub_locs.clear();
		if (opt.cycle_reg && opt.cycle_counter && opt.cycle_limit) {
			for (u32 s = 0; s < u32(env.slots.size()); s++) {
				if (env.slots[s].addr == static_cast<const void*>(opt.cycle_counter) && env.slots[s].type == Type::I64)
					cyc_slot = s;
				if (env.slots[s].addr == static_cast<const void*>(opt.cycle_limit) && env.slots[s].type == Type::I64)
					lim_slot = s;
			}
			cyc_on = cyc_slot != kNoSlot && lim_slot != kNoSlot;
		}
	}

	bool run();
	u64 spills;
	int num_cached;
	bool self_loop;
	size_t entry_offset;		// the code after the block's constants
	std::vector<size_t> guard_fails;	// the rel32s of the guard's failing jumps (Backend::guard_fails)

private:
	// --- analysis ---
	void analyze();
	void choose_cached_slots();
	u32 next_use(Value v) const { return use_cursor[v] < use_end[v] ? uses[use_cursor[v]] : ~u32(0); }

	// --- registers ---
	int alloc(Value v, int hint = -1);
	int hint_of(Value v) const;		// v's register, if v dies here and it is free now
	void spill(Value v);
	void release_dying(u32 pos);
	void consume_uses(u32 pos);

	// --- operands ---
	bool is_const(Value v) const { return block.insts[v].op == Op::Const; }
	u64 const_of(Value v) const { return block.insts[v].imm(); }
	bool imm32(Value v, int size, i32& out) const;
	void load_to(int r, Value v);
	int reg_or_load(Value v, int scratch);
	Mem slot_mem(u32 slot)
	{
		const u64 addr = u64(reinterpret_cast<uintptr_t>(env.slots[slot].addr));
		if (opt.context_base) {			// near the context register: [R13 + disp8]
			const i64 off = i64(addr) - i64(u64(reinterpret_cast<uintptr_t>(opt.context_base)));
			if (Assembler::fits_i8(off))
				return Mem::at(kContextReg, i32(off));
		}
		return abs_mem(addr);
	}
	Mem abs_mem(u64 addr);			// RIP-relative when it reaches, else through R11
	void exit_to_leave(size_t at) { as.patch_rel32_to(at, leave_addr); }
	Mem spill_mem(i32 s) const { return Mem::at(RSP, kShadow + 8 * s); }
	void mask(int r, Type t);
	void def(Value v, int from);			// the result, from a scratch register

	// --- operations ---
	bool emit(u32 pos);
	size_t page_walk(const PageTables& pt, bool write, Value addr);
	size_t linear_access(const PageTables& pt, const Inst& in, bool write, int dest, size_t& to_func, size_t& done);
	// the pool without the pinned register (Settings::pinned_base: R15, the last one)
	// (the pinned ones are the pool's last: R15, then R14, then R13)
	int pool_size() const { return kPoolSize - (opt.context_base ? 3 : cyc_on ? 2 : opt.pinned_base ? 1 : 0); }
	// Settings::cycle_reg: R14 = limit - counter (the members: at the end)
	bool is_cycles(u32 slot) const { return cyc_on && slot == cyc_slot; }
	bool is_limit(u32 slot) const { return cyc_on && slot == lim_slot; }
	void total_to(int r);			// r = the counter (limit - R14)
	void total_from(int r);			// R14 = limit - r
	void call_c(const void* fn);	// the counter written before, R14 read again after
	void load_slot(int r, u32 slot, int bits);		// (the counter's: computed)
	void find_cycle_compares();
	Loc where(Value v) const;
	void load_loc(int r, const Loc& l, int bits = 32);
	int cache_walk(const PageTables& pt, const void* cache, Value addr, int bytes, std::vector<size_t>& to_slow);
	void abort_exit();				// after a memory function: the abort slot set ends the block
	size_t emit_guard_fail();		// the guard's test: the jump taken when the block may not run
	void find_self_loop();
	// locs: where the record's values are, for a stub; else where they are now
	void emit_sync(const SyncRecord* rec, const Loc* locs = NULL);	// uses RAX, R11
	void emit_verify(const SyncRecord* rec);		// uses RCX, R11; keeps RAX
	void emit_load(u32 pos, const Inst& in);
	void emit_store(const Inst& in);
	void emit_binary(u32 pos, const Inst& in);
	bool emit_shift(const Inst& in);
	Cond emit_compare_flags(const Inst& in);
	Cond emit_overflow_flags(const Inst& in);
	void emit_cast(u32 pos, const Inst& in);
	bool slot_operand(Value v, int size, Mem& m);		// a folded getreg as a memory operand

	const Block& block;
	const Env& env;
	Assembler& as;
	// The cold code (CodeCache's second half): the slow paths, out of the way
	// of the code that runs. to_cold() swaps the two assemblers, so that the
	// code emitting a slow path writes it there as it would inline (sizes,
	// rel32 offsets: the cold code's), then to_hot() swaps them back
	Assembler& cold;
	bool in_cold;
	void to_cold() { std::swap(as, cold); in_cold = true; }
	void to_hot() { std::swap(as, cold); in_cold = false; }
	// the slow path of a cached access, after its fast path: begin_cold()
	// sends the fast path's jumps (rel32s in the code that runs) to the cold
	// code and returns where the fast path goes on (right after it); the slow
	// path is emitted, then end_cold() jumps back there
	u64 begin_cold(const std::vector<size_t>& to_slow);
	void end_cold(u64 resume);
	// Settings::mirror: an access's alignment test (its jump into to_slow);
	// returns the address's register, and where a jump may replace the access
	std::vector<FaultSite>& sites;
	int mirror_check(Value addr, int bytes, std::vector<size_t>& to_slow, u64& patch, i32& disp);
	void mirror_pad(u64 patch);		// 5 bytes from patch at least (a jump's)
	bool near_image;
	u64 leave_addr;
	LinkRequest* request;
	const Guard* guard;
	u64* counter;
	const Settings& opt;
	bool failed;
	size_t pending_watch;			// page_walk's jump for a watched page
	size_t pending_resume;			// where a write that isn't to code goes on
	int pending_addr;				// the register page_walk had the address in
	bool pending_precise;			// the code bitmap can tell code from data
	void emit_precise_watch(const Inst& in, std::vector<size_t>& to_slow);
	// a constant address in a fast block: 1, plain memory at host; 2, a
	// handler's page; 0, walk the tables at run time
	int const_page(const PageTables& pt, bool write, const Inst& in, u8*& host) const;
	Scratch& sc;
	std::vector<ExitStub>& stubs;
	void emit_exit(size_t jump_at, const Inst& in);
	void write_back(u32 mask);

	// guest slots in host registers (see the top)
	std::vector<int>& cached_reg;		// per slot: its register, or -1
	std::vector<u32>& cached_slots;		// the slots, by bit in the masks
	std::vector<u8>& aliased;			// a cached getreg: its value is the slot's register
	int value_pool;						// kPool[0, value_pool) hold values
	std::vector<int>& vpool;			// the registers values get
	bool scratch_pool;					// R8, R9 among them
	void save_scratch_pool(bool restore);
	std::vector<i32>& resident;			// a value computed in its slot's register
	u32 dirty;							// cached slots written so far
	u32 exposed_cached;					// cached slots the handlers see
	u32 to_write_back() const { return self_loop ? written : dirty; }
	void around_handler(bool after);	// exposed cached slots: to memory, and back
	u32 written;						// cached slots written anywhere in the block
	size_t loop_head;

	std::vector<u32>& uses;				// per value: its use positions
	std::vector<u32>& use_cursor;
	std::vector<u32>& use_end;
	std::vector<i32>& reg_of;
	std::vector<i32>& spill_of;
	std::vector<u8>& spill_valid;
	std::vector<u8>& folded;			// a getreg read from memory where it is used
	std::vector<u8>& fused;				// a compare whose only user, the next exit.if, branches on it
	std::vector<u8>& tested;			// an and whose only user, the compare with 0 next, tests it
	std::vector<u8>& rmw;				// slot += k: 1 the add (on memory), 2 its setreg (nothing)
	Cond fused_cc;
	int owner[16];
	i32 num_spill_slots;
	u32 current;
	std::vector<Value>& current_operands;
	// the last use of a value (itself when it has none)
	u32 last_use(size_t v) const { return use_cursor[v] < use_end[v] ? uses[use_end[v] - 1] : u32(v); }
	// v is in register r (not a constant, not read from its slot)
	bool in_reg(Value v, int r) const { return r >= 0 && !is_const(v) && !folded[v] && reg_of[v] == r; }
	// an exit stub's record locations (NULL: none kept)
	const Loc* stub_locs(u32 first) const { return sc.stub_locs.empty() ? NULL : &sc.stub_locs[0] + first; }

	// --- vectors (see the top) ---
	std::vector<i32>& xreg_of;
	std::vector<i32>& xspill_of;
	std::vector<u8>& xspill_valid;
	int xowner[16];
	i32 num_vspill_slots;
	bool xsaved;						// xmm6-xmm15 saved at the entry: every exit restores them
	u64 pool_addr;						// the constants, 16-byte aligned before the code
	u32 k_ffff, k_8000, k_w8000;		// the lowerings' constants: their pool index

	// Settings::cycle_reg: on, the slots of the counter and the limit
	bool cyc_on;
	u32 cyc_slot, lim_slot;
	std::vector<u8>& cyc_cmp;		// a compare limit <= counter + k: cmp R14, k
	std::vector<u8>& skipped;		// what that compare reads: not made
	std::vector<u8>& addfold;		// base + k in its access's displacement (Settings::mirror_offsets): not made
	int addr_reg(Value a, int scratch);		// an access's address in a register (scratch: when it is made there)
	void addr_to(int r, Value a);

	bool is_vec(Value v) const { return block.insts[v].type == Type::V128; }
	bool is_vconst(Value v) const { return block.insts[v].op == Op::VConst; }
	Mem vspill_mem(i32 s) const { return Mem::at(RSP, i32(vspill_base()) + 16 * s); }
	int xalloc(Value v, int hint = -1);
	int xhint_of(Value v) const;
	void xspill(Value v);
	void xload_to(int x, Value v);
	int xreg_or_load(Value v, int scratch);
	void xdef(Value v, int from);
	void xsave_regs(bool restore);
	bool emit_vector(u32 pos, const Inst& in);
	template <typename F> void xbinary(u32 pos, Value a, Value b, bool commutative, const F& op);
	template <typename F> void xunary(u32 pos, Value a, const F& op);

public:
	// for the vector lowerings' function objects
	Mem pool_mem(u32 index) const { return Mem::abs(pool_addr + 16 * u64(index)); }
	void x_u16_biased(int x, int scratch);	// a signed I32x4 saturated to 0-65535, minus 0x8000
	u32 w8000() const { return k_w8000; }
};

// C code may run there: the counter, the limit may change
static bool may_run_c(Op op)
{
	return op == Op::Call || op == Op::Load || op == Op::Store;
}

// Settings::cycle_reg. The counter's getreg used once, by counter +/- k stored
// straight back (only constants in between): R14 -/+= k (rmw). limit <=
// counter + k, the getregs and the add used there only, nothing in between
// that may change the counter or the limit (C code, a setreg; the exits'
// records only on their way out): cmp R14, k (signed: R14 <= k), and the
// values it reads are not made.
void Compiler::find_cycle_compares()
{
	const size_t n = block.insts.size();
	cyc_cmp.assign(n, 0);
	skipped.assign(n, 0);
	if (!cyc_on)
		return;
	for (size_t p = 0; p < n; p++) {
		const Inst& g = block.insts[p];
		if (g.op != Op::GetReg || g.c != cyc_slot || use_end[p] - use_cursor[p] != 1)
			continue;
		const u32 q = uses[use_cursor[p]];
		const Inst& a = block.insts[q];
		i32 k = 0;
		if ((a.op != Op::Add && a.op != Op::Sub) || a.type != Type::I64 || a.a != p || !imm32(a.b, 64, k)
			|| use_end[q] - use_cursor[q] != 1)
			continue;
		bool only_consts = true;
		for (u32 x = u32(p) + 1; x < q && only_consts; x++)
			only_consts = block.insts[x].op == Op::Const;
		const u32 u = uses[use_cursor[q]];
		const Inst& s = block.insts[u];
		if (only_consts && u == q + 1 && s.op == Op::SetReg && s.c == cyc_slot && s.a == q) {
			folded[p] = 1;
			rmw[q] = 1;
			rmw[q + 1] = 2;
			continue;
		}
		if (a.op != Op::Add || s.op != Op::CmpUle || s.b != q || Type::E(s.c) != Type::I64)
			continue;
		const Value l = s.a;
		if (is_const(l) || block.insts[l].op != Op::GetReg || block.insts[l].c != lim_slot)
			continue;
		bool ok = true;
		for (u32 x = std::min(u32(p), u32(l)) + 1; x < u && ok; x++) {
			const Inst& in = block.insts[x];
			ok = !may_run_c(in.op) && !(in.op == Op::SetReg && (in.c == cyc_slot || in.c == lim_slot));
		}
		if (!ok)
			continue;
		cyc_cmp[u] = 1;
		skipped[p] = skipped[q] = 1;
		if (use_end[l] - use_cursor[l] == 1)
			skipped[l] = 1;
	}
}

void Compiler::analyze()
{
	const size_t n = block.insts.size();
	std::vector<u32>& count = sc.count;
	count.assign(n + 1, 0);
	CountUses count_uses(count);
	for (size_t i = 0; i < n; i++)
		for_each_operand(block.insts[i], block, count_uses);
	use_cursor.assign(n, 0);
	use_end.assign(n, 0);
	u32 total = 0;
	for (size_t v = 0; v < n; v++) {
		use_cursor[v] = total;
		total += count[v];
		use_end[v] = total;
	}
	uses.assign(total, 0);
	std::vector<u32>& fill = sc.fill;
	fill.assign(use_cursor.begin(), use_cursor.end());
	FillUses filler(uses, fill);
	for (size_t i = 0; i < n; i++) {
		filler.pos = u32(i);
		for_each_operand(block.insts[i], block, filler);
	}

	// x & k compared with 0 right after, and used nowhere else: test x, k
	// there (the and is not emitted; x's use moves to the compare)
	tested.assign(n, 0);
	for (size_t p = 0; p + 1 < n; p++) {
		const Inst& a = block.insts[p];
		const Inst& c = block.insts[p + 1];
		i32 k = 0;
		if (a.op != Op::And || is_const(a.a) || !imm32(a.b, width(a.type), k)
			|| use_end[p] - use_cursor[p] != 1 || uses[use_cursor[p]] != p + 1
			|| (c.op != Op::CmpEq && c.op != Op::CmpNe) || c.a != p || !is_const(c.b) || const_of(c.b) != 0)
			continue;
		for (u32 j = use_cursor[a.a]; j < use_end[a.a]; j++)
			if (uses[j] == p)
				uses[j] = u32(p + 1);
		tested[p] = 1;
	}

	// Settings::mirror_offsets: base + k used once, as the address of an
	// access through the mirror, k 16-bit and as aligned as the access: the
	// access is [R15 + base + k] (base's use moves there), the add not made
	addfold.assign(n, 0);
	if (opt.mirror && opt.mirror_offsets && opt.cold_paths) {
		for (size_t p = 0; p < n; p++) {
			const Inst& a = block.insts[p];
			i32 k = 0;
			if (a.op != Op::Add || a.type != Type::I32 || is_const(a.a) || !imm32(a.b, 32, k) || k < -32768 || k > 32767
				|| use_end[p] - use_cursor[p] != 1)
				continue;
			const u32 q = uses[use_cursor[p]];
			const Inst& m = block.insts[q];
			if ((m.op != Op::Load && m.op != Op::Store) || m.a != p)
				continue;
			const PageTables& pt = env.spaces[m.c].pages;
			if ((m.op == Op::Load ? pt.read_cache : pt.write_cache) == NULL || pt.linear_host || (k & (access_bits(m.type) / 8 - 1)))
				continue;
			const Value x = a.a;
			for (u32 j = use_cursor[x]; j < use_end[x]; j++)
				if (uses[j] == p) {
					uses[j] = q;
					break;
				}
			std::sort(uses.begin() + use_cursor[x], uses.begin() + use_end[x]);
			addfold[p] = 1;
		}
	}

	reg_of.assign(n, -1);
	spill_of.assign(n, -1);
	spill_valid.assign(n, 0);
	sc.free_spills.clear();
	for (int k = 0; k < 16; k++)
		owner[k] = -1;
	xreg_of.assign(n, -1);
	xspill_of.assign(n, -1);
	xspill_valid.assign(n, 0);
	sc.free_vspills.clear();
	for (int k = 0; k < 16; k++)
		xowner[k] = -1;

	choose_cached_slots();
	for (size_t k = 0; k < cached_slots.size(); k++)
		owner[cached_reg[cached_slots[k]]] = -2;		// never a value's
	bool calls = false;
	for (size_t p = 0; p < n; p++)
		calls |= block.insts[p].op == Op::Call;
	vpool.assign(kPool, kPool + value_pool);
	scratch_pool = !calls && opt.scratch_pool;
	if (scratch_pool)
		vpool.insert(vpool.end(), kScratchPool, kScratchPool + kScratchSaves);

	// a cached getreg whose uses all come before the slot is written again
	// reads the slot's register itself
	aliased.assign(n, 0);
	for (size_t p = 0; p < n; p++) {
		const Inst& g = block.insts[p];
		if (g.op != Op::GetReg || cached_reg[g.c] < 0 || use_cursor[p] == use_end[p])
			continue;
		const u32 last = uses[use_end[p] - 1];
		bool ok = true;
		for (u32 k = u32(p) + 1; k < last && ok; k++)
			if (block.insts[k].op == Op::SetReg && block.insts[k].c == g.c)
				ok = false;
		aliased[p] = ok;
	}

	// a value whose only next step is going into a cached slot (setreg right
	// after it) is computed in the slot's register, when the slot's old value
	// isn't read any more and the slot isn't written again while it lives
	resident.assign(n, -1);
	std::vector<u32>& busy = sc.busy;
	busy.assign(env.slots.size(), 0);		// the last read of a value in the slot's register
	for (size_t p = 0; p < n; p++) {
		const Inst& in = block.insts[p];
		if (in.op == Op::GetReg && aliased[p])
			busy[in.c] = std::max(busy[in.c], last_use(p));
		if (p + 1 >= n || in.op == Op::GetReg || in.op == Op::Const || in.op == Op::Call || in.type != Type::I32)
			continue;
		const Inst& set = block.insts[p + 1];
		if (set.op != Op::SetReg || set.a != p || cached_reg[set.c] < 0 || busy[set.c] > p)
			continue;
		const u32 last = last_use(p);
		bool ok = true;
		for (u32 k = u32(p) + 2; k < last && ok; k++)
			if (block.insts[k].op == Op::SetReg && block.insts[k].c == set.c)
				ok = false;
		if (ok) {
			resident[p] = i32(set.c);
			busy[set.c] = std::max(busy[set.c], last);
		}
	}

	// a getreg used once, with nothing in between that may change its slot,
	// is read from memory by its user instead of taking a register (not by a
	// sync record: the record itself may write the slot first)
	std::vector<u8>& sync_used = sc.sync_used;
	sync_used.assign(n, 0);
	for (size_t k = 0; k < block.sync_items.size(); k++) {
		const SyncItem& it = block.sync_items[k];
		if (it.value != kNoValue && it.value < n)
			sync_used[it.value] = 1;
	}
	folded.assign(n, 0);
	for (size_t p = 0; p < n; p++) {
		const Inst& g = block.insts[p];
		if (g.op != Op::GetReg || g.type == Type::V128 || use_end[p] - use_cursor[p] != 1 || cached_reg[g.c] >= 0 || sync_used[p]
			|| is_cycles(g.c))		// (the counter's: see find_cycle_compares())
			continue;
		const u32 user = uses[use_cursor[p]];
		const bool exposed = env.slots[g.c].exposed;
		bool ok = true;
		for (u32 k = u32(p) + 1; k < user && ok; k++) {
			const Inst& in = block.insts[k];
			if (in.op == Op::Call || (in.op == Op::SetReg && in.c == g.c)
				|| (exposed && (in.op == Op::Load || in.op == Op::Store)))
				ok = false;
		}
		// far (the cache away from the image, or a slot in the heap): slot_mem
		// would need R11, which a store's data load must not take (the page)
		folded[p] = ok && near_image && as.rip_reachable(u64(reinterpret_cast<uintptr_t>(env.slots[g.c].addr)), 1 << 20);
	}

	// slot = slot +/- k (the getreg folded, the result only stored back,
	// right after): add [slot], k
	rmw.assign(n, 0);
	for (size_t q = 0; q + 1 < n; q++) {
		const Inst& a = block.insts[q];
		const Inst& s = block.insts[q + 1];
		i32 k = 0;
		if ((a.op != Op::Add && a.op != Op::Sub) || narrow(a.type) || is_const(a.a) || !folded[a.a]
			|| !imm32(a.b, width(a.type), k) || use_end[q] - use_cursor[q] != 1 || uses[use_cursor[q]] != q + 1
			|| s.op != Op::SetReg || s.a != q || s.c != block.insts[a.a].c || cached_reg[s.c] >= 0
			|| env.slots[s.c].type != a.type)
			continue;
		rmw[q] = 1;
		rmw[q + 1] = 2;
	}
	find_cycle_compares();

	// a compare used only by the exit.if right after it: cmp + jcc
	fused.assign(n, 0);
	for (size_t p = 0; p + 1 < n; p++) {
		const Inst& in = block.insts[p];
		const Inst& next = block.insts[p + 1];
		if (in.op >= Op::CmpEq && in.op <= Op::OvfSub && next.op == Op::ExitIf && next.a == p
			&& use_end[p] - use_cursor[p] == 1)
			fused[p] = 1;
	}
}

// The slots worth a register: non-exposed I32 ones, outside the sync records
// (those write slots behind the register's back), in blocks without calls
// (a helper may read or write any slot). Most used first.
void Compiler::choose_cached_slots()
{
	const size_t ns = env.slots.size();
	cached_reg.assign(ns, -1);
	cached_slots.clear();
	value_pool = pool_size();
	if (opt.loops_with_calls)
		find_self_loop();
	for (size_t p = 0; p < block.insts.size(); p++)
		if (block.insts[p].op == Op::Call)
			return;
	if (!opt.slot_cache)
		return;

	if (!opt.loops_with_calls)
		find_self_loop();
	// straight-line code gains nothing measurable (each slot is read and
	// written a few times, and the values lose the registers): loops only
	if (!self_loop && !opt.slot_cache_all)
		return;

	// the accesses in the loop (up to its last exit back to the top) weigh more
	size_t loop_end = 0;
	for (size_t p = 0; p < block.insts.size(); p++) {
		const Inst& in = block.insts[p];
		if ((in.op == Op::Exit || in.op == Op::ExitIf) && (in.flags & kExitLinkable) && in.c == block.guest_pc)
			loop_end = p + 1;
	}
	std::vector<u32>& count = sc.count;
	count.assign(ns, 0);
	for (size_t p = 0; p < block.insts.size(); p++) {
		const Inst& in = block.insts[p];
		if (in.op == Op::GetReg || in.op == Op::SetReg)
			count[in.c] += p < loop_end ? 8 : 1;
	}
	for (size_t k = 0; k < block.sync_items.size(); k++) {
		const SyncItem& it = block.sync_items[k];
		count[it.slot] = 0;
		if (it.base != kNoSlot)
			count[it.base] = 0;
	}
	if (env.abort_slot != kNoSlot) count[env.abort_slot] = 0;
	if (env.jump.pc_slot != kNoSlot) count[env.jump.pc_slot] = 0;
	std::vector<u32>& order = sc.order;
	order.clear();
	for (u32 s = 0; s < ns; s++) {
		const Slot& sl = env.slots[s];
		if (sl.type != Type::I32 || count[s] < (self_loop ? 1u : 2u))
			continue;
		order.push_back(s);
	}
	std::stable_sort(order.begin(), order.end(), ByCountDesc(count));
	const int most = pool_size() >= 8 ? 4 : pool_size() >= 6 ? 3 : 2;	// the rest for values
	for (size_t k = 0; k < order.size(); k++) {
		if (int(cached_slots.size()) >= most)
			break;
		cached_slots.push_back(order[k]);
	}
	value_pool = pool_size() - int(cached_slots.size());
	for (size_t k = 0; k < cached_slots.size(); k++) {
		cached_reg[cached_slots[k]] = kPool[value_pool + int(k)];
		if (env.slots[cached_slots[k]].exposed)
			exposed_cached |= u32(1) << k;
	}
	num_cached = int(cached_slots.size());

	for (size_t p = 0; p < block.insts.size(); p++) {
		const Inst& in = block.insts[p];
		if (in.op == Op::SetReg && cached_reg[in.c] >= 0)
			for (size_t k = 0; k < cached_slots.size(); k++)
				if (cached_slots[k] == in.c)
					written |= u32(1) << k;
	}
}

void Compiler::find_self_loop()
{
	for (size_t p = 0; p < block.insts.size(); p++) {
		const Inst& in = block.insts[p];
		if ((in.op == Op::Exit || in.op == Op::ExitIf) && (in.flags & kExitLinkable) && (guard || block.kernel) && in.c == block.guest_pc)
			self_loop = true;
	}
}

// a memory handler sees the exposed slots: they go to memory before it, and
// come back after it (it may change them)
void Compiler::around_handler(bool after)
{
	if (!after) {
		write_back(exposed_cached & to_write_back());
		return;
	}
	for (size_t k = 0; k < cached_slots.size(); k++)
		if (exposed_cached & (u32(1) << k))
			as.load(32, cached_reg[cached_slots[k]], slot_mem(cached_slots[k]));
}

// R8 and R9 don't survive a call: they wait in their slots
void Compiler::save_scratch_pool(bool restore)
{
	if (!scratch_pool)
		return;
	for (int k = 0; k < kScratchSaves; k++) {
		if (restore)
			as.load(64, kScratchPool[k], spill_mem(kMaxSpills + k));
		else
			as.store(64, spill_mem(kMaxSpills + k), kScratchPool[k]);
	}
}

void Compiler::write_back(u32 mask)
{
	for (size_t k = 0; k < cached_slots.size(); k++)
		if (mask & (u32(1) << k))
			as.store(32, slot_mem(cached_slots[k]), cached_reg[cached_slots[k]]);
}

int Compiler::hint_of(Value v) const
{
	if (v == kNoValue || is_const(v) || folded[v] || reg_of[v] < 0)
		return -1;
	return owner[reg_of[v]] == -1 ? reg_of[v] : -1;		// (a slot's register: -2)
}

int Compiler::alloc(Value v, int hint)
{
	if (use_cursor[v] == use_end[v])
		return -1;			// never used
	if (resident[v] >= 0) {
		reg_of[v] = cached_reg[resident[v]];	// not owned: never spilled
		return reg_of[v];
	}
	if (hint >= 0 && owner[hint] == -1) {
		owner[hint] = int(v);
		reg_of[v] = hint;
		return hint;
	}
	for (size_t k = 0; k < vpool.size(); k++) {
		const int r = vpool[k];
		if (owner[r] < 0) {
			owner[r] = int(v);
			reg_of[v] = r;
			return r;
		}
	}
	// evict the value used farthest away, never an operand of this instruction
	int best = -1;
	u32 best_next = 0;
	for (size_t k = 0; k < vpool.size(); k++) {
		const int r = vpool[k];
		const Value w = Value(owner[r]);
		bool operand = false;
		for (size_t j = 0; j < current_operands.size(); j++)
			operand |= current_operands[j] == w;
		if (operand)
			continue;
		const u32 nu = next_use(w);
		if (best < 0 || nu > best_next) {
			best = r;
			best_next = nu;
		}
	}
	spill(Value(owner[best]));
	owner[best] = int(v);
	reg_of[v] = best;
	return best;
}

void Compiler::spill(Value v)
{
	const int r = reg_of[v];
	if (!spill_valid[v]) {
		if (spill_of[v] < 0) {
			if (!sc.free_spills.empty()) {
				spill_of[v] = sc.free_spills.back();
				sc.free_spills.pop_back();
			} else {
				if (num_spill_slots >= kMaxSpills)
					failed = true;		// more live at once than the shared frame holds
				spill_of[v] = num_spill_slots++ % kMaxSpills;
			}
		}
		as.store(64, spill_mem(spill_of[v]), r);
		spill_valid[v] = 1;
		spills++;
	}
	owner[r] = -1;
	reg_of[v] = -1;
}

// --- the xmm registers: as the GPRs (Belady), for the V128 values ---

int Compiler::xhint_of(Value v) const
{
	if (v == kNoValue || is_vconst(v) || xreg_of[v] < 0)
		return -1;
	return xowner[xreg_of[v]] == -1 ? xreg_of[v] : -1;
}

int Compiler::xalloc(Value v, int hint)
{
	if (use_cursor[v] == use_end[v])
		return -1;			// never used
	if (hint >= 0 && xowner[hint] == -1) {
		xowner[hint] = int(v);
		xreg_of[v] = hint;
		return hint;
	}
	for (size_t k = 0; k < sizeof(kXPool) / sizeof(kXPool[0]); k++) {
		const int x = kXPool[k];
		if (xowner[x] < 0) {
			xowner[x] = int(v);
			xreg_of[v] = x;
			return x;
		}
	}
	int best = -1;
	u32 best_next = 0;
	for (size_t k = 0; k < sizeof(kXPool) / sizeof(kXPool[0]); k++) {
		const int x = kXPool[k];
		const Value w = Value(xowner[x]);
		bool operand = false;
		for (size_t j = 0; j < current_operands.size(); j++)
			operand |= current_operands[j] == w;
		if (operand)
			continue;
		const u32 nu = next_use(w);
		if (best < 0 || nu > best_next) {
			best = x;
			best_next = nu;
		}
	}
	xspill(Value(xowner[best]));
	xowner[best] = int(v);
	xreg_of[v] = best;
	return best;
}

void Compiler::xspill(Value v)
{
	const int x = xreg_of[v];
	if (!xspill_valid[v]) {
		if (xspill_of[v] < 0) {
			if (!sc.free_vspills.empty()) {
				xspill_of[v] = sc.free_vspills.back();
				sc.free_vspills.pop_back();
			} else {
				if (num_vspill_slots >= kMaxVSpills)
					failed = true;
				xspill_of[v] = num_vspill_slots++ % kMaxVSpills;
			}
		}
		as.movdqa_store(vspill_mem(xspill_of[v]), x);
		xspill_valid[v] = 1;
		spills++;
	}
	xowner[x] = -1;
	xreg_of[v] = -1;
}

void Compiler::xload_to(int x, Value v)
{
	if (is_vconst(v)) {
		const V128& k = block.vconsts[block.insts[v].c];
		if (k == V128())
			as.sse(0x66, 0xEF, false, x, x);					// pxor
		else if (k == V128(~u64(0), ~u64(0)))
			as.sse(0x66, 0x76, false, x, x);					// pcmpeqd
		else
			as.movdqa_load(x, pool_mem(block.insts[v].c));
	} else if (xreg_of[v] >= 0) {
		as.movdqa(x, xreg_of[v]);
	} else {
		as.movdqa_load(x, vspill_mem(xspill_of[v]));
	}
}

int Compiler::xreg_or_load(Value v, int scratch)
{
	if (!is_vconst(v) && xreg_of[v] >= 0)
		return xreg_of[v];
	xload_to(scratch, v);
	return scratch;
}

void Compiler::xdef(Value v, int from)
{
	const int x = xalloc(v);
	if (x >= 0)
		as.movdqa(x, from);
}

void Compiler::xsave_regs(bool restore)
{
	for (int k = 0; k < kXSaves; k++) {
		const Mem m = Mem::at(RSP, i32(xsave_base()) + 16 * k);
		if (restore)
			as.movdqa_load(6 + k, m);
		else
			as.movdqa_store(m, 6 + k);
	}
}

// operands whose last use is here give their register back now: the result
// may take it (it is written last)
void Compiler::release_dying(u32 pos)
{
	for (size_t j = 0; j < current_operands.size(); j++) {
		const Value v = current_operands[j];
		const bool vec = is_vec(v);
		if (is_const(v) || (vec ? xreg_of[v] : reg_of[v]) < 0)
			continue;
		// the uses of v at pos are the last ones?
		u32 c = use_cursor[v];
		while (c < use_end[v] && uses[c] <= pos)
			c++;
		if (c != use_end[v])
			continue;
		// the register stays readable for this instruction
		if (vec) {
			if (xowner[xreg_of[v]] == int(v))
				xowner[xreg_of[v]] = -1;
		} else if (owner[reg_of[v]] == int(v)) {
			owner[reg_of[v]] = -1;
		}
	}
}

void Compiler::consume_uses(u32 pos)
{
	for (size_t j = 0; j < current_operands.size(); j++) {
		const Value v = current_operands[j];
		while (use_cursor[v] < use_end[v] && uses[use_cursor[v]] <= pos)
			use_cursor[v]++;
		if (use_cursor[v] == use_end[v] && reg_of[v] >= 0) {
			if (owner[reg_of[v]] == int(v))
				owner[reg_of[v]] = -1;
			reg_of[v] = -1;
		}
		// dead: its spill slot for the next ones (an exit stub or a slow path that read it
		// ran at this point, before any reuse)
		if (use_cursor[v] == use_end[v] && spill_of[v] >= 0) {
			sc.free_spills.push_back(spill_of[v]);
			spill_of[v] = -1;
			spill_valid[v] = 0;
		}
		if (use_cursor[v] == use_end[v] && is_vec(v)) {
			if (xreg_of[v] >= 0) {
				if (xowner[xreg_of[v]] == int(v))
					xowner[xreg_of[v]] = -1;
				xreg_of[v] = -1;
			}
			if (xspill_of[v] >= 0) {
				sc.free_vspills.push_back(xspill_of[v]);
				xspill_of[v] = -1;
				xspill_valid[v] = 0;
			}
		}
	}
}

bool Compiler::imm32(Value v, int size, i32& out) const
{
	if (!is_const(v))
		return false;
	const u64 k = const_of(v);
	if (size == 64) {
		if (!Assembler::fits_i32(i64(k)))
			return false;
		out = i32(i64(k));
		return true;
	}
	out = i32(u32(k));
	return true;
}

void Compiler::load_to(int r, Value v)
{
	if (is_const(v))
		as.mov_imm64(r, const_of(v));
	else if (folded[v]) {
		const Inst& g = block.insts[v];
		as.load(access_bits(g.type), r, slot_mem(g.c));
	} else if (reg_of[v] >= 0)
		as.mov(64, r, reg_of[v]);
	else
		as.load(64, r, spill_mem(spill_of[v]));
}

int Compiler::reg_or_load(Value v, int scratch)
{
	if (!is_const(v) && !folded[v] && reg_of[v] >= 0)
		return reg_of[v];
	load_to(scratch, v);
	return scratch;
}

Mem Compiler::abs_mem(u64 addr)
{
	if (near_image && as.rip_reachable(addr))
		return Mem::abs(addr);
	as.mov_imm64(R11, addr);
	return Mem::at(R11, 0);
}

void Compiler::mask(int r, Type t)
{
	switch (t) {
		case Type::I1:  as.alu_imm(Alu::And, 32, r, 1); break;
		case Type::I8:  as.movzx(r, r, 8); break;
		case Type::I16: as.movzx(r, r, 16); break;
		default: break;
	}
}

void Compiler::def(Value v, int from)
{
	const int r = alloc(v);
	if (r >= 0)
		as.mov(64, r, from);
}

// Computes straight into the result's register, unless that register holds
// the second operand (it may: the operand dies here); then through RAX.
void Compiler::emit_binary(u32 pos, const Inst& in)
{
	const int size = width(in.type);
	const bool commutative = in.op != Op::Sub;
	Value a = in.a, b = in.b;
	// two-address: the result takes the register of an operand dying here
	int hint = hint_of(a);
	if (hint < 0 && commutative)
		hint = hint_of(b);
	const int d = alloc(pos, hint);
	if (commutative && d >= 0 && !is_const(b) && !folded[b] && reg_of[b] == d)
		std::swap(a, b);
	const bool b_in_d = d >= 0 && !is_const(b) && !folded[b] && reg_of[b] == d;
	const int t = (d >= 0 && !b_in_d) ? d : RAX;
	i32 k = 0;
	// a register plus a constant into another one: lea (no copy first)
	if ((in.op == Op::Add || in.op == Op::Sub) && !narrow(in.type) && !is_const(a) && !folded[a] && reg_of[a] >= 0
		&& reg_of[a] != t && imm32(b, size, k) && (in.op == Op::Add || k != i32(0x80000000u))) {
		as.lea_disp(size, t, reg_of[a], in.op == Op::Add ? k : -k);
		if (d >= 0 && t != d)
			as.mov(64, d, t);
		return;
	}
	if (is_const(a) || folded[a] || reg_of[a] != t)
		load_to(t, a);
	if (in.op == Op::Mul) {
		as.imul(size, t, reg_or_load(b, R10));
	} else {
		Alu op = Alu::Add;
		switch (in.op) {
			case Op::Add: op = Alu::Add; break;
			case Op::Sub: op = Alu::Sub; break;
			case Op::And: op = Alu::And; break;
			case Op::Or:  op = Alu::Or;  break;
			default:      op = Alu::Xor; break;
		}
		Mem m;
		if (imm32(b, size, k))
			as.alu_imm(op, size, t, k);
		else if (!narrow(in.type) && slot_operand(b, size, m))
			as.alu_rm(op, size, t, m);
		else
			as.alu(op, size, t, reg_or_load(b, R10));
	}
	if (narrow(in.type) && (in.op == Op::Add || in.op == Op::Sub || in.op == Op::Mul))
		mask(t, in.type);
	if (d >= 0 && t != d)
		as.mov(64, d, t);
}

bool Compiler::emit_shift(const Inst& in)
{
	const int size = width(in.type);
	const int w = type_bits(in.type);
	Shift op = Shift::Shl;
	switch (in.op) {
		case Op::Shl: op = Shift::Shl; break;
		case Op::Shr: op = Shift::Shr; break;
		case Op::Sar: op = Shift::Sar; break;
		case Op::Rol: op = Shift::Rol; break;
		default:      op = Shift::Ror; break;
	}
	const bool rotate = op == Shift::Rol || op == Shift::Ror;
	load_to(RAX, in.a);
	if (narrow(in.type) && op == Shift::Sar)
		as.movsx(RAX, RAX, w == 16 ? 16 : 8);		// I1 sar: unsupported below

	if (is_const(in.b)) {
		const int count = int(const_of(in.b) % u64(w));
		if (count != 0) {
			if (rotate && narrow(in.type)) {
				// (x << c | x >> (w - c)) & mask
				as.mov(64, R10, RAX);
				as.shift_imm(op == Shift::Rol ? Shift::Shl : Shift::Shr, 32, RAX, count);
				as.shift_imm(op == Shift::Rol ? Shift::Shr : Shift::Shl, 32, R10, w - count);
				as.alu(Alu::Or, 32, RAX, R10);
			} else {
				as.shift_imm(op, size, RAX, count);
			}
		}
	} else {
		if (rotate && narrow(in.type))
			return false;
		load_to(RCX, in.b);
		if (narrow(in.type))
			as.alu_imm(Alu::And, 32, RCX, w - 1);	// modulo the width
		as.shift_cl(op, size, RAX);
	}
	if (narrow(in.type))
		mask(RAX, in.type);
	return true;
}

// the compare itself; returns the condition that is true
Cond Compiler::emit_compare_flags(const Inst& in)
{
	const Type t = Type::E(in.c);
	const int size = width(t);
	const bool is_signed = in.op == Op::CmpSlt || in.op == Op::CmpSle;
	int ra;
	int rb;
	i32 k = 0;
	bool use_imm = false;
	if (cyc_cmp[size_t(&in - &block.insts[0])]) {		// limit <= counter + k: R14 <= k
		imm32(block.insts[in.b].b, 64, k);
		as.alu_imm(Alu::Cmp, 64, kCycleReg, k);
		return CC_LE;
	}
	if (tested[in.a]) {			// (x & k) == 0, != 0
		const Inst& a = block.insts[in.a];
		imm32(a.b, width(a.type), k);
		const int r = reg_or_load(a.a, RAX);
		if (u32(k) <= 0xff)		// (only ZF counts here)
			as.test8_imm(r, u8(k));
		else
			as.test_imm(width(a.type), r, u32(k));
		return in.op == Op::CmpEq ? CC_E : CC_NE;
	}
	if (!(is_signed && narrow(t)) && is_const(in.a) && !is_const(in.b) && imm32(in.a, size, k)) {
		// k op x: cmp x, k with the condition mirrored
		as.alu_imm(Alu::Cmp, size, reg_or_load(in.b, R10), k);
		switch (in.op) {
			case Op::CmpEq:  return CC_E;
			case Op::CmpNe:  return CC_NE;
			case Op::CmpUlt: return CC_A;
			case Op::CmpUle: return CC_AE;
			case Op::CmpSlt: return CC_G;
			default:         return CC_GE;
		}
	}
	if (is_signed && narrow(t)) {
		const int from = t == Type::I16 ? 16 : 8;
		load_to(RAX, in.a);
		as.movsx(RAX, RAX, from);
		load_to(R10, in.b);
		as.movsx(R10, R10, from);
		ra = RAX;
		rb = R10;
	} else {
		ra = reg_or_load(in.a, RAX);
		Mem m;
		if (imm32(in.b, size, k)) {
			use_imm = true;
			rb = -1;
		} else if (!narrow(t) && slot_operand(in.b, size, m)) {
			rb = -2;		// cmp ra, [slot]
		} else {
			rb = reg_or_load(in.b, R10);
		}
	}
	if (use_imm && k == 0)
		as.test(size, ra, ra);		// the same flags as cmp ra, 0
	else if (use_imm)
		as.alu_imm(Alu::Cmp, size, ra, k);
	else if (rb == -2)
		as.alu_rm(Alu::Cmp, size, ra, slot_mem(block.insts[in.b].c));
	else
		as.alu(Alu::Cmp, size, ra, rb);

	Cond cc = CC_E;
	switch (in.op) {
		case Op::CmpEq:  cc = CC_E;  break;
		case Op::CmpNe:  cc = CC_NE; break;
		case Op::CmpUlt: cc = CC_B;  break;
		case Op::CmpUle: cc = CC_BE; break;
		case Op::CmpSlt: cc = CC_L;  break;
		default:         cc = CC_LE; break;
	}
	return cc;
}

// a + b or a - b in RAX: the flags tell the signed overflow
Cond Compiler::emit_overflow_flags(const Inst& in)
{
	const int size = width(Type::E(in.c));
	load_to(RAX, in.a);
	const Alu op = in.op == Op::OvfAdd ? Alu::Add : Alu::Sub;
	i32 k = 0;
	if (imm32(in.b, size, k))
		as.alu_imm(op, size, RAX, k);
	else
		as.alu(op, size, RAX, reg_or_load(in.b, R10));
	return CC_O;
}

// Straight into the result's register (an operand dying here may give it)
void Compiler::emit_cast(u32 pos, const Inst& in)
{
	const Type from = block.insts[in.a].type;
	const Type to = in.type;
	const int d = alloc(pos, hint_of(in.a));
	const int t = d >= 0 ? d : RAX;
	// a 64-bit slot's low half, read where it is used: a 32-bit load
	if (in.op == Op::Trunc && to == Type::I32 && from == Type::I64 && !is_const(in.a) && folded[in.a]) {
		as.load(32, t, slot_mem(block.insts[in.a].c));
		return;
	}
	const int s = reg_or_load(in.a, t);
	// (its own instruction: movsxd t, s)
	if (in.op == Op::Sext && from == Type::I32 && to == Type::I64) {
		as.movsxd(t, s);
		return;
	}
	switch (in.op) {
		case Op::Zext:
			if (s != t)
				as.mov(64, t, s);	// already zero-extended
			break;
		case Op::Trunc:
			if (to == Type::I32)
				as.mov(32, t, s);
			else if (to == Type::I16 || to == Type::I8)
				as.movzx(t, s, to == Type::I8 ? 8 : 16);
			else {
				if (s != t)
					as.mov(64, t, s);
				mask(t, to);
			}
			break;
		default:			// Sext
			if (from == Type::I8 || from == Type::I16) {
				as.movsx(t, s, from == Type::I8 ? 8 : 16);
			} else {
				if (s != t)
					as.mov(64, t, s);
				if (from == Type::I1)
					as.neg(width(to), t);
			}
			if (to == Type::I64 && from != Type::I1)
				as.movsxd(t, t);
			if (narrow(to))
				mask(t, to);
			break;
	}
}

// --- vectors: SSE2 ---

// two operands, two-address: a into the result's register (a dying there
// gives it), op(that, b's register); through xmm0 when b holds the result's
template <typename F>
void Compiler::xbinary(u32 pos, Value a, Value b, bool commutative, const F& op)
{
	int hint = xhint_of(a);
	if (hint < 0 && commutative)
		hint = xhint_of(b);
	const int d = xalloc(pos, hint);
	if (commutative && d >= 0 && !is_vconst(b) && xreg_of[b] == d)
		std::swap(a, b);
	const bool b_in_d = d >= 0 && !is_vconst(b) && xreg_of[b] == d;
	const int t = (d >= 0 && !b_in_d) ? d : X0;
	if (is_vconst(a) || xreg_of[a] != t)
		xload_to(t, a);
	const int s = xreg_or_load(b, X1);
	op(t, s);			// (may use xmm2)
	if (d >= 0 && t != d)
		as.movdqa(d, t);
}

// one operand, in place in the result's register
template <typename F>
void Compiler::xunary(u32 pos, Value a, const F& op)
{
	const int d = xalloc(pos, xhint_of(a));
	const int t = d >= 0 ? d : X0;
	if (is_vconst(a) || xreg_of[a] != t)
		xload_to(t, a);
	op(t);				// (may use xmm1, xmm2)
}

// x: I32 lanes saturated to 0-65535, then minus 0x8000 (packssdw then keeps them)
void Compiler::x_u16_biased(int x, int s)
{
	as.movdqa(s, x);
	as.sse_shift_imm(0x72, 4, s, 31);					// psrad: the sign
	as.sse(0x66, 0xDF, false, s, x);					// pandn: x, 0 if negative
	as.movdqa(x, s);
	as.sse_mem(0x66, 0x66, s, pool_mem(k_ffff));		// pcmpgtd: above 65535
	as.sse(0x66, 0xEB, false, x, s);					// por
	as.sse_mem(0x66, 0xDB, x, pool_mem(k_ffff));		// pand
	as.sse_mem(0x66, 0xFA, x, pool_mem(k_8000));		// psubd
}

// The vector lowerings' operations, as function objects (op(t, s) for
// xbinary, op(t) for xunary): t the result's register, s the second operand's
struct SseRR {					// op t, s
	Assembler& as; u8 prefix, opc;
	SseRR(Assembler& a, u8 p, u8 o) : as(a), prefix(p), opc(o) {}
	void operator()(int t, int s) const { as.sse(prefix, opc, false, t, s); }
};
struct SseRRImm {				// op t, s, imm
	Assembler& as; u8 prefix, opc, imm;
	SseRRImm(Assembler& a, u8 p, u8 o, u8 i) : as(a), prefix(p), opc(o), imm(i) {}
	void operator()(int t, int s) const { as.sse_imm(prefix, opc, t, s, imm); }
};
struct SseSelf {				// op t, t
	Assembler& as; u8 prefix, opc;
	SseSelf(Assembler& a, u8 p, u8 o) : as(a), prefix(p), opc(o) {}
	void operator()(int t) const { as.sse(prefix, opc, false, t, t); }
};
struct Sar64Imm {				// (x >> n) | (the sign in every bit << (64 - n))
	Assembler& as; u32 n;
	Sar64Imm(Assembler& a, u32 n_) : as(a), n(n_) {}
	void operator()(int t) const
	{
		if (n == 0)
			return;
		as.sse_imm(0x66, 0x70, X2, t, 0xF5);			// pshufd: dwords 1 1 3 3
		as.sse_shift_imm(0x72, 4, X2, 31);
		as.sse_shift_imm(0x73, 6, X2, u8(64 - n));
		as.sse_shift_imm(0x73, 2, t, u8(n));
		as.sse(0x66, 0xEB, false, t, X2);
	}
};
struct ShiftImm {
	Assembler& as; u8 opc; int ext; u32 n;
	ShiftImm(Assembler& a, u8 o, int e, u32 n_) : as(a), opc(o), ext(e), n(n_) {}
	void operator()(int t) const
	{
		if (n)
			as.sse_shift_imm(opc, ext, t, u8(n));
	}
};
struct Sar64Var {				// by the count in r
	Assembler& as; int r;
	Sar64Var(Assembler& a, int r_) : as(a), r(r_) {}
	void operator()(int t) const
	{
		as.mov(32, RAX, r);
		as.mov_imm32(RCX, 63);
		as.alu_imm(Alu::Cmp, 32, RAX, 63);
		as.cmov(CC_A, 32, RAX, RCX);					// n = min(count, 63)
		as.sse_imm(0x66, 0x70, X2, t, 0xF5);
		as.sse_shift_imm(0x72, 4, X2, 31);
		as.mov_imm32(RCX, 64);
		as.alu(Alu::Sub, 32, RCX, RAX);
		as.movd_to_xmm(32, X1, RCX);
		as.sse(0x66, 0xF3, false, X2, X1);				// psllq 64 - n
		as.movd_to_xmm(32, X1, RAX);
		as.sse(0x66, 0xD3, false, t, X1);				// psrlq n
		as.sse(0x66, 0xEB, false, t, X2);
	}
};
struct ShiftVar {				// by the count in r
	Assembler& as; u8 opc; int r;
	ShiftVar(Assembler& a, u8 o, int r_) : as(a), opc(o), r(r_) {}
	void operator()(int t) const
	{
		as.movd_to_xmm(32, X1, r);
		as.sse(0x66, opc, false, t, X1);
	}
};
struct CmpEq64 {				// both dwords equal
	Assembler& as;
	explicit CmpEq64(Assembler& a) : as(a) {}
	void operator()(int t, int s) const
	{
		as.sse(0x66, 0x76, false, t, s);
		as.sse_imm(0x66, 0x70, X2, t, 0xB1);			// pshufd: the dwords of a lane swapped
		as.sse(0x66, 0xDB, false, t, X2);
	}
};
struct UnzipNarrow {			// the even (odd) halves of the lanes twice as wide, sign-extended there, packed back
	Assembler& as; u8 sh, half; bool odd; int w;
	UnzipNarrow(Assembler& a, u8 sh_, u8 half_, bool odd_, int w_) : as(a), sh(sh_), half(half_), odd(odd_), w(w_) {}
	void operator()(int t, int s) const
	{
		as.movdqa(X2, s);
		const int regs[2] = { t, X2 };
		for (int k = 0; k < 2; k++) {
			if (!odd)
				as.sse_shift_imm(sh, 6, regs[k], half);
			as.sse_shift_imm(sh, 4, regs[k], half);
		}
		as.sse(0x66, w == 16 ? 0x6B : 0x63, false, t, X2);		// packssdw, packsswb
	}
};
struct NarrowLow {				// the low halves: sign-extended, packed (they fit)
	Assembler& as; u8 sh, half; int w;
	NarrowLow(Assembler& a, u8 sh_, u8 half_, int w_) : as(a), sh(sh_), half(half_), w(w_) {}
	void operator()(int t, int s) const
	{
		as.movdqa(X1, s);
		const int regs[2] = { t, X1 };
		for (int k = 0; k < 2; k++) {
			as.sse_shift_imm(sh, 6, regs[k], half);
			as.sse_shift_imm(sh, 4, regs[k], half);
		}
		as.sse(0x66, w == 32 ? 0x6B : 0x63, false, t, X1);
	}
};
struct Widen {					// zero- or sign-extended (sign) halves
	Assembler& as; bool lo, sign; int w;
	Widen(Assembler& a, bool lo_, bool sign_, int w_) : as(a), lo(lo_), sign(sign_), w(w_) {}
	void operator()(int t) const
	{
		as.sse(0x66, 0xEF, false, X2, X2);
		if (sign)
			as.sse(0x66, w == 8 ? 0x64 : w == 16 ? 0x65 : 0x66, false, X2, t);	// the sign: 0 > t
		as.sse(0x66, lo ? (w == 8 ? 0x60 : w == 16 ? 0x61 : 0x62) : (w == 8 ? 0x68 : w == 16 ? 0x69 : 0x6A), false, t, X2);
	}
};
struct Insert {					// lane k of t from r
	Assembler& as; int w, r; u32 k;
	Insert(Assembler& a, int w_, int r_, u32 k_) : as(a), w(w_), r(r_), k(k_) {}
	void operator()(int t) const
	{
		if (w == 16) {
			as.sse_imm(0x66, 0xC4, t, r, u8(k));		// pinsrw
		} else if (w == 8) {
			as.sse_imm(0x66, 0xC5, RAX, t, u8(k >> 1));
			as.mov(32, RCX, r);
			as.movzx(RCX, RCX, 8);
			if (k & 1) {
				as.alu_imm(Alu::And, 32, RAX, 0xff);
				as.shift_imm(Shift::Shl, 32, RCX, 8);
			} else {
				as.alu_imm(Alu::And, 32, RAX, 0xff00);
			}
			as.alu(Alu::Or, 32, RAX, RCX);
			as.sse_imm(0x66, 0xC4, t, RAX, u8(k >> 1));
		} else if (w == 32) {
			as.sse_imm(0x66, 0xC4, t, r, u8(2 * k));
			as.mov(32, RCX, r);
			as.shift_imm(Shift::Shr, 32, RCX, 16);
			as.sse_imm(0x66, 0xC4, t, RCX, u8(2 * k + 1));
		} else {
			as.movd_to_xmm(64, X1, r);
			if (k == 0)
				as.sse(0xF2, 0x10, false, t, X1);		// movsd: the low 64 bits
			else
				as.sse(0x66, 0x6C, false, t, X1);		// punpcklqdq
		}
	}
};
struct NarrowU16 {				// I32 lanes to unsigned 16 bits, saturated
	Compiler& c; Assembler& as;
	NarrowU16(Compiler& c_, Assembler& a) : c(c_), as(a) {}
	void operator()(int t, int s) const
	{
		as.movdqa(X1, s);
		c.x_u16_biased(t, X2);
		c.x_u16_biased(X1, X2);
		as.sse(0x66, 0x6B, false, t, X1);
		as.sse_mem(0x66, 0xEF, t, c.pool_mem(c.w8000()));		// the bias back
	}
};

bool Compiler::emit_vector(u32 pos, const Inst& in)
{
	const Lanes l = Lanes::E(in.flags);
	const int w = lane_bits(l);
	const u8 fp = w == 64 ? 0x66 : 0;		// the float lanes: ps or pd
	switch (in.op) {
		case Op::VConst:
			return true;		// loaded where used, from the constants

		case Op::VAdd:
			xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, w == 8 ? 0xFC : w == 16 ? 0xFD : w == 32 ? 0xFE : 0xD4));
			return true;
		case Op::VSub:
			xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, w == 8 ? 0xF8 : w == 16 ? 0xF9 : w == 32 ? 0xFA : 0xFB));
			return true;
		case Op::VMul:
			if (w == 16) {
				xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, 0xD5));		// pmullw
				return true;
			}
			// 32 bits: the even lanes' and the odd lanes' products (pmuludq), their low halves together
			xload_to(X0, in.a);
			xload_to(X1, in.b);
			as.movdqa(X2, X0);
			as.sse(0x66, 0xF4, false, X0, X1);
			as.sse_shift_imm(0x73, 2, X2, 32);
			as.sse_shift_imm(0x73, 2, X1, 32);
			as.sse(0x66, 0xF4, false, X2, X1);
			as.sse_imm(0x66, 0x70, X0, X0, 0x08);				// pshufd: dwords 0, 2 low
			as.sse_imm(0x66, 0x70, X2, X2, 0x08);
			as.sse(0x66, 0x62, false, X0, X2);					// punpckldq
			xdef(pos, X0);
			return true;
		case Op::VMulHi:
			xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, in.c ? 0xE5 : 0xE4));		// pmulhw, pmulhuw
			return true;

		case Op::VAnd: xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, 0xDB)); return true;
		case Op::VOr:  xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, 0xEB)); return true;
		case Op::VXor: xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, 0xEF)); return true;
		case Op::VAndNot:		// pandn is ~first & second
			xbinary(pos, in.b, in.a, false, SseRR(as, 0x66, 0xDF));
			return true;

		case Op::VShlI: case Op::VShrI: case Op::VSarI: {
			u32 n = in.c;
			const bool sar = in.op == Op::VSarI;
			if (n >= u32(w)) {
				if (!sar) {
					xunary(pos, in.a, SseSelf(as, 0x66, 0xEF));
					return true;
				}
				n = u32(w - 1);
			}
			if (sar && w == 64) {
				// (x >> n) | (the sign in every bit << (64 - n))
				xunary(pos, in.a, Sar64Imm(as, n));
				return true;
			}
			const u8 opc = w == 16 ? 0x71 : w == 32 ? 0x72 : 0x73;
			const int ext = in.op == Op::VShlI ? 6 : in.op == Op::VShrI ? 2 : 4;
			xunary(pos, in.a, ShiftImm(as, opc, ext, n));
			return true;
		}
		case Op::VShl: case Op::VShr: case Op::VSar: {
			const int r = reg_or_load(in.b, R10);		// the count, zero-extended: SSE saturates it as the IR does
			if (in.op == Op::VSar && w == 64) {
				xunary(pos, in.a, Sar64Var(as, r));
				return true;
			}
			const u8 opc = in.op == Op::VShl ? (w == 16 ? 0xF1 : w == 32 ? 0xF2 : 0xF3)
				: in.op == Op::VShr ? (w == 16 ? 0xD1 : w == 32 ? 0xD2 : 0xD3) : (w == 16 ? 0xE1 : 0xE2);
			xunary(pos, in.a, ShiftVar(as, opc, r));
			return true;
		}

		case Op::VCmpEq:
			if (w == 64) {		// both dwords equal
				xbinary(pos, in.a, in.b, true, CmpEq64(as));
				return true;
			}
			xbinary(pos, in.a, in.b, true, SseRR(as, 0x66, w == 8 ? 0x74 : w == 16 ? 0x75 : 0x76));
			return true;
		case Op::VCmpGt:
			xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, w == 8 ? 0x64 : w == 16 ? 0x65 : 0x66));
			return true;
		case Op::VSelect:
			xload_to(X0, in.a);
			as.movdqa(X1, X0);
			as.sse(0x66, 0xDB, false, X0, xreg_or_load(in.b, X2));			// m & t
			as.sse(0x66, 0xDF, false, X1, xreg_or_load(Value(in.c), X2));	// ~m & f
			as.sse(0x66, 0xEB, false, X0, X1);
			xdef(pos, X0);
			return true;

		case Op::VFAdd: xbinary(pos, in.a, in.b, false, SseRR(as, fp, 0x58)); return true;
		case Op::VFSub: xbinary(pos, in.a, in.b, false, SseRR(as, fp, 0x5C)); return true;
		case Op::VFMul: xbinary(pos, in.a, in.b, false, SseRR(as, fp, 0x59)); return true;
		case Op::VFDiv: xbinary(pos, in.a, in.b, false, SseRR(as, fp, 0x5E)); return true;
		case Op::VFCmpEq: case Op::VFCmpLt: case Op::VFCmpLe: case Op::VFCmpUno: {
			const u8 pred = u8(int(in.op) - int(Op::VFCmpEq));		// cmpps: 0 eq, 1 lt, 2 le, 3 unord
			xbinary(pos, in.a, in.b, false, SseRRImm(as, fp, 0xC2, pred));
			return true;
		}

		case Op::VI32ToF32: xunary(pos, in.a, SseSelf(as, 0, 0x5B)); return true;
		case Op::VF32ToI32: xunary(pos, in.a, SseSelf(as, in.c ? 0xF3 : 0x66, 0x5B)); return true;
		case Op::VF64ToF32: xunary(pos, in.a, SseSelf(as, 0x66, 0x5A)); return true;
		case Op::VF32ToF64: xunary(pos, in.a, SseSelf(as, 0, 0x5A)); return true;

		case Op::VZipLo:
			xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, w == 8 ? 0x60 : w == 16 ? 0x61 : w == 32 ? 0x62 : 0x6C));
			return true;
		case Op::VZipHi:
			xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, w == 8 ? 0x68 : w == 16 ? 0x69 : w == 32 ? 0x6A : 0x6D));
			return true;
		case Op::VUnzipLo: case Op::VUnzipHi: {
			const bool odd = in.op == Op::VUnzipHi;
			if (w == 32) {
				xbinary(pos, in.a, in.b, false, SseRRImm(as, 0, 0xC6, odd ? 0xDD : 0x88));	// shufps
			} else if (w == 64) {
				xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, odd ? 0x6D : 0x6C));
			} else {
				// the even (odd) halves of the lanes twice as wide, sign-extended there, packed back
				const u8 sh = w == 16 ? 0x72 : 0x71;
				const u8 half = u8(w);
				xbinary(pos, in.a, in.b, false, UnzipNarrow(as, sh, half, odd, w));
			}
			return true;
		}

		case Op::VNarrow:
			if (w == 64) {
				if (in.c != 0)
					return false;		// (no 64-bit saturation in SSE2: the interpreter)
				xbinary(pos, in.a, in.b, false, SseRRImm(as, 0, 0xC6, 0x88));
				return true;
			}
			if (in.c == 1) {
				xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, w == 32 ? 0x6B : 0x63));		// packssdw, packsswb
			} else if (in.c == 2 && w == 16) {
				xbinary(pos, in.a, in.b, false, SseRR(as, 0x66, 0x67));						// packuswb
			} else if (in.c == 2) {
				xbinary(pos, in.a, in.b, false, NarrowU16(*this, as));
			} else {
				// the low halves: sign-extended, packed (they fit)
				const u8 sh = w == 32 ? 0x72 : 0x71;
				const u8 half = u8(w / 2);
				xbinary(pos, in.a, in.b, false, NarrowLow(as, sh, half, w));
			}
			return true;
		case Op::VWidenLo: case Op::VWidenHi: {
			const bool lo = in.op == Op::VWidenLo;
			xunary(pos, in.a, Widen(as, lo, in.c != 0, w));
			return true;
		}

		case Op::VMaskBits: {
			const int x = xreg_or_load(in.a, X0);
			if (w == 8) {
				as.sse(0x66, 0xD7, false, RAX, x);			// pmovmskb
			} else if (w == 32) {
				as.sse(0, 0x50, false, RAX, x);				// movmskps
			} else if (w == 64) {
				as.sse(0x66, 0x50, false, RAX, x);			// movmskpd
			} else {
				as.movdqa(X0, x);
				as.sse(0x66, 0x63, false, X0, X0);			// packsswb keeps the signs
				as.sse(0x66, 0xD7, false, RAX, X0);
				as.alu_imm(Alu::And, 32, RAX, 0xff);
			}
			def(pos, RAX);
			return true;
		}
		case Op::VAnyTrue: {
			const int x = xreg_or_load(in.a, X1);
			as.sse(0x66, 0xEF, false, X0, X0);
			as.sse(0x66, 0x74, false, X0, x);				// pcmpeqb with 0
			as.sse(0x66, 0xD7, false, RAX, X0);
			as.alu_imm(Alu::Cmp, 32, RAX, 0xffff);
			as.setcc(CC_NE, RAX);
			as.movzx(RAX, RAX, 8);
			def(pos, RAX);
			return true;
		}

		case Op::VGather: {
			// the offsets to GPRs, the elements loaded, put together
			const int base = reg_or_load(in.a, R11);
			const int x = xreg_or_load(in.b, X1);
			as.movd_from_xmm(32, RAX, x);
			as.sse_imm(0x66, 0x70, X0, x, 0x55);
			as.movd_from_xmm(32, RCX, X0);
			as.sse_imm(0x66, 0x70, X0, x, 0xAA);
			as.movd_from_xmm(32, RDX, X0);
			as.sse_imm(0x66, 0x70, X0, x, 0xFF);
			as.movd_from_xmm(32, R10, X0);
			const int regs[4] = { RAX, RCX, RDX, R10 };
			for (int k = 0; k < 4; k++)
				as.load(w, regs[k], Mem::idx(base, regs[k], 0));
			as.movd_to_xmm(32, X0, RAX);
			as.movd_to_xmm(32, X1, RCX);
			as.sse(0x66, 0x62, false, X0, X1);				// punpckldq
			as.movd_to_xmm(32, X2, RDX);
			as.movd_to_xmm(32, X1, R10);
			as.sse(0x66, 0x62, false, X2, X1);
			as.sse(0x66, 0x6C, false, X0, X2);				// punpcklqdq
			xdef(pos, X0);
			return true;
		}

		case Op::VSplat: {
			const int r = reg_or_load(in.a, RAX);
			as.movd_to_xmm(w == 64 ? 64 : 32, X0, r);
			if (w == 8)
				as.sse(0x66, 0x60, false, X0, X0);			// punpcklbw: the byte in a word
			if (w <= 16) {
				as.sse_imm(0xF2, 0x70, X0, X0, 0);			// pshuflw
				as.sse(0x66, 0x6C, false, X0, X0);			// punpcklqdq
			} else if (w == 32) {
				as.sse_imm(0x66, 0x70, X0, X0, 0);			// pshufd
			} else {
				as.sse(0x66, 0x6C, false, X0, X0);
			}
			xdef(pos, X0);
			return true;
		}
		case Op::VExtract: {
			const int x = xreg_or_load(in.a, X1);
			const u32 k = in.c;
			if (w == 16) {
				as.sse_imm(0x66, 0xC5, RAX, x, u8(k));		// pextrw
			} else if (w == 8) {
				as.sse_imm(0x66, 0xC5, RAX, x, u8(k >> 1));
				if (k & 1)
					as.shift_imm(Shift::Shr, 32, RAX, 8);
				as.movzx(RAX, RAX, 8);
			} else if (w == 32) {
				if (k) {
					as.sse_imm(0x66, 0x70, X0, x, u8(k));
					as.movd_from_xmm(32, RAX, X0);
				} else {
					as.movd_from_xmm(32, RAX, x);
				}
			} else {
				if (k) {
					as.sse_imm(0x66, 0x70, X0, x, 0xEE);
					as.movd_from_xmm(64, RAX, X0);
				} else {
					as.movd_from_xmm(64, RAX, x);
				}
			}
			def(pos, RAX);
			return true;
		}
		case Op::VInsert: {
			const int r = reg_or_load(in.b, R10);
			const u32 k = in.c;
			xunary(pos, in.a, Insert(as, w, r, k));
			return true;
		}

		default:
			return false;
	}
}

// A getreg folded into its user, of the operation's width: its slot as the
// operand (I32 slots in 32-bit operations, I64 in 64-bit ones)
bool Compiler::slot_operand(Value v, int size, Mem& m)
{
	if (is_const(v) || !folded[v])
		return false;
	const Inst& g = block.insts[v];
	if ((g.type == Type::I32 && size == 32) || (g.type == Type::I64 && size == 64)) {
		m = slot_mem(g.c);
		return true;
	}
	return false;
}

Loc Compiler::where(Value v) const
{
	Loc l;
	if (is_const(v)) {
		l.is_const = true;
		l.k = const_of(v);
	} else if (reg_of[v] >= 0) {
		l.reg = reg_of[v];
	} else {
		l.spill = spill_of[v];
	}
	return l;
}

void Compiler::load_loc(int r, const Loc& l, int bits)
{
	if (l.is_const)
		as.mov_imm64(r, bits == 64 ? l.k : u64(u32(l.k)));
	else if (l.reg >= 0)
		as.mov(bits, r, l.reg);
	else
		as.load(bits, r, spill_mem(l.spill));
}

void Compiler::total_to(int r)
{
	as.load(64, r, abs_mem(u64(reinterpret_cast<uintptr_t>(opt.cycle_limit))));
	as.alu(Alu::Sub, 64, r, kCycleReg);
}

void Compiler::total_from(int r)
{
	as.load(64, kCycleReg, abs_mem(u64(reinterpret_cast<uintptr_t>(opt.cycle_limit))));
	as.alu(Alu::Sub, 64, kCycleReg, r);
}

// (the arguments are in their registers: RAX and R11 are free)
void Compiler::call_c(const void* fn)
{
	if (cyc_on) {
		total_to(RAX);
		as.store(64, abs_mem(u64(reinterpret_cast<uintptr_t>(opt.cycle_counter))), RAX);
	}
	as.call(u64(reinterpret_cast<uintptr_t>(fn)));
	if (cyc_on) {		// (RAX: the result)
		as.load(64, kCycleReg, abs_mem(u64(reinterpret_cast<uintptr_t>(opt.cycle_limit))));
		as.alu_rm(Alu::Sub, 64, kCycleReg, abs_mem(u64(reinterpret_cast<uintptr_t>(opt.cycle_counter))));
	}
}

void Compiler::load_slot(int r, u32 slot, int bits)
{
	if (is_cycles(slot))
		total_to(r);
	else
		as.load(bits, r, slot_mem(slot));
}

// An I64 slot's item: the base and the sum in 64 bits (imm sign-extended).
// With the counter in R14 (Settings::cycle_reg): counter += k is R14 -= k, a
// counter written R14 = limit - it, a limit written R14 = it - the counter.
void Compiler::emit_sync(const SyncRecord* rec, const Loc* locs)
{
	if (!rec)
		return;
	for (u32 k = 0; k < rec->count; k++) {
		const SyncItem& it = block.sync_items[rec->first + k];
		const int bits = env.slots[it.slot].type == Type::I64 ? 64 : 32;
		if (is_cycles(it.slot) && it.value == kNoValue && it.base == it.slot) {
			if (it.imm)
				as.alu_imm(Alu::Sub, 64, kCycleReg, it.imm);
			continue;
		}
		if (it.value != kNoValue) {
			load_loc(RAX, locs ? locs[k] : where(it.value), bits);
			if (it.imm)
				as.alu_imm(Alu::Add, bits, RAX, it.imm);
		} else if (it.base == kNoSlot) {
			if (bits == 64) {
				as.mov_imm64(RAX, u64(i64(it.imm)));
			} else if (!is_cycles(it.slot) && !is_limit(it.slot)) {
				as.store_imm32(slot_mem(it.slot), u32(it.imm));
				continue;
			}
		} else {
			load_slot(RAX, it.base, bits);
			if (it.imm)
				as.alu_imm(Alu::Add, bits, RAX, it.imm);
		}
		if (is_cycles(it.slot)) {
			total_from(RAX);
		} else if (is_limit(it.slot)) {
			total_to(R10);			// (the counter stays)
			as.store(64, slot_mem(it.slot), RAX);
			as.mov(64, kCycleReg, RAX);
			as.alu(Alu::Sub, 64, kCycleReg, R10);
		} else {
			as.store(bits, slot_mem(it.slot), RAX);
		}
	}
}

// The core's direct-mapped page cache, inline: leaves the page's memory less
// the page's address in R11, so that the access is [R11 + address] (the
// register returned holds the address, zero-extended), or jumps (the jumps
// go into to_slow) for the function: another page there, or an access not
// aligned (one compare).
void Compiler::addr_to(int r, Value a)
{
	if (!is_const(a) && addfold[a]) {		// base + k, 32-bit (the wrap)
		const Inst& add = block.insts[a];
		i32 k = 0;
		imm32(add.b, 32, k);
		const int b = reg_or_load(add.a, r);
		as.lea_disp(32, r, b, k);
		return;
	}
	load_to(r, a);
}

int Compiler::addr_reg(Value a, int scratch)
{
	if (!is_const(a) && addfold[a]) {
		addr_to(scratch, a);
		return scratch;
	}
	return reg_or_load(a, scratch);
}

int Compiler::cache_walk(const PageTables& pt, const void* cache, Value addr, int bytes, std::vector<size_t>& to_slow)
{
	// the tag: the page address, with the low bits that make the access
	// misaligned kept (an entry's tag has them clear: it never matches)
	const int a = addr_reg(addr, RAX);
	as.mov(32, RDX, a);
	as.alu_imm(Alu::And, 32, RDX, i32(~((u32(1) << pt.page_shift) - u32(bytes))));
	// the entry's offset: (address >> page_shift & cache_mask) * 16
	as.mov(32, RCX, a);
	as.shift_imm(Shift::Shr, 32, RCX, pt.page_shift - 4);
	as.alu_imm(Alu::And, 32, RCX, i32(pt.cache_mask << 4));
	const u64 at = u64(reinterpret_cast<uintptr_t>(cache));
	if (near_image && as.rip_reachable(at))
		as.lea(R11, Mem::abs(at));		// (7 bytes, not 10)
	else
		as.mov_imm64(R11, at);
	as.alu_rm(Alu::Cmp, 32, RDX, Mem::idx(R11, RCX, 0));
	to_slow.push_back(as.jcc(CC_NE));
	Mem host = Mem::idx(R11, RCX, 0);
	host.disp = 8;
	as.load(64, R11, host);
	as.alu(Alu::Sub, 64, R11, RDX);		// (the tag matched: RDX is the page's address)
	return a;
}

u64 Compiler::begin_cold(const std::vector<size_t>& to_slow)
{
	const u64 resume = as.here();
	to_cold();
	for (size_t j = 0; j < to_slow.size(); j++)
		cold.patch_rel32_to(to_slow[j], as.here());		// (cold: the code that runs, now)
	return resume;
}

void Compiler::end_cold(u64 resume)
{
	as.patch_rel32_to(as.jmp(), resume);
	to_hot();
}

int Compiler::mirror_check(Value addr, int bytes, std::vector<size_t>& to_slow, u64& patch, i32& disp)
{
	// base + k (Settings::mirror_offsets): base's register, k the displacement
	// (as aligned as the access: base's alignment is the address's)
	disp = 0;
	Value v = addr;
	if (!is_const(addr) && addfold[addr]) {
		imm32(block.insts[addr].b, 32, disp);
		v = block.insts[addr].a;
	}
	const int a = reg_or_load(v, RAX);
	patch = as.here();
	if (bytes > 1) {
		as.test8_imm(a, u8(bytes - 1));
		to_slow.push_back(as.jcc(CC_NE));
	}
	return a;
}

void Compiler::mirror_pad(u64 patch)
{
	static const u8 kNop = 0x90;
	while (as.here() < patch + 5)
		as.data(&kNop, 1);
}

void Compiler::abort_exit()
{
	if (env.abort_slot == kNoSlot)
		return;
	as.alu_mem_imm(Alu::Cmp, 32, slot_mem(env.abort_slot), 0);
	const size_t at = as.jcc(CC_NE);
	const u32 writeback = self_loop ? written : dirty;
	if (!writeback) {
		exit_to_leave(at);
		return;
	}
	ExitStub s = make_stub(at, NULL, false, false, false, 0, writeback, 0);
	s.cold = in_cold;
	stubs.push_back(s);
}

size_t Compiler::emit_guard_fail()
{
	if (guard->counter64 && cyc_on && guard->counter64 == opt.cycle_counter && guard->limit64 == opt.cycle_limit) {
		as.test(64, kCycleReg, kCycleReg);		// counter < limit: R14 > 0
		return as.jcc(CC_LE);
	}
	if (guard->counter64) {
		as.load(64, RAX, abs_mem(u64(reinterpret_cast<uintptr_t>(guard->counter64))));
		as.alu_rm(Alu::Cmp, 64, RAX, abs_mem(u64(reinterpret_cast<uintptr_t>(guard->limit64))));
		return as.jcc(CC_AE);
	}
	as.load(32, RAX, abs_mem(u64(reinterpret_cast<uintptr_t>(guard->limit))));
	as.load(32, R10, abs_mem(u64(reinterpret_cast<uintptr_t>(guard->counter))));
	as.alu(Alu::Sub, 32, RAX, R10);
	as.alu_imm(Alu::Cmp, 32, RAX, guard->max);
	return as.jcc(CC_LE);
}

// after the handler: the verified slots must hold what was written, or abort
void Compiler::emit_verify(const SyncRecord* rec)
{
	if (!rec || env.abort_slot == kNoSlot)
		return;
	for (u32 k = 0; k < rec->count; k++) {
		const SyncItem& it = block.sync_items[rec->first + k];
		if (!it.verify)
			continue;
		if (is_cycles(it.slot) || is_limit(it.slot) || is_cycles(it.base)) {
			failed = true;		// (none: the 32-bit compare below wouldn't do)
			return;
		}
		if (it.value != kNoValue) {
			load_loc(RCX, where(it.value));
			if (it.imm)
				as.alu_imm(Alu::Add, 32, RCX, it.imm);
		} else if (it.base == kNoSlot) {
			as.mov_imm32(RCX, u32(it.imm));
		} else {
			as.load(32, RCX, slot_mem(it.base));
			if (it.imm)
				as.alu_imm(Alu::Add, 32, RCX, it.imm);
		}
		as.alu_rm(Alu::Cmp, 32, RCX, slot_mem(it.slot));
		const size_t same = as.jcc(CC_E);
		as.store_imm32(slot_mem(env.abort_slot), 1);
		as.patch_rel32(same, as.size());
	}
}

// The interpreter's page lookup, inline: leaves the offset in the page in
// EAX and the page in R11, or jumps (returned) when the entry is a handler.
// (write: the write map and the watch; one table may serve both)
size_t Compiler::page_walk(const PageTables& pt, bool write, Value addr)
{
	u8** map = write ? pt.write_map : pt.read_map;
	u8* const* shadow = write ? pt.write_shadow : pt.read_shadow;
	if (write && pt.write_watch && !pt.watch_shadow)
		shadow = NULL;			// the watch needs the masked address then
	const u8* watch = pt.write_watch;
	int a = RAX;
	if (shadow) {
		// the tables take the address as it comes: no masking
		map = const_cast<u8**>(shadow);
		watch = pt.watch_shadow;
		a = reg_or_load(addr, RAX);
	} else {
		load_to(RAX, addr);
		if (pt.mask_below) {		// if (a < mask_below) a &= addr_mask
			as.mov(32, RDX, RAX);
			as.alu_imm(Alu::And, 32, RDX, i32(pt.addr_mask));
			as.alu_imm(Alu::Cmp, 32, RAX, i32(pt.mask_below));
			as.cmov(CC_B, 32, RAX, RDX);
		}
	}
	size_t to_watched = ~size_t(0);
	if (write && pt.write_watch) {
		// translated code there: the function writes it, and knows
		as.mov(32, R10, a);
		as.shift_imm(Shift::Shr, 32, R10, pt.watch_shift);
		as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(watch)));
		as.cmp8_mem_imm(Mem::idx(R11, R10, 0), 0);
		to_watched = as.jcc(CC_NE);
		pending_resume = as.size();
		pending_addr = a;
		pending_precise = shadow && pt.code_bitmap;
	}
	as.mov(32, RDX, a);
	as.shift_imm(Shift::Shr, 32, RDX, pt.page_shift);
	as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(map)));
	as.load(64, R11, Mem::idx(R11, RDX, 3));
	as.alu_imm(Alu::Cmp, 64, R11, i32(pt.max_handler));
	const size_t to_handler = as.jcc(CC_B);
	if (a != RAX)
		as.mov(32, RAX, a);
	as.alu_imm(Alu::And, 32, RAX, i32(pt.page_mask));
	if (to_watched != ~size_t(0))
		pending_watch = to_watched;		// patched with to_handler by the caller
	return to_handler;
}

// A write to a watched granule: code, or data next to it? The page's bitmap
// says; data goes back to the inline write (pending_resume), code to the
// function (the jumps left in to_slow).
void Compiler::emit_precise_watch(const Inst& in, std::vector<size_t>& to_slow)
{
	const PageTables& pt = env.spaces[in.c].pages;
	const int bytes = in.type == Type::I8 ? 1 : in.type == Type::I16 ? 2 : 4;
	load_to(RAX, in.a);
	as.mov(32, RDX, RAX);
	as.shift_imm(Shift::Shr, 32, RDX, pt.page_shift);
	as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(pt.code_bitmap)));
	as.load(64, R11, Mem::idx(R11, RDX, 3));
	as.test(64, R11, R11);
	to_slow.push_back(as.jcc(CC_E));			// no bitmap: let the function see
	as.alu_imm(Alu::And, 32, RAX, i32(pt.page_mask));
	as.shift_imm(Shift::Shr, 32, RAX, 1);		// the halfword
	as.mov(32, RCX, RAX);
	as.shift_imm(Shift::Shr, 32, RAX, 3);
	as.load(16, RAX, Mem::idx(R11, RAX, 0));	// its bit, and the next one's
	as.alu_imm(Alu::And, 32, RCX, 7);
	as.shift_cl(Shift::Shr, 32, RAX);
	as.alu_imm(Alu::And, 32, RAX, bytes == 4 ? 3 : 1);
	to_slow.push_back(as.jcc(CC_NE));			// code
	if (pending_addr == RAX)
		load_to(RAX, in.a);
	as.patch_rel32(as.jmp(), pending_resume);
}

// The linear region (PageTables::linear_*): an address below the limit is
// plain memory at host + (address & mask), tested before anything else.
// Leaves a load's value in dest, or makes the store. Returns the jump taken
// when the address isn't in the region; to_func: a write to watched memory
// (the function's call), done: the jump past the rest of the access.
size_t Compiler::linear_access(const PageTables& pt, const Inst& in, bool write, int dest, size_t& to_func, size_t& done)
{
	const int a = reg_or_load(in.a, RAX);
	as.alu_imm(Alu::Cmp, 32, a, i32(pt.linear_limit));
	const size_t out = as.jcc(CC_AE);
	if (a != RAX)
		as.mov(32, RAX, a);
	as.alu_imm(Alu::And, 32, RAX, i32(pt.linear_mask));
	to_func = ~size_t(0);
	const bool pinned = opt.pinned_base && opt.pinned_base == pt.linear_host;
	if (write && pt.linear_watch) {
		as.mov(32, R10, RAX);
		as.shift_imm(Shift::Shr, 32, R10, pt.linear_watch_shift);
		// the watch from the pinned base when it is near it, else its address
		const i64 delta = i64(u64(reinterpret_cast<uintptr_t>(pt.linear_watch))) - i64(u64(reinterpret_cast<uintptr_t>(pt.linear_host)));
		Mem w = Mem::idx(R11, R10, 0);
		if (pinned && Assembler::fits_i32(delta)) {
			w = Mem::idx(R15, R10, 0);
			w.disp = i32(delta);
		} else {
			as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(pt.linear_watch)));
		}
		as.cmp8_mem_imm(w, 0);
		to_func = as.jcc(CC_NE);
	}
	const int bits = access_bits(in.type);
	// a write's value from its own register (R10 if it must change or isn't
	// in one), before R11 may take the base
	int data = -1;
	if (write) {
		if (bits == 32 && pt.swap32) {
			load_to(R10, in.b);
			as.shift_imm(Shift::Rol, 32, R10, 16);
			data = R10;
		} else {
			data = reg_or_load(in.b, R10);
		}
	}
	int base = R15;
	if (!pinned) {
		as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(pt.linear_host)));
		base = R11;
	}
	if (bits == 8 && pt.xor8)
		as.alu_imm(Alu::Xor, 32, RAX, i32(pt.xor8));
	else if (bits == 16 && pt.xor16)
		as.alu_imm(Alu::Xor, 32, RAX, i32(pt.xor16));
	if (write) {
		as.store(bits, Mem::idx(base, RAX, 0), data);
	} else {
		as.load(bits, dest, Mem::idx(base, RAX, 0));
		if (bits == 32 && pt.swap32)
			as.shift_imm(Shift::Rol, 32, dest, 16);
	}
	done = as.jmp();
	return out;
}

// Only in fast blocks: a change of the tables aborts them right after the
// handler that made it (and drops every translation), so the page found now
// holds while the block runs.
int Compiler::const_page(const PageTables& pt, bool write, const Inst& in, u8*& host) const
{
	if (!guard || !is_const(in.a) || !opt.const_pages)
		return 0;
	u8* const* shadow = write ? pt.write_shadow : pt.read_shadow;
	if (!shadow || (write && pt.write_watch && !pt.watch_shadow))
		return 0;
	const u32 addr = u32(const_of(in.a));
	u8* page = shadow[addr >> pt.page_shift];
	if (reinterpret_cast<uintptr_t>(page) < pt.max_handler)
		return 2;
	u32 off = addr & pt.page_mask;
	if (in.type == Type::I8)
		off ^= pt.xor8;
	else if (in.type == Type::I16)
		off ^= pt.xor16;
	host = page + off;
	return 1;
}

void Compiler::emit_load(u32 pos, const Inst& in)
{
	const Space& sp = env.spaces[in.c];
	const PageTables& pt = sp.pages;
	const void* fn = in.type == Type::I8 ? fn_ptr(sp.read8)
		: in.type == Type::I16 ? fn_ptr(sp.read16)
		: in.type == Type::I64 ? fn_ptr(sp.read64)
		: fn_ptr(sp.read32);
	if (!fn) {
		failed = true;
		return;
	}

	u8* host = NULL;
	const int cp = const_page(pt, false, in, host);
	if (cp == 1) {				// plain memory, known now
		as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(host)));
		as.load(access_bits(in.type), RAX, Mem::at(R11, 0));
		if (in.type == Type::I32 && pt.swap32)
			as.shift_imm(Shift::Rol, 32, RAX, 16);
		def(pos, RAX);
		return;
	}
	size_t to_handler = 0, to_done = 0, linear_done = ~size_t(0);
	int dest = -1;		// the result's register, given now: the region loads straight into it
	if (pt.linear_host && cp == 0) {
		dest = alloc(pos);
		size_t unused;
		const size_t out = linear_access(pt, in, false, dest >= 0 ? dest : RAX, unused, linear_done);
		as.patch_rel32(out, as.size());		// (after the access: two statements)
	}
	const bool cached = pt.read_cache != NULL && cp == 0;
	const bool inline_path = (pt.read_map != NULL || cached) && cp == 0;
	if (cached && linear_done == ~size_t(0) && opt.cold_paths && opt.mirror) {
		// the mirror: the alignment, then the guest's address in it (a page it
		// doesn't show faults, and the fault goes on at the slow path)
		const int given = alloc(pos, hint_of(in.a));
		const int r = given >= 0 ? given : RAX;
		std::vector<size_t> to_slow;
		u64 patch = 0;
		i32 disp = 0;
		const int a = mirror_check(in.a, access_bits(in.type) / 8, to_slow, patch, disp);
		const u64 at = as.here();
		Mem m = Mem::idx(R15, a, 0);
		m.disp = disp;
		as.load(access_bits(in.type), r, m);
		mirror_pad(patch);
		const u64 resume = begin_cold(to_slow);
		// (cold) walk: the page cache, for an access sent here for good; then the slow path
		const u64 walk = as.here();
		std::vector<size_t> miss;
		const int wa = cache_walk(pt, pt.read_cache, in.a, access_bits(in.type) / 8, miss);
		as.load(access_bits(in.type), r, Mem::idx(R11, wa, 0));
		as.patch_rel32_to(as.jmp(), resume);
		for (size_t j = 0; j < miss.size(); j++)
			as.patch_rel32(miss[j], as.size());
		FaultSite site = { at, as.here(), patch, walk, 0, 0 };
		sites.push_back(site);
		const SyncRecord* rec = block.sync_of(in);
		emit_sync(rec);
		around_handler(false);
		save_scratch_pool(false);
		addr_to(kArgs[0], in.a);
		call_c(fn);
		save_scratch_pool(true);
		if (in.type == Type::I32)
			as.mov(32, RAX, RAX);
		else
			mask(RAX, in.type);
		emit_verify(rec);
		around_handler(true);
		if (in.flags & kMemAbortExit)
			abort_exit();		// (RAX is kept)
		if (r != RAX)
			as.mov(64, r, RAX);
		end_cold(resume);
		return;
	}
	if (cached && linear_done == ~size_t(0) && opt.cold_paths) {
		// the fast path, its slow path in the cold code; the value straight
		// into its register (given now: the address's, if it dies here)
		const int given = alloc(pos, hint_of(in.a));
		const int r = given >= 0 ? given : RAX;
		std::vector<size_t> to_slow;
		const int a = cache_walk(pt, pt.read_cache, in.a, access_bits(in.type) / 8, to_slow);
		as.load(access_bits(in.type), r, Mem::idx(R11, a, 0));
		const u64 resume = begin_cold(to_slow);
		const SyncRecord* rec = block.sync_of(in);
		emit_sync(rec);
		around_handler(false);
		save_scratch_pool(false);
		addr_to(kArgs[0], in.a);
		call_c(fn);
		save_scratch_pool(true);
		if (in.type == Type::I32)
			as.mov(32, RAX, RAX);
		else
			mask(RAX, in.type);
		emit_verify(rec);
		around_handler(true);
		if (in.flags & kMemAbortExit)
			abort_exit();		// (RAX is kept)
		if (r != RAX)
			as.mov(64, r, RAX);
		end_cold(resume);
		return;
	}
	if (cached) {
		std::vector<size_t> to_slow;
		const int a = cache_walk(pt, pt.read_cache, in.a, access_bits(in.type) / 8, to_slow);
		as.load(access_bits(in.type), RAX, Mem::idx(R11, a, 0));
		to_done = as.jmp();
		for (size_t j = 0; j < to_slow.size(); j++)
			as.patch_rel32(to_slow[j], as.size());
	} else if (inline_path) {
		to_handler = page_walk(pt, false, in.a);
		switch (in.type) {
			case Type::I8:
				if (pt.xor8) as.alu_imm(Alu::Xor, 32, RAX, i32(pt.xor8));
				as.load(8, RAX, Mem::idx(R11, RAX, 0));
				break;
			case Type::I16:
				if (pt.xor16) as.alu_imm(Alu::Xor, 32, RAX, i32(pt.xor16));
				as.load(16, RAX, Mem::idx(R11, RAX, 0));
				break;
			case Type::I64:
				as.load(64, RAX, Mem::idx(R11, RAX, 0));
				break;
			default:
				as.load(32, RAX, Mem::idx(R11, RAX, 0));
				if (pt.swap32) as.shift_imm(Shift::Rol, 32, RAX, 16);
				break;
		}
		to_done = as.jmp();
		as.patch_rel32(to_handler, as.size());
	}
	const SyncRecord* rec = block.sync_of(in);
	emit_sync(rec);
	around_handler(false);
	save_scratch_pool(false);
	addr_to(kArgs[0], in.a);
	call_c(fn);
	save_scratch_pool(true);
	if (in.type == Type::I32)
		as.mov(32, RAX, RAX);
	else
		mask(RAX, in.type);
	emit_verify(rec);
	around_handler(true);
	if (in.flags & kMemAbortExit)
		abort_exit();		// (RAX is kept)
	if (inline_path)
		as.patch_rel32(to_done, as.size());
	if (linear_done == ~size_t(0)) {
		def(pos, RAX);
		return;
	}
	if (dest >= 0)
		as.mov(64, dest, RAX);		// the other paths' value
	as.patch_rel32(linear_done, as.size());
}

void Compiler::emit_store(const Inst& in)
{
	const Space& sp = env.spaces[in.c];
	const PageTables& pt = sp.pages;
	const void* fn = in.type == Type::I8 ? fn_ptr(sp.write8)
		: in.type == Type::I16 ? fn_ptr(sp.write16)
		: in.type == Type::I64 ? fn_ptr(sp.write64)
		: fn_ptr(sp.write32);
	if (!fn) {
		failed = true;
		return;
	}

	u8* host = NULL;
	const int cp = const_page(pt, true, in, host);
	size_t to_handler = 0, to_done = 0, linear_done = ~size_t(0), linear_func = ~size_t(0);
	if (pt.linear_host && cp == 0) {
		const size_t out = linear_access(pt, in, true, -1, linear_func, linear_done);
		as.patch_rel32(out, as.size());
	}
	const bool cached = pt.write_cache != NULL && cp == 0;
	bool inline_path = (pt.write_map != NULL || cached) && cp == 0;
	if (cached && linear_done == ~size_t(0) && opt.cold_paths && opt.mirror) {
		// the mirror (see emit_load); a page it shows read-only faults too
		std::vector<size_t> to_slow;
		u64 patch = 0;
		i32 disp = 0;
		const int a = mirror_check(in.a, access_bits(in.type) / 8, to_slow, patch, disp);
		const int data = reg_or_load(in.b, R10);
		const u64 at = as.here();
		Mem m = Mem::idx(R15, a, 0);
		m.disp = disp;
		as.store(access_bits(in.type), m, data);
		mirror_pad(patch);
		const u64 resume = begin_cold(to_slow);
		const u64 walk = as.here();
		std::vector<size_t> miss;
		const int wa = cache_walk(pt, pt.write_cache, in.a, access_bits(in.type) / 8, miss);
		as.store(access_bits(in.type), Mem::idx(R11, wa, 0), reg_or_load(in.b, R10));
		as.patch_rel32_to(as.jmp(), resume);
		for (size_t j = 0; j < miss.size(); j++)
			as.patch_rel32(miss[j], as.size());
		FaultSite site = { at, as.here(), patch, walk, 0, 0 };
		sites.push_back(site);
		const SyncRecord* rec = block.sync_of(in);
		emit_sync(rec);
		around_handler(false);
		save_scratch_pool(false);
		addr_to(kArgs[0], in.a);
		load_to(kArgs[1], in.b);
		call_c(fn);
		save_scratch_pool(true);
		emit_verify(rec);
		around_handler(true);
		if (in.flags & kMemAbortExit)
			abort_exit();
		end_cold(resume);
		return;
	}
	if (cached && linear_done == ~size_t(0) && opt.cold_paths) {
		// the fast path, its slow path in the cold code
		std::vector<size_t> to_slow;
		const int a = cache_walk(pt, pt.write_cache, in.a, access_bits(in.type) / 8, to_slow);
		const int data = reg_or_load(in.b, R10);
		as.store(access_bits(in.type), Mem::idx(R11, a, 0), data);
		const u64 resume = begin_cold(to_slow);
		const SyncRecord* rec = block.sync_of(in);
		emit_sync(rec);
		around_handler(false);
		save_scratch_pool(false);
		addr_to(kArgs[0], in.a);
		load_to(kArgs[1], in.b);
		call_c(fn);
		save_scratch_pool(true);
		emit_verify(rec);
		around_handler(true);
		if (in.flags & kMemAbortExit)
			abort_exit();
		end_cold(resume);
		return;
	}
	if (cached) {
		std::vector<size_t> to_slow;
		const int a = cache_walk(pt, pt.write_cache, in.a, access_bits(in.type) / 8, to_slow);
		const int data = reg_or_load(in.b, R10);
		as.store(access_bits(in.type), Mem::idx(R11, a, 0), data);
		to_done = as.jmp();
		for (size_t j = 0; j < to_slow.size(); j++)
			as.patch_rel32(to_slow[j], as.size());
	} else if (cp == 1) {				// plain memory, known now: only the watch to test
		const u32 addr = u32(const_of(in.a));
		size_t to_watched = ~size_t(0);
		if (pt.write_watch) {
			as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(pt.watch_shadow + (addr >> pt.watch_shift))));
			as.cmp8_mem_imm(Mem::at(R11, 0), 0);
			to_watched = as.jcc(CC_NE);
		}
		const size_t resume = as.size();
		load_to(R10, in.b);
		if (in.type == Type::I32 && pt.swap32)
			as.shift_imm(Shift::Rol, 32, R10, 16);
		as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(host)));
		as.store(access_bits(in.type), Mem::at(R11, 0), R10);
		if (to_watched == ~size_t(0))
			return;
		to_done = as.jmp();
		as.patch_rel32(to_watched, as.size());
		std::vector<size_t> to_slow;
		if (pt.code_bitmap) {
			pending_resume = resume;
			pending_addr = -1;
			emit_precise_watch(in, to_slow);
		}
		for (size_t j = 0; j < to_slow.size(); j++)
			as.patch_rel32(to_slow[j], as.size());
		inline_path = true;		// to_done gets patched at the end
	} else if (inline_path) {
		to_handler = page_walk(pt, true, in.a);
		load_to(R10, in.b);
		switch (in.type) {
			case Type::I8:
				if (pt.xor8) as.alu_imm(Alu::Xor, 32, RAX, i32(pt.xor8));
				as.store(8, Mem::idx(R11, RAX, 0), R10);
				break;
			case Type::I16:
				if (pt.xor16) as.alu_imm(Alu::Xor, 32, RAX, i32(pt.xor16));
				as.store(16, Mem::idx(R11, RAX, 0), R10);
				break;
			case Type::I64:
				as.store(64, Mem::idx(R11, RAX, 0), R10);
				break;
			default:
				if (pt.swap32) as.shift_imm(Shift::Rol, 32, R10, 16);
				as.store(32, Mem::idx(R11, RAX, 0), R10);
				break;
		}
		to_done = as.jmp();
		std::vector<size_t> to_slow;
		if (pending_watch != ~size_t(0)) {
			as.patch_rel32(pending_watch, as.size());
			pending_watch = ~size_t(0);
			if (pending_precise)
				emit_precise_watch(in, to_slow);
		}
		as.patch_rel32(to_handler, as.size());
		for (size_t j = 0; j < to_slow.size(); j++)
			as.patch_rel32(to_slow[j], as.size());
	}
	if (linear_func != ~size_t(0))
		as.patch_rel32(linear_func, as.size());
	const SyncRecord* rec = block.sync_of(in);
	emit_sync(rec);
	around_handler(false);
	save_scratch_pool(false);
	addr_to(kArgs[0], in.a);
	load_to(kArgs[1], in.b);
	call_c(fn);
	save_scratch_pool(true);
	emit_verify(rec);
	around_handler(true);
	if (in.flags & kMemAbortExit)
		abort_exit();
	if (inline_path)
		as.patch_rel32(to_done, as.size());
	if (linear_done != ~size_t(0))
		as.patch_rel32(linear_done, as.size());
}

bool Compiler::emit(u32 pos)
{
	const Inst& in = block.insts[pos];
	switch (in.op) {
		case Op::Const:
			return true;

		case Op::GetReg: {
			if (in.type == Type::V128) {
				const int x = xalloc(pos);
				if (x >= 0)
					as.movdqu_load(x, slot_mem(in.c));
				return true;
			}
			if (folded[pos] || skipped[pos])
				return true;		// read where it is used (or not at all)
			if (is_cycles(in.c)) {
				const int r = alloc(pos);
				if (r >= 0)
					total_to(r);
				return true;
			}
			if (cached_reg[in.c] >= 0) {
				if (aliased[pos]) {
					reg_of[pos] = cached_reg[in.c];		// not owned: never spilled
					return true;
				}
				const int r = alloc(pos);
				if (r >= 0)
					as.mov(64, r, cached_reg[in.c]);
				return true;
			}
			const int r = alloc(pos);
			if (r >= 0) {
				const Mem m = slot_mem(in.c);
				as.load(access_bits(in.type), r, m);
			}
			return true;
		}

		case Op::SetReg: {
			if (in.type == Type::V128) {
				const int x = xreg_or_load(in.a, X0);
				as.movdqu_store(slot_mem(in.c), x);
				return true;
			}
			if (rmw[pos] == 2)
				return true;		// the add before it wrote the slot
			const int bits = access_bits(in.type);
			i32 k = 0;
			if (is_cycles(in.c) || is_limit(in.c)) {
				int r = reg_or_load(in.a, RAX);
				if (is_cycles(in.c)) {
					total_from(r);
				} else {
					if (r != RAX) {
						as.mov(64, RAX, r);
						r = RAX;
					}
					total_to(R10);		// (the counter stays)
					as.store(64, slot_mem(in.c), RAX);
					as.mov(64, kCycleReg, RAX);
					as.alu(Alu::Sub, 64, kCycleReg, R10);
				}
				return true;
			}
			if (cached_reg[in.c] >= 0) {
				const int sr = cached_reg[in.c];
				if (imm32(in.a, 32, k)) {
					as.mov_imm32(sr, u32(k));
				} else {
					const int r = reg_or_load(in.a, RAX);
					if (r != sr)
						as.mov(32, sr, r);
				}
				for (size_t j = 0; j < cached_slots.size(); j++)
					if (cached_slots[j] == in.c)
						dirty |= u32(1) << j;
				return true;
			}
			if (bits == 32 && imm32(in.a, 32, k)) {
				const Mem m = slot_mem(in.c);
				as.store_imm32(m, u32(k));
			} else {
				const int r = reg_or_load(in.a, RAX);
				const Mem m = slot_mem(in.c);
				as.store(bits, m, r);
			}
			return true;
		}

		case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor:
			if (tested[pos] || skipped[pos] || addfold[pos])
				return true;		// the compare after it tests (or reads R14; or the access's displacement)
			if (rmw[pos] == 1) {
				i32 k = 0;
				imm32(in.b, width(in.type), k);
				if (is_cycles(block.insts[in.a].c)) {		// counter +/- k: R14 -/+ k
					as.alu_imm(in.op == Op::Add ? Alu::Sub : Alu::Add, 64, kCycleReg, k);
					return true;
				}
				as.alu_mem_imm(in.op == Op::Add ? Alu::Add : Alu::Sub, width(in.type), slot_mem(block.insts[in.a].c), k);
				return true;
			}
			emit_binary(pos, in);
			return true;

		case Op::Shl: case Op::Shr: case Op::Sar: case Op::Rol: case Op::Ror:
			if (in.op == Op::Sar && in.type == Type::I1)
				return false;
			if (!emit_shift(in))
				return false;
			def(pos, RAX);
			return true;

		case Op::Not: case Op::Neg: {
			const int d = alloc(pos, hint_of(in.a));
			const int t = d >= 0 ? d : RAX;
			if (is_const(in.a) || folded[in.a] || reg_of[in.a] != t)
				load_to(t, in.a);
			if (in.op == Op::Not && in.type == Type::I1) {
				as.alu_imm(Alu::Xor, 32, t, 1);
				return true;
			}
			if (in.op == Op::Not)
				as.not_(width(in.type), t);
			else
				as.neg(width(in.type), t);
			mask(t, in.type);
			return true;
		}

		case Op::Zext: {		// values are held zero-extended: a copy
			const int d = alloc(pos, hint_of(in.a));
			if (d >= 0 && (is_const(in.a) || folded[in.a] || reg_of[in.a] != d))
				load_to(d, in.a);
			return true;
		}

		case Op::Sext: case Op::Trunc:
			emit_cast(pos, in);
			return true;

		case Op::CmpEq: case Op::CmpNe: case Op::CmpUlt: case Op::CmpUle: case Op::CmpSlt: case Op::CmpSle: {
			if (fused[pos]) {
				fused_cc = emit_compare_flags(in);		// the exit.if next branches on it
				return true;
			}
			const int d = alloc(pos);		// operands read before it is written
			const Cond cc = emit_compare_flags(in);
			if (d >= 0) {
				as.setcc(cc, d);
				as.movzx(d, d, 8);
			}
			return true;
		}

		case Op::OvfAdd: case Op::OvfSub: {
			if (narrow(Type::E(in.c)))
				return false;
			if (fused[pos]) {
				fused_cc = emit_overflow_flags(in);
				return true;
			}
			const int d = alloc(pos);
			const Cond cc = emit_overflow_flags(in);
			if (d >= 0) {
				as.setcc(cc, d);
				as.movzx(d, d, 8);
			}
			return true;
		}

		case Op::Select: {
			// d = c; if (a) d = b. Straight into d, unless d holds a or b
			const int d = alloc(pos, hint_of(in.c));
				const int t = (d >= 0 && !in_reg(in.a, d) && !in_reg(in.b, d)) ? d : RAX;
			if (!in_reg(in.c, t))
				load_to(t, in.c);
			const int rb = reg_or_load(in.b, R10);
			const int ra = reg_or_load(in.a, RCX);
			as.test(32, ra, ra);
			as.cmov(CC_NE, 64, t, rb);
			if (d >= 0 && t != d)
				as.mov(64, d, t);
			return true;
		}

		case Op::HLoad: {
			const int a = reg_or_load(in.a, R11);
			if (in.type == Type::V128) {
				const int x = xalloc(pos);
				const int t = x >= 0 ? x : X0;
				if (in.flags)
					as.sse_mem(0xF3, 0x7E, t, Mem::at(a, 0));		// movq: 64 bits, the high half zeroed
				else
					as.movdqu_load(t, Mem::at(a, 0));
				return true;
			}
			as.load(access_bits(in.type), RAX, Mem::at(a, 0));
			def(pos, RAX);
			return true;
		}
		case Op::HStore: {
			const int a = reg_or_load(in.a, R11);
			if (in.type == Type::V128) {
				const int x = xreg_or_load(in.b, X0);
				if (in.flags)
					as.sse_mem(0x66, 0xD6, x, Mem::at(a, 0));		// movq m64
				else
					as.movdqu_store(Mem::at(a, 0), x);
				return true;
			}
			as.store(access_bits(in.type), Mem::at(a, 0), reg_or_load(in.b, R10));
			return true;
		}

		case Op::Load:
			emit_load(pos, in);
			return true;

		case Op::Store:
			emit_store(in);
			return true;

		case Op::Call: {
			const Helper& h = env.helpers[in.c];
			if (int(in.b) > kNumArgs)
				return false;
			for (u32 j = 0; j < in.b; j++)
				load_to(kArgs[j], block.args[in.a + j]);
			call_c(h.fn);
			if (h.has_result) {
				if (h.result == Type::I32)
					as.mov(32, RAX, RAX);
				else
					mask(RAX, h.result);
				def(pos, RAX);
			}
			return true;
		}

		// floating point: the values are bit patterns in GPRs; each operation goes
		// through xmm0/xmm1 (volatile in both ABIs, no call in between)
		case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: {
			const bool dbl = in.type == Type::I64;
			const int size = dbl ? 64 : 32;
			as.movd_to_xmm(size, 0, reg_or_load(in.a, RAX));
			as.movd_to_xmm(size, 1, reg_or_load(in.b, R10));
			const u8 code = in.op == Op::FAdd ? 0x58 : in.op == Op::FSub ? 0x5C : in.op == Op::FMul ? 0x59 : 0x5E;
			as.sse_arith(code, dbl, 0, 1);
			as.movd_from_xmm(size, RAX, 0);
			def(pos, RAX);
			return true;
		}

		case Op::FCmpEq: case Op::FCmpLt: case Op::FCmpLe: case Op::FCmpUno: {
			const bool dbl = Type::E(in.c) == Type::I64;
			const int size = dbl ? 64 : 32;
			as.movd_to_xmm(size, 0, reg_or_load(in.a, RAX));
			as.movd_to_xmm(size, 1, reg_or_load(in.b, R10));
			// ucomis: unordered sets ZF PF CF; a < b CF; a == b ZF
			switch (in.op) {
				case Op::FCmpEq:
					as.ucomis(dbl, 0, 1);
					as.setcc(CC_E, RAX);
					as.setcc(CC_NP, RCX);
					as.alu(Alu::And, 32, RAX, RCX);
					break;
				case Op::FCmpLt: as.ucomis(dbl, 1, 0); as.setcc(CC_A, RAX); break;		// b > a
				case Op::FCmpLe: as.ucomis(dbl, 1, 0); as.setcc(CC_AE, RAX); break;	// b >= a
				default:         as.ucomis(dbl, 0, 1); as.setcc(CC_P, RAX); break;
			}
			as.movzx(RAX, RAX, 8);
			def(pos, RAX);
			return true;
		}

		case Op::FSqrt: {
			const bool dbl = in.type == Type::I64;
			const int size = dbl ? 64 : 32;
			as.movd_to_xmm(size, 0, reg_or_load(in.a, RAX));
			as.sse_arith(0x51, dbl, 0, 0);
			as.movd_from_xmm(size, RAX, 0);
			def(pos, RAX);
			return true;
		}

		case Op::FExt: case Op::FRnd: {
			const bool from_dbl = in.op == Op::FRnd;
			as.movd_to_xmm(from_dbl ? 64 : 32, 0, reg_or_load(in.a, RAX));
			as.cvts2s(from_dbl, 0, 0);
			as.movd_from_xmm(from_dbl ? 32 : 64, RAX, 0);
			def(pos, RAX);
			return true;
		}

		case Op::SIToF: {
			const bool dbl = in.type == Type::I64;
			const int from = block.insts[in.a].type == Type::I64 ? 64 : 32;
			const int r = reg_or_load(in.a, RAX);
			as.xorps(0, 0);			// (no dependency on xmm0's old upper part)
			as.cvtsi2s(dbl, from, 0, r);
			as.movd_from_xmm(dbl ? 64 : 32, RAX, 0);
			def(pos, RAX);
			return true;
		}

		case Op::FToSI: {
			const bool dbl = block.insts[in.a].type == Type::I64;
			as.movd_to_xmm(dbl ? 64 : 32, 0, reg_or_load(in.a, RAX));
			as.cvts2si(dbl, in.c != 0, in.type == Type::I64 ? 64 : 32, RAX, 0);
			def(pos, RAX);
			return true;
		}

		case Op::Exit:
			emit_exit(as.jmp(), in);
			return true;

		case Op::ExitIf: {
			if (fused[in.a]) {			// the flags of the compare just before
				emit_exit(as.jcc(fused_cc), in);
				return true;
			}
			const int c = reg_or_load(in.a, RAX);
			as.test(32, c, c);
			emit_exit(as.jcc(CC_NE), in);
			return true;
		}

		default:
			return is_vector_op(in.op) && emit_vector(pos, in);
	}
}

bool Compiler::run()
{
	// the thunks keep the counter in R14 (Settings::cycle_reg): a block without its slots can't run
	if (opt.cycle_reg && opt.cycle_counter && opt.cycle_limit && !cyc_on)
		return false;
	// vectors: not with C code (handlers, helpers), which may change the xmm registers
	bool vectors = false, c_code = false;
	for (size_t p = 0; p < block.insts.size(); p++) {
		const Inst& in = block.insts[p];
		vectors |= is_vector_op(in.op) || in.type == Type::V128;
		c_code |= in.op == Op::Call || in.op == Op::Load || in.op == Op::Store;
	}
	if (vectors && c_code)
		return false;
	// their constants before the code, 16-byte aligned: the block's, then the lowerings'
	if (vectors) {
		std::vector<V128>& pool = sc.pool;
		pool.assign(block.vconsts.begin(), block.vconsts.end());
		k_ffff = u32(pool.size());
		pool.push_back(V128(0x0000ffff0000ffffull, 0x0000ffff0000ffffull));
		k_8000 = u32(pool.size());
		pool.push_back(V128(0x0000800000008000ull, 0x0000800000008000ull));
		k_w8000 = u32(pool.size());
		pool.push_back(V128(0x8000800080008000ull, 0x8000800080008000ull));
		as.align(16);
		pool_addr = as.here();
		for (size_t k = 0; k < pool.size(); k++) {
			as.data(&pool[k].lo, 8);
			as.data(&pool[k].hi, 8);
		}
		entry_offset = as.size();
	}
	analyze();

	// the guard of a chainable block: room left for it, or back out
	if (guard) {
		if (guard->max_out)
			as.store_imm32(abs_mem(u64(reinterpret_cast<uintptr_t>(guard->max_out))), u32(guard->max));
		const size_t fail = emit_guard_fail();
		guard_fails.push_back(fail);
		exit_to_leave(fail);
	}
	if (vectors && kXSaves) {
		xsave_regs(false);
		xsaved = true;
	}
	for (size_t k = 0; k < cached_slots.size(); k++)
		as.load(32, cached_reg[cached_slots[k]], slot_mem(cached_slots[k]));
	loop_head = as.size();
	if (counter)
		as.alu_mem_imm(Alu::Add, 64, abs_mem(u64(reinterpret_cast<uintptr_t>(counter))), 1);

	const u32 n = u32(block.insts.size());
	PushOperand push(current_operands);
	for (u32 pos = 0; pos < n; pos++) {
		current = pos;
		current_operands.clear();
		for_each_operand(block.insts[pos], block, push);
		const Inst& cur = block.insts[pos];
		if ((cur.op == Op::CmpEq || cur.op == Op::CmpNe) && tested[cur.a])
			current_operands.push_back(block.insts[cur.a].a);	// the and's operand: used here
		if ((cur.op == Op::Load || cur.op == Op::Store) && !is_const(cur.a) && addfold[cur.a])
			current_operands.push_back(block.insts[cur.a].a);	// base + k's base: used here
		release_dying(pos);
		if (!emit(pos) || failed)
			return false;
		consume_uses(pos);
		if (as.overflow())
			return false;
	}

	// the exit stubs: the sync record, then the jump out. A linkable exit's
	// jump first goes to code asking the dispatcher for the link (where the
	// jump's rel32 is, the pc it goes to); linked, it goes to the next block.
	for (size_t si = 0; si < stubs.size(); si++) {
		const ExitStub& s = stubs[si];
		if (s.cold)
			cold.patch_rel32_to(s.at, as.here());
		else
			as.patch_rel32(s.at, as.size());
		if (s.loop) {
			// back to the top, if the guard lets the block run again (a kernel has none)
			emit_sync(s.rec, stub_locs(s.first_loc));
			if (!guard) {
				as.patch_rel32(as.jmp(), loop_head);
				continue;
			}
			const size_t out = emit_guard_fail();
			as.patch_rel32(as.jmp(), loop_head);
			as.patch_rel32(out, as.size());
			write_back(s.writeback);
			if (xsaved)
				xsave_regs(true);
			const size_t fail = as.jmp();
			guard_fails.push_back(fail);
			exit_to_leave(fail);
			continue;
		}
		if (xsaved)
			xsave_regs(true);		// (whether it leaves, links or jumps through the table)
		write_back(s.writeback);
		emit_sync(s.rec, stub_locs(s.first_loc));
		if (s.known) {
			// the pc, then that pc's entry of the table: its address known now
			as.store_imm32(slot_mem(env.jump.pc_slot), s.pc);
			if (!env.jump.entries) {
				exit_to_leave(as.jmp());
				continue;
			}
			const u64 e = u64(reinterpret_cast<uintptr_t>(&env.jump.entries[(s.pc >> env.jump.shift) & env.jump.mask]));
			Mem pc_at = Mem::at(R11, 0), code_at = Mem::at(R11, 8);
			if (near_image && as.rip_reachable(e)) {
				pc_at = Mem::abs(e);
				code_at = Mem::abs(e + 8);
			} else {
				as.mov_imm64(R11, e);
			}
			as.alu_mem_imm(Alu::Cmp, 32, pc_at, i32(s.pc));
			exit_to_leave(as.jcc(CC_NE));
			as.jmp_mem(code_at);
			continue;
		}
		if (s.indirect) {
			// the jump table: the entry of the pc, if it holds that pc
			const JumpTable& jt = env.jump;
			as.load(32, RAX, slot_mem(jt.pc_slot));
			as.mov(32, RDX, RAX);
			if (jt.shift)
				as.shift_imm(Shift::Shr, 32, RDX, jt.shift);
			as.alu_imm(Alu::And, 32, RDX, i32(jt.mask));
			as.shift_imm(Shift::Shl, 32, RDX, 4);
			as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(jt.entries)));
			as.alu_rm(Alu::Cmp, 32, RAX, Mem::idx(R11, RDX, 0));
			exit_to_leave(as.jcc(CC_NE));
			Mem code = Mem::idx(R11, RDX, 0);
			code.disp = 8;
			as.jmp_mem(code);
			continue;
		}
		if (!s.linkable) {
			exit_to_leave(as.jmp());
			continue;
		}
		// (the request runs once: cold code. Unlinked, the rel32 goes back to
		// it: link() keeps what the rel32 held)
		const size_t link_at = as.jmp();
		const u64 rel_at = as.here() - as.size() + link_at;	// the rel32's address
		if (opt.cold_paths)
			to_cold();
		if (in_cold)
			cold.patch_rel32_to(link_at, as.here());
		else
			as.patch_rel32(link_at, as.size());
		as.mov_imm64(RAX, rel_at);
		as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(request)));
		as.store(64, Mem::at(R11, 0), RAX);
		as.store_imm32(Mem::at(R11, 8), s.pc);
		exit_to_leave(as.jmp());
		if (in_cold)
			to_hot();
	}
	return !as.overflow();
}

void Compiler::emit_exit(size_t jump_at, const Inst& in)
{
	const SyncRecord* rec = block.sync_of(in);
	const bool linkable = (in.flags & kExitLinkable) != 0;
	const bool indirect = (in.flags & kExitIndirect) != 0 && env.jump.entries && env.jump.pc_slot != kNoSlot;
	const bool loop = linkable && (guard || block.kernel) && in.c == block.guest_pc && self_loop;
	const bool known = (in.flags & kExitKnown) != 0 && env.jump.pc_slot != kNoSlot;
	// in a loop, the slots written by the iteration before are dirty too
	const u32 writeback = self_loop ? written : dirty;
	if (!rec && !linkable && !indirect && !writeback && !known && !xsaved) {
		exit_to_leave(jump_at);
		return;
	}
	ExitStub s = make_stub(jump_at, rec, linkable, indirect, loop, in.c, writeback, u32(sc.stub_locs.size()));
	s.known = known;
	if (rec)
		for (u32 k = 0; k < rec->count; k++) {
			const SyncItem& it = block.sync_items[rec->first + k];
			sc.stub_locs.push_back(it.value != kNoValue ? where(it.value) : Loc());
		}
	stubs.push_back(s);
}

} // namespace

bool Backend::init()
{
	sites_.clear();
	linked_.clear();		// (the cache was reset: that code is gone)
	if (!cache_.ok())
		return false;
	u8* code = cache_.cursor();
	Assembler as(code, cache_.free_bytes(), u64(reinterpret_cast<uintptr_t>(code)));
	// enter(target): the callee-saved registers, the frame, then the block
	for (int k = 0; k < kPoolSize; k++)
		as.push(kPool[k]);
	size_t frame_at = 0;
	as.sub_rsp_imm32_patchable(frame_at);
	as.patch_u32(frame_at, frame_size());
	const Settings s = settings();
	if (s.pinned_base)
		as.mov_imm64(R15, u64(reinterpret_cast<uintptr_t>(s.pinned_base)));
	if (s.context_base)
		as.mov_imm64(kContextReg, u64(reinterpret_cast<uintptr_t>(s.context_base)));
	const bool cycles = s.cycle_reg && s.cycle_counter && s.cycle_limit;
	if (cycles) {		// R14 = limit - counter
		as.mov_imm64(RAX, u64(reinterpret_cast<uintptr_t>(s.cycle_limit)));
		as.load(64, kCycleReg, Mem::at(RAX, 0));
		as.mov_imm64(RAX, u64(reinterpret_cast<uintptr_t>(s.cycle_counter)));
		as.alu_rm(Alu::Sub, 64, kCycleReg, Mem::at(RAX, 0));
	}
	as.jmp_reg(kArgs[0]);
	// leave: back to the dispatcher (the counter from R14 first)
	const size_t leave = as.size();
	if (cycles) {
		as.mov_imm64(RAX, u64(reinterpret_cast<uintptr_t>(s.cycle_limit)));
		as.load(64, RAX, Mem::at(RAX, 0));
		as.alu(Alu::Sub, 64, RAX, kCycleReg);
		as.mov_imm64(R11, u64(reinterpret_cast<uintptr_t>(s.cycle_counter)));
		as.store(64, Mem::at(R11, 0), RAX);
	}
	as.add_rsp_imm32(frame_size());
	for (int k = kPoolSize; k-- > 0;)
		as.pop(kPool[k]);
	as.ret();
	if (as.overflow())
		return false;
	cache_.commit(as.size());
	enter_ = ptr_fn<void (*)(void*)>(code);
	leave_ = u64(reinterpret_cast<uintptr_t>(code)) + leave;
	return true;
}

void* Backend::compile(const Block& block, const Env& env, const Guard* guard, u64* counter)
{
	if (!cache_.ok() || !enter_)
		return NULL;
	u8* code = cache_.cursor();
	Assembler as(code, cache_.hot_free(), u64(reinterpret_cast<uintptr_t>(code)));
	u8* cold_code = cache_.cold_cursor();
	Assembler cold(cold_code, cache_.cold_free(), u64(reinterpret_cast<uintptr_t>(cold_code)));
	const size_t first_site = sites_.size();
	const Settings s = settings();
	// a guard on the roles' cycle pair: that pair's pointers (the cycle
	// register's, when Settings::cycle_reg)
	Guard g;
	if (guard) {
		g = *guard;
		if (g.cycles) {
			g.counter64 = roles.cycle_counter;
			g.limit64 = roles.cycle_limit;
		}
	}
	Compiler c(block, env, as, cold, cache_.near_image(), leave_, &request_, guard ? &g : NULL, counter, s, sites_);
	if (!c.run() || cold.overflow()) {
		sites_.resize(first_site);
		stats.rejected++;
		return NULL;
	}
	cache_.commit(as.size());
	cache_.commit_cold(cold.size());
	stats.cold_bytes += cold.size();
	stats.compiled++;
	guard_fails.clear();
	for (size_t k = 0; k < c.guard_fails.size(); k++)
		guard_fails.push_back(u64(reinterpret_cast<uintptr_t>(code)) + c.guard_fails[k]);
	stats.spills += c.spills;
	stats.cached_slots += u64(c.num_cached);
	stats.self_loops += c.self_loop ? 1 : 0;
	return code + c.entry_offset;
}

Settings Backend::settings() const
{
	Settings s;
	s.scratch_pool = options.scratch_pool;
	s.slot_cache = options.slot_cache;
	s.slot_cache_all = options.slot_cache_all;
	s.const_pages = options.const_pages;
	s.loops_with_calls = roles.loops_with_calls;
	s.pinned_base = roles.memory_base;
	s.cold_paths = options.cold_paths;
	s.mirror = roles.mirror;
	s.mirror_offsets = options.fold_offsets;
	s.cycle_reg = options.cycle_reg;
	s.cycle_counter = roles.cycle_counter;
	s.cycle_limit = roles.cycle_limit;
	s.context_base = NULL;
	if (options.context_reg && roles.state_lo && roles.state_hi > roles.state_lo)
		s.context_base = roles.state_hi - roles.state_lo > 128 ? roles.state_lo + 128 : roles.state_lo;
	return s;
}

struct SiteBefore {
	bool operator()(const FaultSite& s, u64 rip) const { return s.at < rip; }
};

FaultSite* Backend::fault_site(u64 rip)
{
	std::vector<FaultSite>::iterator it = std::lower_bound(sites_.begin(), sites_.end(), rip, SiteBefore());
	return it != sites_.end() && it->at == rip ? &*it : NULL;
}

void Backend::patch_site(const FaultSite& s)
{
	u8 jmp[5];
	jmp[0] = 0xE9;
	const i32 rel = i32(i64(s.walk) - i64(s.patch + 5));
	memcpy(jmp + 1, &rel, 4);
	memcpy(reinterpret_cast<void*>(uintptr_t(s.patch)), jmp, 5);
}

void Backend::link(u64 at, void* target)
{
	i32 before;
	memcpy(&before, reinterpret_cast<const void*>(uintptr_t(at)), 4);
	linked_.push_back(std::make_pair(at, before));
	const i32 rel = i32(i64(u64(reinterpret_cast<uintptr_t>(target))) - i64(at + 4));
	memcpy(reinterpret_cast<void*>(uintptr_t(at)), &rel, 4);
	stats.links++;
}

void Backend::unlink_all()
{
	for (size_t k = linked_.size(); k-- > 0;)
		memcpy(reinterpret_cast<void*>(uintptr_t(linked_[k].first)), &linked_[k].second, 4);
	linked_.clear();
}

} // namespace x64
} // namespace drc

#endif // DRC_X64
