// A development tool: built with DRC_DEV_TOOLS (src/cpu/drc/README.md), or
// with DRC_SELFTEST for the program of its own (drc_selftest_main.cpp)
#if defined(DRC_DEV_TOOLS) || defined(DRC_SELFTEST)

#include "drc_selftest.h"
#include "../dsl/dsl.h"
#include "../dsl/decoder.h"
#include "../core/eval.h"
#include "../core/opt.h"
#include "../backend/irinterp/irinterp.h"
#include "../backend/backend.h"
#include "../runtime/code_cache.h"
#include "../runtime/mirror.h"
#if defined(DRC_DEV_TOOLS)
#include "../runtime/sampler.h"
#endif

#include <stdarg.h>
#include <stdio.h>		// vsnprintf (and with DRC_DEV_TOOLS, the sampler's report in a temporary file)
#include <string.h>
#include <string>
#include <vector>

namespace drc {

namespace {

using namespace dsl;

// the report: text gathered into lines, each handed to the sink when it ends
class Out {
public:
	explicit Out(DrcLogSink sink) : sink_(sink) {}
	~Out() { if (!line_.empty()) flush_line(); }

	bool on() const { return sink_ != NULL; }

	void print(const char* fmt, ...)
	{
		if (!sink_)
			return;
		char buf[1024];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		buf[sizeof(buf) - 1] = 0;
		text(buf);
	}

	void text(const std::string& s)
	{
		if (!sink_)
			return;
		for (size_t k = 0; k < s.size(); k++) {
			if (s[k] == '\n')
				flush_line();
			else
				line_ += s[k];
		}
	}

private:
	void flush_line()
	{
		sink_(DRC_LOG_NORMAL, line_.c_str());
		line_.clear();
	}

	DrcLogSink sink_;
	std::string line_;
};

// ---------------------------------------------------------------------------
// The guest: eight 32-bit registers, T (bit 0 of SR), a pc, and 256 bytes of
// memory (addresses wrap; little-endian, any alignment)

struct ToyState {
	u32 r[8];
	u32 sr;
	u32 pc;
	u8  mem[256];
};

ToyState g;		// the state everything runs on (the slots are bound to it)

u8  mem_read8(u32 a)  { return g.mem[a & 0xff]; }
u16 mem_read16(u32 a) { return u16(mem_read8(a) | (mem_read8(a + 1) << 8)); }
u32 mem_read32(u32 a) { return u32(mem_read16(a)) | (u32(mem_read16(a + 2)) << 16); }
void mem_write8(u32 a, u8 v)   { g.mem[a & 0xff] = v; }
void mem_write16(u32 a, u16 v) { mem_write8(a, u8(v)); mem_write8(a + 1, u8(v >> 8)); }
void mem_write32(u32 a, u32 v) { mem_write16(a, u16(v)); mem_write16(a + 2, u16(v >> 16)); }

// helpers: one with a result, one that changes a register behind the block's back
u32 helper_mix(u32 a, u32 b) { return (a * 2654435761u) ^ (b >> 3) ^ 0x5a5au; }
void helper_bump() { g.r[7] += 0x101; }

// ---------------------------------------------------------------------------
// The frontend

class Toy : public Frontend {
public:
	Toy();
	// the block of the program's first n instructions (it ends early at a
	// branch taken); false if the decoder doesn't know an opcode
	bool translate(Block& blk, const u16* prog, int n);

	void ADD(); void SUB(); void AND(); void XOR(); void OR(); void SHL(); void SAR(); void MUL();
	void LI(); void ADDI(); void SLT(); void SLTU(); void SEL(); void MULHS();
	void LDB(); void LDH(); void LDW(); void STB(); void STH(); void STW(); void MIX(); void BUMP();
	void ADDV(); void ROL(); void NOT(); void NEG(); void FADD(); void FMUL(); void FLT(); void SHR();
	void BT(); void BRA(); void LIH();

	int d, s, t, i;		// decoded fields

	Decoder16<Toy> decoder;

private:
	V32 ea() { return R[s] + R[t]; }
	u32 branch_target() const { return pc + 2 + u32(sext8(i) * 2); }

