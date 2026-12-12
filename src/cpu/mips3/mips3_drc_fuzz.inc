// The MIPS III recompiler against the cached interpreter, on random code (a
// fuzz test). Included by mips3.cpp before mips3_run. FBNEO_DRC_FUZZ turns it
// on: at the first mips3_run (a MIPS III driver, kinst say), the test takes the
// cpu over, runs its cases, reports on stderr and ends the process. The
// switches and the shared pieces: drc/runtime/fuzz_core.h.
//
// FBNEO_DRC_FUZZ=seed[,cases[,length[,branch%]]]   defaults 1,100000,4,15
// FBNEO_DRC_FUZZ_BUDGET=n   the cycles of a run (300)
// FBNEO_DRC_FUZZ_VR5500=1   the cpu as a VR5500 (MIPS IV and its own
//                           instructions), whatever the driver set up
//
// A case: a sequence of 1..length random instructions of one class each (by
// the primary opcode; SPECIAL's and REGIMM's functions mostly the known ones;
// the branches, likely ones too, and J/JAL kept inside the sequence), the
// registers 64-bit (sign-extended 32-bit values toward pointers into the test
// RAM through kseg0, the edges; some any 64 bits), HI, LO, the FPU registers
// and FCR31's rounding random; no branch in a delay slot (UNPREDICTABLE: the
// instruction after one is never one), a nop before the final `b .`; Status kernel mode, CU0 and CU1, FR random,
// BEV, EXL, ERL and IE clear (no interrupt); then "b ." with its delay slot,
// which the interpreter's idle detection skips to the run's end. It runs
// twice from the same state: by the cached interpreter (mips3_run, its blocks
// interpreted) and by the recompiler (the same blocks translated at their
// first run), and the two must leave the same Mips3State (registers, COP0,
// the FPU, the TLB, the cycle count), the run's leftover, RAM and accesses to
// the handlers.
//
// The memory, physical: the test ROM at 0 (the vectors at 0x000 and 0x180 are
// "b ."; each case in a slot of its own, run through kseg0), 64KB of RAM at
// 0x00100000, the logging handler for every other page.

#include "drc/runtime/fuzz_core.h"

