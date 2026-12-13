// Optimization passes that run on a finished block (the Builder already
// folded and numbered values while emitting).
#pragma once

#include "ir.h"

namespace drc {

struct OptStats {
	u32 dead_stores;
	u32 dead_values;
	OptStats() : dead_stores(0), dead_values(0) {}
};

// Removes the guest state stores that nothing can observe (a later store to
// the same slot comes first), then every instruction whose value is unused
// and has no effect, and compacts the block.
OptStats optimize(Block& block, const Env& env);

} // namespace drc