	RegFile<Type::I32, 8> R;
	Reg<Type::I32> SR, PC;
	Flag T;
	Mem mem;
	u32 h_mix, h_bump;
	u32 pc;
};

const Insn<Toy> kIsa[] = {
	{ "0000 0ddd 0sss 0ttt", "add",   &Toy::ADD,   0 },
	{ "0000 0ddd 0sss 1ttt", "sub",   &Toy::SUB,   0 },
	{ "0000 1ddd 0sss 0ttt", "and",   &Toy::AND,   0 },
	{ "0000 1ddd 0sss 1ttt", "xor",   &Toy::XOR,   0 },
	{ "0001 0ddd 0sss 0ttt", "or",    &Toy::OR,    0 },
	{ "0001 0ddd 0sss 1ttt", "shl",   &Toy::SHL,   0 },
	{ "0001 1ddd 0sss 0ttt", "sar",   &Toy::SAR,   0 },
	{ "0001 1ddd 0sss 1ttt", "mul",   &Toy::MUL,   0 },
	{ "0010 0ddd iiii iiii", "li",    &Toy::LI,    0 },
	{ "0010 1ddd iiii iiii", "addi",  &Toy::ADDI,  0 },
	{ "0011 0xxx 0sss 0ttt", "slt",   &Toy::SLT,   0 },
	{ "0011 0ddd 0sss 1ttt", "sltu",  &Toy::SLTU,  0 },
	{ "0011 1ddd 0sss 0ttt", "sel",   &Toy::SEL,   0 },
	{ "0011 1ddd 0sss 1ttt", "mulhs", &Toy::MULHS, 0 },
	{ "0100 0ddd 0sss 0ttt", "ldb",   &Toy::LDB,   0 },
	{ "0100 0ddd 0sss 1ttt", "ldh",   &Toy::LDH,   0 },
	{ "0100 1ddd 0sss 0ttt", "ldw",   &Toy::LDW,   0 },
	{ "0100 1ddd 0sss 1ttt", "stb",   &Toy::STB,   0 },
	{ "0101 0ddd 0sss 0ttt", "sth",   &Toy::STH,   0 },
	{ "0101 0ddd 0sss 1ttt", "stw",   &Toy::STW,   0 },
	{ "0101 1ddd 0sss 0ttt", "mix",   &Toy::MIX,   0 },
	{ "0101 1xxx 0xxx 1xxx", "bump",  &Toy::BUMP,  0 },
	{ "0110 0xxx 0sss 0ttt", "addv",  &Toy::ADDV,  0 },
	{ "0110 0ddd 0sss 1ttt", "rol",   &Toy::ROL,   0 },
	{ "0110 1ddd 0sss 0xxx", "not",   &Toy::NOT,   0 },
	{ "0110 1ddd 0sss 1xxx", "neg",   &Toy::NEG,   0 },
	{ "0111 0ddd 0sss 0ttt", "fadd",  &Toy::FADD,  0 },
	{ "0111 0ddd 0sss 1ttt", "fmul",  &Toy::FMUL,  0 },
	{ "0111 1xxx 0sss 0ttt", "flt",   &Toy::FLT,   0 },
	{ "0111 1ddd 0sss 1ttt", "shr",   &Toy::SHR,   0 },
	{ "1000 0xxx iiii iiii", "bt",    &Toy::BT,    0 },
	{ "1000 1xxx iiii iiii", "bra",   &Toy::BRA,   0 },
	{ "1001 iddd iiii iiii", "lih",   &Toy::LIH,   0 },		// i: bit 11, then bits 7..0
};

const FieldBinding<Toy> kFields[] = {
	{ 'd', &Toy::d }, { 's', &Toy::s }, { 't', &Toy::t }, { 'i', &Toy::i },
};

Space make_space()
{
	Space sp;
	sp.read8 = mem_read8;
	sp.read16 = mem_read16;
	sp.read32 = mem_read32;
	sp.write8 = mem_write8;
	sp.write16 = mem_write16;
	sp.write32 = mem_write32;
	sp.name = "mem";
	return sp;
}

Toy::Toy()
	: d(0), s(0), t(0), i(0),
	  R(reg_file<Type::I32, 8>(g.r, "r")),
	  SR(reg<Type::I32>(&g.sr, "sr")),
	  PC(reg<Type::I32>(&g.pc, "pc")),
	  T(SR, 0),
	  mem(space(make_space())),
	  h_mix(helper(&helper_mix, "mix")),
	  h_bump(helper(&helper_bump, "bump")),
	  pc(0)
{
	env.jump.pc_slot = PC.slot();
	decoder.build(kIsa);
}

bool Toy::translate(Block& blk, const u16* prog, int n)
{
	Builder builder(env, blk);
	b = &builder;
	blk.guest_pc = 0;
	for (int k = 0; k < n && !b->ended(); k++) {
		pc = u32(k) * 2;
		const int e = decoder.lookup(prog[k]);
		if (e < 0) {
			b = NULL;
			return false;
		}
		decoder.bind_fields(*this, e, prog[k], kFields);
		(this->*(decoder.entry(e).semantics))();
		blk.guest_insns++;
	}
	if (!b->ended()) {
		const u32 end = u32(n) * 2;
		PC = end;
		exit_to(end);
	}
	b = NULL;
	return true;
}

void Toy::ADD()   { R[d] = R[s] + R[t]; }
void Toy::SUB()   { R[d] = R[s] - R[t]; }
void Toy::AND()   { R[d] = R[s] & R[t]; }
void Toy::XOR()   { R[d] = R[s] ^ R[t]; }
void Toy::OR()    { R[d] = R[s] | R[t]; }
void Toy::SHL()   { R[d] = R[s] << (R[t] & 31u); }
void Toy::SAR()   { R[d] = sar(R[s], R[t] & 31u); }
void Toy::SHR()   { R[d] = R[s] >> (R[t] & 31u); }
void Toy::MUL()   { R[d] = R[s] * R[t]; }
void Toy::LI()    { R[d] = u32(sext8(i)); }
void Toy::ADDI()  { R[d] += u32(sext8(i)); }
void Toy::SLT()   { T = slt(R[s], R[t]); }
void Toy::SLTU()  { R[d] = zext32(R[s] < R[t]); }
void Toy::SEL()   { R[d] = select(T, R[s], R[t]); }
void Toy::MULHS() { R[d] = trunc32(sar(sext64(R[s]) * sext64(R[t]), 32u)); }
void Toy::LDB()   { R[d] = zext32(mem.read8(ea())); }
void Toy::LDH()   { R[d] = sext32(mem.read16(ea())); }
void Toy::LDW()   { R[d] = mem.read32(ea()); }
void Toy::STB()   { mem.write8(ea(), R[d]); }
void Toy::STH()   { mem.write16(ea(), R[d]); }
void Toy::STW()   { mem.write32(ea(), R[d]); }
void Toy::MIX()   { R[d] = call32(h_mix, R[s], R[t]); }
void Toy::BUMP()  { call(h_bump); }
void Toy::ADDV()  { T = add_overflows(R[s], R[t]); }
void Toy::ROL()   { R[d] = rol(R[s], R[t] & 31u); }
void Toy::NOT()   { R[d] = ~R[s]; }
void Toy::NEG()   { R[d] = -R[s]; }
void Toy::FADD()  { R[d] = bits(as_f32(R[s]) + as_f32(R[t])); }
void Toy::FMUL()  { R[d] = bits(as_f32(R[s]) * as_f32(R[t])); }
void Toy::FLT()   { T = flt(as_f32(R[s]), as_f32(R[t])); }
void Toy::LIH()   { R[d] = u32(i) << 7; }

void Toy::BT()
{
	const u32 target = branch_target();
	PC = select(T, imm<Type::I32>(target), imm<Type::I32>(pc + 2));
	exit_to_if(T, target);
}

void Toy::BRA()
{
	const u32 target = branch_target();
	PC = target;
	exit_to(target);
}

// ---------------------------------------------------------------------------
// The reference: the same instructions decoded by hand, in plain C++ (the
// floating point as eval.h defines it)

void reference(const u16* prog, int n)
{
	for (int k = 0; k < n; k++) {
		const u32 op = prog[k], pc = u32(k) * 2;
		u32* rd = &g.r[(op >> 8) & 7];
		const u32 s = g.r[(op >> 4) & 7], t = g.r[op & 7];
		const u32 imm = u32(i32(i8(u8(op))));
		const bool alt = (op >> 3) & 1;
		const u32 a = s + t;
		switch (op >> 11) {
			case 0:  *rd = alt ? s - t : s + t; break;
			case 1:  *rd = alt ? s ^ t : s & t; break;
			case 2:  *rd = alt ? s << (t & 31) : s | t; break;
			case 3:  *rd = alt ? s * t : u32(i32(s) >> (t & 31)); break;
			case 4:  *rd = imm; break;
			case 5:  *rd += imm; break;
			case 6:
				if (alt)
					*rd = s < t;
				else
					g.sr = (g.sr & ~1u) | (i32(s) < i32(t) ? 1u : 0u);
				break;
			case 7:  *rd = alt ? u32(u64(i64(i32(s)) * i64(i32(t))) >> 32) : (g.sr & 1) ? s : t; break;
			case 8:  *rd = alt ? u32(i32(i16(mem_read16(a)))) : mem_read8(a); break;
			case 9:
				if (alt)
					mem_write8(a, u8(*rd));
				else
					*rd = mem_read32(a);
				break;
			case 10:
				if (alt)
					mem_write32(a, *rd);
				else
					mem_write16(a, u16(*rd));
				break;
			case 11:
				if (alt)
					helper_bump();
				else
					*rd = helper_mix(s, t);
				break;
			case 12:
				if (alt) {
					const u32 sh = t & 31;
					*rd = sh ? (s << sh) | (s >> (32 - sh)) : s;
				} else {
					g.sr = (g.sr & ~1u) | u32(eval_overflow(Op::OvfAdd, Type::I32, s, t));
				}
				break;
			case 13: *rd = alt ? 0 - s : ~s; break;
			case 14: *rd = u32(eval_fbinary(alt ? Op::FMul : Op::FAdd, Type::I32, s, t)); break;
			case 15:
				if (alt)
					*rd = s >> (t & 31);
				else
					g.sr = (g.sr & ~1u) | u32(eval_fcompare(Op::FCmpLt, Type::I32, s, t));
				break;
			case 16:		// bt
				if (g.sr & 1) {
					g.pc = pc + 2 + u32(i32(imm) * 2);
					return;
				}
				break;
			case 17:		// bra
				g.pc = pc + 2 + u32(i32(imm) * 2);
				return;
			case 18: case 19:		// lih
				*rd = (((op >> 11) & 1) << 8 | (op & 0xff)) << 7;
				break;
		}
	}
	g.pc = u32(n) * 2;
}

// ---------------------------------------------------------------------------
// The test

struct Rng {
	u32 x;
	explicit Rng(u32 seed) : x(seed ? seed : 0x9e3779b9u) {}
	u32 next() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
};

// register values: plain random, or one that makes edge cases likely
u32 interesting(Rng& rng)
{
	static const u32 k[] = {
		0, 1, 2, 31, 32, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffe, 0x0000ffff, 0x00008000,
		0x3f800000, 0xbf800000, 0x7f800000, 0xff800000, 0x7fc00000, 0x00000001, 0x00800000, 0x7f7fffff,
	};
	const u32 r = rng.next();
	switch (r & 3) {
		case 0:  return k[(r >> 2) % (sizeof(k) / sizeof(k[0]))];
		case 1:  return (r >> 2) & 0xff;
		default: return rng.next();
	}
}

bool same_state(const ToyState& x, const ToyState& y)
{
	return memcmp(&x, &y, sizeof(ToyState)) == 0;
}

// This host's backend, in one configuration of its options: a block compiled
// and run from the dispatcher (no guard, no links: an exit goes back). A host
// without a backend has none (backend NULL: only the IR interpreter runs).
struct Native {
	CodeCache cache;
	Backend* backend;
	std::string name;
	bool ready;			// (false: no code cache, or no backend)