namespace mips3_fuzz {

using namespace drc_fuzz;

static const UINT32 kRomSize = 0x100000;
static const UINT32 kRamPa = 0x00100000, kRamSize = 0x10000;
static const UINT32 kRamVa = 0x80100000;				// kseg0
static const UINT32 kSlotBase = 0x1000, kSlotSize = 0x40;	// 16 words
static const UINT32 kBranchSelf = 0x1000ffff;			// beq $0, $0, .
static INT32 kBudget = 300;

struct Side {
	Mips3State st;
	UINT32 dpend, dtarget;
	INT32 ran, left;
	Log log;
	UINT8 ram[kRamSize];
};

static UINT8* rom;
static UINT8* ram;
static UINT8* ram_base;			// the RAM as a case starts
static Side* side_a;			// the interpreter's
static Side* side_b;			// the recompiler's
static Mips3State base;			// COP0 and the TLB as the test set them

static UINT8  read8(UINT32 a)  { UINT8  v = (UINT8)hashed(a);  log_access(a, v, 1); return v; }
static UINT16 read16(UINT32 a) { UINT16 v = (UINT16)hashed(a); log_access(a, v, 2); return v; }
static UINT32 read32(UINT32 a) { UINT32 v = hashed(a);         log_access(a, v, 4); return v; }
static UINT64 read64(UINT32 a) { UINT64 v = ((UINT64)hashed(a + 4) << 32) | hashed(a); log_access(a, (UINT32)v, 8); return v; }
static void write8(UINT32 a, UINT8 d)   { log_access(a, d, 0x11); }
static void write16(UINT32 a, UINT16 d) { log_access(a, d, 0x12); }
static void write32(UINT32 a, UINT32 d) { log_access(a, d, 0x14); }
static void write64(UINT32 a, UINT64 d) { log_access(a, (UINT32)d, 0x18); log_access(a + 4, (UINT32)(d >> 32), 0x18); }

static void put32(UINT32 pa, UINT32 v) { *(UINT32*)(rom + (pa & (kRomSize - 1))) = v; }

static const UINT8 special_known[] = { 0, 2, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 17, 18, 19, 20, 22, 23, 24, 25, 26, 27,
	28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 54, 56, 58, 59, 60, 62, 63 };
static const UINT8 regimm_known[] = { 0, 1, 2, 3, 8, 9, 10, 11, 12, 14, 16, 17, 18, 19 };
static const UINT8 memops[] = { 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 52, 53, 55, 56, 57, 60, 61, 63, 26, 27 };

struct Class { const char* name; UINT32 weight; };

static Class classes[] = {
	{ "special known",   14 },
	{ "special any",      1 },
	{ "imm arith",        8 },	// 8-15, 24, 25
	{ "load/store",       9 },
	{ "cop1",             3 },	// arithmetic, moves (bc1: a branch)
	{ "cop1x",            1 },	// MIPS IV
	{ "cop0",             1 },	// mfc0/mtc0, dmfc0/dmtc0, the TLB ops, eret
	{ "random",           1 },
	{ "vr5500",           0 },	// its own instructions and variants (on a VR5500: 4)
	{ "branch",           0 },	// beq bne blez bgtz, their likely forms, REGIMM, bc1: by branch%
	{ "j/jal",            0 },
};
static const int kClasses = sizeof(classes) / sizeof(classes[0]);
static const int kBranch = kClasses - 2, kJ = kClasses - 1, kVr5500 = kClasses - 3;

static int pick(Rng& r)
{
	UINT32 total = 0;
	for (int k = 0; k < kClasses; k++) total += classes[k].weight;
	UINT32 x = r.below(total);
	for (int k = 0; k < kClasses; k++) {
		if (x < classes[k].weight) return k;
		x -= classes[k].weight;
	}
	return 0;
}

// the instruction i of n at vpc (the slot's start), toward a target t in 0..n
static UINT32 insn(Rng& r, int i, int n, UINT32 vpc, int branch_pct, int& cls, bool in_slot)
{
	if (in_slot) branch_pct = 0;
	const UINT32 t = r.below(n + 1);
	const UINT32 off = (UINT32)((INT32)t - i - 1) & 0xffff;		// from the delay slot
	const UINT32 rs = r.below(32), rt = r.below(32), rd = r.below(32), sa = r.below(32);
	if (r.chance(branch_pct)) {
		if (r.chance(15)) {
			cls = kJ;
			return ((r.chance(70) ? 2u : 3u) << 26) | (((vpc + t * 4) >> 2) & 0x3ffffff);
		}
		cls = kBranch;
		switch (r.below(4)) {
			case 0: { static const UINT32 o[] = { 4, 5, 6, 7, 20, 21, 22, 23 }; return (o[r.below(8)] << 26) | (rs << 21) | (rt << 16) | off; }
			case 1: return (1u << 26) | (rs << 21) | ((UINT32)regimm_known[r.below(4)] << 16) | off;		// bltz bgez bltzl bgezl
			case 2: return (1u << 26) | (rs << 21) | ((16u + r.below(4)) << 16) | off;					// the -al forms
			default: return (17u << 26) | (8u << 21) | (r.below(32) << 16) | off;							// bc1f/t(l), cc
		}
	}
	cls = pick(r);
	const char* c = classes[cls].name;
	const UINT32 imm = r.chance(30) ? (value(r, 0, 64) & 0xffff) : (r.next() & 0xffff);
	if (!strcmp(c, "special known"))  return (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | special_known[r.below(sizeof(special_known))];
	if (!strcmp(c, "special any"))    return r.next() & 0x03ffffff;
	if (!strcmp(c, "imm arith"))      { static const UINT32 o[] = { 8, 9, 10, 11, 12, 13, 14, 15, 24, 25 }; return (o[r.below(10)] << 26) | (rs << 21) | (rt << 16) | imm; }
	if (!strcmp(c, "load/store"))     return ((UINT32)memops[r.below(sizeof(memops))] << 26) | (rs << 21) | (rt << 16) | (r.chance(60) ? (imm & 0xfff8) : imm);
	if (!strcmp(c, "cop1")) {
		static const UINT32 fmts[] = { 0, 1, 2, 4, 5, 6, 16, 17, 20, 21 };		// mfc1 dmfc1 cfc1 mtc1 dmtc1 ctc1, S D W L
		const UINT32 fmt = fmts[r.below(10)];
		return (17u << 26) | (fmt << 21) | (r.next() & 0x1fffff);
	}
	if (!strcmp(c, "cop1x"))          return (19u << 26) | (r.next() & 0x03ffffff);
	if (!strcmp(c, "vr5500")) {
		switch (r.below(8)) {
			case 0: {	// SPECIAL2: madd maddu mul msub msubu, sometimes a reserved one
				static const UINT32 fn[] = { 0, 1, 2, 4, 5, 0, 1, 2, 4, 5, 3, 6 };
				return (28u << 26) | (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | fn[r.below(12)];
			}
			case 1: {	// ror, dror, dror32: srl, dsrl, dsrl32 with rs = 1
				static const UINT32 fn[] = { 0x02, 0x3a, 0x3e };
				return (1u << 21) | (rt << 16) | (rd << 11) | (sa << 6) | fn[r.below(3)];
			}
			case 2: {	// rorv, drorv: srlv, dsrlv with sa = 1
				static const UINT32 fn[] = { 0x06, 0x16 };
				return (rs << 21) | (rt << 16) | (rd << 11) | (1u << 6) | fn[r.below(2)];
			}
			case 3:		// mult, multu with sa != 0: negate, accumulate, rd from hi
				return (rs << 21) | (rt << 16) | (rd << 11) | ((1u + r.below(31)) << 6) | (0x18 + r.below(2));
			case 4:		// movci
				return (rs << 21) | (r.below(8) << 18) | (r.below(2) << 16) | (rd << 11) | 0x01;
			case 5: {	// movf/movt movz movn recip rsqrt .S .D
				static const UINT32 fn[] = { 0x11, 0x12, 0x13, 0x15, 0x16 };
				return (17u << 26) | ((16u + r.below(2)) << 21) | (rt << 16) | (rd << 11) | (sa << 6) | fn[r.below(5)];
			}
			case 6:		// c.cond.fmt with a condition code
				return (17u << 26) | ((16u + r.below(2)) << 21) | (rt << 16) | (rd << 11) | (r.below(8) << 8) | (0x30 + r.below(16));
			default:	// cache, data operations (create dirty, hit invalidate, writebacks, index ops)
				return (47u << 26) | (rs << 21) | ((((r.below(8)) << 2) | 1u) << 16) | (imm & 0xffe0);
		}
	}
	if (!strcmp(c, "cop0")) {
		switch (r.below(4)) {
			case 0: return (16u << 26) | ((r.chance(50) ? 0u : 1u) << 21) | (rt << 16) | (rd << 11);		// mfc0, dmfc0
			case 1: { static const UINT32 safe[] = { 4, 8, 14, 17, 18, 19, 20, 30, 2, 3, 5, 10, 0, 6, 12, 12, 13 };		// mtc0 to the ones a run may change
				return (16u << 26) | ((r.chance(50) ? 4u : 5u) << 21) | (rt << 16) | (safe[r.below(17)] << 11); }
			case 2: { static const UINT32 fn[] = { 1, 2, 6, 8 }; return (16u << 26) | (16u << 21) | fn[r.below(4)]; }	// tlbr tlbwi tlbwr tlbp
			default: return (16u << 26) | (16u << 21) | 24;		// eret
		}
	}
	return r.next();
}

// a jump or a branch by its encoding (the random classes may make one)
static bool is_jump(UINT32 op)
{
	const UINT32 p = op >> 26;
	if (p == 0) { const UINT32 f = op & 63; return f == 8 || f == 9; }
	if (p == 1) return ((op >> 16) & 0x1c) == 0 || ((op >> 16) & 0x1c) == 0x10;
	if (p == 17) return ((op >> 21) & 31) == 8;
	return (p >= 2 && p <= 7) || (p >= 20 && p <= 23);
}

struct Case {
	int len;
	UINT32 code[16];
	int cls[16];
	UINT64 r[32], hi, lo, fpr[32], epc;
	UINT32 fcr31, sr, llbit;
};

static UINT64 value64(Rng& r)
{
	if (r.chance(20)) return ((UINT64)r.next() << 32) | r.next();
	return (UINT64)(INT64)(INT32)value(r, kRamVa, kRamSize);
}

static void make_case(UINT64 seed, int maxlen, int branch_pct, UINT32 vpc, Case& c)
{
	Rng r(seed);
	c.len = 1 + r.below(maxlen);
	for (int i = 0; i < c.len; i++) {
		// (a branch in a delay slot is UNPREDICTABLE: the instruction after one is none)
		const bool slot = i > 0 && (c.cls[i - 1] == kBranch || c.cls[i - 1] == kJ || is_jump(c.code[i - 1]));
		for (int tries = 0; ; tries++) {
			c.code[i] = insn(r, i, c.len, vpc, branch_pct, c.cls[i], slot);
			if (!slot || !is_jump(c.code[i]) || tries > 20) break;
		}
	}
	for (int k = 0; k < 32; k++) c.r[k] = value64(r);
	c.r[0] = 0;
	c.hi = value64(r); c.lo = value64(r);
	for (int k = 0; k < 32; k++) c.fpr[k] = ((UINT64)r.next() << 32) | r.next();
	c.fcr31 = (r.next() & 0x01800003);
	c.sr = SR_CU0 | SR_CU1 | (r.chance(50) ? SR_FR : 0);
	c.epc = (UINT64)(INT64)(INT32)(vpc + c.len * 4 + 4);
	c.llbit = r.below(2);
}

static UINT32 slot_pa(UINT64 k) { return kSlotBase + (UINT32)(k % ((kRomSize - kSlotBase) / kSlotSize)) * kSlotSize; }

// the code into its slot (n instructions, a nop, then "b ." and its slot); the cached
// blocks over it go
static void place(const Case& c, int n, UINT32 pa)
{
	for (UINT32 k = 0; k < kSlotSize / 4; k++) put32(pa + k * 4, (k & 1) ? 0 : kBranchSelf);
	for (int k = 0; k < n; k++) put32(pa + k * 4, c.code[k]);
	put32(pa + n * 4, 0);				// the last instruction's delay slot, if a branch
	put32(pa + n * 4 + 4, kBranchSelf);
	put32(pa + n * 4 + 8, 0);
	mips3_invalidate(pa, pa + kSlotSize - 1);
}

// the RAM back as the case starts: the 256-byte chunks that changed (and the
// code cached from them)
static void restore_ram()
{
	for (UINT32 o = 0; o < kRamSize; o += 0x100) {
		if (!memcmp(ram + o, ram_base + o, 0x100)) continue;
		memcpy(ram + o, ram_base + o, 0x100);
		mips3_invalidate(kRamPa + o, kRamPa + o + 0xff);
	}
}

static void run_side(const Case& c, UINT32 pa, Side& s, INT32 drc)
{
	// the TLB or the ASID changed: the virtual pages again
	const bool tlb = memcmp(M.tlb, base.tlb, sizeof(M.tlb)) || M.cp0[CP0_EntryHi] != base.cp0[CP0_EntryHi];
	memcpy(&M, &base, sizeof(M));
	if (tlb) VtlbRebuild();
	nDLines = 0;		// the VR5500's data cache lines: none, on both sides
	restore_ram();
	for (int k = 0; k < 32; k++) { M.r[k] = c.r[k]; M.fpr[k] = c.fpr[k]; }
	M.hi = c.hi; M.lo = c.lo; M.fcr31 = c.fcr31; M.llbit = c.llbit;
	M.cp0[CP0_Status] = c.sr;
	M.cp0[CP0_EPC] = c.epc;
	M.pc = 0x80000000u | pa;
	M.delay_pending = 0;
	Mx.dpend = 0;
	nMips3ICount = 0;
	FORCE_EVENT();
	HostCacheFlush();
	s.log.clear();
	g_log = &s.log;
	g_side = drc;
	bBurnUseRecompiler = drc;
	s.ran = mips3_run(kBudget);
	g_log = NULL;
	memcpy(&s.st, &M, sizeof(M));
	s.dpend = Mx.dpend; s.dtarget = Mx.dtarget; s.left = nMips3ICount;
	memcpy(s.ram, ram, kRamSize);
}

// "" when the sides agree, else what differs first
static std::string difference(const Side& a, const Side& b)
{
	char buf[256];
	const Mips3State& x = a.st;
	const Mips3State& y = b.st;
	for (int k = 0; k < 32; k++)
		if (x.r[k] != y.r[k]) { sprintf(buf, "r%d: interpreter %016llx, recompiler %016llx", k, (unsigned long long)x.r[k], (unsigned long long)y.r[k]); return buf; }
#define MIPS3_FUZZ_FIELD(f) if (x.f != y.f) { sprintf(buf, #f ": interpreter %016llx, recompiler %016llx", (unsigned long long)x.f, (unsigned long long)y.f); return buf; }
	MIPS3_FUZZ_FIELD(pc) MIPS3_FUZZ_FIELD(hi) MIPS3_FUZZ_FIELD(lo) MIPS3_FUZZ_FIELD(total_cycles) MIPS3_FUZZ_FIELD(delay_pending)
	MIPS3_FUZZ_FIELD(delay_target) MIPS3_FUZZ_FIELD(llbit) MIPS3_FUZZ_FIELD(fcr31)
#undef MIPS3_FUZZ_FIELD
	for (int k = 0; k < 32; k++)
		if (x.fpr[k] != y.fpr[k]) { sprintf(buf, "f%d: interpreter %016llx, recompiler %016llx", k, (unsigned long long)x.fpr[k], (unsigned long long)y.fpr[k]); return buf; }
	for (int k = 0; k < 32; k++)
		if (x.cp0[k] != y.cp0[k]) { sprintf(buf, "cp0 %d: interpreter %016llx, recompiler %016llx", k, (unsigned long long)x.cp0[k], (unsigned long long)y.cp0[k]); return buf; }
	if (memcmp(&x, &y, sizeof(x))) {
		const UINT8* p = (const UINT8*)&x;
		const UINT8* q = (const UINT8*)&y;
		size_t o = 0;
		while (p[o] == q[o]) o++;
		sprintf(buf, "Mips3State at +%u", (unsigned)o);
		return buf;
	}
	if (a.ran != b.ran || a.left != b.left) { sprintf(buf, "mips3_run: interpreter %d (left %d), recompiler %d (left %d)", a.ran, a.left, b.ran, b.left); return buf; }
	if (a.dpend != b.dpend || a.dtarget != b.dtarget) { sprintf(buf, "pending slot: interpreter %u %08x, recompiler %u %08x", a.dpend, a.dtarget, b.dpend, b.dtarget); return buf; }
	std::string d = bytes_difference(a.ram, b.ram, kRamSize, kRamPa, "RAM");
	if (d.empty()) d = log_difference(a.log, b.log);
	return d;
}

static std::string run_case(const Case& c, int n, UINT32 pa)
{
	place(c, n, pa);
	run_side(c, pa, *side_a, 0);
	run_side(c, pa, *side_b, g_self ? 0 : 1);
	return difference(*side_a, *side_b);
}

static void print_case(const Case& c, int n, UINT64 k)
{
	fprintf(stderr, "  case %llu at %08x, %d instructions:", (unsigned long long)k, 0x80000000u | slot_pa(k), n);
	for (int i = 0; i < n; i++) fprintf(stderr, " %08x", c.code[i]);
	fprintf(stderr, "\n   ");
	for (int i = 0; i < n; i++) fprintf(stderr, " [%s]", classes[c.cls[i]].name);
	fprintf(stderr, "\n   ");
	for (int i = 0; i < 32; i++) fprintf(stderr, " r%d=%llx", i, (unsigned long long)c.r[i]);
	fprintf(stderr, "\n    hi=%llx lo=%llx sr=%08x fcr31=%08x\n", (unsigned long long)c.hi, (unsigned long long)c.lo, c.sr, c.fcr31);
}

static void print_side(const char* what, const Side& s)
{
	const Mips3State& x = s.st;
	fprintf(stderr, "  %s: ran %d, left %d, total %llu, %u accesses\n   ", what, s.ran, s.left, (unsigned long long)x.total_cycles, (unsigned)s.log.count);
	for (int i = 0; i < 32; i++) fprintf(stderr, " r%d=%llx", i, (unsigned long long)x.r[i]);
	fprintf(stderr, "\n    pc=%08x hi=%llx lo=%llx sr=%08x cause=%08x epc=%llx\n", x.pc, (unsigned long long)x.hi, (unsigned long long)x.lo,
		(UINT32)x.cp0[CP0_Status], (UINT32)x.cp0[CP0_Cause], (unsigned long long)x.cp0[CP0_EPC]);
	print_log(s.log, 24);
}

static int run(const Spec& s)
{
	if (const char* b = getenv("FBNEO_DRC_FUZZ_BUDGET")) kBudget = atoi(b);
	rom = alloc(s, 0, kRomSize + 64);
	ram = alloc(s, kRomSize + 0x10000, kRamSize + 64);
	if (getenv("FBNEO_DRC_FUZZ_VR5500")) {
		nMips3Type = MIPS3_TYPE_VR5500;
		Mips3FlushCache();
	}
	if (IS_VR5500) classes[kVr5500].weight = 4;
	fprintf(stderr, "mips3 fuzz: ROM at %p, RAM at %p, VR5500 %d\n", rom, ram, (int)IS_VR5500);
	if (!rom || !ram) return 2;
	ram_base = (UINT8*)malloc(kRamSize);
	side_a = new Side();
	side_b = new Side();
	nDrcHot = 1;			// every block translated at its first run
	bDrcStats = 1;			// (nDrcNative: the coverage)
	for (UINT32 a = 0; a < kRomSize; a += 8) { put32(a, kBranchSelf); put32(a + 4, 0); }
	for (INT32 h = 1; h < 2; h++) {
		Mips3SetReadByteHandler(h, read8); Mips3SetReadHalfHandler(h, read16);
		Mips3SetReadWordHandler(h, read32); Mips3SetReadDoubleHandler(h, read64);
		Mips3SetWriteByteHandler(h, write8); Mips3SetWriteHalfHandler(h, write16);
		Mips3SetWriteWordHandler(h, write32); Mips3SetWriteDoubleHandler(h, write64);
	}
	Mips3MapHandler(1, 0x00000000, MIPS3_PHYS_MASK, MAP_READ | MAP_WRITE | MAP_FETCH);
	Mips3MapMemory(rom, 0x00000000, kRomSize - 1, MAP_READ | MAP_FETCH);
	Mips3MapMemory(ram, kRamPa, kRamPa + kRamSize - 1, MAP_READ | MAP_WRITE | MAP_FETCH);
	M.cp0[CP0_Status] = SR_CU0 | SR_CU1;
	M.cp0[CP0_Cause] = 0;
	M.cp0[CP0_Compare] = 0xffffffff;
	memcpy(&base, &M, sizeof(M));
	VtlbRebuild();
	guard_crashes("mips3");

	static UINT64 runs[64], fails[64];
	memset(runs, 0, sizeof(runs));
	memset(fails, 0, sizeof(fails));
	UINT64 failed = 0, untested = 0;
	const clock_t t0 = clock();
	Case c;
	for (UINT64 k = s.first; k < s.last; k++) {
		const UINT64 cs = case_seed(s.seed, k);
		if (k % 256 == 0 || k == s.first) {
			Rng r(ram_seed(s.seed, k));
			// (no word of it a jump or a branch: code that jumps into the RAM must not
			// meet one in a delay slot, UNPREDICTABLE, where the interpreter and the
			// recompiler part when the first jump's target faults)
			for (UINT32 i = 0; i < kRamSize; i += 4) {
				UINT32 w = r.next();
				while (is_jump(w)) w = r.next();
				*(UINT32*)(ram_base + i) = w;
			}
		}
		g_salt = (UINT32)(cs >> 7);
		g_case = k;
		progress(k);
		const UINT32 pa = slot_pa(k);
		make_case(cs, s.length, s.pct, 0x80000000u | pa, c);
		if (s.only) print_case(c, c.len, k);
		const UINT64 blocks = nDrcNative;
		std::string d = run_case(c, c.len, pa);
		if (nDrcNative == blocks) untested++;
		for (int i = 0; i < c.len; i++) runs[c.cls[i]]++;
		if (s.only) {
			print_side("interpreter", *side_a);
			print_side("recompiler", *side_b);
			print_logs_apart(side_a->log, side_b->log);
			fprintf(stderr, "  %s\n", d.empty() ? "the same" : d.c_str());
		}
		if (d.empty()) continue;
		const std::string first_run = d;
		if (failed < (UINT64)s.max_print) {
			print_side("interpreter (the first run)", *side_a);
			print_side("recompiler (the first run)", *side_b);
			print_logs_apart(side_a->log, side_b->log);
		}
		int n = c.len;
		for (int m = 1; m < c.len; m++) {
			std::string e = run_case(c, m, pa);
			if (!e.empty()) { n = m; d = e; break; }
		}
		if (n == c.len) d = run_case(c, n, pa);
		failed++;
		fails[c.cls[n - 1]]++;
		if (failed <= (UINT64)s.max_print) {
			fprintf(stderr, "mips3 fuzz: DIFFERENT: %s%s%s\n", d.c_str(), d == first_run ? "" : "; the first run: ",
				d == first_run ? "" : first_run.c_str());
			print_case(c, n, k);
		}
	}
	const char* names[64] = {};
	for (int k = 0; k < kClasses; k++) names[k] = classes[k].name;
	report("mips3", s, seconds(t0), failed, untested, names, kClasses, runs, fails);
	return failed ? 1 : 0;
}

} // namespace mips3_fuzz

// mips3_run: the test, when FBNEO_DRC_FUZZ asks for it (once; it ends the process)
static void mips3_drc_fuzz_check()
{
	static INT32 checked = 0;
	if (checked) return;
	checked = 1;
	drc_fuzz::Spec s;
	if (!drc_fuzz::start(s, 15, 15, "mips3")) return;
	exit(mips3_fuzz::run(s));
}
