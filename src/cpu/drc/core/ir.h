// The intermediate representation: linear SSA, one block per translation.
//
// Every instruction is 16 bytes and produces at most one value, whose id is
// the instruction's index in the block. Guest state is reached through
// "slots" (the address of a core variable plus its type), memory through
// "spaces", and C code through "helpers"; the three tables live in the Env
// that a frontend fills once.
#pragma once

#include "c03.h"

#include <cstddef>
#include <string>
#include <vector>

namespace drc {

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
// 64 bits as the emulator's UINT64 / INT64 (burn.h), not uint64_t: that is
// unsigned long on LP64 hosts (64-bit Linux), and the cores' variables must
// bind as they are
typedef unsigned long long u64;
typedef long long i64;

// The enumerations below are scoped as in C++11 (Type::I32, Op::Add) and held
// in a byte: a struct around the enum E, which converts to and from E. A
// template parameter or an integer cast names E itself (Type::E(n)).

// V128: a 128-bit vector; how an operation sees its lanes is the operation's
// (Inst::flags, see Lanes), so a value is just its bits
struct Type {
	enum E { I1, I8, I16, I32, I64, V128 };
	Type() {}
	Type(E e) : v(u8(e)) {}
	operator E() const { return E(v); }
	u8 v;
};

inline int type_bits(Type t)
{
	switch (t) {
		case Type::I1:   return 1;
		case Type::I8:   return 8;
		case Type::I16:  return 16;
		case Type::I32:  return 32;
		case Type::I64:  return 64;
		case Type::V128: return 128;
	}
	return 0;
}

// the same, as a constant expression
template <Type::E T> struct TypeBits {
	enum { value = T == Type::I1 ? 1 : T == Type::I8 ? 8 : T == Type::I16 ? 16 : T == Type::I32 ? 32 : T == Type::I64 ? 64 : 128 };
};

// (of a scalar type; V128 values are never masked)
inline u64 type_mask(Type t)
{
	return type_bits(t) >= 64 ? ~u64(0) : (u64(1) << type_bits(t)) - 1;
}

// A vector operation's lanes (its Inst::flags): lane i is bits [i * w, (i + 1) * w)
// of the 128, w the lane width. The float lanes hold IEEE-754 bit patterns.
struct Lanes {
	enum E { I8x16, I16x8, I32x4, I64x2, F32x4, F64x2 };
	Lanes() {}
	Lanes(E e) : v(u8(e)) {}
	operator E() const { return E(v); }
	u8 v;
};

inline int lane_bits(Lanes l)
{
	switch (l) {
		case Lanes::I8x16: return 8;
		case Lanes::I16x8: return 16;
		case Lanes::I32x4: case Lanes::F32x4: return 32;
		case Lanes::I64x2: case Lanes::F64x2: return 64;
	}
	return 0;
}

inline int lane_count(Lanes l) { return 128 / lane_bits(l); }
inline bool lanes_float(Lanes l) { return l == Lanes::F32x4 || l == Lanes::F64x2; }

// the scalar type of one lane (an extract's result, a splat's operand)
inline Type lane_type(Lanes l)
{
	return lane_bits(l) == 8 ? Type::I8 : lane_bits(l) == 16 ? Type::I16 : lane_bits(l) == 32 ? Type::I32 : Type::I64;
}

// the integer lanes of a width (8-64)
inline Lanes int_lanes(int bits)
{
	return bits == 8 ? Lanes::I8x16 : bits == 16 ? Lanes::I16x8 : bits == 32 ? Lanes::I32x4 : Lanes::I64x2;
}

struct V128 {
	u64 lo, hi;		// bits 0-63, 64-127
	V128() : lo(0), hi(0) {}
	V128(u64 lo_, u64 hi_) : lo(lo_), hi(hi_) {}
	bool operator==(const V128& o) const { return lo == o.lo && hi == o.hi; }
	bool operator!=(const V128& o) const { return !(*this == o); }
};

// sign-extends a value held zero-extended in its type to 64 bits
inline i64 sign_extend(Type t, u64 v)
{
	const int s = 64 - type_bits(t);
	return s == 0 ? i64(v) : i64(v << s) >> s;
}

struct Op {
	enum E {
	// values
	Const,			// imm = b | c << 32
	GetReg,			// c: slot
	SetReg,			// a: value, c: slot                      (no value)
	// arithmetic and logic: a, b of the result type. Shift amounts are taken
	// modulo the width, like the hosts do.
	Add, Sub, Mul, And, Or, Xor, Shl, Shr, Sar, Rol, Ror,
	Not, Neg,		// a
	// width changes: a -> the instruction's type
	Zext, Sext, Trunc,
	// comparisons: a, b -> I1
	CmpEq, CmpNe, CmpUlt, CmpUle, CmpSlt, CmpSle,
	// signed overflow of a + b, a - b (I32 or I64): -> I1; c: the operand type
	OvfAdd, OvfSub,
	Select,			// a: I1 condition, b: if true, c: if false
	// memory: c = space; the width is the instruction's type
	Load,			// a: address
	Store,			// a: address, b: value                    (no value)
	// C code: a = first argument in Block::args, b = argument count, c = helper
	Call,
	// leaving the block: the guest state is in memory at that point.
	// With kExitLinkable, c is the guest pc execution goes on at, known while
	// translating: the backend may then jump straight to that block.
	// With kExitIndirect, the pc is known at run time only, in the jump
	// table's pc slot: the backend may look it up in the table (Env::jump).
	Exit,
	ExitIf,			// a: I1 condition
	// floating point. Values stay integers holding IEEE-754 bit patterns: an
	// I32 is a single, an I64 a double. The semantics are the host's SSE2 with
	// MXCSR at its default (round to nearest even, no flush to zero, exceptions
	// masked): what a guest does otherwise, its frontend spells out.
	FAdd, FSub, FMul, FDiv,		// a, b of the result's type
	FSqrt,			// a
	FCmpEq, FCmpLt, FCmpLe,		// a, b -> I1, ordered (false with a NaN); c: the operand type
	FCmpUno,		// a, b -> I1: either is a NaN; c: the operand type
	FExt,			// a (I32: a single) -> I64 (a double)
	FRnd,			// a (I64: a double) -> I32 (a single), rounded
	SIToF,			// a (a signed I32 or I64) -> the result's type, as a float
	// a (a float of its type) -> the result's type (I32, I64), signed; c: 1
	// truncates, 0 rounds to nearest even. NaN or out of range: the "integer
	// indefinite" (the sign bit alone)
	FToSI,

