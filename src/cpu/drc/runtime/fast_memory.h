// Fast memory for a runtime: a mirror of its guest's address space
// (mirror.h), the fault handler on it, and what a fault does, whatever the
// cpu and the backend.
//
// start() reserves the mirror with the guard the backend's accesses need,
// hands its base to the backend (Roles::mirror, memory_base) and installs the
// handler. A fault in the mirror from one of the backend's accesses goes on at
// that access's slow path, which may show the page; an access faulting again
// and again on the same page (one the mirror can't show: a device, memory not
// shared, a page with code for a write) is sent through the page cache for
// good (Backend::patch_site); one meeting new pages (a copy) stays.
//
// What shows in the mirror, and when it is taken back or made read-only,
// is the core's to decide: mirror() for that.
#pragma once

#include "mirror.h"
#include "../backend/backend.h"

namespace drc {

class FastMemory {
public:
	FastMemory();
	~FastMemory();

	// The guest's first bytes of address space, for the backend's accesses
	// (before its init(): the entry code loads the base). False, and the
	// backend left as it was: FBNEO_DRC_NO_MIRROR, no mirrors on this host,
	// the backend can't use one as configured, or no shared memory given out
	// (nothing would show)
	bool start(Backend& backend, u64 bytes);
	void stop();				// (the backend's roles stay: before its last use)
	bool on() const { return backend_ != NULL; }

	Mirror& mirror() { return mirror_; }

	u64 faults;		// in the mirror, from the backend's accesses
	u64 patched;	// accesses sent through the page cache for good

private:
	FastMemory(const FastMemory&);
	FastMemory& operator=(const FastMemory&);

	static u64 on_fault(void* ctx, u64 pc, u64 addr, bool write);
	static const u32 kPatchAfter = 4;		// faults in a row on one page

	Backend* backend_;
	Mirror mirror_;
};

} // namespace drc
