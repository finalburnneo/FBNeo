// The pieces the cores' fuzz tests share (a core's <cpu>_drc_fuzz.inc): a
// recompiler against its interpreter on random code. Each test takes its
// cpu over at the first run (FBNEO_DRC_FUZZ), gives it memory and handlers of
// its own, runs every case twice from the same state (the interpreter's run,
// the recompiler's), compares what they leave, reports on stderr and ends the
// process: exit code 0, 1 if a case differed, 3 on a crash.
//
// FBNEO_DRC_FUZZ=seed[,cases[,length[,pct]]]   pct: the test's own (thumb%...)
// FBNEO_DRC_FUZZ_CASE=k     only case k, both final states printed
// FBNEO_DRC_FUZZ_FROM=k     from case k on
// FBNEO_DRC_FUZZ_FAILS=n    the differing cases printed (default 10)
// FBNEO_DRC_FUZZ_AT=hex     the test's memory at that host address
// FBNEO_DRC_FUZZ_SELF=1     the interpreter against itself: the test's own check
//                           (a difference there is the harness's, or the core's)
// FBNEO_DRC_FUZZ_PROGRESS=n a line every n cases (a case that hangs)
// FBNEO_DRC_FUZZ_CPU=name   on a board with more than one cpu: the one tested
//
// Header only, C++03, in the emulator's types (the cores include it, after
// burnint.h); one test per translation unit. A development tool: the cores
// include it with DRC_DEV_TOOLS only (src/cpu/drc/README.md).
#ifndef DRC_FUZZ_CORE_H
#define DRC_FUZZ_CORE_H

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>		// _exit (Windows: stdlib.h)
#endif

#include "crash_report.h"

