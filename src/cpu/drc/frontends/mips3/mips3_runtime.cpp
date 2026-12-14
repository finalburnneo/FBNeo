// The MIPS III recompiler's runtime: the translations, the code cache, the
// chaining table, and the interface with the core (mips3_drc.h).
//
// The core owns the blocks and decides when one is translated; here a
// translation is kept by its code (the pc and the entries), so a block the
// interpreter drops and decodes again (a write next to its code, a state
// loaded, its block cache full) finds its native code again at once.

#include "mips3_jit.h"
#include "../../core/opt.h"
#include "../../backend/backend.h"
#include "../../runtime/code_cache.h"
#include "../../runtime/fast_memory.h"
#include "../../runtime/log.h"
#if defined(DRC_DEV_TOOLS)
#include "../../runtime/sampler.h"
#include "../../test/drc_selftest.h"
#endif

#include <algorithm>
#include <cstdio>		// snprintf (and with DRC_DEV_TOOLS, the dumps' files)
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace drc {
namespace mips3 {

struct Translation {
	u32 vpc, fall;
	u8 chain;
	std::vector<Mips3DrcEntry> entries;
	void* code;				// NULL: the backend refused it
	u32 bytes;				// of native code
	u32 insns;				// guest instructions
	u64 runs;				// FBNEO_DRC_PROFILE: times it ran
};

struct ByWork {
	bool operator()(const Translation* a, const Translation* b) const { return a->runs * a->insns > b->runs * b->insns; }
};

static bool same_entries(const std::vector<Mips3DrcEntry>& a, const Mips3DrcEntry* b, int count)
{
	if (int(a.size()) != count)
		return false;
	for (int k = 0; k < count; k++)
		if (a[k].op != b[k].op || a[k].pc != b[k].pc || a[k].kind != b[k].kind || a[k].delay != b[k].delay || a[k].cycles != b[k].cycles)
			return false;
	return true;
}

// address space for the code, touched as it fills
static const size_t kCodeSize = size_t(256) << 20;
static const size_t kCodeReserve = size_t(1) << 20;	// below this, start over

#if defined(DRC_DEV_TOOLS)
// the development tools' files (src/cpu/drc/README.md)
struct DevTools {
	DevTools() : dump(NULL), code_dump(NULL), sample_path(getenv("FBNEO_DRC_SAMPLE")) {}
	FILE* dump;				// FBNEO_DRC_DUMP: each block's IR
	FILE* code_dump;		// FBNEO_DRC_CODE_DUMP: each block's native code (pc, insns, address, size, bytes)
	const char* sample_path;	// FBNEO_DRC_SAMPLE: the sampler's report
	Sampler sampler;
};
#endif

struct Runtime {
	explicit Runtime(const Mips3DrcRefs& r)
		: refs(r), jit(r), code(kCodeSize), backend(create_native_backend(code)), native(false), chain_enabled(true), counting(getenv("FBNEO_DRC_PROFILE") != NULL),
		  compiled(0), refused(0), reused(0), flushes(0), guest_insns(0),
		  stress_flush(0), stress_count(0)
	{
		pending.at = 0;
		pending.pc = 0;
		// what the state is; where it goes in the generated code is the
		// backend's to choose (its options: create_native_backend())
		backend->roles.loops_with_calls = true;
		// blocks chain while total_cycles < the run's limit
		backend->roles.cycle_counter = r.total_cycles;
		backend->roles.cycle_limit = r.run_limit;
		// the GPRs, r[1]..r[31] (r[0] is never stored)
		backend->roles.state_lo = reinterpret_cast<u8*>(r.r + 1);
		backend->roles.state_hi = reinterpret_cast<u8*>(r.r + 32);
		chain_enabled = getenv("FBNEO_DRC_NO_LINK") == NULL;
		jit.set_direct_links(getenv("FBNEO_DRC_NO_DIRECT_LINK") == NULL);
		if (const char* n = getenv("FBNEO_DRC_STRESS_FLUSH"))
			stress_flush = u64(strtoul(n, NULL, 10));
		jit.env.jump.entries = reinterpret_cast<const JumpEntry*>(jumps);
		jit.env.jump.mask = MIPS3_DRC_JUMPS - 1;
		jit.env.jump.shift = 2;
		// a chained block may start while total_cycles < the run's limit
		guard.cycles = true;
		// fast memory: the 4GB of the virtual space in the mirror (when the
		// driver's RAM came from Mips3AllocRam(): else nothing would show)
		fast.start(*backend, u64(1) << 32);
		flush();
	}

	~Runtime()
	{
		fast.stop();
		clear_translations();
		delete backend;
	}

	void clear_translations()
	{
		for (std::multimap<u64, Translation*>::iterator it = translations.begin(); it != translations.end(); ++it)
			delete it->second;
		translations.clear();
	}

	void flush()
	{
		pending.at = 0;		// (init() forgets the links: their code goes)
		clear_translations();
		code.reset();
		native = code.ok() && backend->init();
		clear_jumps();
		flushes++;
	}

	void clear_jumps()
	{
		for (int k = 0; k < MIPS3_DRC_JUMPS; k++) {
			jumps[k].pc = ~0u;
			jumps[k].unused = 0;
			jumps[k].code = backend->exit_code();
		}
	}

	void* translate(u32 vpage, u32 start, const Mips3DrcEntry* entries, int count, u32 fall, bool chain, bool compile, int* full);

	Mips3DrcRefs refs;
	Mips3Jit jit;
	CodeCache code;
	Backend* backend;		// (never NULL: Mips3DrcInit() makes no runtime without one)
	Guard guard;
	bool native;
	bool chain_enabled;
	Mips3DrcJump jumps[MIPS3_DRC_JUMPS];
	// the exit asking to be linked to the next block run (at 0: none)
	LinkRequest pending;
	std::multimap<u64, Translation*> translations;
	bool counting;			// FBNEO_DRC_PROFILE: each block counts its runs
#if defined(DRC_DEV_TOOLS)
	DevTools tools;
#endif
	u64 compiled, refused, reused, flushes, guest_insns;
	// FBNEO_DRC_STRESS_FLUSH=n: every n translations, the code cache is full
	// (a test of the core's way out: every native pointer forgotten)
	u64 stress_flush, stress_count;
	FastMemory fast;		// (Roles::mirror)
};

static Runtime* g_rt = NULL;

static u64 key_of(u32 vpc, const Mips3DrcEntry* e, int count, u32 fall, bool chain)
{
	u64 h = (u64(vpc) << 8) ^ u64(count) ^ (u64(fall) << 40) ^ (u64(chain) << 58);
	h *= 0x9e3779b97f4a7c15ULL;
	for (int k = 0; k < count; k++) {
		h ^= e[k].op ^ (u64(e[k].kind) << 32) ^ (u64(e[k].delay) << 36);
		h *= 0xff51afd7ed558ccdULL;
		h ^= h >> 29;
	}
	return h;
}

void* Runtime::translate(u32 vpage, u32 start, const Mips3DrcEntry* entries, int count, u32 fall, bool chain, bool compile, int* full)
{
	*full = 0;
	chain = chain && chain_enabled;
	const u32 vpc = vpage + start;
	const u64 key = key_of(vpc, entries, count, fall, chain);
	typedef std::multimap<u64, Translation*>::iterator Iter;
	std::pair<Iter, Iter> range = translations.equal_range(key);
	for (Iter it = range.first; it != range.second; ++it) {
		const Translation& t = *it->second;
		if (t.vpc == vpc && t.fall == fall && t.chain == u8(chain) && same_entries(t.entries, entries, count)) {
			reused++;
			return t.code;
		}
	}
	if (!compile || !native)
		return NULL;
	if (code.free_bytes() < kCodeReserve || (stress_flush && ++stress_count % stress_flush == 0)) {
		*full = 1;
		return NULL;
	}

	Translation* t = new Translation();
	t->runs = 0;
	t->insns = 0;
	Block blk;
	void* entry = NULL;
	u32 bytes = 0;
	if (jit.translate(blk, vpage, start, entries, count, fall, chain)) {
		t->insns = blk.guest_insns;
		optimize(blk, jit.env);
#if defined(DRC_DEV_TOOLS)
		if (tools.dump)
			fprintf(tools.dump, "%s\n", drc::dump(blk, jit.env).c_str());
#endif
		const u8* before = code.cursor();
		entry = backend->compile(blk, jit.env, chain ? &guard : NULL, counting ? &t->runs : NULL);
		bytes = u32(code.cursor() - before);
		if (!entry && code.free_bytes() < kCodeReserve) {
			delete t;
			*full = 1;
			return NULL;
		}
		guest_insns += blk.guest_insns;
#if defined(DRC_DEV_TOOLS)
		if (entry && tools.code_dump) {
			const u32 hdr[2] = { vpc, blk.guest_insns };
			const u64 at = u64(reinterpret_cast<uintptr_t>(before));
			fwrite(hdr, 4, 2, tools.code_dump);
			fwrite(&at, 8, 1, tools.code_dump);
			fwrite(&bytes, 4, 1, tools.code_dump);
			fwrite(before, 1, bytes, tools.code_dump);
		}
#endif
	}
	if (entry)
		compiled++;
	else
		refused++;
	t->vpc = vpc;
	t->fall = fall;
	t->chain = u8(chain);
	t->entries.assign(entries, entries + count);
	t->code = entry;
	t->bytes = bytes;
	translations.insert(std::make_pair(key, t));
	return entry;
}

typedef std::pair<u64, std::string> Count;
struct MostFirst {
	bool operator()(const Count& a, const Count& b) const { return a.first > b.first; }
};

} // namespace mips3
} // namespace drc