	// host memory: a (I64) is a host address, plain memory (no handler, no
	// page, any alignment, little-endian). HLoad's type is the result's
	// (zero-extended), HStore's b the value; for a V128, flags 0 moves 128
	// bits, 1 the low 64 (a load zeroes the high half). Loads are not merged:
	// a store may come between them.
	HLoad, HStore,

	// vectors (V128; Inst::flags: the Lanes). Every backend gives these exact
	// bits; the float lanes have the floating-point semantics above, per lane,
	// but for one thing the hosts differ on: when both operands of VFAdd...
	// VFDiv are NaNs, the result is either one, quieted (x86 takes the first,
	// ARM a signalling one first).
	VConst,			// c: the constant, Block::vconsts[c]
	VSplat,			// a (a scalar of lane_type) in every lane
	VExtract,		// a, lane c -> lane_type (zero-extended)
	VInsert,		// a with lane c set to b (a scalar of lane_type)
	// lane by lane, a and b; integer lanes wrap. VMul: I16x8, I32x4, the
	// product's low half; VMulHi: I16x8, its high half, c: 1 signed, 0 unsigned
	VAdd, VSub, VMul, VMulHi,
	// bitwise (the lanes don't matter); VAndNot: a & ~b
	VAnd, VOr, VXor, VAndNot,
	// I16x8, I32x4, I64x2: by c (an immediate), or by b (a scalar I32, the same
	// for every lane). An amount of the lane width or more gives 0 (Shl, Shr),
	// or the sign in every bit (Sar)
	VShlI, VShrI, VSarI, VShl, VShr, VSar,
	// integer lanes -> each lane all ones (true) or 0; VCmpGt: signed, 8-32 bits
	VCmpEq, VCmpGt,
	VSelect,		// bitwise: a (the mask) ? b : c (c: a value)
	// F32x4, F64x2: as FAdd...; the compares give masks like VCmpEq
	VFAdd, VFSub, VFMul, VFDiv,
	VFCmpEq, VFCmpLt, VFCmpLe, VFCmpUno,
	// conversions (flags: the operand's lanes): I32x4 -> F32x4 (rounded);
	// F32x4 -> I32x4 (c: 1 truncates, 0 rounds; NaN or out of range: 0x80000000);
	// F64x2 -> the low 2 lanes of an F32x4, rounded, the high 2 zero; the low 2
	// lanes of an F32x4 -> F64x2
	VI32ToF32, VF32ToI32, VF64ToF32, VF32ToF64,
	// lanes of a and b: Zip interleaves the low (Lo) or high (Hi) halves
	// (a0 b0 a1 b1 ...), Unzip takes the even (Lo) or odd (Hi) lanes (a0 a2 ...
	// b0 b2 ...)
	VZipLo, VZipHi, VUnzipLo, VUnzipHi,
	// the lanes of a, then b (16-64 bits), to half their width: c 0 keeps the
	// low half, 1 saturates signed, 2 saturates a signed lane to unsigned
	VNarrow,
	// the low (Lo) or high (Hi) half of a's lanes (8-32 bits) to twice their
	// width: c 0 zero-extends, 1 sign-extends
	VWidenLo, VWidenHi,
	VMaskBits,		// a -> I32: bit i is lane i's top bit
	VAnyTrue,		// a -> I1: a bit of a is set
	// an I32x4 of the elements at host address a (I64) + each lane of b (an
	// I32x4 of unsigned byte offsets), zero-extended; flags: the elements'
	// width as lanes (I8x16: bytes, I16x8, I32x4)
	VGather,
	Count
	};
	Op() {}
	Op(E e) : v(u8(e)) {}
	operator E() const { return E(v); }
	u8 v;
};

inline bool is_vector_op(Op op) { return op >= Op::VConst && op < Op::Count; }

// The operands of an operation that are values (calls: theirs are in
// Block::args; the bases of sync records aside)
struct Operands {
	enum E { None, A, AB, ABC, Call };
};

inline Operands::E operand_shape(Op op)
{
	switch (op) {
		case Op::Const: case Op::GetReg: case Op::Exit: case Op::VConst:
			return Operands::None;
		case Op::SetReg: case Op::Not: case Op::Neg: case Op::Zext: case Op::Sext: case Op::Trunc:
		case Op::FSqrt: case Op::FExt: case Op::FRnd: case Op::SIToF: case Op::FToSI:
		case Op::Load: case Op::ExitIf: case Op::HLoad:
		case Op::VSplat: case Op::VExtract: case Op::VShlI: case Op::VShrI: case Op::VSarI:
		case Op::VI32ToF32: case Op::VF32ToI32: case Op::VF64ToF32: case Op::VF32ToF64:
		case Op::VWidenLo: case Op::VWidenHi: case Op::VMaskBits: case Op::VAnyTrue:
			return Operands::A;
		case Op::Select: case Op::VSelect:
			return Operands::ABC;
		case Op::Call:
			return Operands::Call;
		default:		// binary, compare, store, the other vector operations
			return Operands::AB;
	}
}

static const u16 kExitLinkable = 1;	// Inst::flags of Exit / ExitIf
static const u16 kExitIndirect = 2;
// with kExitIndirect: the pc is known while translating (c); the exit writes
// it to the jump table's pc slot, and the backend may jump through that pc's
// entry of the table, whose address it knows
static const u16 kExitKnown = 4;

// Inst::flags of Load / Store: the sync record's tag (below), and this bit:
// once its function returns, a nonzero abort slot ends the block (an
// exception taken by the function, which left the guest state final). The
// block then exits right after the access, its earlier stores all made.
static const u16 kMemAbortExit = 0x8000;
static const u16 kMemSyncMask = 0x7fff;

// Guest state written only where C code may run or the block exits, instead
// of by every instruction: the backend writes a sync record on a memory
// access's slow path (before calling the handler) and on an exit's path.
// An item sets a slot to a constant, or to a base plus a constant: a slot,
// or a value of the block (then it counts as an operand of every load,
// store and exit carrying the record). With `verify`, after the handler the
// slot must still hold it, or the abort slot gets 1. A load or store has its
// record in Inst::flags, an exit in Inst::b (the record's index + 1; 0: none).
static const u32 kNoSlot = ~u32(0);

typedef u32 Value;
static const Value kNoValue = ~Value(0);

// an aggregate: make_sync() fills one (a brace list must give value too)
struct SyncItem {
	u32   slot;
	u32   base;			// kNoSlot: none
	i32   imm;
	bool  verify;
	Value value;		// the base instead of a slot; kNoValue: none
};

inline SyncItem make_sync(u32 slot, u32 base, i32 imm, bool verify, Value value = kNoValue)
{
	SyncItem it = { slot, base, imm, verify, value };
	return it;
}

struct SyncRecord {
	u32 first;
	u32 count;
};

const char* op_name(Op op);

struct Inst {
	Op    op;
	Type  type;
	u16   flags;
	Value a;
	Value b;
	u32   c;

