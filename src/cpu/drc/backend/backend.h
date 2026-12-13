// What a runtime sees of the native code generator, whatever the host.
//
// A runtime (frontends/*/..._runtime.cpp) compiles blocks, runs them, links
// their exits and answers the mirror's faults through drc::Backend only; the
// host's backend (backend/x64 on x86-64) implements it, and
// create_native_backend() gives the one this host has. A host without one
// gets NULL: the core's interpreter runs, and nothing is set up for nothing.
//
// The calls through it are the cold ones (a translation, a link, a fault);
// running native code is a call through a pointer, as it always was.
#pragma once

#include "../core/ir.h"
#include "../runtime/code_cache.h"

#include <vector>

namespace drc {

// What a chainable block checks at its entry: it may start while
// *limit - *counter > max, and then writes max to *max_out. Or, with
// counter64: while *counter64 < *limit64 (unsigned), nothing written. Or,
// with cycles: while *Roles::cycle_counter < *Roles::cycle_limit (the same,
// on the pair the backend knows: it may keep it in a register).
struct Guard {
	const i32* limit;
	const i32* counter;
	i32* max_out;
	i32 max;
	const u64* limit64;
	const u64* counter64;
	bool cycles;

	Guard() : limit(NULL), counter(NULL), max_out(NULL), max(0), limit64(NULL), counter64(NULL), cycles(false) {}
};
// Left by a linkable exit that isn't linked yet (Backend::take_request):
// where its jump is, for Backend::link() (the backend's business: a runtime
// only hands it back), and the guest pc it leads to.
struct LinkRequest {
	u64 at;
	u32 pc;
};

// What the guest's state is, as the runtime declares it before init() (the
// entry code may load what it names). Where each lives in the generated
// code is the backend's choice: x86-64's registers are in x64.h (Settings).
struct Roles {
	// The cycle count and the run's limit (a Guard with cycles: counter <
	// limit). A backend may keep limit - counter in a register across blocks,
	// for the slots bound to them (found by address) and the guards
	const u64* cycle_counter;
	const u64* cycle_limit;
	// the guest state used the most, [state_lo, state_hi): a backend may keep
	// a register near it, to reach it with short displacements
	u8* state_lo;
	u8* state_hi;
	// a base kept in a register in every block: the mirror's (with mirror), or
	// a space's linear_host, its region then reached without a 64-bit constant
	u8* memory_base;
	// Fast memory (runtime/mirror.h): the guest's address space at
	// memory_base + address, with Backend::mirror_guard() bytes of guard on
	// each side. A cached access (PageTables::read_cache) then tests the
	// alignment and goes straight there; a page the mirror doesn't show
	// faults, and the fault handler sends the code to the access's slow path
	// (fault_site)
	bool mirror;
	// a guarded block's linkable exit to its own start loops inside it even
	// when the block calls C code (the guard is tested again each time)
	bool loops_with_calls;

	Roles() : cycle_counter(NULL), cycle_limit(NULL), state_lo(NULL), state_hi(NULL), memory_base(NULL), mirror(false), loops_with_calls(false) {}
};

// How the code generator may work, whatever the roles: all on by default but
// slot_cache_all. create_native_backend() turns off what the FBNEO_DRC_NO_*
// switches name (for measuring and for chasing bugs); a runtime leaves them
// alone, and a backend ignores what it has no use for.
struct Options {
	bool scratch_pool;		// more registers for values in blocks without calls (FBNEO_DRC_NO_SCRATCH_POOL)
	bool slot_cache;			// guest slots in host registers, in loops (FBNEO_DRC_NO_SLOT_CACHE)
	bool slot_cache_all;	// ... in every block without calls
	bool const_pages;		// constant addresses resolved at translation (fast blocks)
	bool cold_paths;		// the memory accesses' slow paths out of the way (FBNEO_DRC_NO_COLD)
	bool fold_offsets;		// the mirror: base + k in the access, the add not made (FBNEO_DRC_NO_FOLD_OFFSET)
	bool cycle_reg;			// the cycle count in a register (FBNEO_DRC_NO_CYCLE_REG)
	bool context_reg;		// a register near the state (FBNEO_DRC_NO_CTX_REG)

