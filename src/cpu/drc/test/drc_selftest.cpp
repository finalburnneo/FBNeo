#include "drc_selftest.h"
#include "../dsl/dsl.h"
#include "../dsl/decoder.h"
#include "../core/eval.h"
#include "../core/opt.h"
#include "../backend/irinterp/irinterp.h"
#include "../backend/backend.h"
#include "../runtime/code_cache.h"

#include <string.h>
#include <string>
#include <vector>

namespace drc {

namespace {

using namespace dsl;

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
	void report(FILE* out) const
	{
		for (int k = 0; k < kNatives; k++) {
			if (!native_[k]->backend)
				continue;
			const BackendStats& b = native_[k]->backend->stats;
			// (%u: the counts of a test fit; older msvcrt has no %llu)
			fprintf(out, "  %s: %u blocks, %u spills, %u slots in registers, %u bytes of cold code\n", native_[k]->name.c_str(),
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

int test_known_answers(FILE* out, Toy& toy, Runners& runners)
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
				if (out)
					fprintf(out, "  known answer %d (%s%s): r%d %08x T %u, want %08x T %u\n", int(k),
						pass < 0 ? "reference" : runners.name(r), pass > 0 && (pass & 1) ? ", optimized" : "",
						ka.reg < 0 ? 0 : ka.reg, ka.reg < 0 ? 0 : g.r[ka.reg], g.sr & 1, ka.want, ka.want_t);
				failures++;
			}
		}
	}
	return failures;
}

void report_diff(FILE* out, const char* what, const ToyState& want, const ToyState& got)
{
	fprintf(out, "  %s:", what);
	for (int k = 0; k < 8; k++)
		if (want.r[k] != got.r[k])
			fprintf(out, " r%d %08x (want %08x)", k, got.r[k], want.r[k]);
	if (want.sr != got.sr)
		fprintf(out, " sr %08x (want %08x)", got.sr, want.sr);
	if (want.pc != got.pc)
		fprintf(out, " pc %08x (want %08x)", got.pc, want.pc);
	for (int k = 0; k < 256; k++)
		if (want.mem[k] != got.mem[k])
			fprintf(out, " [%02x] %02x (want %02x)", k, got.mem[k], want.mem[k]);
	fprintf(out, "\n");
}

// the decoders against a linear search of their tables; the table checks
int test_decoders(FILE* out, Rng& rng, Toy& toy)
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
			if (out && failures < 10)
				fprintf(out, "  decoder16: %04x gives entry %d, want %d\n", op, got, want);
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
				if (out && failures < 10)
					fprintf(out, "  decoder16: %04x fields d %d s %d t %d i %d\n", op, toy.d, toy.s, toy.t, toy.i);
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
			if (out && failures < 10)
				fprintf(out, "  decoder32: %08x gives entry %d, want %d\n", op, got, want);
			failures++;
		} else if (got == 2 || got == 3) {
			dec32.bind_fields(toy, got, op, kFields);
			if (toy.s != int((op >> 21) & 31) || toy.t != int((op >> 16) & 31) || toy.i != int(op & 0xffff)) {
				if (out && failures < 10)
					fprintf(out, "  decoder32: %08x fields s %d t %d i %d\n", op, toy.s, toy.t, toy.i);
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
		if (out)
			fprintf(out, "  check_isa: wrong verdict on a table\n");
		failures++;
	}
	return failures;
}

} // namespace

int selftest(FILE* out, unsigned seed, unsigned cases)
{
	Rng rng(seed);
	Toy toy;
	Runners runners;
	int failures = runners.start_failures();
	if (failures && out)
		fprintf(out, "drc selftest: %d native backends did not start (no code cache)\n", failures);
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
			if (out && failures < 20)
				fprintf(out, "drc selftest: case %u not translated\n", c);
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
			if (out && failures < 20) {
				fprintf(out, "drc selftest: case %u (seed %u) %s, program:", c, seed, compiled ? "differs" : "not compiled");
				for (int k = 0; k < n; k++)
					fprintf(out, " %04x", prog[k]);
				fprintf(out, "\n");
				if (compiled)
					report_diff(out, runners.name(r), want, g);
				fprintf(out, "  (%s%s)\n%s", runners.name(r), (pass & 1) ? ", optimized" : "", dump(run, toy.env).c_str());
			}
			failures++;
		}
	}

	if (out) {
		fprintf(out, "drc selftest: %u programs (seed %u) on", cases, seed);
		for (int r = 0; r < runners.count(); r++)
			if (runners.active(r))
				fprintf(out, "%s %s", r ? "," : "", runners.name(r));
		fprintf(out, "; %d failures, checksum %08x\n", failures, sum);
		runners.report(out);
	}
	return failures;
}

} // namespace drc