	explicit Native(const char* what) : cache(size_t(4) << 20), backend(create_native_backend(cache)), ready(false)
	{
		name = backend ? backend->name() : "none";
		name += what;
		if (backend)
			backend->options = Options();		// (the defaults, whatever FBNEO_DRC_NO_* say)
	}
	~Native() { delete backend; }

	bool start()
	{
		cache.reset();
		ready = backend && cache.ok() && backend->init();
		return ready;
	}

	// false when the block wasn't compiled
	bool run(const Block& blk, const Env& env)
	{
		if (!ready || (cache.free_bytes() < (size_t(64) << 10) && !start()))
			return false;
		void* entry = backend->compile(blk, env, NULL);
		if (!entry)
			return false;
		backend->run(entry);
		LinkRequest unused;
		backend->take_request(unused);		// (an exit not linked: nothing links here)
		return true;
	}

private:
	Native(const Native&);
	Native& operator=(const Native&);
};

const int kNatives = 3;

// the options: all on (the defaults); the context register (near the
// registers, sr and pc) and every slot in a host register; all off
void configure(Native* n[kNatives])
{
	for (int k = 0; k < kNatives; k++)
		if (!n[k]->backend)
			return;
	n[1]->backend->options.slot_cache_all = true;
	n[1]->backend->roles.state_lo = reinterpret_cast<u8*>(&g);
	n[1]->backend->roles.state_hi = reinterpret_cast<u8*>(&g.pc + 1);
	n[2]->backend->options.scratch_pool = false;
	n[2]->backend->options.slot_cache = false;
	n[2]->backend->options.cold_paths = false;
	n[2]->backend->options.const_pages = false;
}

// Everything that runs a block: the IR interpreter, then the native backend
// in each configuration (on a host that has one)
class Runners {
public:
	Runners()
	{
		static const char* const what[kNatives] = { "", " (context register, all slots cached)", " (options off)" };
		for (int k = 0; k < kNatives; k++)
			native_[k] = new Native(what[k]);
		configure(native_);
		for (int k = 0; k < kNatives; k++)
			native_[k]->start();
	}
	~Runners()
	{
		for (int k = 0; k < kNatives; k++)
			delete native_[k];
	}