	u64 imm() const { return u64(b) | (u64(c) << 32); }
};
DRC_STATIC_ASSERT(sizeof(Inst) == 16, "Inst must stay 16 bytes");

inline Inst make_inst(Op op, Type t, u16 flags, Value a, Value b, u32 c)
{
	Inst in;
	in.op = op;
	in.type = t;
	in.flags = flags;
	in.a = a;
	in.b = b;
	in.c = c;
	return in;
}

// A guest location: the address of the core variable and its type.
//
// Who may see it outside the block: helper calls and exits see every slot
// (it must be in memory there, and calls may change it). The C code behind
// a memory access (handlers) sees only the exposed slots: they are stored
// before a load or store, and read again after it.
struct Slot {
	void*       addr;
	Type        type;
	bool        exposed;		// read or written by memory handlers
	const char* name;
};

inline Slot make_slot(void* addr, Type t, bool exposed, const char* name)
{
	Slot s;
	s.addr = addr;
	s.type = t;
	s.exposed = exposed;
	s.name = name;
	return s;
}

// The page tables behind a space, when native code may walk them itself and
// call the space's functions only for handler pages. An entry is a host
// pointer to the page, or a handler index below max_handler.
struct PageTables {
	u8** read_map;			// NULL: no inline access
	u8** write_map;
	int  page_shift;
	u32  page_mask;
	uintptr_t max_handler;
	u32  mask_below;		// an address below it is ANDed with addr_mask
	u32  addr_mask;
	u32  xor8;				// byte lanes of the host storage: address ^ xor8
	u32  xor16;
	bool swap32;			// 32-bit words stored with their halves swapped
	// per (address >> watch_shift): nonzero sends the writes to the function
	const u8* write_watch;
	int  watch_shift;
	// optional: the same tables indexed by the address as it comes, the
	// masking (mask_below, addr_mask) already applied by whoever fills them;
	// then native code skips it. The function still gets the address as is.
	u8* const* read_shadow;
	u8* const* write_shadow;
	const u8* watch_shadow;
	// optional, indexed as the shadows: per page, a bit per halfword holding
	// translated code (NULL: none). A write hitting a watched granule but
	// not code is then done by native code, without the function.
	u8* const* code_bitmap;
	// instead of the maps: the core's own direct-mapped cache of pages (the
	// MIPS3 interpreter's virtual page -> host memory). Entry (address >>
	// page_shift) & cache_mask is a PageCacheEntry; native code reads plain
	// memory there when the entry's tag is the address with its page offset
	// cleared but for the bits that make it misaligned (an unaligned access
	// never matches), else calls the function (which fills the entry as the
	// interpreter does)
	const void* read_cache;
	const void* write_cache;
	u32  cache_mask;
	// optional, tested before the rest: a linear region, as the address
	// comes, below linear_limit is plain memory at linear_host + (address &
	// linear_mask) (a RAM and its mirrors). Writes there go to the function
	// when linear_watch[offset >> linear_watch_shift] is nonzero (code)
	u8*  linear_host;
	u32  linear_limit;
	u32  linear_mask;
	const u8* linear_watch;
	int  linear_watch_shift;

