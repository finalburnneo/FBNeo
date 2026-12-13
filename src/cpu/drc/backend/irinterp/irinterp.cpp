#include "irinterp.h"
#include "../../core/eval.h"

#include <string.h>

namespace drc {

static u64 read_slot(const Slot& s)
{
	switch (s.type) {
		case Type::I1:
		case Type::I8:  { u8 v;  memcpy(&v, s.addr, 1); return v; }
		case Type::I16: { u16 v; memcpy(&v, s.addr, 2); return v; }
		case Type::I32: { u32 v; memcpy(&v, s.addr, 4); return v; }
		case Type::I64: { u64 v; memcpy(&v, s.addr, 8); return v; }
		case Type::V128: break;		// (read_vslot)
	}
	return 0;
}

static void write_slot(const Slot& s, u64 v)
{
	switch (s.type) {
		case Type::I1:
		case Type::I8:  { u8 x = u8(v);   memcpy(s.addr, &x, 1); break; }
		case Type::I16: { u16 x = u16(v); memcpy(s.addr, &x, 2); break; }
		case Type::I32: { u32 x = u32(v); memcpy(s.addr, &x, 4); break; }
		case Type::I64: { memcpy(s.addr, &v, 8); break; }
		case Type::V128: break;		// (write_vslot)
	}
}

// a V128 slot: 16 bytes, lane 0 first (little-endian, as the hosts keep vectors)
static V128 read_vslot(const Slot& s)
{
	V128 v;
	memcpy(&v.lo, s.addr, 8);
	memcpy(&v.hi, static_cast<const u8*>(s.addr) + 8, 8);
	return v;
}

static void write_vslot(const Slot& s, const V128& v)
{
	memcpy(s.addr, &v.lo, 8);
	memcpy(static_cast<u8*>(s.addr) + 8, &v.hi, 8);
}

void IrInterpreter::run_vector(const Inst& in, size_t i, const Block& block, const Env& env, u64* val, V128* vv)
{
	(void)env;
	const Lanes l = Lanes::E(in.flags);
	switch (in.op) {
		case Op::VConst:    vv[i] = block.vconsts[in.c]; break;
		case Op::VSplat:    vv[i] = eval_vsplat(l, val[in.a]); break;
		case Op::VExtract:  val[i] = eval_vextract(l, vv[in.a], in.c); break;
		case Op::VInsert:   vv[i] = eval_vinsert(l, vv[in.a], val[in.b], in.c); break;
		case Op::VShlI: case Op::VShrI: case Op::VSarI:
			vv[i] = eval_vshift(in.op, l, vv[in.a], in.c);
			break;
		case Op::VShl: case Op::VShr: case Op::VSar:
			vv[i] = eval_vshift(in.op, l, vv[in.a], val[in.b]);
			break;
		case Op::VSelect:   vv[i] = eval_vselect(vv[in.a], vv[in.b], vv[in.c]); break;
		case Op::VMaskBits: val[i] = eval_vmaskbits(l, vv[in.a]); break;
		case Op::VAnyTrue:  val[i] = eval_vanytrue(vv[in.a]); break;
		case Op::VGather: {
			const u8* base = reinterpret_cast<const u8*>(uintptr_t(val[in.a]));
			const int ew = lane_bits(l);
			V128 r;
			for (int k = 0; k < 4; k++) {
				u64 e = 0;
				memcpy(&e, base + vlane(vv[in.b], 32, k), size_t(ew / 8));		// (little-endian)
				vset_lane(r, 32, k, e);
			}
			vv[i] = r;
			break;
		}
		default:
			if (is_vunary(in.op))
				vv[i] = eval_vunary(in.op, l, vv[in.a], in.c);
			else
				vv[i] = eval_vbinary(in.op, l, vv[in.a], vv[in.b], in.c);
			break;
	}
}

// The IR interpreter can't tell a handler from RAM: it writes a memory
// access's record before every access, and checks it after.
static u64 sync_base(const Env& env, const SyncItem& it, const u64* val)
{
	if (it.value != kNoValue)
		return val[it.value];
	return it.base == kNoSlot ? 0 : read_slot(env.slots[it.base]);
}

static void apply_sync(const Block& block, const Env& env, const SyncRecord* rec, const u64* val)
{
	if (!rec)
		return;
	for (u32 k = 0; k < rec->count; k++) {
		const SyncItem& it = block.sync_items[rec->first + k];
		const u64 base = sync_base(env, it, val);
		write_slot(env.slots[it.slot], base + u64(i64(it.imm)));
	}
}

static void verify_sync(const Block& block, const Env& env, const SyncRecord* rec, const u64* val)
{
	if (!rec || env.abort_slot == kNoSlot)
		return;
	for (u32 k = 0; k < rec->count; k++) {
		const SyncItem& it = block.sync_items[rec->first + k];
		if (!it.verify)
			continue;
		const Slot& s = env.slots[it.slot];
		const u64 base = sync_base(env, it, val);
		if (((base + u64(i64(it.imm))) & type_mask(s.type)) != read_slot(s))
			write_slot(env.slots[env.abort_slot], 1);
	}
}

// an exit to a pc known while translating writes it
static void known_pc(const Inst& in, const Env& env)
{
	if ((in.flags & kExitKnown) && env.jump.pc_slot != kNoSlot)
		write_slot(env.slots[env.jump.pc_slot], in.c);
}

// a kernel's exit back to its top
static bool loops(const Inst& in, const Block& block)
{
	return block.kernel && (in.flags & kExitLinkable) && in.c == block.guest_pc;
}

// a load or store that ends the block when its function set the abort slot
static bool aborted(const Inst& in, const Env& env)
{
	return (in.flags & kMemAbortExit) && env.abort_slot != kNoSlot && read_slot(env.slots[env.abort_slot]) != 0;
}

void IrInterpreter::run(const Block& block, const Env& env)
{
	const size_t n = block.insts.size();
	if (n == 0)
		return;
	if (values_.size() < n)
		values_.resize(n);
	u64* val = &values_[0];
	V128* vv = NULL;
	const Inst* code = &block.insts[0];

	for (size_t i = 0; i < n; i++) {
		const Inst& in = code[i];
		if (is_vector_op(in.op)) {
			if (!vv) {
				if (vvalues_.size() < n)
					vvalues_.resize(n);
				vv = &vvalues_[0];
			}
			run_vector(in, i, block, env, val, vv);
			continue;
		}
		switch (in.op) {
			case Op::Const:
				val[i] = in.imm();
				break;
			case Op::GetReg:
				if (in.type == Type::V128) {
					if (vvalues_.size() < n)
						vvalues_.resize(n);
					vv = &vvalues_[0];
					vv[i] = read_vslot(env.slots[in.c]);
				} else {
					val[i] = read_slot(env.slots[in.c]);
				}
				break;
			case Op::SetReg:
				if (in.type == Type::V128)
					write_vslot(env.slots[in.c], vv[in.a]);
				else
					write_slot(env.slots[in.c], val[in.a]);
				break;

			case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor:
			case Op::Shl: case Op::Shr: case Op::Sar: case Op::Rol: case Op::Ror:
				val[i] = eval_binary(in.op, in.type, val[in.a], val[in.b]);
				break;
			case Op::Not: case Op::Neg:
				val[i] = eval_unary(in.op, in.type, val[in.a]);
				break;
			case Op::Zext: case Op::Sext: case Op::Trunc:
				val[i] = eval_cast(in.op, code[in.a].type, in.type, val[in.a]);
				break;
			case Op::CmpEq: case Op::CmpNe: case Op::CmpUlt: case Op::CmpUle: case Op::CmpSlt: case Op::CmpSle:
				val[i] = eval_compare(in.op, Type::E(in.c), val[in.a], val[in.b]);
				break;
			case Op::OvfAdd: case Op::OvfSub:
				val[i] = eval_overflow(in.op, Type::E(in.c), val[in.a], val[in.b]);
				break;
			case Op::Select:
				val[i] = val[in.a] ? val[in.b] : val[in.c];
				break;

			case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv:
				val[i] = eval_fbinary(in.op, in.type, val[in.a], val[in.b]);
				break;
			case Op::FCmpEq: case Op::FCmpLt: case Op::FCmpLe: case Op::FCmpUno:
				val[i] = eval_fcompare(in.op, Type::E(in.c), val[in.a], val[in.b]);
				break;
			case Op::FSqrt: case Op::FExt: case Op::FRnd: case Op::SIToF: case Op::FToSI:
				val[i] = eval_fconvert(in.op, code[in.a].type, in.type, val[in.a], in.c);
				break;

			case Op::Load: {
				const Space& sp = env.spaces[in.c];
				const u32 addr = u32(val[in.a]);
				const SyncRecord* rec = block.sync_of(in);
				apply_sync(block, env, rec, val);
				switch (in.type) {
					case Type::I8:  val[i] = sp.read8(addr);  break;
					case Type::I16: val[i] = sp.read16(addr); break;
					case Type::I64: val[i] = sp.read64(addr); break;
					default:        val[i] = sp.read32(addr); break;
				}
				verify_sync(block, env, rec, val);
				if (aborted(in, env)) {
					executed += i + 1;
					return;
				}
				break;
			}
			case Op::Store: {
				const Space& sp = env.spaces[in.c];
				const u32 addr = u32(val[in.a]);
				const SyncRecord* rec = block.sync_of(in);
				apply_sync(block, env, rec, val);
				switch (in.type) {
					case Type::I8:  sp.write8(addr, u8(val[in.b]));   break;
					case Type::I16: sp.write16(addr, u16(val[in.b])); break;
					case Type::I64: sp.write64(addr, val[in.b]);      break;
					default:        sp.write32(addr, u32(val[in.b])); break;
				}
				verify_sync(block, env, rec, val);
				if (aborted(in, env)) {
					executed += i + 1;
					return;
				}
				break;
			}

			case Op::HLoad: {
				const u8* p = reinterpret_cast<const u8*>(uintptr_t(val[in.a]));
				if (in.type == Type::V128) {
					if (vvalues_.size() < n)
						vvalues_.resize(n);
					vv = &vvalues_[0];
					V128 v;
					memcpy(&v.lo, p, 8);
					if (!in.flags)
						memcpy(&v.hi, p + 8, 8);
					vv[i] = v;
				} else {
					u64 x = 0;
					memcpy(&x, p, size_t(type_bits(in.type) / 8));		// (little-endian)
					val[i] = x;
				}
				break;
			}
			case Op::HStore: {
				u8* p = reinterpret_cast<u8*>(uintptr_t(val[in.a]));
				if (in.type == Type::V128) {
					memcpy(p, &vv[in.b].lo, 8);
					if (!in.flags)
						memcpy(p + 8, &vv[in.b].hi, 8);
				} else {
					const u64 x = val[in.b];
					memcpy(p, &x, size_t(type_bits(in.type) / 8));
				}
				break;
			}

			case Op::Call: {
				const Helper& h = env.helpers[in.c];
				u64 args[6];
				for (u32 j = 0; j < in.b; j++)
					args[j] = val[block.args[in.a + j]];
				val[i] = h.thunk(h.fn, args);
				break;
			}

			case Op::Exit:
				apply_sync(block, env, block.sync_of(in), val);
				if (loops(in, block)) {
					executed += i + 1;
					i = size_t(-1);		// (the top)
					break;
				}
				known_pc(in, env);
				executed += i + 1;
				return;
			case Op::ExitIf:
				if (val[in.a]) {
					apply_sync(block, env, block.sync_of(in), val);
					if (loops(in, block)) {
						executed += i + 1;
						i = size_t(-1);
						break;
					}
					known_pc(in, env);
					executed += i + 1;
					return;
				}
				break;

			default:		// (Count; the vector operations are run above)
				break;
		}
	}
}

} // namespace drc