	int count() const { return 1 + kNatives; }
	const char* name(int r) const { return r == 0 ? "irinterp" : native_[r - 1]->name.c_str(); }
	// a host's backend that couldn't start is a failure (see start_failures)
	bool active(int r) const { return r == 0 || native_[r - 1]->ready; }
	int start_failures() const
	{
		int n = 0;
		for (int k = 0; k < kNatives; k++)
			n += native_[k]->backend && !native_[k]->ready ? 1 : 0;
		return n;
	}
	// false when the backend refused the block
	bool run(int r, const Block& blk, const Env& env)
	{
		if (r == 0) {
			interp_.run(blk, env);
			return true;
		}
		return native_[r - 1]->run(blk, env);
	}
	// what each configuration did: the options must make different code
	void report(Out& out) const
	{
		for (int k = 0; k < kNatives; k++) {
			if (!native_[k]->backend)
				continue;
			const BackendStats& b = native_[k]->backend->stats;
			// (%u: the counts of a test fit; older msvcrt has no %llu)
			out.print("  %s: %u blocks, %u spills, %u slots in registers, %u bytes of cold code\n", native_[k]->name.c_str(),
				unsigned(b.compiled), unsigned(b.spills), unsigned(b.cached_slots), unsigned(b.cold_bytes));
		}
	}

private:
	Runners(const Runners&);
	Runners& operator=(const Runners&);

