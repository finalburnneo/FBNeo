#include "opt.h"

#include <vector>

namespace drc {

static bool has_effect(Op op)
{
	switch (op) {
		case Op::SetReg: case Op::Load: case Op::Store: case Op::Call: case Op::Exit: case Op::ExitIf: case Op::HStore:
			return true;		// a load may call a handler: it stays
		default:
			return false;
	}
}

// the passes' working memory, kept between blocks (no allocation per block)
struct OptScratch {
	std::vector<u8> dead, live;
	std::vector<u32> overwritten;		// per slot: == generation, a later store comes first
	std::vector<u32> exposed;			// the exposed slots
	const Env* env;
	size_t slots;
	u32 generation;
	std::vector<Value> remap, args;

	OptScratch() : env(NULL), slots(0), generation(0) {}

	// a new generation: every slot seen again
	void seen_all()
	{
		if (++generation == 0) {
			for (size_t s = 0; s < overwritten.size(); s++) overwritten[s] = 0;
			generation = 1;
		}
	}
	void seen_exposed()
	{
		for (size_t k = 0; k < exposed.size(); k++)
			overwritten[exposed[k]] = 0;
	}
};

// for_each_operand: the operands of a live instruction are live
struct MarkLive {
	std::vector<u8>& live;
	explicit MarkLive(std::vector<u8>& l) : live(l) {}
	void operator()(Value v) { live[v] = 1; }
};

OptStats optimize(Block& block, const Env& env)
{
	OptStats stats;
	std::vector<Inst>& insts = block.insts;
	const size_t n = insts.size();
	// per thread, as translations may run on several
	static DRC_THREAD_LOCAL OptScratch* scratch = NULL;
	if (scratch == NULL)
		scratch = new OptScratch();
	OptScratch& sc = *scratch;
	if (sc.env != &env || sc.slots != env.slots.size()) {
		sc.env = &env;
		sc.slots = env.slots.size();
		sc.overwritten.assign(sc.slots, 0);
		sc.generation = 0;
		sc.exposed.clear();
		for (size_t s = 0; s < sc.slots; s++)
			if (env.slots[s].exposed)
				sc.exposed.push_back(u32(s));
	}
	std::vector<u8>& dead = sc.dead;
	dead.assign(n, 0);

	// --- dead guest state stores, walking backwards ---
	// overwritten[s] == generation: a later store to s comes before anything
	// sees s (a new generation forgets them all at once)
	std::vector<u32>& overwritten = sc.overwritten;
	sc.seen_all();
	for (size_t i = n; i-- > 0;) {
		const Inst& in = insts[i];
		switch (in.op) {
			case Op::Exit: case Op::ExitIf: case Op::Call:
				sc.seen_all();
				break;
			case Op::Load: case Op::Store:
				if (in.flags & kMemAbortExit)
					sc.seen_all();		// it may end the block: an exit
				else
					sc.seen_exposed();
				break;
			case Op::GetReg:
				overwritten[in.c] = 0;
				break;
			case Op::SetReg:
				if (overwritten[in.c] == sc.generation) {
					dead[i] = 1;
					stats.dead_stores++;
				} else {
					overwritten[in.c] = sc.generation;
				}
				break;
			default:
				break;
		}
	}

	// --- live values: from the effects, through the operands ---
	std::vector<u8>& live = sc.live;
	live.assign(n, 0);
	MarkLive mark(live);
	for (size_t i = n; i-- > 0;) {
		const Inst& in = insts[i];
		if (!dead[i] && has_effect(in.op))
			live[i] = 1;
		if (live[i])
			for_each_operand(in, block, mark);
	}

	// --- compaction ---
	std::vector<Value>& remap = sc.remap;
	remap.assign(n, kNoValue);
	std::vector<Value>& args = sc.args;
	args.clear();
	size_t out = 0;
	for (size_t i = 0; i < n; i++) {
		if (!live[i]) {
			if (!dead[i])
				stats.dead_values++;
			continue;
		}
		Inst in = insts[i];
		switch (operand_shape(in.op)) {
			case Operands::None:
				break;
			case Operands::A:
				in.a = remap[in.a];
				break;
			case Operands::AB:
				in.a = remap[in.a];
				in.b = remap[in.b];
				break;
			case Operands::ABC:
				in.a = remap[in.a];
				in.b = remap[in.b];
				in.c = remap[in.c];
				break;
			case Operands::Call: {
				const u32 first = u32(args.size());
				for (u32 j = 0; j < in.b; j++)
					args.push_back(remap[block.args[in.a + j]]);
				in.a = first;
				break;
			}
		}
		remap[i] = Value(out);
		insts[out++] = in;
	}
	insts.resize(out);
	block.args.swap(args);
	for (size_t k = 0; k < block.sync_items.size(); k++) {
		SyncItem& it = block.sync_items[k];
		if (it.value != kNoValue)
			it.value = remap[it.value];
	}
	return stats;
}

} // namespace drc
