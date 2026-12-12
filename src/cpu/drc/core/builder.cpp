#include "builder.h"
#include "eval.h"

#include <algorithm>
#include <cassert>

namespace drc {

Builder::Builder(const Env& env, Block& block)
	: env_(env), block_(block), numbered_(0), ended_(false), memory_sync_(0), memory_abort_exit_(false)
{
	reset();
}

void Builder::reset()
{
	block_.clear();
	if (numbering_.empty())
		numbering_.resize(256);
	for (size_t i = 0; i < numbering_.size(); i++)
		numbering_[i].v = kNoValue;
	numbered_ = 0;
	known_.assign(env_.slots.size(), kNoValue);
	ended_ = false;
	memory_sync_ = 0;
}

u32 Builder::sync(const SyncItem* items, u32 count)
{
	const u32 first = u32(block_.sync_items.size());
	block_.sync_items.insert(block_.sync_items.end(), items, items + count);
	const SyncRecord rec = { first, count };
	block_.syncs.push_back(rec);
	return u32(block_.syncs.size());		// index + 1
}

Value Builder::emit(const Inst& in)
{
	assert(!ended_);
	block_.insts.push_back(in);
	return Value(block_.insts.size() - 1);
}

// the entry holding key's value, or the empty one where it goes
Value* Builder::find_or_slot(const Key& key)
{
	const size_t mask = numbering_.size() - 1;
	for (size_t i = KeyHash()(key) & mask; ; i = (i + 1) & mask) {
		Entry& e = numbering_[i];
		if (e.v == kNoValue || e.key == key) {
			e.key = key;
			return &e.v;
		}
	}
}

void Builder::grow()
{
	std::vector<Entry> old(numbering_.size() * 2);
	old.swap(numbering_);
	for (size_t i = 0; i < numbering_.size(); i++)
		numbering_[i].v = kNoValue;
	for (size_t i = 0; i < old.size(); i++)
		if (old[i].v != kNoValue)
			*find_or_slot(old[i].key) = old[i].v;
}

Value Builder::pure(Op op, Type t, Value a, Value b, u32 c, u16 flags)
{
	Key key;
	key.op = u8(op);
	key.type = u8(t);
	key.flags = flags;
	key.a = a;
	key.b = b;
	key.c = c;
	Value* slot = find_or_slot(key);
	if (*slot != kNoValue)
		return *slot;
	const Value v = emit(make_inst(op, t, flags, a, b, c));
	*slot = v;
	if (++numbered_ * 2 > numbering_.size())
		grow();
	return v;
}

void Builder::forget_regs(bool exposed_only)
{
	for (size_t s = 0; s < known_.size(); s++)
		if (!exposed_only || env_.slots[s].exposed)
			known_[s] = kNoValue;
}

Value Builder::constant(Type t, u64 v)
{
	v &= type_mask(t);
	return pure(Op::Const, t, kNoValue, u32(v), u32(v >> 32));
}

Value Builder::get_reg(u32 slot)
{
	if (known_[slot] != kNoValue)
		return known_[slot];
	const Slot& s = env_.slots[slot];
	const Value v = emit(make_inst(Op::GetReg, s.type, 0, kNoValue, kNoValue, slot));
	known_[slot] = v;
	return v;
}

void Builder::set_reg(u32 slot, Value v)
{
	const Slot& s = env_.slots[slot];
	assert(type_of(v) == s.type);
	(void)s;
	emit(make_inst(Op::SetReg, s.type, 0, v, kNoValue, slot));
	known_[slot] = v;
}

Value Builder::binary(Op op, Value a, Value b)
{
	const Type t = type_of(a);
	assert(t == type_of(b));
	const u64 mask = type_mask(t);

	if (is_const(a) && is_const(b))
		return constant(t, eval_binary(op, t, const_value(a), const_value(b)));

	if (is_commutative(op) && is_const(a))
		std::swap(a, b);

	if (is_const(b)) {
		const u64 k = const_value(b);
		const bool shift = op == Op::Shl || op == Op::Shr || op == Op::Sar || op == Op::Rol || op == Op::Ror;
		if (shift && k % u64(type_bits(t)) == 0)
			return a;
		switch (op) {
			case Op::Add: case Op::Sub: case Op::Or: case Op::Xor:
				if (k == 0) return a;
				break;
			case Op::And:
				if (k == mask) return a;
				if (k == 0) return b;
				break;
			case Op::Mul:
				if (k == 1) return a;
				if (k == 0) return b;
				break;
			default:
				break;
		}
		if (op == Op::Or && k == mask)
			return b;
		if (op == Op::Sub)		// canonical form: x - k  ->  x + (-k)
			return binary(Op::Add, a, constant(t, (0 - k) & mask));

		// (x op k1) op k2  ->  x op (k1 op k2), for associative ops. Copies of
		// the operands: constant() may emit, and the vector move under a reference
		const Inst& ia = block_.insts[a];
		if (ia.op == op && is_const(ia.b) && (op == Op::Add || op == Op::And || op == Op::Or || op == Op::Xor)) {
			const Value x = ia.a;
			const u64 k1 = const_value(ia.b);
			return binary(op, x, constant(t, eval_binary(op, t, k1, k)));
		}
	}

	if (a == b) {
		if (op == Op::Sub || op == Op::Xor) return constant(t, 0);
		if (op == Op::And || op == Op::Or) return a;
	}

	return pure(op, t, a, b, 0);
}

Value Builder::unary(Op op, Value a)
{
	const Type t = type_of(a);
	if (is_const(a))
		return constant(t, eval_unary(op, t, const_value(a)));
	const Inst& ia = block_.insts[a];
	if (ia.op == op)		// not(not x), neg(neg x)
		return ia.a;
	return pure(op, t, a, kNoValue, 0);
}

Value Builder::cast(Op op, Type to, Value a)
{
	const Type from = type_of(a);
	if (from == to)
		return a;
	assert(op == Op::Trunc ? type_bits(to) < type_bits(from) : type_bits(to) > type_bits(from));
	if (is_const(a))
		return constant(to, eval_cast(op, from, to, const_value(a)));
	if (op == Op::Trunc) {
		const Inst& ia = block_.insts[a];
		if ((ia.op == Op::Zext || ia.op == Op::Sext) && type_of(ia.a) == to)
			return ia.a;
	}
	return pure(op, to, a, kNoValue, 0);
}

Value Builder::compare(Op op, Value a, Value b)
{
	const Type t = type_of(a);
	assert(t == type_of(b));
	if (is_const(a) && is_const(b))
		return constant(Type::I1, eval_compare(op, t, const_value(a), const_value(b)));
	if (a == b) {
		const bool reflexive = op == Op::CmpEq || op == Op::CmpUle || op == Op::CmpSle;
		return constant(Type::I1, reflexive ? 1 : 0);
	}
	if (is_commutative(op) && is_const(a))
		std::swap(a, b);
	// the operand type is needed by signed compares: keep it in c
	return pure(op, Type::I1, a, b, u32(t));
}

Value Builder::overflow(Op op, Value a, Value b)
{
	const Type t = type_of(a);
	assert(t == type_of(b) && (t == Type::I32 || t == Type::I64));
	if (is_const(a) && is_const(b))
		return constant(Type::I1, eval_overflow(op, t, const_value(a), const_value(b)));
	if (is_const(b) && const_value(b) == 0)
		return constant(Type::I1, 0);
	if (op == Op::OvfAdd && is_const(a))
		std::swap(a, b);
	return pure(op, Type::I1, a, b, u32(t));
}

Value Builder::select(Value cond, Value if_true, Value if_false)
{
	assert(type_of(cond) == Type::I1);
	assert(type_of(if_true) == type_of(if_false));
	if (is_const(cond))
		return const_value(cond) ? if_true : if_false;
	if (if_true == if_false)
		return if_true;
	return pure(Op::Select, type_of(if_true), cond, if_true, if_false);
}

Value Builder::fbinary(Op op, Value a, Value b)
{
	const Type t = type_of(a);
	assert(t == type_of(b) && (t == Type::I32 || t == Type::I64));
	if (is_const(a) && is_const(b))
		return constant(t, eval_fbinary(op, t, const_value(a), const_value(b)));
	// (no commuting either: with two NaNs, SSE returns the first one, quieted)
	return pure(op, t, a, b, 0);
}

Value Builder::fcompare(Op op, Value a, Value b)
{
	const Type t = type_of(a);
	assert(t == type_of(b) && (t == Type::I32 || t == Type::I64));
	if (is_const(a) && is_const(b))
		return constant(Type::I1, eval_fcompare(op, t, const_value(a), const_value(b)));
	return pure(op, Type::I1, a, b, u32(t));
}

Value Builder::fconvert(Op op, Type to, Value a, u32 c)
{
	const Type from = type_of(a);
	assert((from == Type::I32 || from == Type::I64) && (to == Type::I32 || to == Type::I64));
	assert(op != Op::FSqrt || from == to);
	assert(op != Op::FExt || (from == Type::I32 && to == Type::I64));
	assert(op != Op::FRnd || (from == Type::I64 && to == Type::I32));
	if (is_const(a))
		return constant(to, eval_fconvert(op, from, to, const_value(a), c));
	return pure(op, to, a, kNoValue, c);		// (from: the operand's type)
}

// --- vectors ---

Value Builder::vconstant(const V128& v)
{
	u32 index = 0;
	while (index < block_.vconsts.size() && block_.vconsts[index] != v)
		index++;
	if (index == block_.vconsts.size())
		block_.vconsts.push_back(v);
	return pure(Op::VConst, Type::V128, kNoValue, kNoValue, index);
}

bool Builder::vconst_is(Value v, u64 lane_value, int w) const
{
	if (!is_vconst(v))
		return false;
	const V128& k = vconst_value(v);
	for (int i = 0; i < 128 / w; i++)
		if (vlane(k, w, i) != (lane_value & lane_mask(w)))
			return false;
	return true;
}

Value Builder::vsplat(Lanes l, Value x)
{
	assert(type_of(x) == lane_type(l));
	if (is_const(x))
		return vconstant(eval_vsplat(l, const_value(x)));
	return vpure(Op::VSplat, Type::V128, l, x, kNoValue, 0);
}

Value Builder::vextract(Lanes l, Value v, u32 lane)
{
	assert(type_of(v) == Type::V128 && int(lane) < lane_count(l));
	if (is_vconst(v))
		return constant(lane_type(l), eval_vextract(l, vconst_value(v), lane));
	const Inst& iv = block_.insts[v];
	if (iv.op == Op::VSplat && Lanes::E(iv.flags) == l)
		return iv.a;
	return vpure(Op::VExtract, lane_type(l), l, v, kNoValue, lane);
}

Value Builder::vinsert(Lanes l, Value v, Value x, u32 lane)
{
	assert(type_of(v) == Type::V128 && type_of(x) == lane_type(l) && int(lane) < lane_count(l));
	if (is_vconst(v) && is_const(x))
		return vconstant(eval_vinsert(l, vconst_value(v), const_value(x), lane));
	return vpure(Op::VInsert, Type::V128, l, v, x, lane);
}

Value Builder::vbinary(Op op, Lanes l, Value a, Value b, u32 c)
{
	assert(type_of(a) == Type::V128 && type_of(b) == Type::V128);
	assert(op != Op::VMul || l == Lanes::I16x8 || l == Lanes::I32x4);
	assert(op != Op::VMulHi || l == Lanes::I16x8);
	assert(op != Op::VCmpGt || (!lanes_float(l) && lane_bits(l) <= 32));
	assert(op != Op::VNarrow || (!lanes_float(l) && lane_bits(l) >= 16));
	assert(!(op >= Op::VFAdd && op <= Op::VFCmpUno) || lanes_float(l));
	if (is_vbitwise(op))
		l = Lanes::I32x4;		// one form for the value numbering
	if (is_vconst(a) && is_vconst(b))
		return vconstant(eval_vbinary(op, l, vconst_value(a), vconst_value(b), c));

	const bool commutative = op == Op::VAdd || op == Op::VMul || op == Op::VMulHi || op == Op::VAnd
		|| op == Op::VOr || op == Op::VXor || op == Op::VCmpEq;
	if (commutative && is_vconst(a))
		std::swap(a, b);
	const V128 zero, ones(~u64(0), ~u64(0));
	if (!lanes_float(l)) {
		if (is_vconst(b) && vconst_value(b) == zero) {
			switch (op) {
				case Op::VAdd: case Op::VSub: case Op::VOr: case Op::VXor: case Op::VAndNot:
					return a;
				case Op::VAnd: case Op::VMul: case Op::VMulHi:
					return b;
				default:
					break;
			}
		}
		if (is_vconst(b) && vconst_value(b) == ones) {
			if (op == Op::VAnd) return a;
			if (op == Op::VOr) return b;
			if (op == Op::VAndNot) return vconstant(zero);
		}
		if (is_vconst(a) && vconst_value(a) == zero && op == Op::VAndNot)
			return a;
		if (op == Op::VMul && vconst_is(b, 1, lane_bits(l)))
			return a;
		if (a == b) {
			switch (op) {
				case Op::VSub: case Op::VXor: case Op::VAndNot: case Op::VCmpGt:
					return vconstant(zero);
				case Op::VAnd: case Op::VOr:
					return a;
				case Op::VCmpEq:
					return vconstant(ones);
				default:
					break;
			}
		}
	}
	return vpure(op, Type::V128, l, a, b, c);
}

Value Builder::vshift_imm(Op op, Lanes l, Value a, u32 amount)
{
	assert(type_of(a) == Type::V128 && is_vshift_imm(op) && !lanes_float(l) && lane_bits(l) >= 16);
	if (is_vconst(a))
		return vconstant(eval_vshift(op, l, vconst_value(a), amount));
	if (amount == 0)
		return a;
	if (amount >= u32(lane_bits(l))) {
		if (op != Op::VSarI)
			return vconstant(V128());
		amount = u32(lane_bits(l) - 1);		// all sign bits: the same
	}
	return vpure(op, Type::V128, l, a, kNoValue, amount);
}

Value Builder::vshift(Op op, Lanes l, Value a, Value amount)
{
	assert(type_of(a) == Type::V128 && type_of(amount) == Type::I32 && is_vshift(op) && !lanes_float(l) && lane_bits(l) >= 16);
	if (is_const(amount)) {
		const u64 k = const_value(amount);
		const Op imm = Op::E(int(Op::VShlI) + (int(op) - int(Op::VShl)));
		return vshift_imm(imm, l, a, k >= 128 ? 128u : u32(k));
	}
	return vpure(op, Type::V128, l, a, amount, 0);
}

Value Builder::vselect(Value mask, Value if_true, Value if_false)
{
	assert(type_of(mask) == Type::V128 && type_of(if_true) == Type::V128 && type_of(if_false) == Type::V128);
	if (if_true == if_false)
		return if_true;
	if (is_vconst(mask)) {
		const V128& m = vconst_value(mask);
		if (m == V128(~u64(0), ~u64(0))) return if_true;
		if (m == V128()) return if_false;
		if (is_vconst(if_true) && is_vconst(if_false))
			return vconstant(eval_vselect(m, vconst_value(if_true), vconst_value(if_false)));
	}
	return vpure(Op::VSelect, Type::V128, Lanes::I32x4, mask, if_true, if_false);
}

Value Builder::vunary(Op op, Lanes l, Value a, u32 c)
{
	assert(type_of(a) == Type::V128 && is_vunary(op));
	assert(op != Op::VI32ToF32 || l == Lanes::I32x4);
	assert(op != Op::VF32ToI32 || l == Lanes::F32x4);
	assert(op != Op::VF64ToF32 || l == Lanes::F64x2);
	assert(op != Op::VF32ToF64 || l == Lanes::F32x4);
	assert((op != Op::VWidenLo && op != Op::VWidenHi) || (!lanes_float(l) && lane_bits(l) <= 32));
	if (is_vconst(a))
		return vconstant(eval_vunary(op, l, vconst_value(a), c));
	return vpure(op, Type::V128, l, a, kNoValue, c);
}

Value Builder::vmaskbits(Lanes l, Value a)
{
	assert(type_of(a) == Type::V128);
	if (is_vconst(a))
		return constant(Type::I32, eval_vmaskbits(l, vconst_value(a)));
	return vpure(Op::VMaskBits, Type::I32, l, a, kNoValue, 0);
}

Value Builder::vanytrue(Value a)
{
	assert(type_of(a) == Type::V128);
	if (is_vconst(a))
		return constant(Type::I1, eval_vanytrue(vconst_value(a)));
	return vpure(Op::VAnyTrue, Type::I1, Lanes::I32x4, a, kNoValue, 0);
}

Value Builder::hload(Type t, Value addr, bool half)
{
	assert(type_of(addr) == Type::I64 && t != Type::I1);
	return emit(make_inst(Op::HLoad, t, u16(t == Type::V128 && half ? 1 : 0), addr, kNoValue, 0));
}

void Builder::hstore(Value addr, Value v, bool half)
{
	assert(type_of(addr) == Type::I64 && type_of(v) != Type::I1);
	emit(make_inst(Op::HStore, type_of(v), u16(type_of(v) == Type::V128 && half ? 1 : 0), addr, v, 0));
}

Value Builder::vgather(Lanes element, Value base, Value offsets)
{
	assert(type_of(base) == Type::I64 && type_of(offsets) == Type::V128);
	assert(element == Lanes::I8x16 || element == Lanes::I16x8 || element == Lanes::I32x4);
	return emit(make_inst(Op::VGather, Type::V128, u16(element), base, offsets, 0));
}

u16 Builder::memory_flags() const
{
	assert(memory_sync_ <= kMemSyncMask);
	return u16(memory_sync_ | (memory_abort_exit_ ? kMemAbortExit : 0));
}

Value Builder::load(u32 space, Type t, Value addr)
{
	const Value v = emit(make_inst(Op::Load, t, memory_flags(), addr, kNoValue, space));
	forget_regs(true);		// a handler may have changed the exposed slots
	return v;
}

void Builder::store(u32 space, Value addr, Value v)
{
	emit(make_inst(Op::Store, type_of(v), memory_flags(), addr, v, space));
	forget_regs(true);
}

Value Builder::call(u32 helper, const Value* args, u32 count)
{
	const Helper& h = env_.helpers[helper];
	assert(count == h.nargs);
	const u32 first = u32(block_.args.size());
	block_.args.insert(block_.args.end(), args, args + count);
	const Value v = emit(make_inst(Op::Call, h.has_result ? h.result : Type(Type::I32), 0, first, count, helper));
	forget_regs(false);		// the helper may change any guest state
	return h.has_result ? v : kNoValue;
}

void Builder::exit(bool linkable, u32 next, u32 sync)
{
	emit(make_inst(Op::Exit, Type::I1, u16(linkable ? kExitLinkable : 0), kNoValue, sync, linkable ? next : 0));
	ended_ = true;
}

void Builder::exit_indirect(u32 sync)
{
	emit(make_inst(Op::Exit, Type::I1, kExitIndirect, kNoValue, sync, 0));
	ended_ = true;
}

void Builder::exit_indirect_if(Value cond, u32 sync)
{
	assert(type_of(cond) == Type::I1);
	if (is_const(cond)) {
		if (const_value(cond))
			exit_indirect(sync);
		return;
	}
	emit(make_inst(Op::ExitIf, Type::I1, kExitIndirect, cond, sync, 0));
}

void Builder::exit_known(u32 next, u32 sync)
{
	emit(make_inst(Op::Exit, Type::I1, u16(kExitIndirect | kExitKnown), kNoValue, sync, next));
	ended_ = true;
}

void Builder::exit_known_if(Value cond, u32 next, u32 sync)
{
	assert(type_of(cond) == Type::I1);
	if (is_const(cond)) {
		if (const_value(cond))
			exit_known(next, sync);
		return;
	}
	emit(make_inst(Op::ExitIf, Type::I1, u16(kExitIndirect | kExitKnown), cond, sync, next));
}

void Builder::exit_if(Value cond, bool linkable, u32 next, u32 sync)
{
	assert(type_of(cond) == Type::I1);
	if (is_const(cond)) {
		if (const_value(cond))
			exit(linkable, next, sync);
		return;
	}
	emit(make_inst(Op::ExitIf, Type::I1, u16(linkable ? kExitLinkable : 0), cond, sync, linkable ? next : 0));
}

} // namespace drc