namespace drc_fuzz {

struct Rng {
	UINT64 s;
	explicit Rng(UINT64 seed) : s(seed) {}
	UINT32 next()
	{
		UINT64 z = (s += 0x9e3779b97f4a7c15ull);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
		return (UINT32)((z ^ (z >> 31)) >> 16);
	}
	UINT32 below(UINT32 n) { return next() % n; }
	bool chance(UINT32 pct) { return below(100) < pct; }
};

static inline UINT32 mix(UINT32 x)
{
	x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
	return x;
}

// the seed of case k, and of the RAM of its group of 256 (so that a case
// reruns alone with the memory it had)
static inline UINT64 case_seed(UINT64 seed, UINT64 k) { return seed * 0x9e3779b97f4a7c15ull ^ (k + 1) * 0xd1b54a32d192ed03ull; }
static inline UINT64 ram_seed(UINT64 seed, UINT64 k) { return case_seed(seed, k & ~255ull) ^ 0x5555; }

// a value for a register: toward pointers into the RAM, the edges, small numbers
static inline UINT32 value(Rng& r, UINT32 ram, UINT32 ram_size)
{
	static const UINT32 edges[] = { 0, 1, 2, 3, 4, 0x1f, 0x20, 0x21, 0xff, 0x100, 0x7fffffff, 0x80000000,
		0x80000001, 0xfffffffe, 0xffffffff, 0x0000ffff, 0xffff8000, 0x00008000, 0x7fff, 0x8000ffff };
	switch (r.below(10)) {
		case 0: case 1: case 2: case 3: {
			const UINT32 p = ram + ram_size / 2 + r.below(ram_size / 2) - ram_size / 4;
			return r.chance(70) ? (p & ~3u) : p;
		}
		case 4: return edges[r.below(sizeof(edges) / sizeof(edges[0]))];
		case 5: return r.below(64);
		default: return r.next();
	}
}

// --- the handlers' log ---

struct Access { UINT32 addr, data; UINT8 kind; };	// kind: the size, | 0x10 for a write

struct Log {
	std::vector<Access> v;
	size_t count;
	Log() : count(0) {}
	void clear() { v.clear(); count = 0; }
};

static const size_t kLogMax = 4096;
static Log* g_log = NULL;			// the run logging
static UINT32 g_salt = 0;			// per case: what the handlers read
static bool g_self = false;			// FBNEO_DRC_FUZZ_SELF

static inline void log_access(UINT32 a, UINT32 d, UINT8 kind)
{
	if (!g_log) return;
	if (g_log->v.size() < kLogMax) { Access x = { a, d, kind }; g_log->v.push_back(x); }
	g_log->count++;
}

// what a handler reads at a: a hash of it, the same in both runs
static inline UINT32 hashed(UINT32 a) { return mix(a * 0x9e3779b1u ^ g_salt); }

static inline std::string log_difference(const Log& a, const Log& b)
{
	char buf[256];
	const size_t m = a.v.size() < b.v.size() ? a.v.size() : b.v.size();
	for (size_t k = 0; k < m; k++) {
		const Access& x = a.v[k];
		const Access& y = b.v[k];
		if (x.addr != y.addr || x.data != y.data || x.kind != y.kind) {
			sprintf(buf, "access %u: interpreter %s%d %08x=%08x, recompiler %s%d %08x=%08x", (unsigned)k,
				(x.kind & 0x10) ? "w" : "r", x.kind & 15, x.addr, x.data, (y.kind & 0x10) ? "w" : "r", y.kind & 15, y.addr, y.data);
			return buf;
		}
	}
	if (a.count != b.count) {
		sprintf(buf, "accesses: interpreter %u, recompiler %u", (unsigned)a.count, (unsigned)b.count);
		return buf;
	}
	return "";
}

static inline std::string bytes_difference(const UINT8* a, const UINT8* b, size_t n, UINT32 base, const char* what)
{
	for (size_t k = 0; k < n; k++)
		if (a[k] != b[k]) {
			char buf[160];
			sprintf(buf, "%s at %08x: interpreter %02x, recompiler %02x", what, base + (UINT32)k, a[k], b[k]);
			return buf;
		}
	return "";
}

static inline void print_log(const Log& l, int most, size_t from = 0)
{
	for (size_t k = from; k < l.v.size() && k < from + (size_t)most; k++)
		fprintf(stderr, "    %4u %s%d %08x=%08x\n", (unsigned)k, (l.v[k].kind & 0x10) ? "w" : "r", l.v[k].kind & 15, l.v[k].addr, l.v[k].data);
}

// both logs around where they part (a case run alone)
static inline void print_logs_apart(const Log& a, const Log& b)
{
	size_t k = 0;
	while (k < a.v.size() && k < b.v.size() && a.v[k].addr == b.v[k].addr && a.v[k].data == b.v[k].data && a.v[k].kind == b.v[k].kind)
		k++;
	if (k == a.v.size() && k == b.v.size()) return;
	const size_t from = k > 6 ? k - 6 : 0;
	fprintf(stderr, "  the accesses part at %u; the interpreter's:\n", (unsigned)k);
	print_log(a, 12, from);
	fprintf(stderr, "  the recompiler's:\n");
	print_log(b, 12, from);
}

// --- the run ---

struct Spec {
	unsigned long long seed, cases;
	int length, pct;
	UINT64 first, last;
	bool only;
	int max_print;
	UINT64 at;			// FBNEO_DRC_FUZZ_AT, 0 if none
};

// the spec, or false when the test isn't wanted (FBNEO_DRC_FUZZ unset, or
// FBNEO_DRC_FUZZ_CPU names another cpu than the test's own, `cpu`). Also
// quiets stdout (the interpreters print there) and sets FBNEO_DRC_HOT=1 (for
// a runtime that reads it: every block translated at its first run)
static inline bool start(Spec& s, int default_pct, int max_length, const char* cpu)
{
	const char* spec = getenv("FBNEO_DRC_FUZZ");
	if (spec == NULL || !spec[0]) return false;
	const char* which = getenv("FBNEO_DRC_FUZZ_CPU");		// a board with more than one: which
	if (which && which[0] && strcmp(which, cpu) != 0) return false;
	s.seed = 1; s.cases = 100000; s.length = 4; s.pct = default_pct;
	sscanf(spec, "%llu,%llu,%d,%d", &s.seed, &s.cases, &s.length, &s.pct);
	if (s.length < 1) s.length = 1;
	if (s.length > max_length) s.length = max_length;
	s.first = 0; s.last = s.cases; s.only = false;
	if (const char* c = getenv("FBNEO_DRC_FUZZ_CASE")) { s.first = strtoull(c, NULL, 10); s.last = s.first + 1; s.only = true; }
	if (const char* f = getenv("FBNEO_DRC_FUZZ_FROM")) s.first = strtoull(f, NULL, 10);
	const char* fails = getenv("FBNEO_DRC_FUZZ_FAILS");
	s.max_print = fails ? atoi(fails) : 10;
	const char* at = getenv("FBNEO_DRC_FUZZ_AT");
	s.at = at ? strtoull(at, NULL, 16) : 0;
	g_self = getenv("FBNEO_DRC_FUZZ_SELF") != NULL;
#if defined(_WIN32)
	freopen("NUL", "w", stdout);
	_putenv("FBNEO_DRC_HOT=1");			// every block translated at its first run
#else
	freopen("/dev/null", "w", stdout);
	setenv("FBNEO_DRC_HOT", "1", 1);
#endif
	return true;
}

// a switch for the recompiler, before it starts (its runtime reads them then)
static inline void set_env(const char* name, const char* value)
{
#if defined(_WIN32)
	std::string kv = std::string(name) + "=" + value;
	_putenv(kv.c_str());
#else
	setenv(name, value, 1);
#endif
}

// memory for the test: at s.at (and after) when asked, else from the heap
static inline UINT8* alloc(const Spec& s, size_t offset, size_t size)
{
	if (s.at) return (UINT8*)DrcAllocAt(s.at + offset, size);
	return (UINT8*)calloc(1, size);
}

// FBNEO_DRC_FUZZ_PROGRESS=n: a line on stderr every n cases (a test that hangs)
static inline void progress(UINT64 k)
{
	static long every = -1;
	if (every < 0) {
		const char* p = getenv("FBNEO_DRC_FUZZ_PROGRESS");
		every = p ? atol(p) : 0;
	}
	if (every > 0 && k % (UINT64)every == 0) {
		fprintf(stderr, "fuzz: case %llu\n", (unsigned long long)k);
		fflush(stderr);
	}
}

// a crash: which case, which run
static volatile UINT64 g_case = 0;
static volatile int g_side = 0;			// 1: the recompiler's run
static const char* g_name = "";

static void crashed(int)
{
	fprintf(stderr, "%s fuzz: CRASH in case %llu (%s)\n", g_name, (unsigned long long)g_case, g_side ? "recompiler" : "interpreter");
	fflush(stderr);
	_exit(3);
}

// (in the crash report too: a crash in generated code may end the process
// before the signal's handler, the stack not unwinding through the code)
static void describe_case(uint64_t)		// a DrcCrashDescribe (the framework's type: a host address)
{
	fprintf(stderr, "%s fuzz: the crash is in case %llu (%s)\n", g_name, (unsigned long long)g_case, g_side ? "recompiler" : "interpreter");
	fflush(stderr);
}

static inline void guard_crashes(const char* name)
{
	g_name = name;
	signal(SIGSEGV, crashed);
	signal(SIGILL, crashed);
	DrcCrashReportInstall();
	DrcCrashReportAdd(describe_case);
}

// the summary and the counts by class (runs, and differing cases by the
// last instruction of their shortest prefix)
static inline void report(const char* name, const Spec& s, double secs, UINT64 failed, UINT64 untested,
	const char* const* classes, int n, const UINT64* runs, const UINT64* fails)
{
	const UINT64 total = s.last - s.first;
	fprintf(stderr, "%s fuzz: seed %llu, %llu cases (length 1-%d, %d%%) in %.1f s (%.0f a second): %llu different, %llu where no block ran\n",
		name, s.seed, (unsigned long long)total, s.length, s.pct, secs, secs > 0 ? total / secs : 0.0,
		(unsigned long long)failed, (unsigned long long)untested);
	fprintf(stderr, "%s fuzz: instructions by class (different: by the last of the shortest prefix):\n", name);
	for (int k = 0; k < n; k++)
		if (classes[k])
			fprintf(stderr, "  %-16s %10llu %6llu\n", classes[k], (unsigned long long)runs[k], (unsigned long long)fails[k]);
	fflush(stderr);
}

static inline double seconds(clock_t t0) { return double(clock() - t0) / CLOCKS_PER_SEC; }

} // namespace drc_fuzz

#endif
