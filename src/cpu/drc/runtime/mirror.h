// Fast memory: a guest's address space laid out in the host's. A Mirror
// reserves a range of address space whose 4KB pages each show a page of
// shared memory (from shared_alloc(): memory that can show at more than one
// address), read-only or read-write, or nothing. Native code then reaches the
// guest's plain memory at base + guest address with one instruction; an
// access to a page shown read-only or not at all faults, and the fault
// handler sends the code to the access's slow path.
//
// 64-bit Windows 10 1803 and later, on x86-64 (placeholders: VirtualAlloc2,
// MapViewOfFile3, looked up at run time). Elsewhere shared_alloc() gives
// NULL and Mirror::init() fails: the callers keep their own memory and the
// page caches. A runtime uses it through fast_memory.h.
#pragma once

#include "../core/ir.h"

// the hosts with mirrors: 64-bit Windows on x86-64, the one with a backend
// that uses them (the fault handler reads and moves the pc: Rip, or Pc on
// ARM64, which is ready for an ARM64 backend; _WIN64 is also ARM64's, and
// MinGW defines _M_X64 only once <windows.h> is in)
#if !defined(DRC_MIRROR) && defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))
#define DRC_MIRROR
#endif

namespace drc {

// page-aligned (64KB), zeroed; NULL when the host has no mirrors
u8* shared_alloc(size_t bytes);
bool shared_free(u8* p);		// false: not from shared_alloc()
bool shared_any();				// some given out (a mirror would show something)

class Mirror {
public:
	Mirror();
	~Mirror();

	// reserves the range (a multiple of 4KB) and guard bytes on each side,
	// never shown (base + an address + an offset may land there: it faults)
	bool init(u64 bytes, u64 guard = 0);
	void release();
	bool ok() const { return base_ != NULL; }
	u8* base() const { return base_; }
	u64 size() const { return size_; }
	u64 guard() const { return guard_; }

	// shows bytes of shared memory from host at base + off (all 4KB aligned,
	// as one view: unmap() takes it back whole, from off); false: host isn't
	// shared memory, or the system refused
	bool map(u64 off, const u8* host, u64 bytes, bool writable);
	void unmap(u64 off);
	void protect(u64 off, bool writable);		// a 4KB page (of a view)

	u64 maps, unmaps, protects;		// system calls made (statistics)

private:
	Mirror(const Mirror&);
	Mirror& operator=(const Mirror&);

	u8* base_;
	u64 size_, guard_;
};

// A fault on an address in [lo, hi): fn(ctx, pc, address, write) gives where
// the code goes on (the faulting instruction's pc), or 0 (not one of its
// accesses: the next handler sees it)
typedef u64 (*FaultFn)(void* ctx, u64 pc, u64 addr, bool write);
void set_fault_handler(u64 lo, u64 hi, FaultFn fn, void* ctx);
void clear_fault_handler();
bool in_fault_range(u64 addr);		// (a crash report's: not a crash)

} // namespace drc