// ---------------------------------------------------------------------------
// The interface with mips3.cpp

using drc::u64;
using drc::mips3::g_rt;
using drc::mips3::Runtime;

#if defined(DRC_DEV_TOOLS)
// FBNEO_DRC_SELFTEST=seed[,programs]: the framework's self-test
// (src/cpu/drc/test), its report in the log. Run before the runtime sets its
// fault handler: the test sets its own.
static void run_selftest(const char* spec)
{
	char* end = NULL;
	const unsigned seed = unsigned(strtoul(spec, &end, 0));
	unsigned programs = 100000;
	if (*end == ',')
		programs = unsigned(strtoul(end + 1, NULL, 0));
	const int failures = drc::selftest(drc::log_sink(), seed, programs);
	drc::log(failures ? DRC_LOG_ERROR : DRC_LOG_IMPORTANT, "mips3 drc: the framework's self-test: %d failures", failures);
}
#endif

int Mips3DrcInit(const Mips3DrcRefs* refs)
{
	delete g_rt;
	g_rt = NULL;
#if defined(DRC_DEV_TOOLS)
	if (const char* spec = getenv("FBNEO_DRC_SELFTEST"))
		run_selftest(spec);
#endif
	if (!drc::has_native_backend()) {
		drc::log(DRC_LOG_IMPORTANT, "mips3 drc: no recompiler for this host: the interpreter runs");
		return 0;
	}
	g_rt = new Runtime(*refs);
#if defined(DRC_DEV_TOOLS)
	if (const char* path = getenv("FBNEO_DRC_DUMP"))
		g_rt->tools.dump = fopen(path, "w");
	if (const char* path = getenv("FBNEO_DRC_CODE_DUMP"))
		g_rt->tools.code_dump = fopen(path, "wb");
	if (g_rt->tools.sample_path && !g_rt->tools.sampler.start(200))
		drc::log(DRC_LOG_IMPORTANT, "mips3 drc: sampling isn't available here");
#endif
	return 1;
}

