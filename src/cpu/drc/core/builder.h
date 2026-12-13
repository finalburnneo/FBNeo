// Emits IR into a Block, optimizing as it goes:
//  - constant folding and algebraic identities (x+0, x&0, x^x, ...),
//    reassociation of constant chains (x+1+2 -> x+3);
//  - local value numbering: a pure operation with the same operands as an
//    earlier one returns the earlier value;
//  - guest register forwarding: reading a slot already read or written in the
//    block returns that value, until a helper call (which may change any
//    slot) or, for an exposed slot, a memory access (its handler may).
// Dead stores and values are removed afterwards by optimize() (opt.h).
#pragma once

#include "ir.h"

namespace drc {

class Builder {
public:
	Builder(const Env& env, Block& block);

	void reset();

	const Env& env() const { return env_; }
	Block& block() { return block_; }

	Type type_of(Value v) const { return block_.insts[v].type; }
	bool is_const(Value v) const { return block_.insts[v].op == Op::Const; }
	u64 const_value(Value v) const { return block_.insts[v].imm(); }

	Value constant(Type t, u64 v);
	Value get_reg(u32 slot);
	void set_reg(u32 slot, Value v);

	Value binary(Op op, Value a, Value b);
	Value unary(Op op, Value a);
	Value cast(Op op, Type to, Value a);
	Value compare(Op op, Value a, Value b);
	Value overflow(Op op, Value a, Value b);		// OvfAdd, OvfSub
	Value select(Value cond, Value if_true, Value if_false);

	// floating point (see ir.h): folded when constant, no algebraic identities
	// (x + 0 is not x for -0, x * 1 quiets a signalling NaN)
	Value fbinary(Op op, Value a, Value b);			// FAdd..FDiv
	Value fcompare(Op op, Value a, Value b);		// FCmpEq..FCmpUno
	Value fconvert(Op op, Type to, Value a, u32 c = 0);	// FSqrt, FExt, FRnd, SIToF, FToSI

	// vectors (see ir.h), folded when constant, and the bitwise identities
	// (x & 0, x | ~0, a select of a constant mask...): what makes a kernel
	// written for every mode the code of the one it is built for
	bool is_vconst(Value v) const { return block_.insts[v].op == Op::VConst; }
	const V128& vconst_value(Value v) const { return block_.vconsts[block_.insts[v].c]; }
	bool vconst_is(Value v, u64 lane_value, int w) const;		// a constant with every lane (w bits) = lane_value
	Value vconstant(const V128& v);
	Value vsplat(Lanes l, Value x);						// x: a scalar of lane_type(l)
	Value vextract(Lanes l, Value v, u32 lane);
	Value vinsert(Lanes l, Value v, Value x, u32 lane);
	Value vbinary(Op op, Lanes l, Value a, Value b, u32 c = 0);	// VAdd...VAndNot, compares, float, Zip/Unzip, VNarrow
	Value vshift_imm(Op op, Lanes l, Value a, u32 amount);	// VShlI, VShrI, VSarI
	Value vshift(Op op, Lanes l, Value a, Value amount);		// VShl, VShr, VSar (amount: I32)
	Value vselect(Value mask, Value if_true, Value if_false);
	Value vunary(Op op, Lanes l, Value a, u32 c = 0);		// the conversions, VWidenLo/Hi
	Value vmaskbits(Lanes l, Value a);
	Value vanytrue(Value a);

	// host memory (see ir.h): addr an I64; for a V128, half: the low 64 bits only
	Value hload(Type t, Value addr, bool half = false);
	void hstore(Value addr, Value v, bool half = false);
	Value vgather(Lanes element, Value base, Value offsets);

	Value load(u32 space, Type t, Value addr);
	void store(u32 space, Value addr, Value v);

	// returns kNoValue for helpers without a result
	Value call(u32 helper, const Value* args, u32 count);

	// linkable: execution goes on at guest pc `next`, known now; sync: a tag
	// from sync() written on the exit's path
	void exit(bool linkable = false, u32 next = 0, u32 sync = 0);
	void exit_if(Value cond, bool linkable = false, u32 next = 0, u32 sync = 0);
	// execution goes on at the pc in Env::jump.pc_slot, known at run time
	void exit_indirect(u32 sync = 0);
	void exit_indirect_if(Value cond, u32 sync = 0);
	// to a pc known now, through its jump table entry (kExitKnown)
	void exit_known(u32 next, u32 sync = 0);
	void exit_known_if(Value cond, u32 next, u32 sync = 0);

	// a sync record (see ir.h); returns its tag
	u32 sync(const SyncItem* items, u32 count);
	// the record the next loads and stores carry (0: none)
	void set_memory_sync(u32 tag) { memory_sync_ = tag; }
	// the next loads and stores end the block when the abort slot is set
	// after their function (kMemAbortExit)
	void set_memory_abort_exit(bool on) { memory_abort_exit_ = on; }
	bool ended() const { return ended_; }

private:
	struct Key {
		u8 op, type;
		u16 flags;		// a vector operation's lanes
		u32 a, b, c;
		bool operator==(const Key& o) const { return op == o.op && type == o.type && flags == o.flags && a == o.a && b == o.b && c == o.c; }
	};
	struct KeyHash {
		size_t operator()(const Key& k) const
		{
			u64 h = (u64(k.flags) << 16 | u64(k.op) << 8 | k.type) * 0x9e3779b97f4a7c15ULL;
			h ^= (u64(k.a) << 32 | k.b) + 0x632be59bd9b4e019ULL + (h << 6) + (h >> 2);
			h ^= u64(k.c) * 0xff51afd7ed558ccdULL;
			return size_t(h ^ (h >> 29));
		}
	};

	Value emit(const Inst& in);
	Value pure(Op op, Type t, Value a, Value b, u32 c, u16 flags = 0);
	Value vpure(Op op, Type t, Lanes l, Value a, Value b, u32 c) { return pure(op, t, a, b, c, u16(l)); }
	void forget_regs(bool exposed_only);

	// the value numbering: open addressing in one vector (no allocation per
	// value), kept half empty at most
	struct Entry {
		Key key;
		Value v;		// kNoValue: empty
	};
	Value* find_or_slot(const Key& key);
	void grow();

	const Env& env_;
	Block& block_;
	std::vector<Entry> numbering_;
	u32 numbered_;
	std::vector<Value> known_;		// slot -> value, or kNoValue
	bool ended_;
	u32 memory_sync_;
	bool memory_abort_exit_;
	u16 memory_flags() const;
};

} // namespace drc