	PageTables()
		: read_map(NULL), write_map(NULL), page_shift(0), page_mask(0), max_handler(0), mask_below(0),
		  addr_mask(~0u), xor8(0), xor16(0), swap32(false), write_watch(NULL), watch_shift(0),
		  read_shadow(NULL), write_shadow(NULL), watch_shadow(NULL), code_bitmap(NULL),
		  read_cache(NULL), write_cache(NULL), cache_mask(0),
		  linear_host(NULL), linear_limit(0), linear_mask(0), linear_watch(NULL), linear_watch_shift(0)
	{
	}
};

// An entry of a core's page cache (PageTables::read_cache): the page's
// address with its offset clear (~0: no page), and its host memory
struct PageCacheEntry {
	u32 tag;
	u32 unused;
	u8* host;
};
DRC_STATIC_ASSERT(sizeof(void*) != 8 || sizeof(PageCacheEntry) == 16, "PageCacheEntry: 16 bytes, for the backends' indexing (64-bit hosts)");

// A memory space, accessed exactly as the core's interpreter does.
struct Space {
	u8   (*read8)(u32);
	u16  (*read16)(u32);
	u32  (*read32)(u32);
	void (*write8)(u32, u8);
	void (*write16)(u32, u16);
	void (*write32)(u32, u32);
	const char* name;
	PageTables pages;			// optional
	u64  (*read64)(u32);		// for I64 accesses (NULL: none)
	void (*write64)(u32, u64);

