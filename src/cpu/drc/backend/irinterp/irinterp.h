// The universal backend: executes a block's IR directly. It needs no code
// generation, so it runs on any host, and it is the reference the native
// backends are tested against.
#pragma once

#include "../../core/ir.h"

#include <vector>

namespace drc {

class IrInterpreter {
public:
	// Runs the block until an exit; the guest state is then in memory.
	void run(const Block& block, const Env& env);

	IrInterpreter() : executed(0) {}

	u64 executed;		// IR instructions run, for statistics

private:
	std::vector<u64> values_;
	std::vector<V128> vvalues_;		// the V128 values (by value, as values_)
	void run_vector(const Inst& in, size_t i, const Block& block, const Env& env, u64* val, V128* vv);
};

} // namespace drc