#if defined(DRC_DEV_TOOLS)
// FBNEO_DRC_SAMPLE=file: the sampler's report, the blocks named
static void write_samples(Runtime& rt)
{
	rt.tools.sampler.stop();
	// FBNEO_DRC_SAMPLE_RIPS=file: the samples as they are (u64 each), with FBNEO_DRC_CODE_DUMP
	if (const char* rp = getenv("FBNEO_DRC_SAMPLE_RIPS")) {
		FILE* rf = fopen(rp, "wb");
		if (rf) {
			if (!rt.tools.sampler.rips().empty())
				fwrite(&rt.tools.sampler.rips()[0], 8, rt.tools.sampler.rips().size(), rf);
			fclose(rf);
		}
	}
	FILE* fp = fopen(rt.tools.sample_path, "w");
	if (!fp)
		return;
	std::vector<drc::Sampler::Range> ranges;
	char rname[64];
	typedef std::multimap<u64, drc::mips3::Translation*>::const_iterator Iter;
	for (Iter it = rt.translations.begin(); it != rt.translations.end(); ++it) {
		const drc::mips3::Translation& t = *it->second;
		if (!t.code)
			continue;
		snprintf(rname, sizeof(rname), "block %08x (%u entries%s)", t.vpc, unsigned(t.entries.size()), t.chain ? "" : ", idle");
		drc::Sampler::Range r;
		r.start = u64(reinterpret_cast<uintptr_t>(t.code));
		r.size = t.bytes;
		r.name = rname;
		ranges.push_back(r);
	}
	if (rt.code.ok() && rt.code.cursor() > rt.code.base()) {
		drc::Sampler::Range r;
		r.start = u64(reinterpret_cast<uintptr_t>(rt.code.base()));
		r.size = 64;
		r.name = "generated: the entry/exit thunk";
		ranges.push_back(r);
	}
	rt.tools.sampler.report(fp, ranges);
	fclose(fp);
}
#endif

