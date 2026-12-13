#include "fast_memory.h"

#include <stdlib.h>

namespace drc {

FastMemory::FastMemory() : faults(0), patched(0), backend_(NULL) {}

FastMemory::~FastMemory()
{
	stop();
}

bool FastMemory::start(Backend& backend, u64 bytes)
{
	stop();
	const u64 guard = backend.mirror_guard();
	if (getenv("FBNEO_DRC_NO_MIRROR") || !guard || !shared_any() || !mirror_.init(bytes, guard))
		return false;
	backend_ = &backend;
	backend.roles.mirror = true;
	backend.roles.memory_base = mirror_.base();
	const u64 base = u64(reinterpret_cast<uintptr_t>(mirror_.base()));
	set_fault_handler(base - mirror_.guard(), base + mirror_.size() + mirror_.guard(), &FastMemory::on_fault, this);
	return true;
}

void FastMemory::stop()
{
	if (!backend_)
		return;
	clear_fault_handler();
	mirror_.release();
	backend_ = NULL;
}

u64 FastMemory::on_fault(void* ctx, u64 pc, u64 addr, bool)
{
	FastMemory& fm = *static_cast<FastMemory*>(ctx);
	FaultSite* s = fm.backend_->fault_site(pc);
	if (!s)
		return 0;
	fm.faults++;
	const u32 page = u32((addr - u64(reinterpret_cast<uintptr_t>(fm.mirror_.base()))) >> 12);
	if (page != s->page) {
		s->page = page;
		s->faults = 0;
	}
	if (++s->faults == kPatchAfter) {
		fm.backend_->patch_site(*s);
		fm.patched++;
	}
	return s->slow;
}

} // namespace drc