	Space()
		: read8(NULL), read16(NULL), read32(NULL), write8(NULL), write16(NULL), write32(NULL), name(NULL),
		  read64(NULL), write64(NULL)
	{
	}
};

// A C function callable from a block. The thunk calls it from the IR
// interpreter; the native backends call fn directly.
struct Helper {
	void*       fn;
	u64       (*thunk)(void* fn, const u64* args);
	u8          nargs;
	bool        has_result;
	Type        result;
	const char* name;
};

// Where indirect exits go: a direct-mapped table, kept by the runtime, from
// guest pcs to the native code a block may jump to without the dispatcher
// (code that checks itself whether it may run). Entry (pc >> shift) & mask;
// an empty entry has a pc no exit leaves to, and code that goes back to the
// dispatcher all the same.
struct JumpEntry {
	u32   pc;
	u32   unused;
	void* code;
};
DRC_STATIC_ASSERT(sizeof(void*) != 8 || sizeof(JumpEntry) == 16, "JumpEntry: 16 bytes, for the backends' indexing (64-bit hosts)");

struct JumpTable {
	const JumpEntry* entries;		// NULL: no table, indirect exits leave
	u32 mask;
	int shift;
	u32 pc_slot;			// I32: the guest pc as the block exits

	JumpTable() : entries(NULL), mask(0), shift(0), pc_slot(kNoSlot) {}
};

struct Env {
	std::vector<Slot>   slots;
	std::vector<Space>  spaces;
	std::vector<Helper> helpers;
	u32 abort_slot;			// set to 1 when a verified sync item fails
	JumpTable jump;

	Env() : abort_slot(kNoSlot) {}
};

struct Block {
	std::vector<Inst>  insts;
	std::vector<Value> args;		// call arguments
	std::vector<SyncItem> sync_items;
	std::vector<SyncRecord> syncs;
	std::vector<V128> vconsts;		// VConst's constants
	u32 guest_pc;
	u32 guest_insns;
	// a kernel: code called from C, not guest code. No guard; a linkable exit
	// to guest_pc goes back to the top (a loop), on every backend
	bool kernel;

	Block() : guest_pc(0), guest_insns(0), kernel(false) {}

	void clear()
	{
		insts.clear();
		args.clear();
		sync_items.clear();
		syncs.clear();
		vconsts.clear();
		guest_pc = 0;
		guest_insns = 0;
		kernel = false;
	}

	// calls f on every value a sync record uses as a base
	template <typename F>
	void for_each_sync_value(const SyncRecord* rec, F& f) const
	{
		if (rec)
			for (u32 k = 0; k < rec->count; k++)
				if (sync_items[rec->first + k].value != kNoValue)
					f(sync_items[rec->first + k].value);
	}

	// the sync record of a load, store or exit, or NULL
	const SyncRecord* sync_of(const Inst& in) const
	{
		u32 tag = 0;
		if (in.op == Op::Load || in.op == Op::Store)
			tag = in.flags & kMemSyncMask;
		else if (in.op == Op::Exit || in.op == Op::ExitIf)
			tag = in.b;
		return tag ? &syncs[tag - 1] : NULL;
	}
};

// Calls f(Value) on every operand of `in` that is a value, the bases of its
// sync record included. f is a function object, taken by reference (its
// state stays the caller's); in C++03 its type is declared at namespace scope.
template <typename F>
void for_each_operand(const Inst& in, const Block& block, F& f)
{
	if (in.op == Op::Load || in.op == Op::Store || in.op == Op::Exit || in.op == Op::ExitIf)
		block.for_each_sync_value(block.sync_of(in), f);
	switch (operand_shape(in.op)) {
		case Operands::None:
			break;
		case Operands::A:
			f(in.a);
			break;
		case Operands::AB:
			f(in.a); f(in.b);
			break;
		case Operands::ABC:
			f(in.a); f(in.b); f(Value(in.c));
			break;
		case Operands::Call:
			for (u32 j = 0; j < in.b; j++)
				f(block.args[in.a + j]);
			break;
	}
}

std::string dump(const Block& block, const Env& env);

} // namespace drc