void Mips3DrcExit()
{
	if (!g_rt)
		return;
	Runtime& rt = *g_rt;
	drc::log(DRC_LOG_NORMAL, "mips3 drc: %s backend %s: %llu blocks compiled (%.1f instructions each), %llu refused, %llu found again; %llu flushes, %llu spills, %llu blocks looping inside, %llu exits linked; code cache %s the image",
		rt.backend->name(), rt.native ? "on" : "off", (unsigned long long)rt.compiled, rt.compiled ? double(rt.guest_insns) / double(rt.compiled) : 0.0,
		(unsigned long long)rt.refused, (unsigned long long)rt.reused, (unsigned long long)(rt.flushes - 1),
		(unsigned long long)rt.backend->stats.spills, (unsigned long long)rt.backend->stats.self_loops, (unsigned long long)rt.backend->stats.links, rt.code.near_image() ? "near" : "far from");
	{
		u64 hot = 0;
		for (std::multimap<u64, drc::mips3::Translation*>::const_iterator it = rt.translations.begin(); it != rt.translations.end(); ++it)
			hot += it->second->bytes;
		drc::log(DRC_LOG_NORMAL, "mips3 drc: native code %llu KB (%.1f bytes a guest instruction), %llu KB more out of the way (the slow paths)",
			(unsigned long long)(hot >> 10), rt.guest_insns ? double(hot) / double(rt.guest_insns) : 0.0, (unsigned long long)(rt.backend->stats.cold_bytes >> 10));
	}
	if (rt.fast.on())
		drc::log(DRC_LOG_NORMAL, "mips3 drc: fast memory: %llu faults (%llu accesses sent to their slow path for good); %llu pages shown, %llu taken back, %llu made read-only or writable",
			(unsigned long long)rt.fast.faults, (unsigned long long)rt.fast.patched, (unsigned long long)rt.fast.mirror().maps,
			(unsigned long long)rt.fast.mirror().unmaps, (unsigned long long)rt.fast.mirror().protects);

	// the instructions left to the interpreter's handlers, most run first
	std::vector<drc::mips3::Count> top;
	char name[32];
	for (int k = 0; k < 64; k++) {
		if (k == 0 || k == 0x11 || k == 0x10)
			continue;
		if (drc::mips3::g_interpreted[k]) {
			snprintf(name, sizeof(name), "op %02x", k);
			top.push_back(drc::mips3::Count(drc::mips3::g_interpreted[k], name));
		}
	}
	for (int k = 0; k < 64; k++)
		if (drc::mips3::g_interpreted_special[k]) {
			snprintf(name, sizeof(name), "special %02x", k);
			top.push_back(drc::mips3::Count(drc::mips3::g_interpreted_special[k], name));
		}
	for (int k = 0; k < 64; k++)
		if (drc::mips3::g_interpreted_cop0[k]) {
			snprintf(name, sizeof(name), k >= 32 ? "mfc0 r%d" : "cop0 rs %02x", k & 31);
			top.push_back(drc::mips3::Count(drc::mips3::g_interpreted_cop0[k], name));
		}
	for (int k = 0; k < 32; k++)
		if (drc::mips3::g_interpreted_cop1[k]) {
			snprintf(name, sizeof(name), "cop1 fmt %02x", k);
			top.push_back(drc::mips3::Count(drc::mips3::g_interpreted_cop1[k], name));
		}
	std::sort(top.begin(), top.end(), drc::mips3::MostFirst());
	u64 total = 0;
	for (size_t k = 0; k < top.size(); k++)
		total += top[k].first;
	std::string ops;
	for (size_t k = 0; k < top.size() && k < 12; k++) {
		char item[64];
		snprintf(item, sizeof(item), " %s %llu%s", top[k].second.c_str(), (unsigned long long)top[k].first, k + 1 < top.size() && k < 11 ? "," : "");
		ops += item;
	}
	drc::log(DRC_LOG_NORMAL, "mips3 drc: %llu instructions run by the interpreter's handlers:%s", (unsigned long long)total, ops.c_str());
	memset(drc::mips3::g_interpreted, 0, sizeof(drc::mips3::g_interpreted));
	memset(drc::mips3::g_interpreted_special, 0, sizeof(drc::mips3::g_interpreted_special));
	memset(drc::mips3::g_interpreted_cop1, 0, sizeof(drc::mips3::g_interpreted_cop1));
	memset(drc::mips3::g_interpreted_cop0, 0, sizeof(drc::mips3::g_interpreted_cop0));

	if (rt.counting) {
		std::vector<drc::mips3::Translation*> all;
		u64 insns = 0, runs = 0;
		for (std::multimap<u64, drc::mips3::Translation*>::const_iterator it = rt.translations.begin(); it != rt.translations.end(); ++it) {
			all.push_back(it->second);
			insns += it->second->runs * it->second->insns;
			runs += it->second->runs;
		}
		std::sort(all.begin(), all.end(), drc::mips3::ByWork());
		drc::log(DRC_LOG_NORMAL, "mips3 drc: native code ran %llu blocks, %llu instructions; the most:", (unsigned long long)runs, (unsigned long long)insns);
		for (size_t k = 0; k < all.size() && k < 25; k++)
			drc::log(DRC_LOG_NORMAL, "mips3 drc:   %08x %3u insns %10llu runs %5.2f%%%s", all[k]->vpc, all[k]->insns, (unsigned long long)all[k]->runs,
				insns ? 100.0 * double(all[k]->runs * all[k]->insns) / double(insns) : 0.0, all[k]->chain ? "" : " (idle)");
	}
#if defined(DRC_DEV_TOOLS)
	if (rt.tools.sample_path)
		write_samples(rt);
	if (rt.tools.dump)
		fclose(rt.tools.dump);
	if (rt.tools.code_dump)
		fclose(rt.tools.code_dump);
#endif
	delete g_rt;
	g_rt = NULL;
}