	Options() : scratch_pool(true), slot_cache(true), slot_cache_all(false), const_pages(true), cold_paths(true), fold_offsets(true),
	            cycle_reg(true), context_reg(true) {}
	void read_env();		// the FBNEO_DRC_NO_* switches
};
// An access to the mirror: where it is (the instruction that may fault), and
// where its slow path starts (in the cold code: where a fault goes on). patch:
// where a jump to walk may be written over the access (patch_site), walk: the
// same access through the page cache, then the slow path (an access that
// keeps faulting on a page the mirror can't show)
struct FaultSite {
	u64 at;
	u64 slow;
	u64 patch;
	u64 walk;
	u32 page, faults;		// (the fault handler's: the last page, its faults in a row)
};

struct BackendStats {
	u64 compiled, rejected, spills, links, cached_slots, self_loops, cold_bytes;

	BackendStats() : compiled(0), rejected(0), spills(0), links(0), cached_slots(0), self_loops(0), cold_bytes(0) {}
};

class Backend {
public:
	virtual ~Backend() {}

	// "x64", say: for the reports
	virtual const char* name() const = 0;

	// (re)creates the entry and exit code: after every reset of the cache.
	// Set roles and options before
	virtual bool init() = 0;

	// the block's entry, or NULL when it uses something not supported yet or
	// the cache is full. counter: if given, the block adds 1 to it each time it
	// runs (past the guard)
	virtual void* compile(const Block& block, const Env& env, const Guard* guard, u64* counter = NULL) = 0;

	// runs native code from an entry until it goes back to the dispatcher
	void run(void* entry) { enter_(entry); }

	// code going back to the dispatcher: for the empty jump table entries
	virtual void* exit_code() const = 0;

	// The last run's exit asking to be linked, if it left by one (cleared:
	// false the next time, until another one does)
	bool take_request(LinkRequest& out)
	{
		if (!request_.at)
			return false;
		out = request_;
		request_.at = 0;
		return true;
	}
	// Sends an exit to a block's entry from now on: at is a LinkRequest's (or a
	// guard_fails entry). The backend keeps what was there for unlink_all(),
	// and does what the host needs for code written over (the instruction
	// cache, a write window)
	virtual void link(u64 at, void* target) = 0;
	// Undoes every link() since init(), the last first: those exits ask to be
	// linked again (the blocks they went to may be gone)
	virtual void unlink_all() = 0;

	// The guard a mirror needs on each side for this backend's accesses, as
	// its options stand (0: it can't use one)
	virtual u64 mirror_guard() const = 0;
	// Roles::mirror: the access at the faulting pc, if it is one (NULL: not ours)
	virtual FaultSite* fault_site(u64 pc) = 0;
	// sends the access through the page cache from now on (FaultSite::walk)
	virtual void patch_site(const FaultSite& s) = 0;

	Roles roles;
	Options options;
	BackendStats stats;
	// the last guarded block compiled: where its guard's failing jumps are
	// (they go back to the dispatcher until link() sends them elsewhere: a
	// variant of the block that needs no guard, say)
	std::vector<u64> guard_fails;

protected:
	Backend() : enter_(NULL)
	{
		request_.at = 0;
		request_.pc = 0;
	}

	void (*enter_)(void*);		// set by init()
	LinkRequest request_;		// written by the generated code

private:
	Backend(const Backend&);
	Backend& operator=(const Backend&);
};

// this host's backend, on the cache given (the caller deletes it), or NULL
Backend* create_native_backend(CodeCache& cache);
bool has_native_backend();

} // namespace drc
