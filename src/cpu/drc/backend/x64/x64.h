// The x86-64 backend: compiles a block's IR into host code.
//
// All the blocks share one frame, set up by an entry thunk: run(entry)
// saves the callee-saved registers, reserves the spill area and jumps to the
// block; a block leaves through the thunk's exit, or jumps straight into the
// next block once a linkable exit has been linked to it, or when an indirect
// exit finds the pc in the jump table.
//
// Only backend.cpp includes this: the runtimes see drc::Backend.
#pragma once

#include "../backend.h"

#include <utility>
#include <vector>

// x86-64 hosts only; elsewhere there is no x64::Backend (create_native_backend: NULL)
#if !defined(DRC_X64) && (defined(_M_X64) || defined(__x86_64__))
#define DRC_X64
#endif

#if defined(DRC_X64)

namespace drc {
namespace x64 {

// What the code generator works from: the roles and options, put the
// x86-64 way (Backend::settings())
struct Settings {
	bool scratch_pool;		// R8, R9 hold values in blocks without calls
	bool slot_cache;			// guest slots in host registers, in loops
	bool slot_cache_all;	// ... in every block without calls
	bool const_pages;		// constant addresses resolved at translation (fast blocks)
	bool loops_with_calls;	// Roles::loops_with_calls
	// R15 holds it in every block (set by the entry thunk, out of the pool):
	// Roles::memory_base
	u8* pinned_base;
	bool cold_paths;		// the memory accesses' slow paths in the cold code
	// Roles::mirror: an access through a page cache tests the alignment and is
	// [R15 + address]; a fault goes to its slow path. Needs cold_paths
	bool mirror;
	// an address base + k (k 16-bit, the add used by the mirror's accesses
	// only): [R15 + base + k], the add not made. The mirror has 64KB guards:
	// base + k outside 4GB (the 32-bit wrap) faults into the slow path, which
	// makes the add
	bool mirror_offsets;
	// The cycle count in a register: R14 holds *cycle_limit - *cycle_counter
	// (signed) in every block, the counter in memory only right for C code (it
	// is written before each call and at the exit to the dispatcher; R14 is
	// read again after each call, which may change either). The guard of a
	// chainable block (Guard::counter64, limit64 the same) is then R14 > 0;
	// counter += k is R14 -= k; limit <= counter + k is R14 <= k. Out of the pool
	bool cycle_reg;
	const u64* cycle_counter;
	const u64* cycle_limit;
	// R13 holds it in every block (as Dolphin's and PPSSPP's context
	// register): a slot within -128..127 bytes of it is [R13 + disp8] (3-4
	// bytes less than RIP-relative). Roles::state_lo, or state_lo + 128 when
	// the state is longer than 128 bytes (its first 256 then in reach). Out
	// of the pool, with R14, R15
	u8* context_base;
};

class Backend : public drc::Backend {
public:
	explicit Backend(CodeCache& cache) : cache_(cache), leave_(0) {}

	const char* name() const { return "x64"; }
	bool init();
	void* compile(const Block& block, const Env& env, const Guard* guard, u64* counter = NULL);
	void* exit_code() const { return reinterpret_cast<void*>(uintptr_t(leave_)); }
	// (at: a linkable exit's rel32)
	void link(u64 at, void* target);
	void unlink_all();
	u64 mirror_guard() const { return options.cold_paths ? 0x10000 : 0; }
	FaultSite* fault_site(u64 rip);
	void patch_site(const FaultSite& s);

private:
	Settings settings() const;

	CodeCache& cache_;
	u64 leave_;		// the thunk's exit
	// the mirror's accesses, by address (the code cache fills upwards; init() empties it)
	std::vector<FaultSite> sites_;
	// the rel32s link() wrote, and what they held before (their request)
	std::vector<std::pair<u64, i32> > linked_;
};

} // namespace x64
} // namespace drc

#endif