Mips3DrcJump* Mips3DrcJumps()
{
	return g_rt->jumps;
}

void* Mips3DrcLeave()
{
	return g_rt->backend->exit_code();
}

void* Mips3DrcTranslate(uint32_t vpage, uint32_t start, const Mips3DrcEntry* entries, int count, uint32_t fall, int chain, int compile, int* full)
{
	return g_rt->translate(vpage, start, entries, count, fall, chain != 0, compile != 0, full);
}

void Mips3DrcFlush()
{
	g_rt->flush();
}

void Mips3DrcRun(void* code)
{
	Runtime& rt = *g_rt;
	rt.backend->run(code);
	rt.backend->take_request(rt.pending);		// (none: the last one stays)
}

void Mips3DrcLink(uint32_t pc, void* code)
{
	Runtime& rt = *g_rt;
	if (!rt.pending.at)
		return;
	if (rt.pending.pc == pc)
		rt.backend->link(rt.pending.at, code);
	rt.pending.at = 0;
}

void Mips3DrcUnlinkAll()
{
	Runtime& rt = *g_rt;
	rt.backend->unlink_all();
	rt.pending.at = 0;
}

uint8_t* Mips3DrcSharedAlloc(size_t bytes)
{
	return drc::shared_alloc(bytes);
}

int Mips3DrcSharedFree(uint8_t* p)
{
	return drc::shared_free(p) ? 1 : 0;
}

int Mips3DrcMirrorOn()
{
	return g_rt && g_rt->fast.on() ? 1 : 0;
}

int Mips3DrcMirrorMap(uint32_t vpn, const uint8_t* host, uint32_t pages, int writable)
{
	if (!Mips3DrcMirrorOn())
		return 0;
	return g_rt->fast.mirror().map(u64(vpn) << 12, host, u64(pages) << 12, writable != 0) ? 1 : 0;
}

void Mips3DrcMirrorUnmap(uint32_t vpn)
{
	if (Mips3DrcMirrorOn())
		g_rt->fast.mirror().unmap(u64(vpn) << 12);
}

void Mips3DrcMirrorProtect(uint32_t vpn, int writable)
{
	if (Mips3DrcMirrorOn())
		g_rt->fast.mirror().protect(u64(vpn) << 12, writable != 0);
}