	IrInterpreter interp_;
	Native* native_[kNatives];
};

// FNV-1a over the final states: the same for every build of one seed on one
// kind of host. Hosts differ in which NaN an operation on two NaNs gives:
// eval.h's x86-64 path keeps the first, its plain C path (32-bit x86, ARM)
// whatever the compiler makes of `x + y`
u32 checksum(u32 h, const ToyState& st)
{
	const u8* p = reinterpret_cast<const u8*>(&st);
	for (size_t k = 0; k < sizeof(ToyState); k++)
		h = (h ^ p[k]) * 16777619u;
	return h;
}

// Results known beforehand, not computed by eval.h as the reference's
// floating point is: what an error in eval.h itself would not show.
struct KnownAnswer {
	u16 prog[4];
	int n;
	u32 r0, r1;			// the inputs
	int reg;			// the register to check (-1: T only)
	u32 want;
	u32 want_t;
};

const KnownAnswer kKnown[] = {
	{ { 0x7201 }, 1, 0x3f800000, 0x40000000, 2, 0x40400000, 0 },		// fadd r2,r0,r1: 1 + 2 = 3
	{ { 0x7209 }, 1, 0x3fc00000, 0xc0800000, 2, 0xc0c00000, 0 },		// fmul r2,r0,r1: 1.5 * -4 = -6
	{ { 0x7201 }, 1, 0x7f7fffff, 0x7f7fffff, 2, 0x7f800000, 0 },		// fadd: overflow to +inf
	{ { 0x7801 }, 1, 0x3f800000, 0x40000000, -1, 0, 1 },			// flt r0,r1: 1 < 2
	{ { 0x7801 }, 1, 0x7fc00000, 0x40000000, -1, 0, 0 },			// flt: NaN < 2 is false
	{ { 0x6001 }, 1, 0x7fffffff, 0x00000001, -1, 0, 1 },			// addv r0,r1: signed overflow
	{ { 0x6001 }, 1, 0xffffffff, 0x00000001, -1, 0, 0 },			// addv: -1 + 1, none
	{ { 0x3a09 }, 1, 0x80000000, 0x80000000, 2, 0x40000000, 0 },		// mulhs r2,r0,r1
	{ { 0x3a09 }, 1, 0xffffffff, 0x00000002, 2, 0xffffffff, 0 },		// mulhs: -1 * 2, high word
	{ { 0x1a01 }, 1, 0x80000000, 0x0000001f, 2, 0xffffffff, 0 },		// sar r2,r0,r1
	{ { 0x6209 }, 1, 0x80000001, 0x00000001, 2, 0x00000003, 0 },		// rol r2,r0,r1
};

int test_known_answers(Out& out, Toy& toy, Runners& runners)
{
	int failures = 0;
	for (size_t k = 0; k < sizeof(kKnown) / sizeof(kKnown[0]); k++) {
		const KnownAnswer& ka = kKnown[k];
		Block blk;
		if (!toy.translate(blk, ka.prog, ka.n)) {
			failures++;
			continue;
		}
		Block opt = blk;
		optimize(opt, toy.env);
		// the reference, then each runner on the block and optimized
		for (int pass = -1; pass < 2 * runners.count(); pass++) {
			const int r = pass >> 1;
			if (pass >= 0 && !runners.active(r))
				continue;
			memset(&g, 0, sizeof(g));
			g.r[0] = ka.r0;
			g.r[1] = ka.r1;
			bool ok = true;
			if (pass < 0)
				reference(ka.prog, ka.n);
			else
				ok = runners.run(r, (pass & 1) ? opt : blk, toy.env);
			ok = ok && (ka.reg < 0 || g.r[ka.reg] == ka.want) && (g.sr & 1) == ka.want_t;
			if (!ok) {
				if (out.on())
					out.print("  known answer %d (%s%s): r%d %08x T %u, want %08x T %u\n", int(k),
						pass < 0 ? "reference" : runners.name(r), pass > 0 && (pass & 1) ? ", optimized" : "",
						ka.reg < 0 ? 0 : ka.reg, ka.reg < 0 ? 0 : g.r[ka.reg], g.sr & 1, ka.want, ka.want_t);
				failures++;
			}
		}
	}
	return failures;
}

void report_diff(Out& out, const char* what, const ToyState& want, const ToyState& got)
{
	out.print("  %s:", what);
	for (int k = 0; k < 8; k++)
		if (want.r[k] != got.r[k])
			out.print(" r%d %08x (want %08x)", k, got.r[k], want.r[k]);
	if (want.sr != got.sr)
		out.print(" sr %08x (want %08x)", got.sr, want.sr);
	if (want.pc != got.pc)
		out.print(" pc %08x (want %08x)", got.pc, want.pc);
	for (int k = 0; k < 256; k++)
		if (want.mem[k] != got.mem[k])
			out.print(" [%02x] %02x (want %02x)", k, got.mem[k], want.mem[k]);
	out.print("\n");
}

// the decoders against a linear search of their tables; the table checks
int test_decoders(Out& out, Rng& rng, Toy& toy)
{
	int failures = 0;
	const size_t n = sizeof(kIsa) / sizeof(kIsa[0]);
	std::vector<Pattern> patterns;
	for (size_t k = 0; k < n; k++)
		patterns.push_back(parse_pattern(kIsa[k].pattern));

	for (u32 op = 0; op < 0x10000; op++) {
		int want = -1;
		for (size_t k = 0; k < n && want < 0; k++)
			if ((op & patterns[k].fixed_mask) == patterns[k].fixed_bits)
				want = int(k);
		const int got = toy.decoder.lookup(u16(op));
		if (got != want) {
			if (out.on() && failures < 10)
				out.print("  decoder16: %04x gives entry %d, want %d\n", op, got, want);
			failures++;
			continue;
		}
		if (got >= 0) {
			toy.decoder.bind_fields(toy, got, u16(op), kFields);
			const int lih = int(((op >> 11) & 1) << 8 | (op & 0xff));
			if ((patterns[got].field['d' - 'a'] && toy.d != int((op >> 8) & 7))
				|| (patterns[got].field['s' - 'a'] && toy.s != int((op >> 4) & 7))
				|| (patterns[got].field['t' - 'a'] && toy.t != int(op & 7))
				|| (patterns[got].field['i' - 'a'] && toy.i != (op >> 12 == 9 ? lih : int(op & 0xff)))) {
				if (out.on() && failures < 10)
					out.print("  decoder16: %04x fields d %d s %d t %d i %d\n", op, toy.d, toy.s, toy.t, toy.i);
				failures++;
			}
		}
	}

	// 32-bit patterns, one with ignored bits in the top six (in several buckets)
	static const Insn<Toy> k32[] = {
		{ "000000 sssss ttttt ddddd xxxxx 100000", "add", &Toy::ADD,  0 },
		{ "000000 sssss ttttt ddddd xxxxx 100010", "sub", &Toy::SUB,  0 },
		{ "001000 sssss ttttt iiiiiiiiiiiiiiii",   "addi", &Toy::ADDI, 0 },
		{ "1x0011 sssss ttttt iiiiiiiiiiiiiiii",   "ldw", &Toy::LDW,  0 },
		{ "000010 iiiiiiiiiiiiiiiiiiiiiiiiii",     "bra", &Toy::BRA,  0 },
	};
	const size_t n32 = sizeof(k32) / sizeof(k32[0]);
	Decoder32<Toy> dec32;
	dec32.build(k32);
	std::vector<Pattern> p32;
	for (size_t k = 0; k < n32; k++)
		p32.push_back(parse_pattern(k32[k].pattern));
	for (int c = 0; c < 200000; c++) {
		u32 op = rng.next();
		if (c & 1) {		// half of them opcodes of the table
			const Pattern& p = p32[rng.next() % n32];
			op = p.fixed_bits | (op & ~p.fixed_mask);
		}
		int want = -1;
		for (size_t k = 0; k < n32 && want < 0; k++)
			if ((op & p32[k].fixed_mask) == p32[k].fixed_bits)
				want = int(k);
		const int got = dec32.lookup(op);
		if (got != want) {
			if (out.on() && failures < 10)
				out.print("  decoder32: %08x gives entry %d, want %d\n", op, got, want);
			failures++;
		} else if (got == 2 || got == 3) {
			dec32.bind_fields(toy, got, op, kFields);
			if (toy.s != int((op >> 21) & 31) || toy.t != int((op >> 16) & 31) || toy.i != int(op & 0xffff)) {
				if (out.on() && failures < 10)
					out.print("  decoder32: %08x fields s %d t %d i %d\n", op, toy.s, toy.t, toy.i);
				failures++;
			}
		}
	}

	// tables check_isa must refuse: two patterns matching one opcode, a bad
	// character, a wrong width
	static const Insn<Toy> kOverlap[] = {
		{ "0000 xxxx xxxx xxxx", "a", &Toy::ADD, 0 },
		{ "0001 xxxx xxxx xxxx", "b", &Toy::SUB, 0 },
		{ "0000 0000 xxxx xxxx", "c", &Toy::AND, 0 },
	};
	static const Insn<Toy> kBadChar[] = { { "0000 0000 0000 000Z", "a", &Toy::ADD, 0 } };
	static const Insn<Toy> kBadWidth[] = { { "0000 0000 0000", "a", &Toy::ADD, 0 } };
	if (check_isa(kIsa, 16) != -1 || check_isa(kOverlap, 16) != 2 || check_isa(kBadChar, 16) != 0
		|| check_isa(kBadWidth, 16) != 0) {
		if (out.on())
			out.print("  check_isa: wrong verdict on a table\n");
		failures++;
	}
	return failures;
}

// ---------------------------------------------------------------------------
// Fast memory (runtime/mirror.h), the system's side: shared memory, views of
// it in a mirror, and faults sent on by the handler. (The backend's accesses
// through a mirror need a page cache, which the toy has not.)

#define MIRROR_CHECK(x) do { if (!(x)) { out.print("  mirror: line %d: %s\n", __LINE__, #x); failures++; } } while (0)

#if defined(DRC_MIRROR)

// the faults the handler saw
struct FaultLog {
	u64 load, store, slow;		// the stubs' faulting instructions, and where they go on
	u64 rip, addr;
	bool write;
	int count;
};

u64 on_mirror_fault(void* ctx, u64 rip, u64 addr, bool write)
{
	FaultLog& f = *static_cast<FaultLog*>(ctx);
	if (rip != f.load && rip != f.store)
		return 0;
	f.rip = rip;
	f.addr = addr;
	f.write = write;
	f.count++;
	return f.slow;
}

int test_mirror(Out& out, const char*& what)
{
	int failures = 0;
	const bool others = shared_any();		// (a core's memory, if it made some)
	MIRROR_CHECK(shared_alloc(0) == NULL);
	u8* p = shared_alloc((size_t(3) << 16) - 5);		// (rounded up to 64KB: 192KB)
	if (!p) {
		what = "none on this host (Windows 10 1803 or later)";
		return failures;
	}
	what = "shared memory, views, faults";
	u8* q = shared_alloc(1);
	MIRROR_CHECK(q != NULL && shared_any());
	if (!q)
		return failures;
	MIRROR_CHECK((uintptr_t(p) & 0xffff) == 0 && (uintptr_t(q) & 0xffff) == 0);
	bool zero = true;
	for (size_t k = 0; k < (size_t(3) << 16); k++)
		zero = zero && p[k] == 0;
	MIRROR_CHECK(zero);
	u8 local[8192];
	MIRROR_CHECK(!shared_free(local));

	const u64 kSize = u64(1) << 32, kGuard = 0x10000, kHigh = 0xffff0000ull;
	Mirror m;
	MIRROR_CHECK(m.init(kSize, kGuard) && m.ok() && m.size() == kSize && m.guard() == kGuard);
	if (!m.ok()) {
		shared_free(p);
		shared_free(q);
		return failures;
	}
	u8* const base = m.base();

	// refused: memory not shared, misaligned, empty, out of the mirror or of the block
	MIRROR_CHECK(!m.map(0, local, 4096, true));
	MIRROR_CHECK(!m.map(1, p, 4096, true) && !m.map(0, p + 1, 4096, true) && !m.map(0, p, 100, true));
	MIRROR_CHECK(!m.map(0, p, 0, true) && !m.map(kSize - 4096, p, 8192, true));
	MIRROR_CHECK(!m.map(0, p + (size_t(3) << 16) - 4096, 8192, true));
	MIRROR_CHECK(m.maps == 0);

	// views: at the start of the range; two pages in the middle, with one on
	// each side next to it; p's first page again, high and read-only
	MIRROR_CHECK(m.map(0, p + 0x8000, 4096, true));
	MIRROR_CHECK(m.map(0x10000, p, 8192, true));
	MIRROR_CHECK(m.map(0x12000, q, 4096, true));
	MIRROR_CHECK(m.map(0xf000, p + 0x2000, 4096, true));
	MIRROR_CHECK(m.map(kHigh, p, 4096, false));
	MIRROR_CHECK(m.maps == 5 && m.protects == 1);
	if (failures) {		// (reading a view not there would crash: no fault handler yet)
		m.release();
		shared_free(p);
		shared_free(q);
		return failures;
	}

	// one memory, every view of it
	p[0x8000] = 0x11;
	p[4] = 0x5a;
	p[0x1ffc] = 0x77;
	q[8] = 0x33;
	p[0x2010] = 0x44;
	MIRROR_CHECK(base[0] == 0x11 && base[0x10004] == 0x5a && base[0x11ffc] == 0x77 && base[kHigh + 4] == 0x5a);
	MIRROR_CHECK(base[0x12008] == 0x33 && base[0xf010] == 0x44);
	base[0x10008] = 0xc3;
	base[0x12010] = 0x3c;
	MIRROR_CHECK(p[8] == 0xc3 && base[kHigh + 8] == 0xc3 && q[0x10] == 0x3c);

	// faults: code that loads or stores a word, and where the handler sends it
	CodeCache cache(size_t(64) << 10);
	MIRROR_CHECK(cache.ok());
	if (!cache.ok()) {
		m.release();
		shared_free(p);
		shared_free(q);
		return failures;
	}
	static const u8 kStubs[] = {
		0x8b, 0x01, 0xc3,						// load: mov eax, [rcx]; ret (Win64: rcx, rdx)
		0x89, 0x11, 0x31, 0xc0, 0xc3,			// store: mov [rcx], edx; xor eax, eax; ret
		0xb8, 0xef, 0xbe, 0xad, 0xde, 0xc3,		// the slow path: mov eax, 0xdeadbeef; ret
	};
	u8* code = cache.cursor();
	memcpy(code, kStubs, sizeof(kStubs));
	cache.commit(sizeof(kStubs));
	u32 (*load)(const u8*) = ptr_fn<u32 (*)(const u8*)>(code);
	u32 (*store)(u8*, u32) = ptr_fn<u32 (*)(u8*, u32)>(code + 3);
	FaultLog f;
	memset(&f, 0, sizeof(f));
	f.load = u64(uintptr_t(code));
	f.store = f.load + 3;
	f.slow = f.load + 8;
	const u64 lo = u64(uintptr_t(base)) - kGuard, hi = u64(uintptr_t(base)) + kSize + kGuard;
	set_fault_handler(lo, hi, on_mirror_fault, &f);
	MIRROR_CHECK(in_fault_range(lo) && in_fault_range(hi - 1) && !in_fault_range(lo - 1) && !in_fault_range(hi));

	// shown: no fault
	MIRROR_CHECK(load(base + 0x10004) == 0x5a && load(base + kHigh) == p[0] && f.count == 0);
	MIRROR_CHECK(store(base + 0x11000, 0x01020304) == 0 && p[0x1000] == 0x04 && p[0x1003] == 0x01 && f.count == 0);
	// not shown, in the guards, read-only: the slow path, with where and how
	MIRROR_CHECK(load(base + 0x20000) == 0xdeadbeef && f.count == 1 && f.rip == f.load && !f.write
		&& f.addr == u64(uintptr_t(base)) + 0x20000);
	MIRROR_CHECK(load(base - 16) == 0xdeadbeef && f.count == 2 && f.addr == lo + kGuard - 16);
	MIRROR_CHECK(load(base + kSize + 8) == 0xdeadbeef && f.count == 3);
	MIRROR_CHECK(store(base + kHigh + 4, 0x99) == 0xdeadbeef && f.count == 4 && f.rip == f.store && f.write
		&& p[4] == 0x5a);
	// made writable, then read-only again (a page of the view)
	m.protect(kHigh, true);
	MIRROR_CHECK(store(base + kHigh + 4, 0x99) == 0 && p[4] == 0x99 && f.count == 4);
	m.protect(kHigh, false);
	MIRROR_CHECK(store(base + kHigh + 4, 0x98) == 0xdeadbeef && f.count == 5 && p[4] == 0x99);

	// taken back: faults; then one view over the places of two taken back and
	// a part of the rest (the placeholders joined again)
	m.unmap(0x10000);
	m.unmap(0x12000);
	MIRROR_CHECK(m.unmaps == 2);
	MIRROR_CHECK(load(base + 0x10004) == 0xdeadbeef && load(base + 0x12008) == 0xdeadbeef && f.count == 7);
	MIRROR_CHECK(m.map(0x10000, p + 0x4000, 0x4000, true));
	p[0x4000 + 0x3ff0] = 0x66;
	MIRROR_CHECK(load(base + 0x13ff0) == 0x66 && load(base + 0x14000) == 0xdeadbeef && f.count == 8);
	MIRROR_CHECK(base[0xf010] == 0x44 && base[0] == 0x11);		// (the neighbours still there)

	clear_fault_handler();
	MIRROR_CHECK(!in_fault_range(lo));

	// released, then again
	m.release();
	MIRROR_CHECK(!m.ok());
	MIRROR_CHECK(m.init(kSize, kGuard) && m.map(kHigh, q, 4096, true) && m.base()[kHigh + 8] == 0x33);
	m.release();

	MIRROR_CHECK(shared_free(p) && !shared_free(p) && shared_any() && shared_free(q) && shared_any() == others);
	return failures;
}

#else

// another host: no mirrors, and nothing pretends there are
int test_mirror(Out& out, const char*& what)
{
	int failures = 0;
	what = "none on this host (64-bit Windows on x86-64 only)";
	u8 local[4096];
	Mirror m;
	MIRROR_CHECK(shared_alloc(4096) == NULL && !shared_any() && !shared_free(local));
	MIRROR_CHECK(!m.init(u64(1) << 20) && !m.ok() && !m.map(0, local, 4096, true));
	set_fault_handler(0, 1 << 20, NULL, NULL);
	MIRROR_CHECK(!in_fault_range(0));
	clear_fault_handler();
	return failures;
}

#endif

#undef MIRROR_CHECK

// ---------------------------------------------------------------------------
// The sampler (runtime/sampler.h): this thread sampled while it spins, on
// x86-64 in code of the test's own, where nearly every sample must then be;
// the report written, that code named in it. A development tool: with
// DRC_DEV_TOOLS only

#define SAMPLER_CHECK(x) do { if (!(x)) { out.print("  sampler: line %d: %s\n", __LINE__, #x); failures++; } } while (0)

#if !defined(DRC_DEV_TOOLS)

int test_sampler(Out&, const char*& what)
{
	what = "not built (DRC_DEV_TOOLS)";
	return 0;
}

#elif defined(_WIN32)

// the spinning code is x86-64's (the host's, not a backend's)
#if defined(_M_X64) || defined(__x86_64__)
#define SELFTEST_X64_SPIN
#endif

int test_sampler(Out& out, const char*& what)
{
	int failures = 0;
	u64 start = 0, size = 0;		// the spinning code
#if defined(SELFTEST_X64_SPIN)
	CodeCache cache(size_t(64) << 10);
	SAMPLER_CHECK(cache.ok());
	if (!cache.ok())
		return failures;
	static const u8 kSpin[] = { 0x48, 0xff, 0xc9, 0x75, 0xfb, 0xc3 };		// dec rcx; jnz (back); ret (Win64: rcx)
	u8* code = cache.cursor();
	memcpy(code, kSpin, sizeof(kSpin));
	cache.commit(sizeof(kSpin));
	void (*spin)(u64) = ptr_fn<void (*)(u64)>(code);
	start = u64(uintptr_t(code));
	size = sizeof(kSpin);
	what = "this thread, in code of its own; the report";
#else
	what = "this thread; the report";
#endif

	Sampler s;
	const bool started = s.start(100);
	SAMPLER_CHECK(started);
	if (!started)
		return failures;
	// (the samples are taken while this thread is stopped: no race on them.
	// About 50 ms; a few seconds at most, on a busy machine)
	for (int k = 0; k < 2000 && s.samples() < 500; k++) {
#if defined(SELFTEST_X64_SPIN)
		spin(u64(1) << 22);
#else
		volatile u32 x = 0;
		for (u32 i = 0; i < (1u << 20); i++)
			x = x + i;
#endif
	}
	s.stop();
	const size_t n = s.samples();
	SAMPLER_CHECK(n >= 100);
	if (size) {
		size_t in_spin = 0;
		for (size_t k = 0; k < n; k++)
			in_spin += s.rips()[k] - start < size ? 1 : 0;
		SAMPLER_CHECK(in_spin * 10 >= n * 8);
	}

	FILE* fp = tmpfile();
	if (!fp) {
		what = "this thread (no temporary file: the report not checked)";
		return failures;
	}
	std::vector<Sampler::Range> ranges;
	if (size) {		// (in reverse order: the report sorts them)
		Sampler::Range r;
		r.size = 0x100;
		r.name = "after the spin";
		r.start = start + 0x200;
		ranges.push_back(r);
		r.start = start + 0x100;
		ranges.push_back(r);
		r.start = start;
		r.size = size;
		r.name = "the spin";
		ranges.push_back(r);
	}
	s.report(fp, ranges);
	rewind(fp);
	std::string text;
	char line[512];
	while (fgets(line, sizeof(line), fp))
		text += line;
	fclose(fp);
	SAMPLER_CHECK(strtoul(text.c_str(), NULL, 10) == n && text.find(" samples, one per 100 us\n") != std::string::npos);
	SAMPLER_CHECK(!size || text.find("the spin, by offset:") != std::string::npos);
	return failures;
}

#else

// another host: nothing sampled
int test_sampler(Out& out, const char*& what)
{
	int failures = 0;
	what = "none on this host (Windows only)";
	Sampler s;
	SAMPLER_CHECK(!s.start(100) && s.samples() == 0);
	return failures;
}

#endif

#undef SAMPLER_CHECK

} // namespace

int selftest(DrcLogSink sink, unsigned seed, unsigned cases)
{
	Out out(sink);
	Rng rng(seed);
	Toy toy;
	Runners runners;
	int failures = runners.start_failures();
	if (failures && out.on())
		out.print("drc selftest: %d native backends did not start (no code cache)\n", failures);
	const char* mirror = "";
	failures += test_mirror(out, mirror);
	const char* sampler = "";
	failures += test_sampler(out, sampler);
	failures += test_decoders(out, rng, toy);
	failures += test_known_answers(out, toy, runners);
	u32 sum = 2166136261u;

	const size_t n_isa = sizeof(kIsa) / sizeof(kIsa[0]);
	std::vector<Pattern> patterns;
	for (size_t k = 0; k < n_isa; k++)
		patterns.push_back(parse_pattern(kIsa[k].pattern));

	Block blk, opt;
	u16 prog[24];
	for (unsigned c = 0; c < cases; c++) {
		// a program: entries of the table with their free bits random
		const int n = 1 + int(rng.next() % 24);
		for (int k = 0; k < n; k++) {
			const Pattern& p = patterns[rng.next() % n_isa];
			prog[k] = u16(p.fixed_bits | (rng.next() & ~p.fixed_mask & 0xffff));
		}
		ToyState start;
		for (int k = 0; k < 8; k++)
			start.r[k] = interesting(rng);
		start.sr = rng.next() & 1;
		start.pc = 0;
		for (int k = 0; k < 256; k++)
			start.mem[k] = u8(rng.next());

		g = start;
		reference(prog, n);
		const ToyState want = g;
		sum = checksum(sum, want);

		blk.clear();
		if (!toy.translate(blk, prog, n)) {
			if (out.on() && failures < 20)
				out.print("drc selftest: case %u not translated\n", c);
			failures++;
			continue;
		}
		opt = blk;
		optimize(opt, toy.env);

		// each runner, on the block as built and optimized
		for (int pass = 0; pass < 2 * runners.count(); pass++) {
			const int r = pass >> 1;
			if (!runners.active(r))
				continue;
			const Block& run = (pass & 1) ? opt : blk;
			g = start;
			const bool compiled = runners.run(r, run, toy.env);
			if (compiled && same_state(want, g))
				continue;
			if (out.on() && failures < 20) {
				out.print("drc selftest: case %u (seed %u) %s, program:", c, seed, compiled ? "differs" : "not compiled");
				for (int k = 0; k < n; k++)
					out.print(" %04x", prog[k]);
				out.print("\n");
				if (compiled)
					report_diff(out, runners.name(r), want, g);
				out.print("  (%s%s)\n", runners.name(r), (pass & 1) ? ", optimized" : "");
				out.text(dump(run, toy.env));
			}
			failures++;
		}
	}

	if (out.on()) {
		out.print("drc selftest: %u programs (seed %u) on", cases, seed);
		for (int r = 0; r < runners.count(); r++)
			if (runners.active(r))
				out.print("%s %s", r ? "," : "", runners.name(r));
		out.print("; %d failures, checksum %08x\n", failures, sum);
		runners.report(out);
		out.print("  mirror: %s\n  sampler: %s\n", mirror, sampler);
	}
	return failures;
}

} // namespace drc

#endif // DRC_DEV_TOOLS || DRC_SELFTEST
